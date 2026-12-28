#include "mcp.hpp"

#include "headless.hpp"
#include "help.hpp"
#include "json.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace fs = std::filesystem;

namespace {

// From 2026-07-28 on, every request names its version. Before that, clients started with `initialize`.
constexpr const char* kModernVersion = "2026-07-28";
constexpr const char* kLegacyVersions[] = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
constexpr const char* kServerInfo = R"({"name": "shady", "title": "Shady", "version": "0.6.0"})";
constexpr const char* kInstructions =
    "Shady is a workbench for .slang shaders: a compute pass places instances of a mesh, vertex and fragment draw them, and an optional "
    "PostProcess changes the image. An optional LitSurface lets the engine light the object. A .shady project holds one or more shaders, each with its own mesh, textures and values. "
    "Read the docs page '2-shader-contract' before writing a shader. Then: create_project or list_projects, write_shader, which reports compile "
    "errors, and render to look at the result. If the person has the project open in Shady, it picks up the changes.";

// Each tool's arguments: name, type, what it is. A name with '!' is required.
struct Argument {
    const char *name, *type, *about;
};
struct Tool {
    const char *name, *about;
    bool readOnly;
    std::vector<Argument> arguments;
};
constexpr Argument kProject{"project!", "string", "Path of the .shady file"};
constexpr Argument kInput{"project!", "string", "Path of a .shady project, or of a single .slang file"};
constexpr Argument kShader{"shader", "string", "Name of the shader in the project, such as 'waves'. Default: the one shown last in Shady"};

const std::vector<Tool>& tools() {
    static const std::vector<Tool> all = {
        {"docs", "Read Shady's documentation. Without a page: lists the pages.", true, {{"page", "string", "Such as '2-shader-contract'"}}},
        {"list_projects", "List the projects used recently in Shady, and the folder for new ones.", true, {}},
        {"create_project", "Create a folder with a .shady project and its first shader. Never overwrites.", false,
         {{"name!", "string", "Name of the project, folder and shader"}, {"folder", "string", "Where to create it. Default: the folder Shady uses"},
          {"source", "string", "Slang source"}, {"template", "string", "What to start from instead of a source: Example, Blank, PBR, Toon and more. See docs page '9-templates'"}}},
        {"read_project", "Read a project: the settings and the source of every shader in it.", true, {kInput}},
        {"write_shader", "Replace the whole source of a shader and compile it. It is saved even if it does not compile; the errors are returned.", false,
         {kInput, kShader, {"source!", "string", "The complete Slang source"}}},
        {"add_shader", "Add another shader to a project. Uses <name>.slang next to the project if it exists, else creates it.", false,
         {kProject, {"name!", "string", "Name without .slang"}, {"source", "string", "Slang source for a new file"}, {"template", "string", "What to start from instead of a source: Example, Blank, PBR, Toon and more. See docs page '9-templates'"}}},
        {"update_project", "Change settings of one shader in a project, such as {\"mesh\": \"Sphere\", \"instances\": 200, \"parameters\": {\"_RimPower\": 3}}. Settings that are not named stay.", false,
         {kProject, kShader, {"settings!", "object", "Keys as in the .shady format, see docs page '7-shady-format'"}}},
        {"compile", "Compile a shader. Returns errors, or its parameters and textures.", true, {kInput, kShader}},
        {"render", "Draw a shader with its project's settings and return the image.", true,
         {kInput, kShader, {"settings", "object", "Settings for this image only, as in update_project, such as {\"camera\": [0.7, 0.6, 12], \"time\": 2}"},
          {"width", "integer", "Default 800"}, {"height", "integer", "Default 600"},
          {"frames", "integer", "Frames of 1/60 second to run before taking the image, for simulations. Default 1"}}},
        {"export", "Write engine files for a shader into an 'out' folder next to the project.", false,
         {kInput, kShader, {"engine!", "string", "Unity, Unreal or Godot"}}},
        {"list_engines", "List the engine projects that are open with Shady's bridge plugin.", true, {}},
        {"send_to_engine", "Send shaders to open engine projects, where the bridge plugin imports them and builds an object for each. Replaces what was sent before under the same name.", false,
         {kInput, {"shader", "string", "Default: all shaders in the project"}, {"engine_project", "string", "Name from list_engines. Default: all of them"}}},
        {"install_bridge", "Add the bridge plugin to a Unity, Unreal or Godot project.", false, {{"folder!", "string", "Folder of the engine project"}}},
    };
    return all;
}

struct Failure {
    std::string message;
};

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

fs::path fromUtf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string toolList() {
    std::string out;
    for (const Tool& tool : tools()) {
        std::string properties, required;
        for (const Argument& argument : tool.arguments) {
            std::string name = argument.name;
            if (name.back() == '!') {
                name.pop_back();
                required += (required.empty() ? "" : ", ") + jsonQuote(name);
            }
            properties += (properties.empty() ? "" : ", ") + jsonQuote(name) + ": {\"type\": \"" + argument.type + "\", \"description\": " + jsonQuote(argument.about) + "}";
        }
        out += (out.empty() ? "" : ", ") + ("{\"name\": " + jsonQuote(tool.name)) + ", \"description\": " + jsonQuote(tool.about) +
               ", \"inputSchema\": {\"type\": \"object\", \"properties\": {" + properties + "}, \"required\": [" + required +
               "], \"additionalProperties\": false}, \"annotations\": {\"readOnlyHint\": " + (tool.readOnly ? "true" : "false") + ", \"openWorldHint\": false}}";
    }
    return "[" + out + "]";
}

void write(const fs::path& path, const std::string& text) {
    std::ofstream stream(path, std::ios::binary);
    stream << text;
    stream.close();
    if (!stream) throw Failure{"cannot write " + utf8(path)};
}

struct Opened {
    fs::path file;
    std::vector<Document> documents;
    size_t active = 0, chosen = 0;
    Document& document() { return documents[chosen]; }

