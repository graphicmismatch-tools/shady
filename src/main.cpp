#include "camera.hpp"
#include "compiler.hpp"
#include "editor.hpp"
#include "gpu_backend.hpp"
#include "headless.hpp"
#include "help.hpp"
#include "mcp.hpp"
#include "smoke_test.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string utf8(const fs::path& path) {
    auto text = path.u8string();
    return {text.begin(), text.end()};
}

fs::path fromUtf8(const char* text) {
    return fs::path(reinterpret_cast<const char8_t*>(text));
}

struct App {
    SDL_Window* window = nullptr;
    GpuBackend gpu;
    OrbitCamera camera;
    ShaderParams params;
    SceneOptions scene;
    bool animate = true;
    bool running = true;

    fs::path file;
    std::string source;
    bool isTemplate = false; // the bundled shader: saving asks for a new place
    fs::path projectFile;    // empty: only a shader is open
    std::string savedProject;
    std::vector<Document> shaders; // of the open project. The active one is out of date: it lives in the members around here
    size_t active = 0;
    int focusTab = 0; // frames for which the tab bar has to follow `active` instead of the other way around
    fs::file_time_type projectTime{};
    ProjectManager projects;
    fs::path meshFile; // empty: none
    std::map<std::string, fs::path> textures; // by name in the shader
    struct LoadedTexture {
        fs::path path;
        bool linear = false;
        bool operator==(const LoadedTexture&) const = default;
    };
    std::array<LoadedTexture, kTextureSlots> loadedTextures;
    std::string textureTarget; // which one the open file dialog is for
    bool fitMesh = true;
    bool dirty = false;
    fs::file_time_type fileTime{};
    double nextFileCheck = 0;
    CodeEditor editor;
    HelpWindow help;

    std::future<CompileResult> compiling;
    bool compileAgain = false;
    bool hasCompute = false;
    std::string log;
    std::string notes; // log lines that the next compile must not clear
    bool scrollLog = false;

    std::vector<BridgeProject> bridges; // open engine projects
    fs::path bridgeTarget;              // mailbox of the project that saving updates; empty: none yet
    std::string bridgeTargetName;
    bool sendOnSave = true;
    bool sendAll = false; // every shader of the project, not only the active one
    std::future<std::vector<std::pair<std::string, ExportResult>>> sending;
    BridgeProject sendingTo;
    bool sendAgain = false;
    std::vector<std::pair<BridgeProject, std::string>> sent; // waiting for the engine to finish these
    double nextBridgeCheck = 0;

    // Something that would discard unsaved edits, waiting for confirmation.
    enum class Pending { None, Open, Quit } pending = Pending::None;
    fs::path pendingFile;
    Uint32 dialogEvent = 0;

    void print(const std::string& text) {
        log += text;
        if (!log.empty() && log.back() != '\n') log += '\n';
        scrollLog = true;
    }

    void compile() {
        if (compiling.valid()) {
            compileAgain = true;
            return;
        }
        compiling = std::async(std::launch::async, compileShader, source, file, gpu.shaderFormat);
    }

