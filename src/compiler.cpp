#include "compiler.hpp"

#include "json.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <regex>
#include <set>

namespace fs = std::filesystem;

namespace {

struct StageInfo {
    const char* entry;
    const char* stage;
    const char* define;
    int paramsSpace; // SDL_GPU's uniform buffer set/space for this stage
    int resourceSpace; // textures and storage buffers
};
constexpr StageInfo kVertex{"vertexMain", "vertex", "-DSHADY_STAGE_VERTEX", 1, 0};
constexpr StageInfo kFragment{"fragmentMain", "fragment", "-DSHADY_STAGE_FRAGMENT", 3, 2};
constexpr StageInfo kCompute{"computeMain", "compute", "-DSHADY_STAGE_COMPUTE", 2, 1};
constexpr StageInfo kPostVertex{"postVertexMain", "vertex", "-DSHADY_STAGE_POST", 1, 0};
constexpr StageInfo kPost{"postMain", "fragment", "-DSHADY_STAGE_POST", 3, 2};

constexpr StageInfo kSort{"sortMain", "compute", "-DSHADY_STAGE_COMPUTE", 2, 1};

std::string utf8(const fs::path& path) {
    auto text = path.u8string();
    return {text.begin(), text.end()};
}

bool runProcess(const std::vector<std::string>& args, std::string& output) {
    std::vector<const char*> argv;
    for (const auto& arg : args) argv.push_back(arg.c_str());
    argv.push_back(nullptr);

    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
    SDL_Process* process = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    if (!process) {
        output = "Could not start '" + args[0] + "': " + SDL_GetError() +
                 "\nInstall slangc, then set the SLANGC environment variable or reconfigure with "
                 "-DSLANGC_EXECUTABLE=/path/to/slangc\n";
        return false;
    }
    size_t size = 0;
    int exitCode = -1;
    if (void* data = SDL_ReadProcess(process, &size, &exitCode)) {
        output.assign(static_cast<const char*>(data), size);
        SDL_free(data);
    } else {
        output = std::string("Could not read slangc output: ") + SDL_GetError() + "\n";
    }
    SDL_DestroyProcess(process);
    if (exitCode != 0 && output.empty())
        output = "slangc exited with code " + std::to_string(exitCode) + "\n";
    return exitCode == 0;
}

void replaceAll(std::string& text, const std::string& from, const std::string& to) {
    for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size())
        text.replace(at, from.size(), to);
}

// A SPIR-V module using descriptors the pipeline layout lacks can crash the driver
// (and take unsaved edits with it), so reject it before it gets that far.
std::string checkSpirvBindings(const std::vector<uint8_t>& code, const StageInfo& stage, bool vertexTextures) {
    if (&stage == &kSort) return {}; // Shady's own
    std::vector<uint32_t> words(code.size() / 4);
    std::memcpy(words.data(), code.data(), words.size() * 4);
    constexpr uint32_t OpDecorate = 71, Binding = 33, DescriptorSet = 34;
    constexpr uint32_t OpTypeImage = 25, OpTypeSampledImage = 27, OpTypePointer = 32, OpVariable = 59;
    std::map<uint32_t, uint32_t> bindings, sets, pointers; // by result id
    std::set<uint32_t> textures; // plain 2D images, and those combined with a sampler
    bool allowed = true;
    for (size_t i = 5; i < words.size();) { // types and decorations come before the variables
        const uint32_t op = words[i] & 0xffff, length = words[i] >> 16;
        if (length == 0 || i + length > words.size()) return "slangc produced malformed SPIR-V";
        const uint32_t* word = &words[i];
        if (op == OpDecorate && length == 4 && word[2] == Binding) bindings[word[1]] = word[3];
        if (op == OpDecorate && length == 4 && word[2] == DescriptorSet) sets[word[1]] = word[3];
        if (op == OpTypeImage && length >= 9 && word[3] == 1 && !word[5] && !word[6] && word[7] == 1) textures.insert(word[1]);
        if (op == OpTypeSampledImage && length == 3 && textures.contains(word[2])) textures.insert(word[1]);
        if (op == OpTypePointer && length == 4) pointers[word[1]] = word[3];
        if (op == OpVariable && length >= 4 && sets.contains(word[2])) {
            const int set = int(sets[word[2]]);
            const uint32_t binding = bindings[word[2]];
            const bool texture = textures.contains(pointers[word[1]]);
            const bool fragment = std::string(stage.stage) == "fragment", vertex = std::string(stage.stage) == "vertex";
            if (texture)
                allowed = allowed && (fragment ? set == 2 && binding < kTextureSlots + 2
                                               : set == 0 && binding < kTextureSlots && (!vertex || vertexTextures));
            else if (vertex && set == 0 && vertexTextures)
                allowed = allowed && (binding == kTextureSlots || binding == kTextureSlots + 1);
            else
                allowed = allowed && binding == 0 && (set == stage.paramsSpace || (set == stage.resourceSpace && !fragment));
        }
        i += length;
    }
    if (allowed) return {};
    return std::string(stage.entry) +
           " uses a resource Shady does not bind. Only the Params cbuffer, the instance buffer (vertex, "
           "compute) and 2D textures in slots 0 to 5 are available; see shaders/default.slang.";
}