    void save() {
        std::vector<Project> shaders;
        for (const Document& document : documents) shaders.push_back(document.settings);
        write(file, writeProject(shaders, active, file.parent_path()));
    }
};

Opened openInput(const Json& arguments, bool projectOnly = false) {
    Opened opened;
    std::error_code ec;
    opened.file = fs::absolute(fromUtf8(arguments["project"].text), ec).lexically_normal();
    if (projectOnly && opened.file.extension() != ".shady") throw Failure{"this needs a .shady project"};
    std::string error;
    if (!loadDocuments(opened.file, opened.documents, opened.active, error)) throw Failure{error};
    opened.chosen = opened.active;
    if (const std::string& name = arguments["shader"].text; !name.empty()) {
        const int found = findDocument(opened.documents, name);
        if (found < 0) throw Failure{"the project has no shader called " + name};
        opened.chosen = size_t(found);
    }
    return opened;
}

// Goes through the text of a .shady file, so that these are the same names, units and checks.
void change(Project& project, const Json& settings, const fs::path& folder) {
    if (settings.type != Json::Object) throw Failure{"settings has to be an object"};
    Json json;
    parseJson(writeProject({project}, 0, folder), json);
    json.names.push_back("sendInstances"); // only written when it is off
    json.items.emplace_back().type = Json::Bool;
    json.items.back().number = project.scene.sendInstances;
    for (size_t i = 0; i < settings.names.size(); ++i) {
        const std::string& name = settings.names[i];
        const auto found = std::find(json.names.begin(), json.names.end(), name);
        if (found == json.names.end() || name == "shady" || name == "shader") throw Failure{"there is no setting called " + name + "; see docs page '7-shady-format'"};
        Json& old = json.items[size_t(found - json.names.begin())];
        const Json& value = settings.items[i];
        if (old.type != value.type) throw Failure{name + " has the wrong type; now it is " + writeJson(old)};
        if (old.type != Json::Object) {
            old = value;
            continue;
        }
        for (size_t k = 0; k < value.names.size(); ++k) { // parameters and textures
            Json item = value.items[k];
            if (name == "parameters" && (item.type == Json::Number || item.type == Json::Bool)) {
                Json list;
                list.type = Json::Array;
                item.type = Json::Number;
                list.items.push_back(item);
                item = list;
            }
            const auto member = std::find(old.names.begin(), old.names.end(), value.names[k]);
            if (member != old.names.end()) {
                old.items[size_t(member - old.names.begin())] = item;
            } else {
                old.names.push_back(value.names[k]);
                old.items.push_back(item);
            }
        }
    }
    std::vector<Project> changed;
    size_t active = 0;
    std::string error;
    if (!readProject(writeJson(json), folder, changed, active, error)) throw Failure{error};
    project = changed[0];
}

std::string compileReport(Document& document) {
    const CompileResult result = check(document);
    if (!result.ok) throw Failure{utf8(document.settings.shader) + " does not compile:\n" + result.log};
    std::string out = "Compiled " + utf8(document.settings.shader.filename()) + (result.hasCompute ? ", with" : ", without") + " a compute pass" + (result.hasPost ? " and PostProcess" : "") + (result.hasLit ? ", lit by the engine" : "") + ".\n" + result.log;
    const char* const types[] = {"float", "int", "uint", "bool", "matrix"};
    for (const ShaderField& field : document.settings.params.fields) {
        const auto value = document.settings.params.value(field);
        out += "\nparameter " + field.name + ": " + types[int(field.type)] + (field.components > 1 ? std::to_string(field.components) : "") + (field.color ? " color" : "") + " =";
        for (int i = 0; i < field.components; ++i) out += " " + std::to_string(value[size_t(i)]);
        if (field.min < field.max) out += ", from " + std::to_string(field.min) + " to " + std::to_string(field.max);
    }
    for (const ShaderTexture& texture : document.settings.params.textures) {
        const auto found = document.settings.textures.find(texture.name);
        out += "\ntexture " + texture.name + ": " + (found == document.settings.textures.end() || found->second.empty() ? "none, so it is white" : utf8(found->second));
    }
    return out;
}

// The source argument, else the template.
std::string startSource(const Json& arguments, Project& settings) {
    const std::string& name = arguments["template"].text;
    if (arguments["source"].type == Json::String) {
        if (!name.empty()) throw Failure{"give a source or a template, not both"};
        return arguments["source"].text;
    }
    std::string text, error;
    if (!readTemplate(name.empty() ? "Example" : name, text, settings, error)) throw Failure{error};
    return text;
}

int integer(const Json& arguments, const char* name, int fallback, int high) {
    const Json& value = arguments[name];
    if (value.type == Json::Null) return fallback;
    if (!(value.number >= 1 && value.number <= high) || value.number != std::floor(value.number))
        throw Failure{std::string(name) + " has to be a whole number from 1 to " + std::to_string(high)};
    return int(value.number);
}

std::string render(const Json& arguments) { // base64 PNG
    static GpuBackend gpu; // kept for the next image; the system frees it when the process ends
    static bool ready = false;
    const int width = integer(arguments, "width", 800, 4096), height = integer(arguments, "height", 600, 4096), frames = integer(arguments, "frames", 1, 3600);
    Opened opened = openInput(arguments);
    if (arguments["settings"].type != Json::Null) change(opened.document().settings, arguments["settings"], opened.file.parent_path());
    std::string log;
    if (!ready && !(ready = startHidden(gpu, log))) throw Failure{log};
    SDL_Surface* image = renderDocument(gpu, opened.document(), width, height, frames, log);
    if (!image) throw Failure{log};
    SDL_IOStream* memory = SDL_IOFromDynamicMem();
    const bool saved = SDL_SavePNG_IO(image, memory, false);
    SDL_DestroySurface(image);
    std::string png(size_t(std::max<Sint64>(SDL_TellIO(memory), 0)), '\0');
    SDL_SeekIO(memory, 0, SDL_IO_SEEK_SET);
    SDL_ReadIO(memory, png.data(), png.size());
    SDL_CloseIO(memory);
    if (!saved) throw Failure{std::string("cannot encode the image: ") + SDL_GetError()};

    static const char* const digits = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < png.size(); i += 3) {
        Uint32 bits = 0;
        for (size_t k = 0; k < 3; ++k) bits = bits << 8 | (i + k < png.size() ? Uint8(png[i + k]) : 0u);
        for (size_t k = 0; k < 4; ++k) out += i + k <= png.size() ? digits[bits >> (18 - 6 * k) & 63] : '=';
    }
    return out;
}