    void pollCompile() {
        if (!compiling.valid() || compiling.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        const CompileResult result = compiling.get();
        log = std::exchange(notes, {});
        if (!result.log.empty()) print(result.log);
        std::string error;
        if (!result.ok) {
            print("Compile failed; still showing the last working shader.");
        } else if (!gpu.setShader(result, error)) {
            print("error: pipeline creation failed: " + error + "\nStill showing the last working shader.");
        } else {
            hasCompute = result.hasCompute;
            applyInterface(params, result);
            print("Compiled " + utf8(file.filename()) + (hasCompute ? " (compute, vertex, fragment" : " (vertex, fragment") +
                  (result.hasPost ? ", post" : "") + (result.hasLit ? ", lit)" : ")"));
            syncTextures();
        }
        if (compileAgain) {
            compileAgain = false;
            compile();
        }
    }

    void note(const std::string& text) {
        print(text);
        if (compiling.valid()) notes += text + "\n";
    }

    bool openShader(const fs::path& path) {
        std::string text;
        if (!readText(path, text)) {
            note("error: cannot read " + utf8(path));
            return false;
        }
        std::error_code ec;
        const fs::path absolute = fs::absolute(path, ec).lexically_normal();
        if (absolute != file) params.custom.clear(); // they belong to the other shader
        file = absolute;
        isTemplate = fs::equivalent(file, resourcePath("shaders/default.slang"), ec);
        source = std::move(text);
        dirty = false;
        fileTime = fs::last_write_time(file, ec);
        compile();
        return true;
    }

    Project settings() const { return {file, meshFile, textures, params, scene, camera, animate, fitMesh}; }

    // Everything that is open, edits included.
    std::vector<Document> documents() const {
        std::vector<Document> all = shaders;
        if (all.empty()) all.resize(1);
        all[active] = {settings(), source, dirty, fileTime};
        return all;
    }

    // Makes this the active shader.
    void show(Document document) {
        Project& project = document.settings;
        file = project.shader;
        std::error_code ec;
        isTemplate = fs::equivalent(file, resourcePath("shaders/default.slang"), ec);
        source = std::move(document.source);
        dirty = document.dirty;
        fileTime = document.fileTime;
        nextFileCheck = 0;
        project.params.fields = std::move(params.fields); // until the compile finishes
        project.params.textures = std::move(params.textures);
        project.params.instanceStride = params.instanceStride;
        params = std::move(project.params);
        scene = project.scene;
        camera = project.camera;
        animate = project.animate;
        fitMesh = project.fitMesh;
        compile(); // first, so that notes about the mesh outlive it
        // The paths stay even if loading fails, so that saving does not drop them.
        gpu.setMesh({});
        gpu.restart();
        meshFile = project.mesh;
        if (!meshFile.empty()) loadMesh(meshFile);
        textures = std::move(project.textures); // loaded once the compile tells their slots
    }

    void activate(size_t index) {
        focusTab = 2;
        if (index == active) return;
        shaders = documents();
        active = index;
        show(shaders[active]);
    }

    // What the open project looks like on disk once saved. Orbiting the camera, letting time run and
    // looking at another shader are not edits worth asking about, so `forComparing` leaves those out.
    std::string projectText(bool forComparing) const {
        std::vector<Project> all;
        for (size_t i = 0; i < std::max<size_t>(shaders.size(), 1); ++i) {
            Project& project = all.emplace_back(i == active ? settings() : shaders[i].settings);
            if (!forComparing) continue;
            project.camera = {};
            project.params.time = 0;
        }
        return writeProject(all, forComparing ? 0 : active, projectFile.parent_path());
    }

    bool unsaved() const {
        for (size_t i = 0; i < shaders.size(); ++i)
            if (i != active && shaders[i].dirty) return true;
        return dirty || (!projectFile.empty() && projectText(true) != savedProject);
    }

    bool openProject(const fs::path& path) {
        std::vector<Document> loaded;
        size_t index = 0;
        std::string error;
        if (!loadDocuments(path, loaded, index, error)) {
            print("error: " + error);
            return false;
        }
        std::error_code ec;
        const fs::path absolute = fs::absolute(path, ec).lexically_normal();
        if (absolute == projectFile) // a reload
            for (size_t i = 0; i < loaded.size(); ++i)
                if (loaded[i].settings.shader == file) index = i;
        projectFile = absolute;
        projectTime = fs::last_write_time(projectFile, ec);
        shaders = std::move(loaded);
        active = index;
        focusTab = 2;
        show(shaders[active]);
        savedProject = projectText(true);
        projects.remember(projectFile);
        return true;
    }

    // Creates the file if there is none.
    void addShader(fs::path path) {
        if (projectFile.empty()) return;
        std::error_code ec;
        path = fs::absolute(path, ec).lexically_normal();
        if (path.extension().empty()) path += ".slang";
        shaders = documents();
        for (size_t i = 0; i < shaders.size(); ++i)
            if (shaders[i].settings.shader == path) return activate(i);
        Document added;
        added.settings.shader = path;
        if (!fs::exists(path, ec)) {
            std::string error;
            if (newShader.empty()) added = shaders[active]; // a copy
            else if (!readTemplate(newShader, added.source, added.settings, error)) return note("error: " + error);
            added.dirty = false;
            added.settings.shader = path;
            if (!write(path, added.source)) return;
        } else if (!readText(path, added.source)) {
            return note("error: cannot read " + utf8(path));
        }
        added.fileTime = fs::last_write_time(path, ec);
        shaders.push_back(std::move(added));
        activate(shaders.size() - 1);
    }

    // Only from the project; the file stays.
    void removeShader(size_t index) {
        if (index == active) activate(index ? index - 1 : 1);
        shaders.erase(shaders.begin() + std::ptrdiff_t(index));
        if (index < active) --active;
        focusTab = 2;
    }

    bool open(const fs::path& path) {
        std::string extension = utf8(path.extension());
        for (char& c : extension) c = char(SDL_tolower(c));
        const bool ok = extension == ".shady" ? openProject(path) : openShader(path);
        if (ok && extension != ".shady") {
            projectFile.clear();
            shaders.clear();
            active = 0;
        }
        if (ok) projects.visible = false;
        else projects.error = "Could not open " + utf8(path) + ". See the log.";
        return ok;
    }

    bool write(const fs::path& path, const std::string& text) {
        std::ofstream stream(path, std::ios::binary);
        stream << text;
        stream.close();
        print((stream ? "Saved " : "error: cannot write ") + utf8(path));
        return bool(stream);
    }

    void saveShader(const fs::path& path) {
        std::error_code ec;
        const fs::path absolute = fs::absolute(path, ec).lexically_normal();
        if (!write(absolute, source)) return;
        file = absolute;
        isTemplate = fs::equivalent(file, resourcePath("shaders/default.slang"), ec);
        dirty = false;
        fileTime = fs::last_write_time(file, ec);
    }

    void save() {
        if (isTemplate) { // also keeps an update of Shady from overwriting someone's work
            showDialog(SaveProjectDialog);
            return;
        }
        if (dirty || projectFile.empty()) saveShader(file);
        std::error_code ec;
        bool written = !dirty;
        for (size_t i = 0; i < shaders.size(); ++i) {
            Document& other = shaders[i];
            if (i == active || !other.dirty) continue;
            other.dirty = !write(other.settings.shader, other.source);
            other.fileTime = fs::last_write_time(other.settings.shader, ec);
            written = written && !other.dirty;
        }
        if (!projectFile.empty() && written && write(projectFile, projectText(false))) {
            savedProject = projectText(true);
            projectTime = fs::last_write_time(projectFile, ec);
        }
        if (!unsaved()) updateEngine();
    }

    void updateEngine() {
        if (sendOnSave && !bridgeTarget.empty()) send();
    }

    void saveProjectAs(fs::path path) {
        std::error_code ec;
        path = fs::absolute(path, ec).lexically_normal();
        if (path.extension() != ".shady") path += ".shady";
        if (isTemplate) { // the project gets its own copy
            const fs::path copy = fs::path(path).replace_extension(".slang");
            if (fs::exists(copy, ec)) {
                print("error: " + utf8(copy) + " already exists. Choose another project name.");
                return;
            }
            saveShader(copy);
            if (isTemplate) return;
        }
        projectFile = path;
        savedProject.clear();
        save();
        if (!unsaved()) projects.remember(projectFile);
    }

    void request(Pending action, const fs::path& path = {}) {
        pending = action;
        pendingFile = path;
        if (!unsaved()) runPending();
    }

    void runPending() {
        const Pending action = std::exchange(pending, Pending::None);
        if (action == Pending::Open) open(pendingFile);
        if (action == Pending::Quit) running = false;
    }

    void checkFileOnDisk(double now) {
        if (now < nextFileCheck) return;
        nextFileCheck = now + 0.5;
        std::error_code ec;
        // Another program, such as the MCP server, may have changed the settings.
        if (const auto time = fs::last_write_time(projectFile, ec); !projectFile.empty() && !ec && time != projectTime) {
            projectTime = time;
            if (unsaved()) print("warning: " + utf8(projectFile.filename()) + " changed on disk. Your unsaved edits were kept; use File > Reload to discard them.");
            else if (openProject(projectFile)) return updateEngine();
        }
        const auto time = fs::last_write_time(file, ec);
        if (ec || time == fileTime) return;
        fileTime = time;
        if (dirty)
            print("warning: " + utf8(file.filename()) +
                  " changed on disk. Your unsaved edits were kept; use File > Reload to discard them.");
        else if (openShader(file))
            updateEngine();
    }

    std::string newShader = "Example"; // the template for NewShaderDialog, empty for a copy of the open shader
    enum DialogKind { OpenDialog, SaveShaderDialog, SaveProjectDialog, TextureDialog, MeshDialog, FolderDialog, BridgeDialog, NewShaderDialog, AddShaderDialog };

    void showDialog(DialogKind kind) {
        static const SDL_DialogFileFilter all[] = {{"Shady projects and Slang shaders", "shady;slang"}, {"All files", "*"}};
        static const SDL_DialogFileFilter shaders[] = {{"Slang shaders", "slang"}, {"All files", "*"}};
        static const SDL_DialogFileFilter project[] = {{"Shady projects", "shady"}};
        static const SDL_DialogFileFilter images[] = {{"Images", "png;bmp"}};
        static const SDL_DialogFileFilter meshes[] = {{"3D models", "fbx;gltf;glb;obj"}};
        struct Request {
            App* app;
            DialogKind kind;
        };
        // SDL may call back from another thread, so hand the result over as an event.
        const auto finish = [](void* user, const char* const* files, int) {
            const std::unique_ptr<Request> request(static_cast<Request*>(user));
            if (files && !files[0]) return; // cancelled
            SDL_Event event{};
            event.type = request->app->dialogEvent;
            event.user.data1 = SDL_strdup(files ? files[0] : SDL_GetError());
            event.user.code = files ? int(request->kind) : -1;
            SDL_PushEvent(&event);
        };
        auto* request = new Request{this, kind}; // finish() is called exactly once
        const fs::path& current = projectFile.empty() ? file : projectFile;
        const std::string folder = utf8(current.parent_path());
        if (kind == OpenDialog) SDL_ShowOpenFileDialog(finish, request, window, all, 2, folder.c_str(), false);
        if (kind == AddShaderDialog) SDL_ShowOpenFileDialog(finish, request, window, shaders, 2, folder.c_str(), false);
        if (kind == NewShaderDialog) SDL_ShowSaveFileDialog(finish, request, window, shaders, 2, utf8(current.parent_path() / ((newShader.empty() ? utf8(file.stem()) + "_2" : exportName(newShader)) + ".slang")).c_str());
        if (kind == SaveShaderDialog) SDL_ShowSaveFileDialog(finish, request, window, shaders, 2, utf8(file).c_str());
        if (kind == SaveProjectDialog) {
            // Suggest the user's own folder rather than the one Shady is installed in.
            std::error_code ec;
            fs::path own = fromUtf8(projects.parent.c_str());
            if (!fs::exists(own, ec)) own = own.parent_path();
            const fs::path start = isTemplate ? own / "my_shader.shady" : fs::path(current).replace_extension(".shady");
            SDL_ShowSaveFileDialog(finish, request, window, project, 1, utf8(start).c_str());
        }
        if (kind == TextureDialog) SDL_ShowOpenFileDialog(finish, request, window, images, 1, folder.c_str(), false);
        if (kind == MeshDialog) SDL_ShowOpenFileDialog(finish, request, window, meshes, 1, folder.c_str(), false);
        if (kind == FolderDialog || kind == BridgeDialog) SDL_ShowOpenFolderDialog(finish, request, window, projects.parent.c_str(), false);
    }

    const ShaderTexture* findTexture(const std::string& name) const {
        for (const ShaderTexture& texture : params.textures)
            if (texture.name == name) return &texture;
        return nullptr;
    }

    bool loadTexture(const ShaderTexture& texture, const fs::path& path) {
        SDL_Surface* image = SDL_LoadSurface(utf8(path).c_str());
        const bool ok = image && gpu.setTexture(texture.slot, image, texture.linear);
        if (ok) {
            loadedTextures[texture.slot] = {path, texture.linear};
            note("Loaded " + texture.name + " from " + utf8(path));
        } else {
            note("error: cannot load " + utf8(path) + ": " + SDL_GetError() + " (PNG and BMP are supported)");
        }
        SDL_DestroySurface(image);
        return ok;
    }

    void pickTexture(const std::string& name, const fs::path& path) {
        const ShaderTexture* texture = findTexture(name);
        if (!texture) note("error: this shader has no texture to load " + utf8(path.filename()) + " into");
        else if (loadTexture(*texture, path)) textures[name] = path;
    }

    // After a compile: a texture may have moved to another slot, or be new.
    void syncTextures() {
        std::array<const ShaderTexture*, kTextureSlots> declared{};
        for (const ShaderTexture& texture : params.textures) declared[texture.slot] = &texture;
        for (uint32_t slot = 0; slot < kTextureSlots; ++slot) {
            LoadedTexture wanted;
            if (declared[slot])
                if (const auto found = textures.find(declared[slot]->name); found != textures.end() && !found->second.empty())
                    wanted = {found->second, declared[slot]->linear};
            if (wanted == loadedTextures[slot]) continue;
            // A failed file stays in `textures`, so that saving does not drop it.
            if (wanted.path.empty() || !loadTexture(*declared[slot], wanted.path)) gpu.setTexture(slot, nullptr);
            loadedTextures[slot] = wanted;
        }
    }

    // ponytail: parses on the UI thread; move to std::async if big scans make it stall for too long.
    bool loadMesh(const fs::path& path) {
        Mesh mesh;
        std::string error;
        if (!loadMeshFile(path, fitMesh, mesh, error)) {
            note("error: cannot load " + utf8(path) + ": " + error);
            return false;
        }
        if (!gpu.setMesh(mesh)) {
            note("error: cannot load " + utf8(path) + ": " + SDL_GetError());
            return false;
        }
        meshFile = path;
        note("Loaded " + utf8(path) + " (" + std::to_string(mesh.indices.size() / 3) + " triangles)");
        return true;
    }

    void pickMesh(const fs::path& path) {
        if (!loadMesh(path)) return;
        scene.mesh = MeshKind::Custom;
        limitInstances();
    }

    void limitInstances() {
        gpu.setSubdivision(scene.subdivision);
        // A detailed mesh times a thousand instances can hang the GPU, and unsaved edits with it.
        const auto affordable = uint32_t(std::clamp<size_t>(20'000'000 / std::max(1u, gpu.triangles(scene.mesh)), 1, GpuBackend::kMaxInstances));
        if (params.instanceCount > affordable) {
            params.instanceCount = affordable;
            note("Lowered Instances to " + std::to_string(affordable) + " to keep the preview responsive.");
        }
    }

    void handleEvent(const SDL_Event& event) {
        ImGui_ImplSDL3_ProcessEvent(&event);
        if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            request(Pending::Quit);
        } else if (event.type == SDL_EVENT_DROP_FILE) {
            std::string extension = utf8(fromUtf8(event.drop.data).extension());
            for (char& c : extension) c = char(SDL_tolower(c));
            if (extension == ".png" || extension == ".bmp")
                pickTexture(params.textures.empty() ? "" : params.textures[0].name, fromUtf8(event.drop.data));
            else if (extension == ".obj" || extension == ".fbx" || extension == ".gltf" || extension == ".glb")
                pickMesh(fromUtf8(event.drop.data));
            else
                request(Pending::Open, fromUtf8(event.drop.data));
        } else if (event.type == dialogEvent) {
            char* text = static_cast<char*>(event.user.data1);
            if (event.user.code == OpenDialog) request(Pending::Open, fromUtf8(text));
            if (event.user.code == SaveShaderDialog) saveShader(fromUtf8(text));
            if (event.user.code == SaveProjectDialog) saveProjectAs(fromUtf8(text));
            if (event.user.code == TextureDialog) pickTexture(textureTarget, fromUtf8(text));
            if (event.user.code == MeshDialog) pickMesh(fromUtf8(text));
            if (event.user.code == FolderDialog) projects.parent = text;
            if (event.user.code == NewShaderDialog || event.user.code == AddShaderDialog) addShader(fromUtf8(text));
            if (event.user.code == BridgeDialog) {
                const ExportResult result = installBridge(fromUtf8(text));
                print((result.ok ? "" : "error: ") + result.message);
            }
            if (event.user.code < 0) print(std::string("error: file dialog failed: ") + text +
                                           "\nDrop a file on the window or pass a path on the command line.");
            SDL_free(text);
        }
    }

