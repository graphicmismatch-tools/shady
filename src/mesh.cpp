#include "mesh.hpp"

#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>
#include <ufbx.h>

namespace fs = std::filesystem;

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

Mesh makeSphere(int subdivision) {
    const uint32_t rings = 16u << subdivision, segments = 32u << subdivision;
    constexpr float pi = 3.14159265358979f;
    Mesh mesh;
    for (uint32_t y = 0; y <= rings; ++y)
        for (uint32_t x = 0; x <= segments; ++x) {
            const float s = float(x) / float(segments), t = float(y) / float(rings);
            const float phi = s * 2 * pi, theta = t * pi;
            const float n[3] = {std::sin(theta) * std::cos(phi), std::cos(theta),
                                std::sin(theta) * std::sin(phi)};
            mesh.vertices.push_back(
                {{n[0] * 0.5f, n[1] * 0.5f, n[2] * 0.5f}, {n[0], n[1], n[2]}, {1 - s, t}}); // u grows to the right, seen from outside
        }
    for (uint32_t y = 0; y < rings; ++y)
        for (uint32_t x = 0; x < segments; ++x) {
            const uint32_t a = y * (segments + 1) + x, b = a + 1, c = a + segments + 1, d = c + 1;
            mesh.indices.insert(mesh.indices.end(), {a, b, d, a, d, c}); // counter-clockwise
        }
    return mesh;
}

constexpr size_t kMaxVertices = 8'000'000, kMaxIndices = kMaxVertices * 6;
constexpr const char* kTooBig = "it has more than 8 million vertices or 16 million triangles";

std::string utf8(const fs::path& path) {
    auto text = path.u8string();
    return {text.begin(), text.end()};
}

bool loadFbxOrObj(const std::string& file, Mesh& mesh, std::string& error) {
    ufbx_load_opts options{};
    options.target_axes = ufbx_axes_right_handed_y_up;
    options.target_unit_meters = 1;
    options.generate_missing_normals = true;
    options.ignore_animation = true;
    options.ignore_embedded = true;
    ufbx_error problem{};
    const std::unique_ptr<ufbx_scene, decltype(&ufbx_free_scene)> scene(
        ufbx_load_file(file.c_str(), &options, &problem), ufbx_free_scene);
    if (!scene) {
        error = std::string(problem.description.data, problem.description.length);
        return false;
    }
    std::vector<uint32_t> corners;
    std::vector<Vertex> flat; // one per triangle corner, deduplicated below
    for (const ufbx_node* node : scene->nodes) {
        const ufbx_mesh* part = node->mesh;
        if (!part || !node->visible) continue;
        // Only the most detailed level of an LOD group.
        const ufbx_node* parent = node->parent;
        if (parent && parent->attrib_type == UFBX_ELEMENT_LOD_GROUP && parent->children[0] != node) continue;
        const bool mirrored = ufbx_matrix_determinant(&node->geometry_to_world) < 0; // keep faces pointing outward
        const ufbx_matrix normalMatrix = ufbx_matrix_for_normals(&node->geometry_to_world);
        corners.resize(part->max_face_triangles * 3);
        for (const ufbx_face face : part->faces) {
            const uint32_t triangles = ufbx_triangulate_face(corners.data(), corners.size(), part, face);
            if (mirrored)
                for (uint32_t t = 0; t < triangles; ++t) std::swap(corners[t * 3 + 1], corners[t * 3 + 2]);
            if (flat.size() + triangles * 3 > kMaxIndices) {
                error = kTooBig;
                return false;
            }
            for (uint32_t i = 0; i < triangles * 3; ++i) {
                const uint32_t corner = corners[i];
                const ufbx_vec3 p = ufbx_transform_position(&node->geometry_to_world, ufbx_get_vertex_vec3(&part->vertex_position, corner));
                const ufbx_vec3 n = ufbx_transform_direction(&normalMatrix, ufbx_get_vertex_vec3(&part->vertex_normal, corner));
                const ufbx_vec2 uv = part->vertex_uv.exists ? ufbx_get_vertex_vec2(&part->vertex_uv, corner) : ufbx_vec2{0, 1};
                flat.push_back({{float(p.x), float(p.y), float(p.z)}, {float(n.x), float(n.y), float(n.z)},
                                {float(uv.x), 1 - float(uv.y)}}); // these formats put v = 0 at the bottom
            }
        }
    }
    if (flat.empty()) return true; // the caller reports it
    mesh.indices.resize(flat.size());
    const ufbx_vertex_stream stream{flat.data(), flat.size(), sizeof(Vertex)};
    flat.resize(ufbx_generate_indices(&stream, 1, mesh.indices.data(), mesh.indices.size(), nullptr, &problem));
    if (problem.type != UFBX_ERROR_NONE || flat.size() > kMaxVertices) {
        error = flat.size() > kMaxVertices ? kTooBig : "out of memory";
        return false;
    }
    mesh.vertices = std::move(flat);
    return true;
}