std::string call(const std::string& tool, const Json& arguments) {
    if (tool == "docs") {
        HelpWindow help;
        help.load();
        std::string list;
        for (const HelpWindow::Page& page : help.pages) {
            if (arguments["page"].text == utf8(page.path.stem())) return page.source;
            list += "\n" + utf8(page.path.stem()) + ": " + page.title;
        }
        if (!arguments["page"].text.empty()) throw Failure{"there is no such page. Pages:" + list};
        return "Pages:" + list;
    }
    if (tool == "list_projects") {
        ProjectManager projects;
        projects.load();
        std::string list = "New projects go into " + projects.parent + "\n";
        std::error_code ec;
        for (const fs::path& path : projects.recent)
            if (fs::exists(path, ec)) list += "\n" + utf8(path);
        return list;
    }
    if (tool == "create_project") {
        ProjectManager projects;
        projects.load();
        const std::string& folder = arguments["folder"].text;
        std::error_code ec;
        std::string error;
        Project settings;
        const std::string source = startSource(arguments, settings);
        const fs::path created = createProject(fs::absolute(fromUtf8(folder.empty() ? projects.parent : folder), ec), arguments["name"].text, source, error, settings);
        if (created.empty()) throw Failure{error};
        projects.remember(created);
        return "Created " + utf8(created);
    }
    if (tool == "read_project") {
        Opened opened = openInput(arguments);
        std::string out;
        if (opened.file.extension() == ".shady") readText(opened.file, out);
        for (const Document& document : opened.documents) out += "\n--- " + utf8(document.settings.shader) + "\n" + document.source;
        return out;
    }
    if (tool == "write_shader") {
        Opened opened = openInput(arguments);
        Document& document = opened.document();
        std::error_code ec;
        if (document.settings.shader.extension() != ".slang") throw Failure{"only .slang files can be written"};
        if (fs::equivalent(document.settings.shader, resourcePath("shaders/default.slang"), ec)) throw Failure{"this is Shady's own example. Use create_project first."};
        document.source = arguments["source"].text;
        write(document.settings.shader, document.source);
        return compileReport(document);
    }
    if (tool == "add_shader") {
        Opened opened = openInput(arguments, true);
        const std::string& name = arguments["name"].text;
        if (name.empty() || name.front() == '.' || name.find_first_of("/\\:*?\"<>|") != std::string::npos) throw Failure{"use a plain name, without a folder"};
        const fs::path file = opened.file.parent_path() / fromUtf8(name.ends_with(".slang") ? name : name + ".slang");
        if (findDocument(opened.documents, utf8(file.filename())) >= 0) throw Failure{"the project already has a shader called " + name};
        std::error_code ec;
        const bool exists = fs::exists(file, ec);
        if (exists && arguments["source"].type == Json::String) throw Failure{utf8(file) + " already exists. Leave out the source to add it as it is."};
        if (exists && !arguments["template"].text.empty()) throw Failure{utf8(file) + " already exists. Leave out the template to add it as it is."};
        Project settings;
        if (!exists) write(file, startSource(arguments, settings));
        Document& added = opened.documents.emplace_back();
        added.settings = settings;
        added.settings.shader = file;
        readText(file, added.source);
        opened.save();
        return "Added " + utf8(file) + "\n" + compileReport(added);
    }
    if (tool == "update_project") {
        Opened opened = openInput(arguments, true);
        change(opened.document().settings, arguments["settings"], opened.file.parent_path());
        opened.save();
        return "Saved. The settings of " + utf8(opened.document().settings.shader.filename()) + " are now:\n" + writeProject({opened.document().settings}, 0, opened.file.parent_path());
    }
    if (tool == "compile") {
        Opened opened = openInput(arguments);
        return compileReport(opened.document());
    }
    if (tool == "export") {
        Opened opened = openInput(arguments);
        const std::string& engine = arguments["engine"].text;
        const int target = engine == "Unity" ? 0 : engine == "Unreal" ? 1 : engine == "Godot" ? 2 : -1;
        if (target < 0) throw Failure{"engine has to be Unity, Unreal or Godot"};
        compileReport(opened.document());
        const Project& settings = opened.document().settings;
        const ExportResult result = exportShader(ExportTarget(target), opened.document().source, settings.shader, settings.params, settings.scene, opened.file.parent_path() / "out");
        if (!result.ok) throw Failure{result.message};
        return result.message;
    }
    if (tool == "list_engines") {
        std::string list;
        for (const BridgeProject& project : connectedProjects()) list += project.name + ": " + describe(project) + ", " + utf8(project.path) + "\n";
        return list.empty() ? "No engine project is open with the bridge plugin. Add it with install_bridge, then open the project in its editor." : list;
    }
    if (tool == "send_to_engine") {
        Opened opened = openInput(arguments);
        std::string log;
        // Clients commonly give up after a minute.
        if (!sendAndWait(arguments["shader"].text.empty() ? opened.documents : std::vector<Document>{opened.document()}, arguments["engine_project"].text, 45, log)) throw Failure{log};
        return log;
    }
    // install_bridge
    std::error_code ec;
    const ExportResult result = installBridge(fs::absolute(fromUtf8(arguments["folder"].text), ec));
    if (!result.ok) throw Failure{result.message};
    return result.message;
}

