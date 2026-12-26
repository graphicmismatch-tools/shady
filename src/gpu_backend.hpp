#pragma once
#include "compiler.hpp"
#include "mesh.hpp"

#include <SDL3/SDL.h>

#include <string>

// Mirrors `cbuffer Params` in the shader (matrix is column-major).
struct ShaderParams {
    float viewProjection[16] = {};
    float baseColor[4] = {1, 1, 1, 1}; // sRGB as picked; renderScene converts to linear
    float time = 0;
    float scale = 1;
    float instanceSpread = 1.5f;
    float extrudeAmount = 0.15f;
    uint32_t instanceCount = 1000;
    uint32_t padding[3] = {};
};
static_assert(sizeof(ShaderParams) == 112);

struct SceneOptions {
    MeshKind mesh = MeshKind::Cube;
    bool wireframe = false;
    bool runCompute = true; // off: a static CPU-filled grid is drawn instead
    SDL_FColor clearColor{0.06f, 0.07f, 0.09f, 1};
};

class GpuBackend {
public:
    static constexpr uint32_t kMaxInstances = 100000;

    bool init(SDL_Window* window);
    void shutdown();

    // Builds every pipeline first and swaps only if all succeed; on failure the
    // previous shader keeps rendering and `error` says why.
    bool setShader(const CompileResult& shader, std::string& error);

    bool resizeViewport(uint32_t width, uint32_t height);
    // Uploads `_MainTex` with mipmaps, treated as sRGB; nullptr resets it to white.
    bool setTexture(SDL_Surface* image);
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
    };
    struct MeshRange {
        uint32_t indexCount, firstIndex;
        int32_t vertexOffset;
    };

    void release(Pipelines& pipelines);
    bool createMeshes();
    bool upload(SDL_GPUCommandBuffer* commands, SDL_GPUBuffer* buffer, const void* data,
                uint32_t size, bool cycle);

    SDL_Window* window = nullptr;
    Pipelines active;
    uint32_t threadsX = 64;
    SDL_GPUTexture* depth = nullptr;
    SDL_GPUTextureFormat depthFormat = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    SDL_GPUBuffer* vertices = nullptr;
    SDL_GPUBuffer* indices = nullptr;
    SDL_GPUBuffer* instances = nullptr;
    SDL_GPUTexture* mainTexture = nullptr;
    SDL_GPUSampler* sampler = nullptr;
    MeshRange meshes[int(MeshKind::Count)]{};
    uint32_t gridCount = 0; // what the CPU grid in `instances` was built for; 0 = stale
    float gridSpread = 0, gridExtrude = 0;
};