bool compileStage(const StageInfo& stage, const fs::path& input, const fs::path& includeDir,
                  SDL_GPUShaderFormat format, const CompileResult& shader, StageCode& result, std::string& log) {
    const bool metal = format == SDL_GPU_SHADERFORMAT_MSL;
    const char* target = metal ? "metal" : format == SDL_GPU_SHADERFORMAT_DXIL ? "dxil" : "spirv";
    const fs::path outputPath = input.parent_path() / (std::string(stage.entry) + ".out");
    const std::string space = std::to_string(stage.paramsSpace);
    const std::string textures = std::string(stage.stage) == "fragment" ? "2" : "0";

    std::vector<std::string> args{
        slangcPath(), utf8(input), "-target", target, "-entry", stage.entry, "-stage", stage.stage,
        "-matrix-layout-column-major", "-I", utf8(includeDir), "-I", utf8(resourcePath("shaders")), stage.define,
        "-DSHADY_PARAMS_SET=" + space, "-DSHADY_PARAMS_SPACE=space" + space,
        // Metal has one flat buffer index space, so storage goes after the uniform buffer.
        metal ? "-DSHADY_INSTANCES_IN=t1" : shader.vertexTextures ? "-DSHADY_INSTANCES_IN=t6" : "-DSHADY_INSTANCES_IN=t0",
        metal ? "-DSHADY_ORDER_IN=t2" : "-DSHADY_ORDER_IN=t7",
        metal ? "-DSHADY_SORT_IN=t1" : "-DSHADY_SORT_IN=t0", metal ? "-DSHADY_SORT_OUT=u2" : "-DSHADY_SORT_OUT=u0",
        "-DSHADY_INSTANCES_BINDING=6", "-DSHADY_ORDER_BINDING=7",
        "-DSHADY_TEXTURE_SET=" + textures, "-DSHADY_TEXTURE_SPACE=space" + textures,
        metal ? "-DSHADY_INSTANCES_OUT=u1" : "-DSHADY_INSTANCES_OUT=u0",
        "-o", utf8(outputPath)};
    if (shader.hasPost) args.push_back("-DSHADY_POST");
    if (shader.hasLit) args.push_back("-DSHADY_LIT");
    if (&stage == &kVertex) args.insert(args.end(), {"-reflection-json", utf8(input.parent_path() / "params.json")});
    if (format == SDL_GPU_SHADERFORMAT_DXIL) args.insert(args.end(), {"-profile", "sm_6_0"});
    if (format == SDL_GPU_SHADERFORMAT_SPIRV) args.insert(args.end(), {"-profile", "spirv_1_3"});

    std::string output;
    const bool ok = runProcess(args, output);
    if (log.find(output) == std::string::npos) log += output; // stages repeat the same warnings
    if (!ok) {
        if (output.find("'dxc'") != std::string::npos)
            log += "DXIL needs dxcompiler.dll and dxil.dll next to slangc.exe, or start with "
                   "SDL_GPU_DRIVER=vulkan. See README.md.\n";
        return false;
    }

    std::ifstream file(outputPath, std::ios::binary);
    result.code.assign(std::istreambuf_iterator<char>(file), {});
    if (result.code.empty()) {
        log += std::string("slangc wrote no code for ") + stage.entry + "\n";
        return false;
    }
    if (format == SDL_GPU_SHADERFORMAT_SPIRV) {
        if (auto error = checkSpirvBindings(result.code, stage, shader.vertexTextures); !error.empty()) {
            log += "error: " + error + "\n";
            return false;
        }
    }
    if (metal) result.code.push_back(0);
    result.entryPoint = format == SDL_GPU_SHADERFORMAT_SPIRV ? "main" : stage.entry;
    return true;
}

