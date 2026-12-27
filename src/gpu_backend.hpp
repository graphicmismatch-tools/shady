#pragma once
#include "compiler.hpp"
#include "mesh.hpp"

#include <SDL3/SDL.h>

#include <array>
#include <map>
#include <string>
#include <vector>

// Values for `cbuffer Params`, matched to its members by name.
struct ShaderParams {
    float viewProjection[16] = {}; // column-major
    float baseColor[4] = {1, 1, 1, 1}; // sRGB as picked; renderScene converts to linear
    float time = 0;
    float deltaTime = 0; // 0 while paused
    float scale = 1;
    float instanceSpread = 1.5f;
    float extrudeAmount = 0.15f;
    uint32_t instanceCount = 1000;

    // Members of Params that the user added, and the values changed from their defaults.
    // Colors are sRGB as picked, like baseColor.
    std::vector<ShaderField> fields;
    std::map<std::string, std::array<float, 4>> custom;
    std::vector<ShaderTexture> textures;
    uint32_t instanceStride = 32;

    std::array<float, 4> value(const ShaderField& field) const {
        const auto found = custom.find(field.name);
        return found == custom.end() ? field.initial : found->second;
    }
};

bool isBuiltinParam(const std::string& name);
float srgbToLinear(float value);

enum class Blend { Opaque, Alpha, Additive, Count };
inline constexpr const char* kBlendNames[] = {"Opaque", "Alpha", "Additive"};
enum class Cull { None, Back, Front, Count };
inline constexpr const char* kCullNames[] = {"None", "Back", "Front"};

struct SceneOptions {
    MeshKind mesh = MeshKind::Cube;
    int subdivision = 0; // of the built-in meshes
    Blend blend = Blend::Opaque;
    Cull cull = Cull::None;
    bool wireframe = false;
    bool runCompute = true; // off: a static CPU-filled grid is drawn instead
    bool sendInstances = true; // off: the bridge makes one ordinary object; the preview stays the same
    SDL_FColor clearColor{0.06f, 0.07f, 0.09f, 1};
};

class GpuBackend {
public:
    static constexpr uint32_t kMaxInstances = 100000;

    bool init(SDL_Window* window); // nullptr: only renders to the viewport texture
    void shutdown();

    // Builds every pipeline first and swaps only if all succeed; on failure the
    // previous shader keeps rendering and `error` says why.
    bool setShader(const CompileResult& shader, std::string& error);

    // Replaces MeshKind::Custom. An empty mesh clears it, and a cube is drawn instead.
    bool setMesh(const Mesh& mesh);
    bool resizeViewport(uint32_t width, uint32_t height);
    // Rebuilds the built-in meshes if the level changed.
    bool setSubdivision(int level);
    uint32_t triangles(MeshKind mesh) const { return meshes[int(mesh)].indexCount / 3; }
    // Uploads an image with mipmaps; nullptr resets the slot to white.
    bool setTexture(uint32_t slot, SDL_Surface* image, bool linear = false);
    // Starts the compute state over: _Frame is 0 in the next frame.
    void restart() { frame = 0; }
    void renderScene(SDL_GPUCommandBuffer* commands, const ShaderParams& params,
                     const SceneOptions& options);

    // Blocking RGBA8 readback of the viewport; used by the smoke test.
    SDL_Surface* readViewport();

    SDL_GPUDevice* device = nullptr;
    SDL_GPUShaderFormat shaderFormat = SDL_GPU_SHADERFORMAT_INVALID;
    SDL_GPUTexture* viewport = nullptr;
    uint32_t width = 0, height = 0;

private:
    struct Pipelines {
        SDL_GPUGraphicsPipeline* fill = nullptr;
        SDL_GPUGraphicsPipeline* wireframe = nullptr;
        SDL_GPUComputePipeline* compute = nullptr;
        SDL_GPUGraphicsPipeline* post = nullptr;
    };
    struct MeshRange {
        uint32_t indexCount, firstIndex;
        int32_t vertexOffset;
    };

    void release(Pipelines& pipelines);
    SDL_GPUTexture* createTexture(SDL_Surface* image, bool linear);
    bool createMeshBuffers(const Mesh& mesh, SDL_GPUBuffer*& vertices, SDL_GPUBuffer*& indices);
    std::vector<uint8_t> packParams(const ShaderParams& params, uint32_t instanceCount) const;
    void sortInstances(SDL_GPUCommandBuffer* commands, const float (&forward)[3], uint32_t count, bool byDistance);
    bool upload(SDL_GPUCommandBuffer* commands, SDL_GPUBuffer* buffer, const void* data,
                uint32_t size, bool cycle);

    SDL_Window* window = nullptr;
    Pipelines active;
    uint32_t threadsX = 64;
    CompileResult shader; // what `active` was built from
    Blend blend = Blend::Opaque;
    Cull cull = Cull::None;
    uint32_t frame = 0, lastCount = 0;
    SDL_GPUTexture* sceneColor = nullptr; // linear, drawn to instead of `viewport` if there is a post pass
    SDL_GPUTexture* depth = nullptr;
    SDL_GPUTextureFormat depthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    SDL_GPUBuffer* vertices = nullptr;
    SDL_GPUBuffer* indices = nullptr;
    SDL_GPUBuffer* customVertices = nullptr;
    SDL_GPUBuffer* customIndices = nullptr;
    SDL_GPUBuffer* instances = nullptr;
    SDL_GPUBuffer* order = nullptr;
    SDL_GPUComputePipeline* sort = nullptr;
    bool sorted = true; // `order` is something other than 0, 1, 2, ...
    SDL_GPUTexture* textures[kTextureSlots] = {}; // nullptr: white
    SDL_GPUTexture* white = nullptr;
    SDL_GPUSampler* sampler = nullptr;
    SDL_GPUSampler* clampLinear = nullptr;
    SDL_GPUSampler* clampNearest = nullptr;
    int subdivision = -1;
    MeshRange meshes[int(MeshKind::Count)]{};
    uint32_t gridCount = 0; // what the CPU grid in `instances` was built for; 0 = stale
    float gridSpread = 0, gridExtrude = 0;
};