// cgltf uses fopen, which cannot open every path on Windows, and does not mind devices.
cgltf_result readForGltf(const cgltf_memory_options*, const cgltf_file_options*, const char* path, cgltf_size* size, void** data) {
    std::error_code ec;
    if (!fs::is_regular_file(fs::path(reinterpret_cast<const char8_t*>(path)), ec)) return cgltf_result_file_not_found;
    size_t found = 0;
    void* bytes = SDL_LoadFile(path, &found);
    if (!bytes) return cgltf_result_io_error;
    if (size && *size > found) { // the size a .gltf claims for its .bin
        SDL_free(bytes);
        return cgltf_result_data_too_short;
    }
    if (size) *size = found;
    *data = bytes;
    return cgltf_result_success;
}

bool loadGltf(const std::string& file, Mesh& mesh, std::string& error) {
    cgltf_options options{};
    options.file.read = readForGltf;
    options.file.release = [](const cgltf_memory_options*, const cgltf_file_options*, void* data) { SDL_free(data); };
    cgltf_data* parsed = nullptr;
    cgltf_result result = cgltf_parse_file(&options, file.c_str(), &parsed);
    const std::unique_ptr<cgltf_data, decltype(&cgltf_free)> data(parsed, cgltf_free);
    if (result == cgltf_result_success) result = cgltf_load_buffers(&options, parsed, file.c_str());
    if (result == cgltf_result_success) result = cgltf_validate(parsed); // rejects out of range indices
    if (result != cgltf_result_success) {
        error = result == cgltf_result_file_not_found ? "it needs a .bin file that is missing" : "the file is damaged or not glTF 2.0";
        return false;
    }
    for (size_t i = 0; i < data->nodes_count; ++i) {
        const cgltf_node& node = data->nodes[i];
        if (!node.mesh) continue;
        float m[16];
        cgltf_node_transform_world(&node, m);
        // Normals need the inverse transpose; the cofactors are that, up to a scale.
        const float c[9] = {m[5] * m[10] - m[6] * m[9], m[6] * m[8] - m[4] * m[10], m[4] * m[9] - m[5] * m[8],
                            m[9] * m[2] - m[10] * m[1], m[10] * m[0] - m[8] * m[2], m[8] * m[1] - m[9] * m[0],
                            m[1] * m[6] - m[2] * m[5], m[2] * m[4] - m[0] * m[6], m[0] * m[5] - m[1] * m[4]};
        const float mirrored = m[0] * c[0] + m[1] * c[1] + m[2] * c[2] < 0 ? -1.0f : 1.0f;
        for (size_t k = 0; k < node.mesh->primitives_count; ++k) {
            const cgltf_primitive& part = node.mesh->primitives[k];
            const cgltf_accessor* positions = cgltf_find_accessor(&part, cgltf_attribute_type_position, 0);
            const cgltf_accessor* normals = cgltf_find_accessor(&part, cgltf_attribute_type_normal, 0);
            const cgltf_accessor* uvs = cgltf_find_accessor(&part, cgltf_attribute_type_texcoord, 0);
            const bool strip = part.type == cgltf_primitive_type_triangle_strip, fan = part.type == cgltf_primitive_type_triangle_fan;
            if (!positions || !(strip || fan || part.type == cgltf_primitive_type_triangles)) continue; // points, lines
            if (part.has_draco_mesh_compression || (positions->buffer_view && positions->buffer_view->has_meshopt_compression)) {
                error = "it uses mesh compression; export it again without compression";
                return false;
            }
            const size_t count = part.indices ? part.indices->count : positions->count;
            const size_t base = mesh.vertices.size(), firstIndex = mesh.indices.size();
            if (positions->count > kMaxVertices - base || count > (kMaxIndices - firstIndex) / 3) {
                error = kTooBig;
                return false;
            }
            for (size_t v = 0; v < positions->count; ++v) {
                float p[3] = {}, n[3] = {}, uv[2] = {};
                cgltf_accessor_read_float(positions, v, p, 3);
                if (normals) cgltf_accessor_read_float(normals, v, n, 3);
                if (uvs) cgltf_accessor_read_float(uvs, v, uv, 2);
                Vertex vertex{{}, {}, {uv[0], uv[1]}};
                for (int a = 0; a < 3; ++a) {
                    vertex.position[a] = m[a] * p[0] + m[4 + a] * p[1] + m[8 + a] * p[2] + m[12 + a];
                    vertex.normal[a] = (c[a] * n[0] + c[3 + a] * n[1] + c[6 + a] * n[2]) * mirrored;
                }
                mesh.vertices.push_back(vertex);
            }
            auto index = [&](size_t at) { return uint32_t(base + (part.indices ? cgltf_accessor_read_index(part.indices, at) : at)); };
            for (size_t t = 0; t + 2 < count; t += strip || fan ? 1 : 3)
                mesh.indices.insert(mesh.indices.end(), {index(fan ? 0 : t), index(t + 1), index(t + 2)});
            for (size_t t = firstIndex; t < mesh.indices.size(); t += 3) // strips alternate, mirrored nodes invert
                if ((strip && (t - firstIndex) / 3 % 2 == 1) != (mirrored < 0)) std::swap(mesh.indices[t + 1], mesh.indices[t + 2]);
            if (normals) continue;
            for (size_t t = firstIndex; t < mesh.indices.size(); t += 3) {
                Vertex* corner[3];
                for (size_t a = 0; a < 3; ++a) corner[a] = &mesh.vertices[mesh.indices[t + a]];
                float u[3], w[3];
                for (int a = 0; a < 3; ++a) {
                    u[a] = corner[1]->position[a] - corner[0]->position[a];
                    w[a] = corner[2]->position[a] - corner[0]->position[a];
                }
                for (int a = 0; a < 3; ++a)
                    for (Vertex* vertex : corner)
                        vertex->normal[a] += u[(a + 1) % 3] * w[(a + 2) % 3] - u[(a + 2) % 3] * w[(a + 1) % 3];
            }
        }
    }
    return true;
}

} // namespace

