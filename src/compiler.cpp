#include "compiler.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <iterator>
#include <regex>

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
std::string checkSpirvBindings(const std::vector<uint8_t>& code, const StageInfo& stage) {
    std::vector<uint32_t> words(code.size() / 4);
    std::memcpy(words.data(), code.data(), words.size() * 4);
    constexpr uint32_t OpDecorate = 71, Binding = 33, DescriptorSet = 34;
    for (size_t i = 5; i < words.size();) {
        const uint32_t op = words[i] & 0xffff, length = words[i] >> 16;
        if (length == 0 || i + length > words.size()) return "slangc produced malformed SPIR-V";
        if (op == OpDecorate && length == 4) {
            const uint32_t kind = words[i + 2], value = words[i + 3];
            const bool bad = (kind == Binding && value != 0) ||
                             (kind == DescriptorSet && int(value) != stage.paramsSpace &&
                              int(value) != stage.resourceSpace);
            if (bad)
                return std::string(stage.entry) +
                       " uses a resource Shady does not bind. Only the Params cbuffer, the "
                       "instance buffer (vertex, compute) and _MainTex (fragment) are available; see shaders/default.slang.";
        }
        i += length;
    }
    return {};
}

bool compileStage(const StageInfo& stage, const fs::path& input, const fs::path& includeDir,
                  SDL_GPUShaderFormat format, StageCode& result, std::string& log) {
    const bool metal = format == SDL_GPU_SHADERFORMAT_MSL;
    const char* target = metal ? "metal" : format == SDL_GPU_SHADERFORMAT_DXIL ? "dxil" : "spirv";
    const fs::path outputPath = input.parent_path() / (std::string(stage.entry) + ".out");
    const std::string space = std::to_string(stage.paramsSpace);

    std::vector<std::string> args{
        slangcPath(), utf8(input), "-target", target, "-entry", stage.entry, "-stage", stage.stage,
        "-matrix-layout-column-major", "-I", utf8(includeDir), "-I", utf8(resourcePath("shaders")), stage.define,
        "-DSHADY_PARAMS_SET=" + space, "-DSHADY_PARAMS_SPACE=space" + space,
        // Metal has one flat buffer index space, so storage goes after the uniform buffer.
        metal ? "-DSHADY_INSTANCES_IN=t1" : "-DSHADY_INSTANCES_IN=t0",
        metal ? "-DSHADY_INSTANCES_OUT=u1" : "-DSHADY_INSTANCES_OUT=u0",
        "-o", utf8(outputPath)};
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
        if (auto error = checkSpirvBindings(result.code, stage); !error.empty()) {
            log += "error: " + error + "\n";
            return false;
        }
    }
    if (metal) result.code.push_back(0);
    result.entryPoint = format == SDL_GPU_SHADERFORMAT_SPIRV ? "main" : stage.entry;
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
    std::smatch match;
    static const std::regex threads(R"(numthreads\s*\(\s*(\d{1,4})\s*,\s*(\d{1,4})\s*,\s*(\d{1,4})\s*\))");
    if (std::regex_search(code, match, threads))
        for (int i = 0; i < 3; ++i) result.threads[i] = uint32_t(std::stoul(match[i + 1]));

    const fs::path includeDir = file.has_parent_path() ? file.parent_path() : fs::path(".");
    auto compile = [&](const StageInfo& stage, StageCode& out) {
        return compileStage(stage, input, includeDir, format, out, result.log);
    };
    result.ok = compile(kVertex, result.vertex) && compile(kFragment, result.fragment) &&
                (!result.hasCompute || compile(kCompute, result.compute));

    replaceAll(result.log, utf8(input), utf8(file));
    fs::remove_all(dir, ec);
    return result;
}
