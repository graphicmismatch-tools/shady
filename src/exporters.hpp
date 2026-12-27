#pragma once
#include "gpu_backend.hpp"

#include <filesystem>
#include <string>

enum class ExportTarget { Unity, Unreal, Godot };

struct ExportResult {
    bool ok = false;
    std::string message;
};

// Letters, digits and '_' only, never starting with a digit.
std::string exportName(const std::filesystem::path& shaderFile);

// Name of a texture's property in the exported Godot script.
std::string godotTextureName(const std::string& texture);

// Like exportShader, but writes into this very folder.
ExportResult writeShader(ExportTarget target, const std::string& source,
                         const std::filesystem::path& shaderFile, const ShaderParams& params,
                         const SceneOptions& scene, const std::filesystem::path& folder);

// Writes engine templates into outRoot/<shader_name>/<engine>/, wrapping the shader's
// @portable section. Current control values become the property defaults.
// Existing files in that folder are overwritten.
ExportResult exportShader(ExportTarget target, const std::string& source,
                          const std::filesystem::path& shaderFile, const ShaderParams& params,
                          const SceneOptions& scene, const std::filesystem::path& outRoot);
