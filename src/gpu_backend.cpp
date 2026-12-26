#include "gpu_backend.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <utility>

namespace {

struct Instance { // mirrors ShadyInstance
    float positionScale[4];
    float colorExtrude[4];
};
static_assert(sizeof(Instance) == 32);

constexpr SDL_GPUTextureFormat kColorFormat = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;

} // namespace

bool GpuBackend::init(SDL_Window* targetWindow) {
    window = targetWindow;

    // slangc emits SPIR-V 1.3 at minimum (Vulkan 1.1) and SV_InstanceID needs
    // shaderDrawParameters. This is VkPhysicalDeviceShaderDrawParametersFeatures,
    // spelled out so the build does not need Vulkan headers.
    struct {
        uint32_t sType = 1000063000;
        void* pNext = nullptr;
        uint32_t shaderDrawParameters = 1;
    } drawParameters;
    SDL_GPUVulkanOptions vulkan{};
    vulkan.vulkan_api_version = (1u << 22) | (1u << 12); // VK_API_VERSION_1_1
    vulkan.feature_list = &drawParameters;

    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true);
    // SDL prefers D3D12 over Vulkan on Windows; without DXC only Vulkan can work.
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_DXIL_BOOLEAN, canCompileDxil());
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_MSL_BOOLEAN, true);
#ifndef NDEBUG
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, true);
#else
    SDL_SetBooleanProperty(props, SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN, false);
#endif
    SDL_SetPointerProperty(props, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_OPTIONS_POINTER, &vulkan);
    device = SDL_CreateGPUDeviceWithProperties(props);
    SDL_DestroyProperties(props);
    if (!device || !SDL_ClaimWindowForGPUDevice(device, window)) return false;

    const SDL_GPUShaderFormat supported = SDL_GetGPUShaderFormats(device);
    for (auto format : {SDL_GPU_SHADERFORMAT_SPIRV, SDL_GPU_SHADERFORMAT_DXIL, SDL_GPU_SHADERFORMAT_MSL})
        if (supported & format) shaderFormat = format;

    if (!SDL_GPUTextureSupportsFormat(device, depthFormat, SDL_GPU_TEXTURETYPE_2D,
                                      SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET))
        depthFormat = SDL_GPU_TEXTUREFORMAT_D24_UNORM;

    SDL_GPUBufferCreateInfo info{};
    info.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ | SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
    info.size = kMaxInstances * sizeof(Instance);
    instances = SDL_CreateGPUBuffer(device, &info);

    SDL_GPUSamplerCreateInfo samplerInfo{};
    samplerInfo.min_filter = samplerInfo.mag_filter = SDL_GPU_FILTER_LINEAR;
    samplerInfo.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_LINEAR;
    samplerInfo.max_lod = 1000;
    sampler = SDL_CreateGPUSampler(device, &samplerInfo); // address modes default to repeat
    return instances && sampler && createMeshes() && setTexture(nullptr) && resizeViewport(1280, 720);
}

void GpuBackend::shutdown() {
    if (!device) return;
    SDL_WaitForGPUIdle(device);
    release(active);
    SDL_ReleaseGPUTexture(device, viewport);
    SDL_ReleaseGPUTexture(device, depth);
    SDL_ReleaseGPUTexture(device, mainTexture);
    SDL_ReleaseGPUSampler(device, sampler);
    SDL_ReleaseGPUBuffer(device, vertices);
    SDL_ReleaseGPUBuffer(device, indices);
    SDL_ReleaseGPUBuffer(device, customVertices);
    SDL_ReleaseGPUBuffer(device, customIndices);
    SDL_ReleaseGPUBuffer(device, instances);
    SDL_ReleaseWindowFromGPUDevice(device, window);
    SDL_DestroyGPUDevice(device);
    device = nullptr;
}

void GpuBackend::release(Pipelines& p) { // SDL defers destruction until the GPU is done
    SDL_ReleaseGPUGraphicsPipeline(device, p.fill);
    SDL_ReleaseGPUGraphicsPipeline(device, p.wireframe);
    SDL_ReleaseGPUComputePipeline(device, p.compute);
    p = {};
}

