#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct Vertex {
    float position[3];
    float normal[3];
    float uv[2];
};

enum class MeshKind { Cube, Sphere, Quad, Plane, Custom, Count };
inline constexpr const char* kMeshNames[] = {"Cube", "Sphere", "Quad", "Plane", "Custom"};

struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};

Mesh makeMesh(MeshKind kind); // any kind but Custom

// Reads FBX, OBJ, glTF or GLB, merging every mesh in the scene. Missing normals are computed;
// materials, bones and animation are ignored. `fit` centers the result and scales it into a
// 1 unit box, like the built-in ones.
bool loadMeshFile(const std::filesystem::path& file, bool fit, Mesh& mesh, std::string& error);
