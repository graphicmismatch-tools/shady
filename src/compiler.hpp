#pragma once
#include <SDL3/SDL_gpu.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

struct StageCode {
    std::vector<uint8_t> code; // null-terminated for MSL
    std::string entryPoint;
};

// One member of `cbuffer Params`, at the offset slangc chose for the current backend.
struct ShaderField {
    enum Type { Float, Int, Uint, Bool, Matrix } type = Float;
    std::string name;
    int components = 1; // more than 1 only for Float
    uint32_t offset = 0;
    uint32_t componentSize = 4; // a Metal bool is 1 byte
    // From the `// @param` comment on the same line.
    std::array<float, 4> initial{};
    float min = 0, max = 0; // equal: no range
    bool color = false;
};

struct CompileResult {
    bool ok = false;
    std::string log;
    SDL_GPUShaderFormat format = SDL_GPU_SHADERFORMAT_INVALID;
    StageCode vertex, fragment, compute;
    bool hasCompute = false;
    uint32_t threads[3] = {64, 1, 1};
    std::vector<ShaderField> fields; // all of Params, built-in members included
    uint32_t paramsSize = 0;
};

// `name` next to the executable (packaged builds), otherwise in the source tree.
std::filesystem::path resourcePath(const std::string& name);

// The SLANGC environment variable, else a packaged slangc, else the one chosen at configure time.
std::string slangcPath();

// Compiles vertexMain, fragmentMain and (if present) computeMain by running slangc.
// `file` only names the source in diagnostics and resolves relative includes.
// Blocking and free of shared state, so it can run on a worker thread.
CompileResult compileShader(const std::string& source, const std::filesystem::path& file,
                            SDL_GPUShaderFormat format);

// Whether slangc can emit DXIL, i.e. whether dxcompiler can be found for it.
bool canCompileDxil();

std::string stripComments(const std::string& source);
