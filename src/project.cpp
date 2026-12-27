#include "project.hpp"

#include "json.hpp"
#include "language_server.hpp"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>

namespace fs = std::filesystem;

namespace {

constexpr int kFormatVersion = 2; // 1 has a single shader, and is still written for that

std::string utf8(const fs::path& path) {
    auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

fs::path fromUtf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string number(float value) { // shortest form that reads back the same
    char text[32];
    for (int digits = 6; digits <= 9; ++digits) {
        SDL_snprintf(text, sizeof text, "%.*g", digits, double(value));
        if (std::strtof(text, nullptr) == value) break;
    }
    return text;
}

std::string numbers(const float* values, int count) {
    std::string out = "[";
    for (int i = 0; i < count; ++i) out += (i ? ", " : "") + number(values[i]);
    return out + "]";
}

const char* boolean(bool value) { return value ? "true" : "false"; }

std::string relativeTo(const fs::path& path, const fs::path& folder) {
    if (path.empty()) return "";
    const fs::path relative = path.lexically_relative(folder); // empty across Windows drives
    return utf8(relative.empty() ? path : relative);
}

// Files can come from anyone, so every value is checked before it reaches the renderer.
float readNumber(const Json& json, float fallback, float low, float high) {
    if (json.type != Json::Number || !(json.number >= double(low) && json.number <= double(high))) return fallback;
    return float(json.number);
}

void readNumbers(const Json& json, float* out, size_t count, float low, float high) {
    for (size_t i = 0; i < std::min(count, json.items.size()); ++i) out[i] = readNumber(json.items[i], out[i], low, high);
}

void readBool(const Json& json, bool& out) {
    if (json.type == Json::Bool) out = json.number != 0;
}

// The members of one shader's object, without the braces.
std::string writeShader(const Project& project, const fs::path& folder, const std::string& indent) {
    const ShaderParams& params = project.params;
    std::string out;
    auto line = [&](const char* key, const std::string& value) { out += indent + jsonQuote(key) + ": " + value + ",\n"; };
    line("shader", jsonQuote(relativeTo(project.shader, folder)));
    line("mesh", jsonQuote(kMeshNames[int(project.scene.mesh)]));
    line("meshFile", jsonQuote(relativeTo(project.mesh, folder)));
    line("fitMesh", boolean(project.fitMesh));
    std::string mainTexture, others;
    for (const auto& [name, path] : project.textures) {
        if (name == "_MainTex") mainTexture = relativeTo(path, folder); // where version 0.2 looks for it
        else if (!path.empty()) others += (others.empty() ? "" : ", ") + jsonQuote(name) + ": " + jsonQuote(relativeTo(path, folder));
    }
    line("texture", jsonQuote(mainTexture));
    line("textures", "{" + others + "}");
    line("subdivision", std::to_string(project.scene.subdivision));
    line("blend", jsonQuote(kBlendNames[int(project.scene.blend)]));
    line("cull", jsonQuote(kCullNames[int(project.scene.cull)]));
    line("instances", std::to_string(params.instanceCount));
    if (!project.scene.sendInstances) line("sendInstances", "false");
    line("computePass", boolean(project.scene.runCompute));
    line("wireframe", boolean(project.scene.wireframe));
    line("clearColor", numbers(&project.scene.clearColor.r, 3));
    const float view[] = {project.camera.yaw, project.camera.pitch, project.camera.distance};
    line("camera", numbers(view, 3));
    line("animate", boolean(project.animate));
    line("time", number(params.time));
    line("baseColor", numbers(params.baseColor, 4));
    line("scale", number(params.scale));
    line("instanceSpread", number(params.instanceSpread));
    line("extrudeAmount", number(params.extrudeAmount));
    out += indent + "\"parameters\": {";
    const char* separator = "\n";
    for (const auto& [name, value] : params.custom) {
        out += separator + (indent + "  " + jsonQuote(name)) + ": " + numbers(value.data(), 4);
        separator = ",\n";
    }
    return out + (params.custom.empty() ? "}\n" : "\n" + indent + "}\n");
}

bool readShader(const Json& root, const fs::path& folder, Project& project, std::string& error) {
    constexpr float big = 1e9f;
    if (root["shader"].text.empty()) {
        error = "it does not name a shader";
        return false;
    }
    auto path = [&](const Json& json) {
        const std::string& value = json.text;
        return value.empty() ? fs::path() : (folder / fromUtf8(value)).lexically_normal();
    };
    project = {};
    project.shader = path(root["shader"]);
    project.mesh = path(root["meshFile"]);
    if (!root["texture"].text.empty()) project.textures["_MainTex"] = path(root["texture"]);
    const Json& textures = root["textures"];
    for (size_t i = 0; i < textures.names.size(); ++i)
        if (!textures.items[i].text.empty()) project.textures[textures.names[i]] = path(textures.items[i]);
    readBool(root["fitMesh"], project.fitMesh);
    readBool(root["animate"], project.animate);
    for (int i = 0; i < int(MeshKind::Count); ++i)
        if (root["mesh"].text == kMeshNames[i]) project.scene.mesh = MeshKind(i);
    for (int i = 0; i < int(Blend::Count); ++i)
        if (root["blend"].text == kBlendNames[i]) project.scene.blend = Blend(i);
    for (int i = 0; i < int(Cull::Count); ++i)
        if (root["cull"].text == kCullNames[i]) project.scene.cull = Cull(i);
    project.scene.subdivision = int(readNumber(root["subdivision"], 0, 0, float(kMaxSubdivision)));
    readBool(root["sendInstances"], project.scene.sendInstances);
    readBool(root["computePass"], project.scene.runCompute);
    readBool(root["wireframe"], project.scene.wireframe);
    readNumbers(root["clearColor"], &project.scene.clearColor.r, 3, 0, 1);

    OrbitCamera& camera = project.camera;
    float view[] = {camera.yaw, camera.pitch, camera.distance};
    readNumbers(root["camera"], view, 3, -big, big);
    camera.yaw = view[0];
    camera.pitch = std::clamp(view[1], -1.55f, 1.55f);
    camera.distance = std::clamp(view[2], 0.5f, 3000.0f);

    ShaderParams& params = project.params;
    params.instanceCount = uint32_t(readNumber(root["instances"], float(params.instanceCount), 1, float(GpuBackend::kMaxInstances)));
    params.time = readNumber(root["time"], params.time, -big, big);
    params.scale = readNumber(root["scale"], params.scale, -big, big);
    params.instanceSpread = readNumber(root["instanceSpread"], params.instanceSpread, -big, big);
    params.extrudeAmount = readNumber(root["extrudeAmount"], params.extrudeAmount, -big, big);
    readNumbers(root["baseColor"], params.baseColor, 4, 0, 1);
    const Json& custom = root["parameters"];
    for (size_t i = 0; i < custom.names.size(); ++i)
        readNumbers(custom.items[i], params.custom[custom.names[i]].data(), 4, -3e38f, 3e38f);
    return true;
}

} // namespace

std::string writeProject(const std::vector<Project>& shaders, size_t active, const fs::path& folder) {
    if (shaders.size() == 1) return "{\n  \"shady\": 1,\n" + writeShader(shaders[0], folder, "  ") + "}\n";
    std::string out = "{\n  \"shady\": " + std::to_string(kFormatVersion) + ",\n  \"active\": " + std::to_string(active) + ",\n  \"shaders\": [";
    for (size_t i = 0; i < shaders.size(); ++i) out += (i ? ",\n    {\n" : "\n    {\n") + writeShader(shaders[i], folder, "      ") + "    }";
    return out + "\n  ]\n}\n";
}

bool readProject(const std::string& text, const fs::path& folder, std::vector<Project>& shaders, size_t& active, std::string& error) {
    Json root;
    if (!parseJson(text, root) || root["shady"].type != Json::Number) {
        error = "not a Shady project";
        return false;
    }
    if (root["shady"].number > kFormatVersion) {
        error = "made by a newer version of Shady";
        return false;
    }
    shaders.clear();
    active = 0;
    if (root["shaders"].type != Json::Array) return readShader(root, folder, shaders.emplace_back(), error);
    for (const Json& item : root["shaders"].items)
        if (!readShader(item, folder, shaders.emplace_back(), error)) return false;
    if (shaders.empty()) {
        error = "it does not name a shader";
        return false;
    }
    active = size_t(readNumber(root["active"], 0, 0, float(shaders.size() - 1)));
    return true;
}

fs::path createProject(const fs::path& parent, const std::string& name, const std::string& source, std::string& error) {
    const bool usable = !name.empty() && name.front() != '.' && name.front() != ' ' && name.back() != '.' && name.back() != ' ' &&
                        std::none_of(name.begin(), name.end(), [](char c) {
                            return static_cast<unsigned char>(c) < 0x20 || SDL_strchr("/\\:*?\"<>|", c);
                        });
    if (!usable) {
        error = "Use a name without / \\ : * ? \" < > | that does not start or end with a dot or space.";
        return {};
    }
    if (!parent.is_absolute()) {
        error = "Choose a folder for the project.";
        return {};
    }
    std::error_code ec;
    const fs::path folder = parent / fromUtf8(name);
    if (fs::exists(folder, ec)) {
        error = utf8(folder) + " already exists.";
        return {};
    }
    if (!fs::create_directories(folder, ec)) {
        error = "Cannot create " + utf8(folder) + ": " + ec.message();
        return {};
    }
    Project project;
    project.shader = folder / fromUtf8(name + ".slang");
    const fs::path file = folder / fromUtf8(name + ".shady");
    std::ofstream shader(project.shader, std::ios::binary), settings(file, std::ios::binary);
    shader << source;
    settings << writeProject({project}, 0, folder);
    shader.close();
    settings.close();
    if (!shader || !settings) {
        error = "Cannot write to " + utf8(folder);
        return {};
    }
    return file;
}

void ProjectManager::load() {
    if (char* folder = SDL_GetPrefPath("graphicmismatch", "shady")) {
        listFile = fromUtf8(folder) / "projects.json";
        SDL_free(folder);
    }
    std::ifstream stream(listFile, std::ios::binary);
    Json root;
    parseJson({std::istreambuf_iterator<char>(stream), {}}, root);
    for (const Json& item : root["recent"].items)
        if (!item.text.empty()) recent.push_back(fromUtf8(item.text));
    parent = root["parent"].text;
    if (parent.empty()) {
        const char* documents = SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS);
        if (!documents) documents = SDL_GetUserFolder(SDL_FOLDER_HOME);
        if (documents) parent = utf8(fromUtf8(documents) / "Shady");
    }
}

