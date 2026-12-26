#include "mesh.hpp"

#include <cmath>

namespace {

// Appends an n*n grid spanning origin +/- u +/- v.
void addGrid(Mesh& mesh, const float (&origin)[3], const float (&u)[3], const float (&v)[3],
             const float (&normal)[3], uint32_t n) {
    const uint32_t base = uint32_t(mesh.vertices.size());
    for (uint32_t y = 0; y <= n; ++y)
        for (uint32_t x = 0; x <= n; ++x) {
            const float s = float(x) / float(n), t = float(y) / float(n);
            Vertex vertex{};
            for (int i = 0; i < 3; ++i) {
                vertex.position[i] = origin[i] + u[i] * (2 * s - 1) + v[i] * (2 * t - 1);
                vertex.normal[i] = normal[i];
            }
            vertex.uv[0] = s;
            vertex.uv[1] = 1 - t;
            mesh.vertices.push_back(vertex);
        }
    for (uint32_t y = 0; y < n; ++y)
        for (uint32_t x = 0; x < n; ++x) {
            const uint32_t a = base + y * (n + 1) + x, b = a + 1, c = a + n + 1, d = c + 1;
            mesh.indices.insert(mesh.indices.end(), {a, b, d, a, d, c});
        }
}

Mesh makeSphere() {
    constexpr uint32_t rings = 16, segments = 32;
    constexpr float pi = 3.14159265358979f;
    Mesh mesh;
    for (uint32_t y = 0; y <= rings; ++y)
        for (uint32_t x = 0; x <= segments; ++x) {
            const float s = float(x) / segments, t = float(y) / rings;
            const float phi = s * 2 * pi, theta = t * pi;
            const float n[3] = {std::sin(theta) * std::cos(phi), std::cos(theta),
                                std::sin(theta) * std::sin(phi)};
            mesh.vertices.push_back(
                {{n[0] * 0.5f, n[1] * 0.5f, n[2] * 0.5f}, {n[0], n[1], n[2]}, {s, t}});
        }
    for (uint32_t y = 0; y < rings; ++y)
        for (uint32_t x = 0; x < segments; ++x) {
            const uint32_t a = y * (segments + 1) + x, b = a + 1, c = a + segments + 1, d = c + 1;
            mesh.indices.insert(mesh.indices.end(), {a, b, d, a, d, c});
        }
    return mesh;
}

} // namespace

Mesh makeMesh(MeshKind kind) {
    constexpr float h = 0.5f;
    if (kind == MeshKind::Sphere) return makeSphere();
    Mesh mesh;
    if (kind == MeshKind::Quad) {
        addGrid(mesh, {0, 0, 0}, {h, 0, 0}, {0, h, 0}, {0, 0, 1}, 1);
    } else if (kind == MeshKind::Plane) { // subdivided so vertex displacement is visible
        addGrid(mesh, {0, 0, 0}, {h, 0, 0}, {0, 0, -h}, {0, 1, 0}, 32);
    } else {
        addGrid(mesh, {0, 0, h}, {h, 0, 0}, {0, h, 0}, {0, 0, 1}, 1);
        addGrid(mesh, {0, 0, -h}, {-h, 0, 0}, {0, h, 0}, {0, 0, -1}, 1);
        addGrid(mesh, {h, 0, 0}, {0, 0, -h}, {0, h, 0}, {1, 0, 0}, 1);
        addGrid(mesh, {-h, 0, 0}, {0, 0, h}, {0, h, 0}, {-1, 0, 0}, 1);
        addGrid(mesh, {0, h, 0}, {h, 0, 0}, {0, 0, -h}, {0, 1, 0}, 1);
        addGrid(mesh, {0, -h, 0}, {h, 0, 0}, {0, 0, h}, {0, -1, 0}, 1);
    }
    return mesh;
}