bool GpuBackend::upload(SDL_GPUCommandBuffer* commands, SDL_GPUBuffer* buffer, const void* data,
                        uint32_t size, bool cycle) {
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size = size;
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &info);
    void* mapped = transfer ? SDL_MapGPUTransferBuffer(device, transfer, false) : nullptr;
    if (mapped) {
        std::memcpy(mapped, data, size);
        SDL_UnmapGPUTransferBuffer(device, transfer);
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(commands);
        const SDL_GPUTransferBufferLocation source{transfer, 0};
        const SDL_GPUBufferRegion target{buffer, 0, size};
        SDL_UploadToGPUBuffer(pass, &source, &target, cycle);
        SDL_EndGPUCopyPass(pass);
    }
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    return mapped != nullptr;
}

bool GpuBackend::createMeshBuffers(const Mesh& mesh, SDL_GPUBuffer*& newVertices, SDL_GPUBuffer*& newIndices) {
    SDL_GPUBufferCreateInfo info{};
    info.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    info.size = uint32_t(mesh.vertices.size() * sizeof(Vertex));
    newVertices = SDL_CreateGPUBuffer(device, &info);
    const uint32_t vertexBytes = info.size;
    info.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    info.size = uint32_t(mesh.indices.size() * sizeof(uint32_t));
    newIndices = SDL_CreateGPUBuffer(device, &info);
    SDL_GPUCommandBuffer* commands = newVertices && newIndices ? SDL_AcquireGPUCommandBuffer(device) : nullptr;
    if (!commands) return false;
    const bool ok = upload(commands, newVertices, mesh.vertices.data(), vertexBytes, false) &&
                    upload(commands, newIndices, mesh.indices.data(), info.size, false);
    return SDL_SubmitGPUCommandBuffer(commands) && ok;
}

bool GpuBackend::createMeshes() {
    Mesh all;
    for (int i = 0; i < int(MeshKind::Custom); ++i) {
        const Mesh mesh = makeMesh(MeshKind(i));
        meshes[i] = {uint32_t(mesh.indices.size()), uint32_t(all.indices.size()),
                     int32_t(all.vertices.size())};
        all.vertices.insert(all.vertices.end(), mesh.vertices.begin(), mesh.vertices.end());
        all.indices.insert(all.indices.end(), mesh.indices.begin(), mesh.indices.end());
    }
    return createMeshBuffers(all, vertices, indices);
}

bool GpuBackend::setMesh(const Mesh& mesh) {
    SDL_GPUBuffer *newVertices = nullptr, *newIndices = nullptr;
    const bool ok = mesh.indices.empty() || createMeshBuffers(mesh, newVertices, newIndices);
    if (ok) {
        std::swap(customVertices, newVertices);
        std::swap(customIndices, newIndices);
        meshes[int(MeshKind::Custom)] = {uint32_t(mesh.indices.size()), 0, 0};
    }
    SDL_ReleaseGPUBuffer(device, newVertices); // now the old ones, or the failed ones
    SDL_ReleaseGPUBuffer(device, newIndices);
    return ok;
}

bool GpuBackend::setTexture(SDL_Surface* image) {
    SDL_Surface* rgba = image ? SDL_ConvertSurface(image, SDL_PIXELFORMAT_RGBA32)
                              : SDL_CreateSurface(1, 1, SDL_PIXELFORMAT_RGBA32);
    if (!rgba) return false;
    if (!image) SDL_FillSurfaceRect(rgba, nullptr, 0xffffffff);
    const uint32_t w = uint32_t(rgba->w), h = uint32_t(rgba->h), row = w * 4;

    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET; // target: mipmaps
    info.width = w;
    info.height = h;
    info.layer_count_or_depth = 1;
    info.num_levels = uint32_t(std::bit_width(std::max(w, h)));
    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transferInfo.size = row * h;

    // 16384 is the largest 2D texture desktop GPUs guarantee; it also keeps row * h in range.
    const bool fits = w <= 16384 && h <= 16384;
    if (!fits) SDL_SetError("image is larger than 16384 pixels");
    SDL_GPUTexture* texture = fits ? SDL_CreateGPUTexture(device, &info) : nullptr;
    SDL_GPUTransferBuffer* transfer = texture ? SDL_CreateGPUTransferBuffer(device, &transferInfo) : nullptr;
    auto* mapped = transfer ? static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device, transfer, false)) : nullptr;
    SDL_GPUCommandBuffer* commands = mapped ? SDL_AcquireGPUCommandBuffer(device) : nullptr;
    if (commands) {
        for (uint32_t y = 0; y < h; ++y)
            std::memcpy(mapped + size_t(y) * row, static_cast<uint8_t*>(rgba->pixels) + size_t(y) * rgba->pitch, row);
        SDL_UnmapGPUTransferBuffer(device, transfer);
        SDL_GPUTextureTransferInfo source{};
        source.transfer_buffer = transfer;
        SDL_GPUTextureRegion target{};
        target.texture = texture;
        target.w = w;
        target.h = h;
        target.d = 1;
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(commands);
        SDL_UploadToGPUTexture(pass, &source, &target, false);
        SDL_EndGPUCopyPass(pass);
        if (info.num_levels > 1) SDL_GenerateMipmapsForGPUTexture(commands, texture);
    }
    const bool ok = commands && SDL_SubmitGPUCommandBuffer(commands);
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    SDL_DestroySurface(rgba);
    if (ok) std::swap(mainTexture, texture);
    SDL_ReleaseGPUTexture(device, texture);
    return ok;
}