void ProjectManager::store() const {
    std::string out = "{\n  \"parent\": " + jsonQuote(parent) + ",\n  \"recent\": [";
    for (size_t i = 0; i < recent.size(); ++i) out += (i ? ",\n    " : "\n    ") + jsonQuote(utf8(recent[i]));
    if (!listFile.empty()) std::ofstream(listFile, std::ios::binary) << out << "\n  ]\n}\n";
}

void ProjectManager::remember(const fs::path& project) {
    std::erase(recent, project);
    recent.insert(recent.begin(), project);
    if (recent.size() > 50) recent.pop_back();
    store();
}

ProjectManager::Action ProjectManager::draw() {
    Action action = Action::None;
    if (!visible) return action;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(em * 46, em * 30), ImGuiCond_Appearing);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::Begin("Projects", &visible, ImGuiWindowFlags_NoCollapse)) {
        if (ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive()) visible = false;

        ImGui::SeparatorText("New project");
        ImGui::PushItemWidth(-em * 8);
        bool create = ImGui::InputText("Name", &name, ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::InputText("##folder", &parent);
        ImGui::PopItemWidth();
        ImGui::SameLine();
        if (ImGui::Button("Folder...")) action = Action::PickFolder;
        ImGui::Checkbox("Start from the shader that is open now", &copyCurrent);
        create |= ImGui::Button("Create");
        if (create) action = Action::Create;
        ImGui::SameLine();
        if (ImGui::Button("Open other...")) action = Action::Browse;
        if (!error.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 110, 100, 255));
            ImGui::TextWrapped("%s", error.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::SeparatorText("Recent projects");
        if (recent.empty()) ImGui::TextDisabled("Projects you create or open appear here.");
        size_t remove = recent.size();
        ImGui::BeginChild("recent");
        for (size_t i = 0; i < recent.size(); ++i) {
            ImGui::PushID(int(i));
            const float buttons = em * 12;
            if (ImGui::Selectable("##open", false, ImGuiSelectableFlags_AllowOverlap,
                                  ImVec2(ImGui::GetContentRegionAvail().x - buttons, em * 2.6f))) {
                chosen = recent[i];
                action = Action::Open;
            }
            const ImVec2 low = ImGui::GetItemRectMin(), high = ImGui::GetItemRectMax();
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->PushClipRect(low, high, true);
            const float x = low.x + em * 0.4f;
            draw->AddText(ImVec2(x, low.y + em * 0.2f), ImGui::GetColorU32(ImGuiCol_Text), utf8(recent[i].stem()).c_str());
            draw->AddText(ImVec2(x, low.y + em * 1.3f), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                          utf8(recent[i].parent_path()).c_str());
            draw->PopClipRect();
            ImGui::SameLine();
            if (ImGui::Button("Show folder")) {
                if (!SDL_OpenURL(fileUri(recent[i].parent_path()).c_str()))
                    error = std::string("Cannot show the folder: ") + SDL_GetError();
            }
            ImGui::SameLine();
            if (ImGui::Button("Remove")) remove = i;
            ImGui::SetItemTooltip("Takes it off this list. The files stay.");
            ImGui::PopID();
        }
        ImGui::EndChild();
        if (remove < recent.size()) {
            recent.erase(recent.begin() + std::ptrdiff_t(remove));
            store();
        }
    }
    ImGui::End();
    if (action != Action::None) error.clear();
    return action;
}
