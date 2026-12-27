#pragma once
#include "exporters.hpp"

#include <map>
#include <optional>
#include <vector>

// Shady's end of the bridge plugins in plugins/. Both sides share a mailbox folder per engine project,
// ~/.shady/bridge/<engine>-<hash>:
//   project.json           who is there. The plugin rewrites it twice a second while the editor is open
//   inbox/<shader>/        a shader to set up. shady.json describes it; the folder appears all at once
//   outbox/<shader>.json   how that went: {"ok": true, "message": "..."}

struct BridgeProject {
    ExportTarget engine = ExportTarget::Unity;
    std::string name, version;
    std::filesystem::path path; // of the engine project
    std::filesystem::path box;
    bool current = true; // false: the plugin is from another version of Shady
};

std::string describe(const BridgeProject& project); // "Game (Unity 6000.3)"

// Where the mailboxes are. Empty if there is no home folder.
std::filesystem::path bridgeFolder();

// The engine projects that are open right now.
std::vector<BridgeProject> connectedProjects(const std::filesystem::path& mailboxes = bridgeFolder());

// Hands the shader, its mesh and its textures to the plugin, which does the rest and then replies.
ExportResult sendToBridge(const BridgeProject& project, const std::string& source, const std::filesystem::path& shaderFile,
                          const ShaderParams& params, const SceneOptions& scene, const Mesh& mesh,
                          const std::map<std::string, std::filesystem::path>& textures);

// What the plugin said about the shader that was sent under this name; nothing until it is done.
std::optional<ExportResult> bridgeReply(const BridgeProject& project, const std::string& name);

// Copies the plugin into the Unity, Unreal or Godot project in this folder, replacing an older one.
ExportResult installBridge(const std::filesystem::path& folder);