bool GpuBackend::resizeViewport(uint32_t newWidth, uint32_t newHeight) {
    newWidth = std::clamp(newWidth, 1u, 8192u);
    newHeight = std::clamp(newHeight, 1u, 8192u);
    if (viewport && newWidth == width && newHeight == height) return true;

    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.width = newWidth;
    info.height = newHeight;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    info.format = kColorFormat;
    info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    SDL_GPUTexture* newColor = SDL_CreateGPUTexture(device, &info);
    info.format = depthFormat;
    info.usage = SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
    SDL_GPUTexture* newDepth = SDL_CreateGPUTexture(device, &info);
    if (!newColor || !newDepth) { // keep the old size
        SDL_ReleaseGPUTexture(device, newColor);
        SDL_ReleaseGPUTexture(device, newDepth);
        return false;
    }
    SDL_ReleaseGPUTexture(device, viewport);
    SDL_ReleaseGPUTexture(device, depth);
    viewport = newColor;
    depth = newDepth;
    width = newWidth;
    height = newHeight;
    return true;
}

bool GpuBackend::setShader(const CompileResult& shader, std::string& error) {
    auto createShader = [&](const StageCode& stage, SDL_GPUShaderStage kind) {
        SDL_GPUShaderCreateInfo info{};
        info.code = stage.code.data();
        info.code_size = stage.code.size();
        info.entrypoint = stage.entryPoint.c_str();
        info.format = shader.format;
        info.stage = kind;
        info.num_storage_buffers = kind == SDL_GPU_SHADERSTAGE_VERTEX ? 1 : 0;
        info.num_samplers = kind == SDL_GPU_SHADERSTAGE_FRAGMENT ? 1 : 0;
        info.num_uniform_buffers = 1;
        return SDL_CreateGPUShader(device, &info);
    };
    SDL_GPUShader* vertex = createShader(shader.vertex, SDL_GPU_SHADERSTAGE_VERTEX);
    if (!vertex) error = SDL_GetError();
    SDL_GPUShader* fragment = createShader(shader.fragment, SDL_GPU_SHADERSTAGE_FRAGMENT);
    if (!fragment) error = SDL_GetError();

    Pipelines next;
    if (vertex && fragment) {
        SDL_GPUVertexBufferDescription buffer{};
        buffer.pitch = sizeof(Vertex);
        buffer.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        const SDL_GPUVertexAttribute attributes[] = {
            {0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex, position)},
            {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3, offsetof(Vertex, normal)},
            {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, offsetof(Vertex, uv)}};
        SDL_GPUColorTargetDescription target{};
        target.format = kColorFormat;

        SDL_GPUGraphicsPipelineCreateInfo info{};
        info.vertex_shader = vertex;
        info.fragment_shader = fragment;
        info.vertex_input_state = {&buffer, 1, attributes, 3};
        info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE; // quads and planes show both sides
        info.rasterizer_state.enable_depth_clip = true;
        info.depth_stencil_state.enable_depth_test = true;
        info.depth_stencil_state.enable_depth_write = true;
        info.depth_stencil_state.compare_op = SDL_GPU_COMPAREOP_LESS;
        info.target_info.color_target_descriptions = &target;
        info.target_info.num_color_targets = 1;
        info.target_info.depth_stencil_format = depthFormat;
        info.target_info.has_depth_stencil_target = true;
        next.fill = SDL_CreateGPUGraphicsPipeline(device, &info);
        if (!next.fill) error = SDL_GetError();

        // Optional: without support SDL falls back to fill, or creation fails and we do.
        info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_LINE;
        next.wireframe = SDL_CreateGPUGraphicsPipeline(device, &info);
    }
    SDL_ReleaseGPUShader(device, vertex);
    SDL_ReleaseGPUShader(device, fragment);

    if (next.fill && shader.hasCompute) {
        SDL_GPUComputePipelineCreateInfo info{};
        info.code = shader.compute.code.data();
        info.code_size = shader.compute.code.size();
        info.entrypoint = shader.compute.entryPoint.c_str();
        info.format = shader.format;
        info.num_readwrite_storage_buffers = 1;
        info.num_uniform_buffers = 1;
        info.threadcount_x = shader.threads[0];
        info.threadcount_y = shader.threads[1];
        info.threadcount_z = shader.threads[2];
        next.compute = SDL_CreateGPUComputePipeline(device, &info);
        if (!next.compute) error = SDL_GetError();
    }
    if (!next.fill || (shader.hasCompute && !next.compute)) {
        release(next);
        return false;
    }
    release(active);
    active = next;
    threadsX = std::max(1u, shader.threads[0]);
    fields = shader.fields;
    paramsSize = shader.paramsSize;
    return true;
}