std::string failure(const std::string& id, int code, const std::string& message, const std::string& data = "") {
    return "{\"jsonrpc\": \"2.0\", \"id\": " + id + ", \"error\": {\"code\": " + std::to_string(code) + ", \"message\": " + jsonQuote(message) + (data.empty() ? "" : ", \"data\": " + data) + "}}";
}

} // namespace

std::string answerMcp(const std::string& message) {
    Json request;
    if (!parseJson(message, request)) return failure("null", -32700, "Parse error");
    if (request.type != Json::Object || request["method"].type != Json::String) return failure("null", -32600, "Invalid request");
    if (request["id"].type == Json::Null) return {}; // a notification
    const std::string id = writeJson(request["id"]), &method = request["method"].text;
    const Json& params = request["params"];
    const Json& meta = params["_meta"];
    const Json& version = meta["io.modelcontextprotocol/protocolVersion"];
    const bool modern = version.type == Json::String || method == "server/discover";
    if (modern) {
        if (version.type != Json::String || meta["io.modelcontextprotocol/clientCapabilities"].type != Json::Object)
            return failure(id, -32602, "_meta needs the protocol version and the client's capabilities");
        if (version.text != kModernVersion)
            return failure(id, -32022, "Unsupported protocol version", std::string("{\"supported\": [\"") + kModernVersion + "\"], \"requested\": " + jsonQuote(version.text) + "}");
    }
    auto result = [&](const std::string& members, bool cacheable = false) {
        return "{\"jsonrpc\": \"2.0\", \"id\": " + id + ", \"result\": {" + members +
               (!modern ? "" : std::string(", \"resultType\": \"complete\", \"_meta\": {\"io.modelcontextprotocol/serverInfo\": ") + kServerInfo + "}" +
                                   (cacheable ? ", \"ttlMs\": 3600000, \"cacheScope\": \"public\"" : "")) + "}}";
    };
    if (method == "server/discover")
        return result(std::string("\"supportedVersions\": [\"") + kModernVersion + "\"], \"capabilities\": {\"tools\": {}}, \"instructions\": " + jsonQuote(kInstructions), true);
    if (method == "initialize" && !modern) {
        const std::string& wanted = params["protocolVersion"].text;
        const bool known = std::find(std::begin(kLegacyVersions), std::end(kLegacyVersions), wanted) != std::end(kLegacyVersions);
        return result("\"protocolVersion\": " + jsonQuote(known ? wanted : kLegacyVersions[0]) + ", \"capabilities\": {\"tools\": {}}, \"serverInfo\": " + kServerInfo +
                      ", \"instructions\": " + jsonQuote(kInstructions));
    }
    if (method == "ping" && !modern) return "{\"jsonrpc\": \"2.0\", \"id\": " + id + ", \"result\": {}}";
    if (method == "tools/list") return result("\"tools\": " + toolList(), true);
    if (method != "tools/call") return failure(id, -32601, "Method not found: " + method);

    const std::string& name = params["name"].text;
    const Json& arguments = params["arguments"];
    const auto tool = std::find_if(tools().begin(), tools().end(), [&](const Tool& candidate) { return name == candidate.name; });
    if (tool == tools().end()) return failure(id, -32602, "Unknown tool: " + name);
    try {
        for (Argument argument : tool->arguments) {
            std::string key = argument.name;
            const bool required = key.back() == '!';
            if (required) key.pop_back();
            const Json& value = arguments[key.c_str()];
            const std::string type = argument.type;
            const bool fits = type == "string" ? value.type == Json::String : type == "object" ? value.type == Json::Object : value.type == Json::Number;
            if (value.type == Json::Null ? required : !fits) throw Failure{key + " is needed, as " + type};
        }
        if (name == "render") return result("\"content\": [{\"type\": \"image\", \"mimeType\": \"image/png\", \"data\": \"" + render(arguments) + "\"}]");
        return result("\"content\": [{\"type\": \"text\", \"text\": " + jsonQuote(call(name, arguments)) + "}]");
    } catch (const Failure& problem) {
        return result("\"content\": [{\"type\": \"text\", \"text\": " + jsonQuote(problem.message) + "}], \"isError\": true");
    } catch (const std::exception& problem) { // such as a path that the system refuses
        return result("\"content\": [{\"type\": \"text\", \"text\": " + jsonQuote(problem.what()) + "}], \"isError\": true");
    }
}

int runMcpServer() {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    // ponytail: one request at a time; use threads if clients ever wait on a slow import
    for (std::string line; std::getline(std::cin, line);) {
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        if (const std::string answer = answerMcp(line); !answer.empty()) std::cout << answer << '\n' << std::flush;
    }
    return 0;
}