    void exportTo(ExportTarget target) {
        print(exportShader(target, source, file, params, scene, projectFile.empty() ? fs::path("out") : projectFile.parent_path() / "out").message);
    }

    // In the background: this compiles again, to be sure that what is sent is what was saved.
    void send() {
        if (sending.valid()) {
            sendAgain = true;
            return;
        }
        const auto target = std::find_if(bridges.begin(), bridges.end(), [&](const auto& bridge) { return bridge.box == bridgeTarget; });
        if (target == bridges.end()) return note("warning: " + bridgeTargetName + " is not open in its editor any more, so it was not updated.");
        sendingTo = *target;
        std::vector<Document> all = documents();
        if (!sendAll) all = {all[active]};
        sending = std::async(std::launch::async, sendDocuments, sendingTo, std::move(all));
    }

    void sendTo(const BridgeProject& project) {
        bridgeTarget = project.box;
        bridgeTargetName = describe(project);
        send();
    }

    void checkBridges(double now) {
        if (sending.valid() && sending.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            for (const auto& [name, result] : sending.get()) {
                note((result.ok ? "" : "error: ") + result.message);
                std::erase_if(sent, [&](const auto& old) { return old.first.box == sendingTo.box && old.second == name; });
                if (result.ok) sent.emplace_back(sendingTo, name);
            }
            if (std::exchange(sendAgain, false)) send();
        }
        if (now < nextBridgeCheck) return;
        nextBridgeCheck = now + 0.5;
        bridges = connectedProjects();
        std::erase_if(sent, [&](const auto& waiting) {
            const auto reply = bridgeReply(waiting.first, waiting.second);
            if (reply) note(reply->message);
            return bool(reply);
        });
    }