bool isBuiltinParam(const std::string& name) {
    for (const char* builtin : {"_ViewProjection", "_BaseColor", "_Time", "_Scale", "_InstanceSpread", "_ExtrudeAmount", "_InstanceCount"})
        if (name == builtin) return true;
    return false;
}

float srgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }

std::vector<uint8_t> GpuBackend::packParams(const ShaderParams& params, uint32_t instanceCount) const {
    std::vector<uint8_t> block(std::max(16u, (paramsSize + 15) / 16 * 16));
    for (const ShaderField& field : fields) {
        if (field.type == ShaderField::Matrix) {
            std::memcpy(block.data() + field.offset, params.viewProjection, sizeof params.viewProjection);
            continue;
        }
        std::array<float, 4> value{};
        if (field.name == "_BaseColor") std::copy_n(params.baseColor, 4, value.begin());
        else if (field.name == "_Time") value[0] = params.time;
        else if (field.name == "_Scale") value[0] = params.scale;
        else if (field.name == "_InstanceSpread") value[0] = params.instanceSpread;
        else if (field.name == "_ExtrudeAmount") value[0] = params.extrudeAmount;
        else if (field.name == "_InstanceCount") value[0] = float(instanceCount);
        else value = params.value(field);
        if (field.color || field.name == "_BaseColor")
            for (size_t i = 0; i < 3; ++i) value[i] = srgbToLinear(value[i]);
        for (int i = 0; i < field.components; ++i) {
            uint32_t bits = 0;
            // Clamped first: converting an out-of-range float to an integer is undefined.
            const double number = double(value[size_t(i)]);
            if (field.type == ShaderField::Float) bits = std::bit_cast<uint32_t>(value[size_t(i)]);
            if (field.type == ShaderField::Int) bits = uint32_t(int32_t(std::clamp(number, -2147483648.0, 2147483647.0)));
            if (field.type == ShaderField::Uint) bits = uint32_t(std::clamp(number, 0.0, 4294967295.0));
            if (field.type == ShaderField::Bool) bits = number != 0;
            std::memcpy(block.data() + field.offset + size_t(i) * 4, &bits, field.componentSize); // little endian
        }
    }
    return block;
}

