#pragma once
#include <cstdint>
#include <vector>

struct Vertex {
    float position[3];
    float normal[3];
    float uv[2];
};

enum class MeshKind { Cube, Sphere, Quad, Plane, Count };
inline constexpr const char* kMeshNames[] = {"Cube", "Sphere", "Quad", "Plane"};

struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};

Mesh makeMesh(MeshKind kind);