// `float _Name; // @param 0.5 range(0, 1)` -> {"_Name", " 0.5 range(0, 1)"}
std::map<std::string, std::string> findParamHints(const std::string& source) {
    std::map<std::string, std::string> hints;
    for (size_t begin = 0; begin < source.size();) {
        const size_t end = std::min(source.find('\n', begin), source.size());
        const std::string line = source.substr(begin, end - begin);
        begin = end + 1;
        const size_t comment = line.find("//"), tag = line.find("@param");
        const size_t last = line.find_last_of(';', comment);
        if (comment == std::string::npos || tag == std::string::npos || tag < comment || last == std::string::npos) continue;
        auto isWord = [&](size_t i) { return SDL_isalnum(static_cast<unsigned char>(line[i])) || line[i] == '_'; };
        size_t stop = last;
        while (stop > 0 && SDL_isspace(static_cast<unsigned char>(line[stop - 1]))) --stop;
        size_t start = stop;
        while (start > 0 && isWord(start - 1)) --start;
        hints.emplace(line.substr(start, stop - start), line.substr(tag + 6));
    }
    return hints;
}

// Reads up to `count` numbers separated by commas or spaces; returns how many there were.
int readNumbers(const char* p, float* out, int count) {
    int found = 0;
    while (found < count) {
        while (*p == ' ' || *p == '\t' || *p == ',') ++p;
        char* after = nullptr;
        const float value = std::strtof(p, &after);
        if (after == p || !std::isfinite(value)) break;
        out[found++] = value;
        p = after;
    }
    return found;
}

void applyHint(ShaderField& field, const std::string& hint) {
    if (readNumbers(hint.c_str(), field.initial.data(), 4) == 1) // one number fills every component
        for (int i = 1; i < field.components; ++i) field.initial[size_t(i)] = field.initial[0];
    if (hint.find("true") != std::string::npos) field.initial[0] = 1;
    float range[2];
    const size_t at = hint.find("range(");
    if (at != std::string::npos && readNumbers(hint.c_str() + at + 6, range, 2) == 2 && range[0] < range[1]) {
        field.min = range[0];
        field.max = range[1];
    }
    field.color = field.type == ShaderField::Float && field.components >= 3 && hint.find("color") != std::string::npos;
    if (field.color && field.components == 3) field.initial[3] = 1; // engines store an alpha anyway
}

// `SHADY_TEXTURE(Noise, 1) // @param linear` on one line
bool isLinearTexture(const std::string& source, const std::string& name) {
    for (size_t at = 0; (at = source.find("SHADY_TEXTURE(", at)) != std::string::npos; ++at) {
        const std::string line = source.substr(at, source.find('\n', at) - at);
        const size_t first = line.find_first_not_of(" \t", 14), last = line.find_first_of(" \t,", first);
        const size_t tag = line.find("@param", line.find("//"));
        if (last != std::string::npos && "_" + line.substr(first, last - first) + "Tex" == name && line.find("//") != std::string::npos &&
            tag != std::string::npos && line.find("linear", tag) != std::string::npos)
            return true;
    }
    return false;
}