    void drawBridgeMenu() {
        const auto target = std::find_if(bridges.begin(), bridges.end(), [&](const auto& bridge) { return bridge.box == bridgeTarget; });
        const BridgeProject* again = target != bridges.end() ? &*target : bridges.size() == 1 ? &bridges[0] : nullptr;
        if (again && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_E, ImGuiInputFlags_RouteGlobal)) sendTo(*again);
        if (!ImGui::BeginMenu("Send")) return;
        if (bridges.empty()) ImGui::TextDisabled("No engine is connected");
        for (const BridgeProject& bridge : bridges) {
            ImGui::PushID(utf8(bridge.box).c_str());
            if (ImGui::MenuItem(describe(bridge).c_str(), &bridge == again ? "Ctrl+E" : nullptr, bridge.box == bridgeTarget)) sendTo(bridge);
            ImGui::PopID();
        }
        ImGui::Separator();
        ImGui::MenuItem("Update on save", nullptr, &sendOnSave);
        if (shaders.size() > 1) ImGui::MenuItem("Send all shaders", nullptr, &sendAll);
        ImGui::MenuItem("Send instances", nullptr, &scene.sendInstances);
        ImGui::SetItemTooltip("Off: one ordinary object, with a material that works on any mesh.\nComputeInstance is not used.");
        if (ImGui::MenuItem("Install bridge plugin...")) showDialog(BridgeDialog);
        ImGui::EndMenu();
    }

    void drawNewShader(const char* label) {
        if (!ImGui::BeginMenu(label, !projectFile.empty())) return;
        if (ImGui::MenuItem("Copy of the open shader...")) {
            newShader.clear();
            showDialog(NewShaderDialog);
        }
        ImGui::SetItemTooltip("The next step of the same thing: same code, values, mesh and camera.");
        ImGui::Separator();
        static const std::vector<Template> all = templates();
        for (const Template& item : all) {
            if (ImGui::MenuItem((item.name + "...").c_str())) {
                newShader = item.name;
                showDialog(NewShaderDialog);
            }
            ImGui::SetItemTooltip("%s", item.about.c_str());
        }
        ImGui::EndMenu();
    }

    void drawMenu() {
        const auto global = ImGuiInputFlags_RouteGlobal;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_R, global)) compile();
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, global)) save();
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_P, global)) projects.visible = !projects.visible;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, global)) showDialog(OpenDialog);
        if (ImGui::Shortcut(ImGuiKey_F1, global)) help.toggle();
        if (ImGui::Shortcut(ImGuiMod_Shift | ImGuiKey_F1, global)) help.search(editor.wordAtCursor());

        if (!ImGui::BeginMenuBar()) return;
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Projects...", "Ctrl+P")) projects.visible = true;
            if (ImGui::MenuItem("Open...", "Ctrl+O")) showDialog(OpenDialog);
            if (ImGui::MenuItem("Save", "Ctrl+S")) save();
            if (ImGui::MenuItem("Save Project As...")) showDialog(SaveProjectDialog);
            if (ImGui::MenuItem("Save Shader As...")) showDialog(SaveShaderDialog);
            ImGui::Separator();
            drawNewShader("New Shader in Project");
            if (ImGui::MenuItem("Add Shader to Project...", nullptr, false, !projectFile.empty())) showDialog(AddShaderDialog);
            ImGui::Separator();
            if (ImGui::MenuItem("Reload")) request(Pending::Open, projectFile.empty() ? file : projectFile);
            ImGui::Separator();
            if (ImGui::MenuItem("Quit")) request(Pending::Quit);
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Export")) {
            if (ImGui::MenuItem("Unity URP")) exportTo(ExportTarget::Unity);
            if (ImGui::MenuItem("Unreal Engine")) exportTo(ExportTarget::Unreal);
            if (ImGui::MenuItem("Godot 4")) exportTo(ExportTarget::Godot);
            ImGui::Separator();
            if (ImGui::MenuItem("All"))
                for (auto target : {ExportTarget::Unity, ExportTarget::Unreal, ExportTarget::Godot})
                    exportTo(target);
            ImGui::EndMenu();
        }
        drawBridgeMenu();
        if (ImGui::BeginMenu("Help")) {
            if (ImGui::MenuItem("Documentation", "F1")) help.toggle();
            const std::string cursorWord = editor.wordAtCursor();
            const std::string lookUp = "Look up '" + cursorWord + "'";
            if (ImGui::MenuItem(cursorWord.empty() ? "Look up word" : lookUp.c_str(), "Shift+F1", false, !cursorWord.empty()))
                help.search(cursorWord);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Compile (Ctrl+R)")) compile();
        ImGui::TextDisabled("%s%s  |  %s  |  %.0f fps%s", title().c_str(), unsaved() ? " *" : "",
                            SDL_GetGPUDeviceDriver(gpu.device), double(ImGui::GetIO().Framerate),
                            compiling.valid() ? "  |  compiling..." : "");
        ImGui::EndMenuBar();
    }

    std::string title() const {
        const std::string shader = isTemplate ? "Untitled" : utf8(file.filename());
        return projectFile.empty() ? shader : utf8(projectFile.filename()) + " (" + shader + ")";
    }

    void drawConfirm() {
        if (pending != Pending::None && !ImGui::IsPopupOpen("Unsaved changes"))
            ImGui::OpenPopup("Unsaved changes");
        if (!ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        ImGui::Text("%s has unsaved changes.", title().c_str());
        const bool saveFirst = ImGui::Button("Save");
        ImGui::SameLine();
        const bool discard = ImGui::Button("Discard");
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Cancel");
        if (saveFirst) save();
        if (cancel || (saveFirst && unsaved())) // a failed save, or one still asking where, must not lose the edits
            pending = Pending::None;
        else if (saveFirst || discard)
            runPending();
        if (saveFirst || discard || cancel) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    void drawTabs() {
        if (projectFile.empty() || !ImGui::BeginTabBar("shaders", ImGuiTabBarFlags_FittingPolicyScroll)) return;
        size_t selected = active, removed = shaders.size();
        for (size_t i = 0; i < shaders.size(); ++i) {
            const fs::path& path = i == active ? file : shaders[i].settings.shader;
            const bool edited = i == active ? dirty : shaders[i].dirty;
            const std::string label = utf8(path.stem()) + (edited ? " *" : "") + "###" + utf8(path);
            if (ImGui::BeginTabItem(label.c_str(), nullptr, focusTab > 0 && i == active ? ImGuiTabItemFlags_SetSelected : 0)) {
                selected = i;
                ImGui::EndTabItem();
            }
            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem("Remove from project", nullptr, false, shaders.size() > 1 && !edited)) removed = i;
                ImGui::SetItemTooltip("The file stays.");
                ImGui::EndPopup();
            }
        }
        if (ImGui::TabItemButton("+", ImGuiTabItemFlags_Trailing)) ImGui::OpenPopup("add");
        if (ImGui::BeginPopup("add")) {
            drawNewShader("New shader");
            if (ImGui::MenuItem("Add existing...")) showDialog(AddShaderDialog);
            ImGui::EndPopup();
        }
        ImGui::EndTabBar();
        if (focusTab > 0) --focusTab;
        else if (selected != active) activate(selected);
        if (removed < shaders.size()) removeShader(removed);
    }

    void drawViewport() {
        const ImVec2 size = ImGui::GetContentRegionAvail();
        if (size.x < 1 || size.y < 1) return;
        const ImVec2 pixels = ImGui::GetIO().DisplayFramebufferScale;
        gpu.resizeViewport(uint32_t(size.x * pixels.x), uint32_t(size.y * pixels.y));
        const ImVec2 origin = ImGui::GetCursorPos();
        ImGui::Image((ImTextureID)(intptr_t)gpu.viewport, size);
        ImGui::SetCursorPos(origin);
        ImGui::InvisibleButton("##orbit", size);
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsItemActive()) camera.orbit(io.MouseDelta.x, io.MouseDelta.y);
        if (ImGui::IsItemHovered() && io.MouseWheel != 0) camera.zoom(io.MouseWheel);
        camera.viewProjection(size.x / size.y, params.viewProjection);
    }

    void drawControls() {
        ImGui::PushItemWidth(-ImGui::GetFontSize() * 9.5f);
        ImGui::SeparatorText("Scene");
        int mesh = int(scene.mesh);
        if (ImGui::Combo("Mesh", &mesh, kMeshNames, int(MeshKind::Count))) {
            if (MeshKind(mesh) == MeshKind::Custom && meshFile.empty()) showDialog(MeshDialog);
            else {
                scene.mesh = MeshKind(mesh);
                limitInstances();
            }
        }
        if (scene.mesh == MeshKind::Custom) {
            if (ImGui::Button(utf8(meshFile.filename()).c_str(), ImVec2(ImGui::CalcItemWidth(), 0))) showDialog(MeshDialog);
            ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::TextUnformatted("Mesh file");
            if (ImGui::Checkbox("Fit to 1 unit", &fitMesh)) loadMesh(meshFile);
        } else if (ImGui::SliderInt("Subdivision", &scene.subdivision, 0, kMaxSubdivision, "%d", ImGuiSliderFlags_AlwaysClamp)) {
            limitInstances();
        }
        int blend = int(scene.blend), cull = int(scene.cull);
        if (ImGui::Combo("Blend", &blend, kBlendNames, int(Blend::Count))) scene.blend = Blend(blend);
        if (ImGui::Combo("Cull faces", &cull, kCullNames, int(Cull::Count))) scene.cull = Cull(cull);
        int count = int(params.instanceCount);
        if (ImGui::SliderInt("Instances", &count, 1, int(GpuBackend::kMaxInstances), "%d",
                             ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp))
            params.instanceCount = uint32_t(count);
        ImGui::BeginDisabled(!hasCompute);
        ImGui::Checkbox("Compute pass", &scene.runCompute);
        ImGui::EndDisabled();
        ImGui::Checkbox("Wireframe", &scene.wireframe);
        ImGui::ColorEdit3("Clear color", &scene.clearColor.r);
        if (ImGui::Button("Reset camera")) camera = {};
        ImGui::SameLine();
        if (ImGui::Button("Front view")) camera = {0, 0, kFrontDistance};
        ImGui::SetItemTooltip("Straight from the front. A Quad fills the height of the view.");
        ImGui::SameLine();
        if (ImGui::Button("Restart")) { // simulations start over
            params.time = 0;
            gpu.restart();
        }

        ImGui::SeparatorText("Uniforms");
        ImGui::Checkbox("Animate _Time", &animate);
        ImGui::DragFloat("_Time", &params.time, 0.01f);
        ImGui::ColorEdit4("_BaseColor", params.baseColor);
        ImGui::DragFloat("_Scale", &params.scale, 0.01f, 0, 100);
        ImGui::DragFloat("_InstanceSpread", &params.instanceSpread, 0.01f, 0, 100);
        ImGui::DragFloat("_ExtrudeAmount", &params.extrudeAmount, 0.005f, -10, 10);

        if (!params.textures.empty()) ImGui::SeparatorText("Textures");
        for (const ShaderTexture& texture : params.textures) {
            ImGui::PushID(texture.name.c_str());
            const auto found = textures.find(texture.name);
            const bool empty = found == textures.end() || found->second.empty();
            const float clearWidth = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemInnerSpacing.x;
            if (ImGui::Button(empty ? "Load..." : utf8(found->second.filename()).c_str(), ImVec2(ImGui::CalcItemWidth() - clearWidth - gap, 0))) {
                textureTarget = texture.name;
                showDialog(TextureDialog);
            }
            ImGui::SameLine(0, gap);
            ImGui::BeginDisabled(empty);
            const bool clear = ImGui::Button("x", ImVec2(clearWidth, 0));
            ImGui::SetItemTooltip("Clear");
            ImGui::EndDisabled();
            ImGui::SameLine(0, gap);
            ImGui::TextUnformatted(texture.name.c_str());
            ImGui::PopID();
            if (clear) {
                textures.erase(texture.name);
                gpu.setTexture(texture.slot, nullptr);
                loadedTextures[texture.slot] = {};
            }
        }

        ImGui::SeparatorText("Parameters");
        if (params.fields.empty()) ImGui::TextDisabled("Add members to Params (see F1)");
        for (const ShaderField& field : params.fields) drawParameter(field);
        ImGui::PopItemWidth();
    }

    void drawParameter(const ShaderField& field) {
        std::array<float, 4> value = params.value(field);
        const char* name = field.name.c_str();
        const bool ranged = field.min < field.max;
        const float speed = ranged ? (field.max - field.min) / 200 : 0.01f;
        bool changed = false;
        if (field.color && field.components == 3) {
            changed = ImGui::ColorEdit3(name, value.data());
        } else if (field.color) {
            changed = ImGui::ColorEdit4(name, value.data());
        } else if (field.type == ShaderField::Float) {
            changed = ranged ? ImGui::SliderScalarN(name, ImGuiDataType_Float, value.data(), field.components, &field.min, &field.max, "%.3f")
                             : ImGui::DragScalarN(name, ImGuiDataType_Float, value.data(), field.components, speed, nullptr, nullptr, "%.3f");
        } else if (field.type == ShaderField::Bool) {
            bool on = value[0] != 0;
            changed = ImGui::Checkbox(name, &on);
            value[0] = on;
        } else { // stored as float: exact up to 2^24
            const int low = field.type == ShaderField::Uint ? 0 : -(1 << 24), high = 1 << 24;
            int number = int(std::clamp(value[0], float(low), float(high)));
            changed = ranged ? ImGui::SliderInt(name, &number, int(field.min), int(field.max))
                             : ImGui::DragInt(name, &number, 0.1f, low, high, "%d", ImGuiSliderFlags_AlwaysClamp);
            value[0] = float(number);
        }
        if (changed) params.custom[field.name] = value;
        if (ImGui::BeginPopupContextItem(name)) {
            if (ImGui::MenuItem("Reset to default", nullptr, false, params.custom.contains(field.name))) params.custom.erase(field.name);
            ImGui::EndPopup();
        }
    }

    void drawProjects() {
        switch (projects.draw()) {
        case ProjectManager::Action::Open: request(Pending::Open, projects.chosen); break;
        case ProjectManager::Action::Browse: showDialog(OpenDialog); break;
        case ProjectManager::Action::PickFolder: showDialog(FolderDialog); break;
        case ProjectManager::Action::Create: {
            std::string text = source;
            Project start = settings();
            if (!projects.start.empty() && !readTemplate(projects.start, text, start, projects.error)) break;
            const fs::path created = createProject(fromUtf8(projects.parent.c_str()), projects.name, text, projects.error, start);
            if (created.empty()) break;
            projects.remember(created); // stays reachable if the user cancels to keep unsaved edits
            request(Pending::Open, created);
            break;
        }
        case ProjectManager::Action::None: break;
        }
    }

    void drawLog() {
        for (size_t begin = 0; begin < log.size();) {
            const size_t end = std::min(log.find('\n', begin), log.size());
            const std::string line = log.substr(begin, end - begin);
            const bool isError = line.starts_with("error") || line.find("failed") != std::string::npos;
            const bool isWarning = line.starts_with("warning");
            if (isError || isWarning)
                ImGui::PushStyleColor(ImGuiCol_Text, isError ? IM_COL32(255, 110, 100, 255) : IM_COL32(255, 205, 90, 255));
            ImGui::TextUnformatted(line.c_str());
            if (isError || isWarning) ImGui::PopStyleColor();
            begin = end + 1;
        }
        // Diagnostics read top-down, so show the start of the log.
        if (std::exchange(scrollLog, false)) ImGui::SetScrollY(0);
    }

    void drawUi() {
        const ImGuiViewport* main = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(main->WorkPos);
        ImGui::SetNextWindowSize(main->WorkSize);
        ImGui::Begin("Shady", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_MenuBar |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
        drawMenu();
        drawConfirm();

        const ImVec2 area = ImGui::GetContentRegionAvail();
        const float controlsWidth = ImGui::GetFontSize() * 23;
        ImGui::BeginChild("top", ImVec2(0, area.y * 0.75f), ImGuiChildFlags_ResizeY);
        ImGui::BeginChild("editor", ImVec2(area.x * 0.4f, 0), ImGuiChildFlags_ResizeX);
        drawTabs();
        if (editor.draw(source, file)) dirty = true;
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("viewport", ImVec2(-controlsWidth, 0), 0,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        drawViewport();
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("controls");
        drawControls();
        ImGui::EndChild();
        ImGui::EndChild();
        ImGui::BeginChild("log", ImVec2(0, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
        drawLog();
        ImGui::EndChild();
        ImGui::End();
    }

    void frame() {
        pollCompile();
        checkFileOnDisk(double(SDL_GetTicks()) / 1000.0);
        checkBridges(double(SDL_GetTicks()) / 1000.0);

        ImGui_ImplSDLGPU3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        params.deltaTime = animate ? std::min(ImGui::GetIO().DeltaTime, 0.1f) : 0; // a stall must not blow up simulations
        params.time += params.deltaTime;
        drawUi();
        drawProjects();
        help.draw();
        ImGui::Render();

        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(gpu.device);
        if (!commands) return;
        SDL_GPUTexture* swapchain = nullptr;
        SDL_WaitAndAcquireGPUSwapchainTexture(commands, window, &swapchain, nullptr, nullptr);
        if (swapchain) {
            gpu.renderScene(commands, params, scene);
            ImDrawData* drawData = ImGui::GetDrawData();
            ImGui_ImplSDLGPU3_PrepareDrawData(drawData, commands);
            SDL_GPUColorTargetInfo target{};
            target.texture = swapchain;
            target.load_op = SDL_GPU_LOADOP_CLEAR;
            target.store_op = SDL_GPU_STOREOP_STORE;
            SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(commands, &target, 1, nullptr);
            ImGui_ImplSDLGPU3_RenderDrawData(drawData, commands, pass);
            SDL_EndGPURenderPass(pass);
        }
        SDL_SubmitGPUCommandBuffer(commands);
    }
};

int fail(const char* what) {
    std::fprintf(stderr, "%s: %s\n", what, SDL_GetError());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, what, SDL_GetError(), nullptr);
    return 1;
}

constexpr const char* kUsage = R"(Usage:
  shady [project.shady | shader.slang]   open the editor
  shady --render <input> <output.png>    draw a project or shader without a window
        --size <width>x<height>          default 1280x720
        --frames <count>                 1/60 second each, for simulations; default 1
        --shader <name>                  which one of the project; default: the one shown last
  shady --install-bridge <folder>        add the bridge plugin to a Unity, Unreal or Godot project
  shady --send <input> [project name]    set up all shaders of a project in the open engine projects
  shady --mcp                            let an AI tool use Shady, over stdin and stdout
  shady --smoke <folder>                 run the self test, writing its images there
  shady --help
)";

int usageError(const std::string& problem) {
    std::fprintf(stderr, "shady: %s\n\n%s", problem.c_str(), kUsage);
    return 2;
}

int sendToEngines(const char* path, const std::string& only) {
    std::vector<Document> documents;
    size_t active = 0;
    std::string log;
    const bool loaded = loadDocuments(fromUtf8(path), documents, active, log);
    if (!loaded) log = "error: " + log + "\n";
    const bool ok = loaded && sendAndWait(documents, only, 300, log);
    std::fputs(log.c_str(), stderr);
    return ok ? 0 : 1;
}

int renderToFile(int argc, char** argv) {
    int width = 1280, height = 720, frames = 1;
    std::string shader;
    std::vector<const char*> paths;
    for (int i = 2; i < argc; ++i) {
        const std::string option = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : "";
        char rest = 0;
        if (option == "--size") {
            if (std::sscanf(value, "%5dx%5d%c", &width, &height, &rest) != 2 || width < 1 || height < 1 || width > 8192 || height > 8192)
                return usageError("--size needs a width and height up to 8192, such as 1280x720");
            ++i;
        } else if (option == "--frames") {
            if (std::sscanf(value, "%6d%c", &frames, &rest) != 1 || frames < 1) return usageError("--frames needs a number from 1 to 999999");
            ++i;
        } else if (option == "--shader") {
            shader = value;
            ++i;
        } else if (option.starts_with("--")) {
            return usageError("unknown option " + option);
        } else {
            paths.push_back(argv[i]);
        }
    }
    if (paths.size() != 2) return usageError("--render needs an input and an output file");

    std::vector<Document> documents;
    size_t active = 0;
    std::string log;
    GpuBackend gpu;
    SDL_Surface* image = nullptr;
    if (!loadDocuments(fromUtf8(paths[0]), documents, active, log)) {
        log = "error: " + log + "\n";
    } else if (const int index = shader.empty() ? int(active) : findDocument(documents, shader); index < 0) {
        log = "error: the project has no shader called " + shader + "\n";
    } else if (startHidden(gpu, log)) {
        image = renderDocument(gpu, documents[size_t(index)], width, height, frames, log);
    }
    std::fputs(log.c_str(), stderr);
    const bool ok = image && SDL_SavePNG(image, paths[1]);
    if (image && !ok) std::fprintf(stderr, "Could not write %s: %s\n", paths[1], SDL_GetError());
    SDL_DestroySurface(image);
    if (gpu.device) gpu.shutdown();
    SDL_Quit();
    return ok ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    const std::string option = argc > 1 ? argv[1] : "";
    if (option == "--help" || option == "-h") {
        std::fputs(kUsage, stdout);
        return 0;
    }
    if (option == "--render") return renderToFile(argc, argv);
    if (option == "--mcp") return runMcpServer();
    if (option == "--send") {
        if (argc != 3 && argc != 4) return usageError("--send needs a project or shader");
        return sendToEngines(argv[2], argc == 4 ? argv[3] : "");
    }
    if (option == "--install-bridge") {
        if (argc != 3) return usageError("--install-bridge needs a folder");
        std::error_code ec;
        const ExportResult result = installBridge(fs::absolute(fromUtf8(argv[2]), ec));
        std::fprintf(stderr, "%s\n", result.message.c_str());
        return result.ok ? 0 : 1;
    }
    const bool smoke = option == "--smoke";
    if (smoke && argc != 3) return usageError("--smoke needs a folder");
    if (!smoke && option.starts_with("-")) return usageError("unknown option " + option);
    if (!SDL_Init(SDL_INIT_VIDEO)) return fail("Could not start SDL");

    App app;
    const float scale = std::max(1.0f, SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()));
    app.window = SDL_CreateWindow("Shady", int(1440 * scale), int(860 * scale),
                                  SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                      (smoke ? SDL_WINDOW_HIDDEN : 0));
    if (!app.window) return fail("Could not create a window");
    if (!app.gpu.init(app.window)) return fail("Could not create a GPU device");

    if (smoke) {
        const int code = runSmokeTest(app.gpu, fromUtf8(argv[2]));
        app.gpu.shutdown();
        SDL_DestroyWindow(app.window);
        SDL_Quit();
        return code;
    }

    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    ImGui::GetStyle().ScaleAllSizes(scale);
    ImGui::GetStyle().FontScaleDpi = scale;
    ImGui_ImplSDL3_InitForSDLGPU(app.window);
    ImGui_ImplSDLGPU3_InitInfo info{};
    info.Device = app.gpu.device;
    info.ColorTargetFormat = SDL_GetGPUSwapchainTextureFormat(app.gpu.device, app.window);
    ImGui_ImplSDLGPU3_Init(&info);

    app.dialogEvent = SDL_RegisterEvents(1);
    app.projects.load();
    if (argc < 2 || !app.open(fromUtf8(argv[1]))) {
        app.notes = std::exchange(app.log, {}); // why the requested file did not open
        app.openShader(resourcePath("shaders/default.slang"));
        app.projects.visible = true;
    }

    while (app.running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) app.handleEvent(event);
        if (SDL_GetWindowFlags(app.window) & SDL_WINDOW_MINIMIZED) {
            SDL_Delay(10);
            continue;
        }
        app.frame();
    }

    SDL_WaitForGPUIdle(app.gpu.device);
    ImGui_ImplSDL3_Shutdown();
    ImGui_ImplSDLGPU3_Shutdown();
    ImGui::DestroyContext();
    app.gpu.shutdown();
    SDL_DestroyWindow(app.window);
    SDL_Quit();
    return 0;
}
