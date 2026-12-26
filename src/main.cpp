#include "camera.hpp"
#include "compiler.hpp"
#include "exporters.hpp"
#include "gpu_backend.hpp"
#include "help.hpp"
#include "smoke_test.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlgpu3.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <future>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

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
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::nullopt;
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
    std::string textureName; // empty: plain white
    bool dirty = false;
    fs::file_time_type fileTime{};
    double nextFileCheck = 0;
    int cursorLine = 1, cursorColumn = 1;
    std::string cursorWord;
    HelpWindow help;

    std::future<CompileResult> compiling;
    bool compileAgain = false;
    bool hasCompute = false;
    std::string log;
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
        log.clear();
        if (!result.log.empty()) print(result.log);
        std::string error;
        if (!result.ok) {
            print("Compile failed; still showing the last working shader.");
        } else if (!gpu.setShader(result, error)) {
            print("error: pipeline creation failed: " + error + "\nStill showing the last working shader.");
        } else {
            hasCompute = result.hasCompute;
            print("Compiled " + utf8(file.filename()) + (hasCompute ? " (compute, vertex, fragment)" : " (vertex, fragment)"));
        }
        if (compileAgain) {
            compileAgain = false;
            compile();
        }
    }

    void open(const fs::path& path) {
        auto text = readFile(path);
        if (!text) {
            print("error: cannot read " + utf8(path));
            return;
        }
        std::error_code ec;
        file = fs::absolute(path, ec);
        source = std::move(*text);
        dirty = false;
        fileTime = fs::last_write_time(file, ec);
        compile();
    }

    void save(const fs::path& path) {
        std::ofstream stream(path, std::ios::binary);
        stream << source;
        stream.close();
        if (!stream) {
            print("error: cannot write " + utf8(path));
            return;
        }
        std::error_code ec;
        file = fs::absolute(path, ec);
        dirty = false;
        fileTime = fs::last_write_time(file, ec);
        print("Saved " + utf8(file));
    }

    void request(Pending action, const fs::path& path = {}) {
        pending = action;
        pendingFile = path;
        if (!dirty) runPending();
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
            open(file);
    }

    enum DialogKind { OpenDialog, SaveDialog, TextureDialog };

    void showDialog(DialogKind kind) {
        static const SDL_DialogFileFilter shaders[] = {{"Slang shaders", "slang"}, {"All files", "*"}};
        static const SDL_DialogFileFilter images[] = {{"Images", "png;bmp"}};
        // SDL may call back from another thread, so hand the result over as an event.
        static const auto finish = [](void* user, const char* const* files, int kindOfDialog) {
            if (files && !files[0]) return; // cancelled
            SDL_Event event{};
            event.type = static_cast<App*>(user)->dialogEvent;
            event.user.data1 = SDL_strdup(files ? files[0] : SDL_GetError());
            event.user.code = files ? kindOfDialog : -1;
            SDL_PushEvent(&event);
        };
        auto onOpen = [](void* user, const char* const* files, int) { finish(user, files, OpenDialog); };
        auto onSave = [](void* user, const char* const* files, int) { finish(user, files, SaveDialog); };
        auto onTexture = [](void* user, const char* const* files, int) { finish(user, files, TextureDialog); };
        const std::string folder = utf8(file.parent_path());
        if (kind == OpenDialog) SDL_ShowOpenFileDialog(onOpen, this, window, shaders, 2, folder.c_str(), false);
        if (kind == SaveDialog) SDL_ShowSaveFileDialog(onSave, this, window, shaders, 2, utf8(file).c_str());
        if (kind == TextureDialog) SDL_ShowOpenFileDialog(onTexture, this, window, images, 1, folder.c_str(), false);
    }

    void loadTexture(const std::string& path) {
        SDL_Surface* image = SDL_LoadSurface(path.c_str());
        if (image && gpu.setTexture(image)) {
            textureName = utf8(fromUtf8(path.c_str()).filename());
            print("Loaded _MainTex from " + path);
        } else {
            print("error: cannot load " + path + ": " + SDL_GetError() + " (PNG and BMP are supported)");
        }
        SDL_DestroySurface(image);
    }

    void handleEvent(const SDL_Event& event) {
        ImGui_ImplSDL3_ProcessEvent(&event);
        if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            request(Pending::Quit);
        } else if (event.type == SDL_EVENT_DROP_FILE) {
            std::string extension = utf8(fromUtf8(event.drop.data).extension());
            for (char& c : extension) c = char(SDL_tolower(c));
            if (extension == ".png" || extension == ".bmp")
                loadTexture(event.drop.data);
            else
                request(Pending::Open, fromUtf8(event.drop.data));
        } else if (event.type == dialogEvent) {
            char* text = static_cast<char*>(event.user.data1);
            if (event.user.code == OpenDialog) request(Pending::Open, fromUtf8(text));
            if (event.user.code == SaveDialog) save(fromUtf8(text));
            if (event.user.code == TextureDialog) loadTexture(text);
            if (event.user.code < 0) print(std::string("error: file dialog failed: ") + text +
                                           "\nDrop a file on the window or pass a path on the command line.");
            SDL_free(text);
        }
    }

    void exportTo(ExportTarget target) {
        print(exportShader(target, source, file, params, "out").message);
    }

    void drawMenu() {
        const auto global = ImGuiInputFlags_RouteGlobal;
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_R, global)) compile();
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, global)) save(file);
        if (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_O, global)) showDialog(OpenDialog);
        if (ImGui::Shortcut(ImGuiKey_F1, global)) help.toggle();
        if (ImGui::Shortcut(ImGuiMod_Shift | ImGuiKey_F1, global)) help.search(cursorWord);

        if (!ImGui::BeginMenuBar()) return;
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Open...", "Ctrl+O")) showDialog(OpenDialog);
            if (ImGui::MenuItem("Save", "Ctrl+S")) save(file);
            if (ImGui::MenuItem("Save As...")) showDialog(SaveDialog);
            if (ImGui::MenuItem("Reload")) request(Pending::Open, file);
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
            const std::string lookUp = "Look up '" + cursorWord + "'";
            if (ImGui::MenuItem(cursorWord.empty() ? "Look up word" : lookUp.c_str(), "Shift+F1", false, !cursorWord.empty()))
                help.search(cursorWord);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Compile (Ctrl+R)")) compile();
        ImGui::TextDisabled("%s%s  |  %s  |  %.0f fps%s", utf8(file.filename()).c_str(), dirty ? " *" : "",
                            SDL_GetGPUDeviceDriver(gpu.device), double(ImGui::GetIO().Framerate),
                            compiling.valid() ? "  |  compiling..." : "");
        ImGui::EndMenuBar();
    }

    void drawConfirm() {
        if (pending != Pending::None && !ImGui::IsPopupOpen("Unsaved changes"))
            ImGui::OpenPopup("Unsaved changes");
        if (!ImGui::BeginPopupModal("Unsaved changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        ImGui::Text("%s has unsaved changes.", utf8(file.filename()).c_str());
        const bool saveFirst = ImGui::Button("Save");
        ImGui::SameLine();
        const bool discard = ImGui::Button("Discard");
        ImGui::SameLine();
        const bool cancel = ImGui::Button("Cancel");
        if (saveFirst) save(file);
        if (cancel || (saveFirst && dirty)) // a failed save must not lose the edits
            pending = Pending::None;
        else if (saveFirst || discard)
            runPending();
        if (saveFirst || discard || cancel) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    void drawEditor() {
        auto trackCursor = [](ImGuiInputTextCallbackData* data) {
            auto* app = static_cast<App*>(data->UserData);
            app->cursorLine = app->cursorColumn = 1;
            for (int i = 0; i < data->CursorPos; ++i) {
                ++app->cursorColumn;
                if (data->Buf[i] == '\n') {
                    ++app->cursorLine;
                    app->cursorColumn = 1;
                }
            }
            auto isWord = [&](int i) { return SDL_isalnum((unsigned char)data->Buf[i]) || data->Buf[i] == '_'; };
            int begin = data->CursorPos, end = data->CursorPos;
            while (begin > 0 && isWord(begin - 1)) --begin;
            while (end < data->BufTextLen && isWord(end)) ++end;
            app->cursorWord.assign(data->Buf + begin, data->Buf + end);
            return 0;
        };
        const ImVec2 size(-1, -ImGui::GetTextLineHeightWithSpacing());
        if (ImGui::InputTextMultiline("##source", &source, size,
                                      ImGuiInputTextFlags_AllowTabInput | ImGuiInputTextFlags_CallbackAlways,
                                      trackCursor, this))
            dirty = true;
        ImGui::TextDisabled("Ln %d, Col %d", cursorLine, cursorColumn);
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
        if (ImGui::Combo("Mesh", &mesh, kMeshNames, int(MeshKind::Count))) scene.mesh = MeshKind(mesh);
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

        ImGui::SeparatorText("Uniforms");
        ImGui::Checkbox("Animate _Time", &animate);
        ImGui::DragFloat("_Time", &params.time, 0.01f);
        ImGui::ColorEdit4("_BaseColor", params.baseColor);
        if (ImGui::Button(textureName.empty() ? "Load..." : textureName.c_str(), ImVec2(ImGui::CalcItemWidth(), 0)))
            showDialog(TextureDialog);
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::TextUnformatted("_MainTex");
        ImGui::BeginDisabled(textureName.empty());
        if (ImGui::Button("Clear texture") && gpu.setTexture(nullptr)) textureName.clear();
        ImGui::EndDisabled();
        ImGui::DragFloat("_Scale", &params.scale, 0.01f, 0, 100);
        ImGui::DragFloat("_InstanceSpread", &params.instanceSpread, 0.01f, 0, 100);
        ImGui::DragFloat("_ExtrudeAmount", &params.extrudeAmount, 0.005f, -10, 10);
        ImGui::PopItemWidth();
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
        drawEditor();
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
        if (animate) params.time += ImGui::GetIO().DeltaTime;
        drawUi();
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

} // namespace

// Usage: shady [shader.slang]
//        shady --smoke <output-dir>
int main(int argc, char** argv) {
    const bool smoke = argc == 3 && std::strcmp(argv[1], "--smoke") == 0;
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
    app.file = resourcePath("shaders/default.slang");
    app.open(argc > 1 ? fromUtf8(argv[1]) : app.file);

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