bool readResources(const Json& parameters, const std::string& source, CompileResult& result) {
    for (const Json& parameter : parameters.items) {
        const Json& type = parameter["type"];
        const std::string& shape = type["baseShape"].text;
        if (shape == "structuredBuffer" && type["resultType"]["kind"].text == "struct") { // not _Order
            for (const Json& size : type["resultType"]["sizes"].items)
                if (size["kind"].text == "uniform") result.instanceStride = uint32_t(std::clamp(size["value"].number, 0.0, 1e6));
        } else if (shape == "texture2D") {
            const Json& all = parameter["bindings"];
            const Json& binding = all.items.empty() ? parameter["binding"] : all.items[0];
            const double slot = binding["index"].number;
            if (binding["space"].number == (result.vertexTextures ? 0 : 2) && slot >= 0 && slot < kTextureSlots)
                result.textures.push_back({parameter["name"].text, uint32_t(slot), isLinearTexture(source, parameter["name"].text)});
        }
    }
    std::sort(result.textures.begin(), result.textures.end(), [](const auto& a, const auto& b) { return a.slot < b.slot; });
    if (result.instanceStride >= 32 && result.instanceStride <= 256 && result.instanceStride % 16 == 0) return true;
    result.log += "error: ShadyInstance has to start with positionScale and colorExtrude, and can add only float4 members, up to 256 bytes in total\n";
    return false;
}

// Offsets differ between Vulkan, D3D12 and Metal, so they come from slangc's reflection.
bool readParams(const std::string& reflection, const std::string& source, CompileResult& result) {
    Json root;
    if (!parseJson(reflection, root)) {
        result.log += "error: cannot read slangc's reflection output\n";
        return false;
    }
    if (!readResources(root["parameters"], source, result)) return false;
    const auto hints = findParamHints(source);
    for (const Json& parameter : root["parameters"].items) {
        if (parameter["type"]["kind"].text != "constantBuffer") continue;
        const Json& layout = parameter["type"]["elementVarLayout"];
        const double size = layout["binding"]["size"].number;
        if (size > 4096) { // SDL_GPU binds no more than this
            result.log += "error: " + parameter["name"].text + " is larger than 4096 bytes\n";
            return false;
        }
        result.paramsSize = uint32_t(size);
        for (const Json& member : layout["type"]["fields"].items) {
            const Json& type = member["type"];
            const bool vector = type["kind"].text == "vector";
            const std::string& scalar = (vector ? type["elementType"] : type)["scalarType"].text;
            const uint32_t bytes = uint32_t(member["binding"]["size"].number);
            ShaderField field;
            field.name = member["name"].text;
            field.offset = uint32_t(member["binding"]["offset"].number);
            field.components = vector ? int(type["elementCount"].number) : 1;
            bool known = true;
            if (field.name == "_ViewProjection" && type["kind"].text == "matrix" && bytes == 64) field.type = ShaderField::Matrix;
            else if (scalar == "float32") field.type = ShaderField::Float;
            else if (scalar == "int32" && !vector) field.type = ShaderField::Int;
            else if (scalar == "uint32" && !vector) field.type = ShaderField::Uint;
            else if (scalar == "bool" && !vector) field.type = ShaderField::Bool, field.componentSize = std::min(bytes, 4u);
            else known = false;
            if (!known || field.components < 1 || field.components > 4 || field.offset + bytes > result.paramsSize) {
                result.log += "warning: " + field.name + " stays zero: parameters can be float, float2, float3, float4, int, uint or bool\n";
                continue;
            }
            if (const auto hint = hints.find(field.name); hint != hints.end()) applyHint(field, hint->second);
            result.fields.push_back(std::move(field));
        }
        break;
    }
    if (std::none_of(result.fields.begin(), result.fields.end(), [](const auto& f) { return f.type == ShaderField::Matrix; }))
        result.log += "warning: Params has no 'float4x4 _ViewProjection', so the camera has no effect\n";
    return true;
}

} // namespace

fs::path resourcePath(const std::string& name) {
    if (const char* base = SDL_GetBasePath()) {
        const fs::path packaged = fs::path(reinterpret_cast<const char8_t*>(base)) / name;
        std::error_code ec;
        if (fs::exists(packaged, ec)) return packaged;
    }
    return fs::path(SOURCE_DIR) / name;
}

