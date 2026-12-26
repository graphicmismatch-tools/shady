#include "camera.hpp"
#include "compiler.hpp"
#include "editor.hpp"
#include "exporters.hpp"
#include "gpu_backend.hpp"
#include "help.hpp"
#include "project.hpp"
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
#include <optional>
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

std::optional<std::string> readFile(const fs::path& path) {
    std::error_code ec;
    std::ifstream file(path, std::ios::binary);
    if (!file || !fs::is_regular_file(path, ec)) return std::nullopt;
    std::string text(std::istreambuf_iterator<char>(file), {});
    if (file.bad()) return std::nullopt;
    return text;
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
            params.fields.clear();
            for (const ShaderField& field : result.fields)
                if (!isBuiltinParam(field.name)) params.fields.push_back(field);
            params.textures = result.textures;
            params.instanceStride = result.instanceStride;
            print("Compiled " + utf8(file.filename()) + (hasCompute ? " (compute, vertex, fragment" : " (vertex, fragment") +
                  (result.hasPost ? ", post)" : ")"));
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
        auto text = readFile(path);
        if (!text) {
            print("error: cannot read " + utf8(path));
            return false;
        }
        std::error_code ec;
        const fs::path absolute = fs::absolute(path, ec).lexically_normal();
        if (absolute != file) params.custom.clear(); // they belong to the other shader
        file = absolute;
        isTemplate = fs::equivalent(file, resourcePath("shaders/default.slang"), ec);
        source = std::move(*text);
        dirty = false;
        fileTime = fs::last_write_time(file, ec);
        compile();
        return true;
    }

    // What the open project looks like on disk once saved. Orbiting the camera or letting time
    // run is not an edit worth asking about, so `forComparing` leaves those out.
    std::string projectText(bool forComparing) const {
        Project project{file, meshFile, textures, params, scene, camera, animate, fitMesh};
        if (forComparing) {
            project.camera = {};
            project.params.time = 0;
        }
        return writeProject(project, projectFile.parent_path());
    }

    bool unsaved() const { return dirty || (!projectFile.empty() && projectText(true) != savedProject); }

    bool openProject(const fs::path& path) {
        std::error_code ec;
        const fs::path absolute = fs::absolute(path, ec).lexically_normal();
        const auto text = readFile(absolute);
        Project project;
        std::string error = "cannot read the file";
        if (!text || !readProject(*text, absolute.parent_path(), project, error)) {
            print("error: cannot open " + utf8(path) + ": " + error);
            return false;
        }
        if (!openShader(project.shader)) return false;
        projectFile = absolute;
        project.params.fields = std::move(params.fields); // until the compile finishes
        project.params.textures = std::move(params.textures);
        project.params.instanceStride = params.instanceStride;
        params = std::move(project.params);
        scene = project.scene;
        camera = project.camera;
        animate = project.animate;
        fitMesh = project.fitMesh;
        // The paths stay even if loading fails, so that saving does not drop them.
        gpu.setMesh({});
        meshFile = project.mesh;
        if (!meshFile.empty()) loadMesh(meshFile);
        textures = std::move(project.textures); // loaded once the compile tells their slots
        savedProject = projectText(true);
        projects.remember(projectFile);
        return true;
    }

    bool open(const fs::path& path) {
        std::string extension = utf8(path.extension());
        for (char& c : extension) c = char(SDL_tolower(c));
        const bool ok = extension == ".shady" ? openProject(path) : openShader(path);
        if (ok && extension != ".shady") projectFile.clear();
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
        if (!projectFile.empty() && !dirty && write(projectFile, projectText(false))) savedProject = projectText(true);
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
        const auto time = fs::last_write_time(file, ec);
        if (ec || time == fileTime) return;
        fileTime = time;
        if (dirty)
            print("warning: " + utf8(file.filename()) +
                  " changed on disk. Your unsaved edits were kept; use File > Reload to discard them.");
        else
            openShader(file);
    }

    enum DialogKind { OpenDialog, SaveShaderDialog, SaveProjectDialog, TextureDialog, MeshDialog, FolderDialog };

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
        if (kind == FolderDialog) SDL_ShowOpenFolderDialog(finish, request, window, projects.parent.c_str(), false);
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
            if (event.user.code < 0) print(std::string("error: file dialog failed: ") + text +
                                           "\nDrop a file on the window or pass a path on the command line.");
            SDL_free(text);
        }
    }

    void exportTo(ExportTarget target) {
        print(exportShader(target, source, file, params, scene, projectFile.empty() ? fs::path("out") : projectFile.parent_path() / "out").message);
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
            const auto text = projects.copyCurrent ? source : readFile(resourcePath("shaders/default.slang")).value_or(source);
            const fs::path created = createProject(fromUtf8(projects.parent.c_str()), projects.name, text, projects.error);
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
  shady --smoke <folder>                 run the self test, writing its images there
  shady --help
)";

int usageError(const std::string& problem) {
    std::fprintf(stderr, "shady: %s\n\n%s", problem.c_str(), kUsage);
    return 2;
}

int renderToFile(int argc, char** argv) {
    int width = 1280, height = 720, frames = 1;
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
        } else if (option.starts_with("--")) {
            return usageError("unknown option " + option);
        } else {
            paths.push_back(argv[i]);
        }
    }
    if (paths.size() != 2) return usageError("--render needs an input and an output file");

    // Nothing is shown, so a machine without a display will do.
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            std::fprintf(stderr, "Could not start SDL: %s\n", SDL_GetError());
            return 1;
        }
    }
    App app;
    const bool ready = app.gpu.init(nullptr) && app.gpu.resizeViewport(uint32_t(width), uint32_t(height));
    if (!ready) std::fprintf(stderr, "Could not create a GPU device: %s\n", SDL_GetError());
    bool ok = ready && app.open(fromUtf8(paths[0]));
    if (app.compiling.valid()) {
        app.compiling.wait();
        app.pollCompile();
    }
    // A missing mesh or texture counts too: the image would be wrong.
    ok = ok && app.log.find("error: ") == std::string::npos && app.log.find("Compile failed") == std::string::npos;
    std::fputs(app.log.c_str(), stderr);
    if (ok) {
        app.camera.viewProjection(float(width) / float(height), app.params.viewProjection);
        app.params.deltaTime = 1.0f / 60;
        for (int i = 0; i < frames; ++i) {
            if (i > 0) app.params.time += app.params.deltaTime;
            SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(app.gpu.device);
            if (!commands) break;
            app.gpu.renderScene(commands, app.params, app.scene);
            SDL_SubmitGPUCommandBuffer(commands);
            if (i % 8 == 7) SDL_WaitForGPUIdle(app.gpu.device); // do not queue thousands of frames
        }
        SDL_Surface* image = app.gpu.readViewport();
        ok = image && SDL_SavePNG(image, paths[1]);
        if (!ok) std::fprintf(stderr, "Could not write %s: %s\n", paths[1], SDL_GetError());
        SDL_DestroySurface(image);
    }
    app.gpu.shutdown();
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