Mesh makeMesh(MeshKind kind, int subdivision) {
    constexpr float h = 0.5f;
    subdivision = std::clamp(subdivision, 0, kMaxSubdivision);
    const uint32_t n = 1u << subdivision;
    if (kind == MeshKind::Sphere) return makeSphere(subdivision);
    Mesh mesh;
    if (kind == MeshKind::Quad) {
        addGrid(mesh, {0, 0, 0}, {h, 0, 0}, {0, h, 0}, {0, 0, 1}, n);
    } else if (kind == MeshKind::Plane) { // always subdivided, so displacement is visible
        addGrid(mesh, {0, 0, 0}, {h, 0, 0}, {0, 0, -h}, {0, 1, 0}, 32 * n);
    } else {
        addGrid(mesh, {0, 0, h}, {h, 0, 0}, {0, h, 0}, {0, 0, 1}, n);
        addGrid(mesh, {0, 0, -h}, {-h, 0, 0}, {0, h, 0}, {0, 0, -1}, n);
        addGrid(mesh, {h, 0, 0}, {0, 0, -h}, {0, h, 0}, {1, 0, 0}, n);
        addGrid(mesh, {-h, 0, 0}, {0, 0, h}, {0, h, 0}, {-1, 0, 0}, n);
        addGrid(mesh, {0, h, 0}, {h, 0, 0}, {0, 0, -h}, {0, 1, 0}, n);
        addGrid(mesh, {0, -h, 0}, {h, 0, 0}, {0, 0, h}, {0, -1, 0}, n);
    }
    return mesh;
}

bool loadMeshFile(const fs::path& file, bool fit, Mesh& mesh, std::string& error) {
    mesh = {};
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        error = "cannot read the file";
        return false;
    }
    std::string extension = utf8(file.extension());
    for (char& c : extension) c = char(SDL_tolower(c));
    const bool gltf = extension == ".gltf" || extension == ".glb";
    if (!(gltf ? loadGltf(utf8(file), mesh, error) : loadFbxOrObj(utf8(file), mesh, error))) return false;
    if (mesh.indices.empty()) {
        error = "it contains no faces";
        return false;
    }

    float low[3], high[3];
    std::copy_n(mesh.vertices[0].position, 3, low);
    std::copy_n(mesh.vertices[0].position, 3, high);
    for (Vertex& vertex : mesh.vertices) {
        float* n = vertex.normal;
        const float length = std::hypot(n[0], n[1], n[2]);
        const bool usable = length > 0 && std::isfinite(length);
        for (int k = 0; k < 3; ++k) {
            if (!std::isfinite(vertex.position[k])) {
                error = "it has vertices without a valid position";
                return false;
            }
            n[k] = usable ? n[k] / length : float(k == 1);
            low[k] = std::min(low[k], vertex.position[k]);
            high[k] = std::max(high[k], vertex.position[k]);
        }
    }
    const float extent = std::max({high[0] - low[0], high[1] - low[1], high[2] - low[2]});
    if (fit && extent > 0 && std::isfinite(extent))
        for (Vertex& vertex : mesh.vertices)
            for (int k = 0; k < 3; ++k)
                vertex.position[k] = (vertex.position[k] - low[k] - (high[k] - low[k]) * 0.5f) / extent;
    return true;
}