void GpuBackend::renderScene(SDL_GPUCommandBuffer* commands, const ShaderParams& params,
                             const SceneOptions& options) {
    const uint32_t count = std::clamp(params.instanceCount, 1u, kMaxInstances);
    const std::vector<uint8_t> uniforms = packParams(params, count);

    if (options.runCompute && active.compute) {
        SDL_PushGPUComputeUniformData(commands, 0, uniforms.data(), uint32_t(uniforms.size()));
        SDL_GPUStorageBufferReadWriteBinding binding{};
        binding.buffer = instances;
        binding.cycle = true;
        SDL_GPUComputePass* pass = SDL_BeginGPUComputePass(commands, nullptr, 0, &binding, 1);
        SDL_BindGPUComputePipeline(pass, active.compute);
        SDL_DispatchGPUCompute(pass, (count + threadsX - 1) / threadsX, 1, 1);
        SDL_EndGPUComputePass(pass);
        gridCount = 0;
    } else if (gridCount != count || gridSpread != params.instanceSpread ||
               gridExtrude != params.extrudeAmount) {
        std::vector<Instance> grid(count);
        const uint32_t side = uint32_t(std::ceil(std::sqrt(double(count))));
        const float center = 0.5f * float(side - 1);
        for (uint32_t i = 0; i < count; ++i)
            grid[i] = {{(float(i % side) - center) * params.instanceSpread, 0,
                        (float(i / side) - center) * params.instanceSpread, 1},
                       {1, 1, 1, params.extrudeAmount}};
        if (upload(commands, instances, grid.data(), uint32_t(grid.size() * sizeof(Instance)), true)) {
            gridCount = count;
            gridSpread = params.instanceSpread;
            gridExtrude = params.extrudeAmount;
        }
    }

    SDL_GPUColorTargetInfo color{};
    color.texture = viewport;
    color.clear_color = options.clearColor;
    color.load_op = SDL_GPU_LOADOP_CLEAR;
    color.store_op = SDL_GPU_STOREOP_STORE;
    color.cycle = true;
    SDL_GPUDepthStencilTargetInfo depthTarget{};
    depthTarget.texture = depth;
    depthTarget.clear_depth = 1;
    depthTarget.load_op = SDL_GPU_LOADOP_CLEAR;
    depthTarget.store_op = SDL_GPU_STOREOP_DONT_CARE;
    depthTarget.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE;
    depthTarget.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
    depthTarget.cycle = true;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(commands, &color, 1, &depthTarget);
    if (active.fill) {
        SDL_PushGPUVertexUniformData(commands, 0, uniforms.data(), uint32_t(uniforms.size()));
        SDL_PushGPUFragmentUniformData(commands, 0, uniforms.data(), uint32_t(uniforms.size()));
        SDL_BindGPUGraphicsPipeline(
            pass, options.wireframe && active.wireframe ? active.wireframe : active.fill);
        const bool custom = options.mesh == MeshKind::Custom && meshes[int(MeshKind::Custom)].indexCount > 0;
        const MeshRange& mesh = meshes[int(custom || options.mesh != MeshKind::Custom ? options.mesh : MeshKind::Cube)];
        const SDL_GPUBufferBinding vertexBinding{custom ? customVertices : vertices, 0};
        const SDL_GPUBufferBinding indexBinding{custom ? customIndices : indices, 0};
        SDL_BindGPUVertexBuffers(pass, 0, &vertexBinding, 1);
        SDL_BindGPUIndexBuffer(pass, &indexBinding, SDL_GPU_INDEXELEMENTSIZE_32BIT);
        SDL_BindGPUVertexStorageBuffers(pass, 0, &instances, 1);
        const SDL_GPUTextureSamplerBinding textureBinding{mainTexture, sampler};
        SDL_BindGPUFragmentSamplers(pass, 0, &textureBinding, 1);
        SDL_DrawGPUIndexedPrimitives(pass, mesh.indexCount, count, mesh.firstIndex,
                                     mesh.vertexOffset, 0);
    }
    SDL_EndGPURenderPass(pass);
}

SDL_Surface* GpuBackend::readViewport() {
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    info.size = width * height * 4;
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &info);
    SDL_GPUCommandBuffer* commands = transfer ? SDL_AcquireGPUCommandBuffer(device) : nullptr;
    SDL_Surface* surface = nullptr;
    if (commands) {
        SDL_GPUTextureRegion source{};
        source.texture = viewport;
        source.w = width;
        source.h = height;
        source.d = 1;
        SDL_GPUTextureTransferInfo target{};
        target.transfer_buffer = transfer;
        SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(commands);
        SDL_DownloadFromGPUTexture(pass, &source, &target);
        SDL_EndGPUCopyPass(pass);
        SDL_SubmitGPUCommandBuffer(commands);
        SDL_WaitForGPUIdle(device);
        if (void* pixels = SDL_MapGPUTransferBuffer(device, transfer, false)) {
            surface = SDL_CreateSurface(int(width), int(height), SDL_PIXELFORMAT_RGBA32);
            for (uint32_t y = 0; surface && y < height; ++y)
                std::memcpy(static_cast<uint8_t*>(surface->pixels) + y * surface->pitch,
                            static_cast<uint8_t*>(pixels) + y * width * 4, width * 4);
            SDL_UnmapGPUTransferBuffer(device, transfer);
        }
    }
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    return surface;
}
