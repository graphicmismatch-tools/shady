#pragma once
#include "camera.hpp"
#include "gpu_backend.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

// What a .shady file stores for one shader. The shader, mesh and texture stay separate files; they are
// written relative to the .shady file, so a project folder can be moved.
struct Project {
    std::filesystem::path shader, mesh;                    // absolute; mesh may be empty
    std::map<std::string, std::filesystem::path> textures; // by name in the shader, such as _MainTex
    ShaderParams params; // without what comes from the compiled shader
    SceneOptions scene;
    OrbitCamera camera;
    bool animate = true;
    bool fitMesh = true;
};

// The text of a .shady file. `active` is the shader to show when it is opened.
std::string writeProject(const std::vector<Project>& shaders, size_t active, const std::filesystem::path& folder);

// Values that are missing or out of range fall back to defaults; false if it is not a project at all.
// `shaders` has at least one entry afterwards.
bool readProject(const std::string& text, const std::filesystem::path& folder, std::vector<Project>& shaders, size_t& active, std::string& error);

// Creates `parent`/`name`/ with a .slang holding `source` and a .shady next to it.
// Never touches an existing folder. Returns the .shady path, or an empty path and `error`.
std::filesystem::path createProject(const std::filesystem::path& parent, const std::string& name,
                                    const std::string& source, std::string& error);

// The window listing recent projects and creating new ones.
class ProjectManager {
public:
    bool visible = false;

    void load(); // recent projects, from the user's preferences folder
    void remember(const std::filesystem::path& project);

    enum class Action { None, Open, Create, Browse, PickFolder };
    Action draw();

    std::filesystem::path chosen; // for Open
    std::string name = "my_shader", parent; // for Create
    bool copyCurrent = false;
    std::string error;

    std::vector<std::filesystem::path> recent; // newest first

private:
    void store() const;

    std::filesystem::path listFile;
};