std::string slangcPath() {
    const char* fromEnvironment = SDL_getenv("SLANGC");
    if (fromEnvironment && *fromEnvironment) return fromEnvironment;
#ifdef _WIN32
    const fs::path packaged = resourcePath("slang/bin/slangc.exe");
#else
    const fs::path packaged = resourcePath("slang/bin/slangc");
#endif
    std::error_code ec;
    return fs::exists(packaged, ec) ? utf8(packaged) : SLANGC_EXECUTABLE;
}

bool canCompileDxil() {
    std::error_code ec;
    const std::string slangc = slangcPath();
    const fs::path path(std::u8string(slangc.begin(), slangc.end()));
    if (path.has_parent_path() && fs::exists(path.parent_path() / "dxcompiler.dll", ec)) return true;
    SDL_SharedObject* onSystemPath = SDL_LoadObject("dxcompiler.dll");
    SDL_UnloadObject(onSystemPath);
    return onSystemPath != nullptr;
}

bool definesPostProcess(const std::string& code) {
    static const std::regex definition(R"(\bfloat3\s+PostProcess\s*\()");
    return std::regex_search(code, definition);
}

bool definesLitSurface(const std::string& code) {
    static const std::regex definition(R"(\bShadyMaterial\s+LitSurface\s*\()");
    return std::regex_search(code, definition);
}

std::string stripComments(const std::string& source) {
    std::string out;
    for (size_t i = 0; i < source.size();) {
        if (source.compare(i, 2, "//") == 0) {
            i = std::min(source.find('\n', i), source.size());
        } else if (source.compare(i, 2, "/*") == 0) {
            const size_t end = source.find("*/", i + 2);
            i = end == std::string::npos ? source.size() : end + 2;
            out += ' ';
        } else {
            out += source[i++];
        }
    }
    return out;
}

CompileResult compileShader(const std::string& source, const fs::path& file,
                            SDL_GPUShaderFormat format) {
    CompileResult result;
    result.format = format;

    static std::atomic<unsigned> counter{0};
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) /
                         ("shady-" + std::to_string(SDL_GetPerformanceCounter()) + "-" +
                          std::to_string(counter++));
    if (ec || !fs::create_directories(dir, ec)) {
        result.log = "Could not create a temporary directory: " + ec.message() + "\n";
        return result;
    }
    const fs::path input = dir / file.filename();
    std::ofstream(input, std::ios::binary) << source;

    const std::string code = stripComments(source);
    result.hasCompute = code.find("computeMain") != std::string::npos;
    result.hasPost = definesPostProcess(code);
    result.hasLit = definesLitSurface(code);
    result.vertexTextures = code.find("SHADY_ORDER_BINDING") != std::string::npos;
    std::smatch match;
    static const std::regex threads(R"(numthreads\s*\(\s*(\d{1,4})\s*,\s*(\d{1,4})\s*,\s*(\d{1,4})\s*\))");
    if (std::regex_search(code, match, threads))
        for (int i = 0; i < 3; ++i) result.threads[i] = uint32_t(std::stoul(match[i + 1]));

    const fs::path includeDir = file.has_parent_path() ? file.parent_path() : fs::path(".");
    auto compile = [&](const StageInfo& stage, StageCode& out) {
        return compileStage(stage, input, includeDir, format, result, out, result.log);
    };
    result.ok = compile(kVertex, result.vertex) && compile(kFragment, result.fragment) &&
                (!result.hasCompute || compile(kCompute, result.compute)) &&
                (!result.hasPost || (compile(kPostVertex, result.postVertex) && compile(kPost, result.post)));
    if (result.ok && result.vertexTextures) { // the same every time, so compile it once
        static std::mutex mutex;
        static StageCode sort;
        const std::lock_guard lock(mutex);
        if (sort.code.empty()) {
            fs::copy_file(resourcePath("shaders/sort.slang"), dir / "sort.slang", fs::copy_options::overwrite_existing, ec);
            result.ok = compileStage(kSort, dir / "sort.slang", includeDir, format, result, sort, result.log);
        }
        result.sort = sort;
    }
    if (result.ok) {
        std::ifstream reflection(dir / "params.json", std::ios::binary);
        result.ok = readParams({std::istreambuf_iterator<char>(reflection), {}}, source, result);
    }

    replaceAll(result.log, utf8(input), utf8(file));
    fs::remove_all(dir, ec);
    return result;
}
