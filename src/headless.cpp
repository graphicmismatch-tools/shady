#include "headless.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

namespace {

std::string utf8(const fs::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

} // namespace

bool readText(const fs::path& path, std::string& text) {
    std::error_code ec;
    std::ifstream file(path, std::ios::binary);
    if (!file || !fs::is_regular_file(path, ec)) return false;
    text.assign(std::istreambuf_iterator<char>(file), {});
    return !file.bad();
}

bool loadDocuments(const fs::path& path, std::vector<Document>& documents, size_t& active, std::string& error) {
    std::error_code ec;
    const fs::path file = fs::absolute(path, ec).lexically_normal();
    documents.clear();
    active = 0;
    std::string extension = utf8(file.extension());
    for (char& c : extension) c = char(SDL_tolower(c));
    if (extension == ".shady") {
        std::string text;
        std::vector<Project> shaders;
        error = "cannot read the file";
        if (!readText(file, text) || !readProject(text, file.parent_path(), shaders, active, error)) {
            error = "cannot open " + utf8(path) + ": " + error;
            return false;
        }
        error.clear();
        for (Project& shader : shaders) documents.emplace_back().settings = std::move(shader);
    } else {
        documents.emplace_back().settings.shader = file;
    }
    for (Document& document : documents) {
        if (!readText(document.settings.shader, document.source)) {
            error = "cannot read " + utf8(document.settings.shader);
            return false;
        }
        document.fileTime = fs::last_write_time(document.settings.shader, ec);
    }
    return true;
}

int findDocument(const std::vector<Document>& documents, const std::string& name) {
    for (size_t i = 0; i < documents.size(); ++i)
        if (name == utf8(documents[i].settings.shader.stem()) || name == utf8(documents[i].settings.shader.filename())) return int(i);
    return -1;
}

void applyInterface(ShaderParams& params, const CompileResult& result) {
    params.fields.clear();
    for (const ShaderField& field : result.fields)
        if (!isBuiltinParam(field.name)) params.fields.push_back(field);
    params.textures = result.textures;
    params.instanceStride = result.instanceStride;
}

CompileResult check(Document& document) {
    CompileResult result = compileShader(document.source, document.settings.shader, SDL_GPU_SHADERFORMAT_SPIRV);
    if (result.ok) applyInterface(document.settings.params, result);
    return result;
}

bool startHidden(GpuBackend& gpu, std::string& error) {
    SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
    if (!SDL_Init(SDL_INIT_VIDEO)) { // no display
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
        if (!SDL_Init(SDL_INIT_VIDEO)) {
            error = std::string("could not start SDL: ") + SDL_GetError();
            return false;
        }
    }
    if (gpu.init(nullptr)) return true;
    error = std::string("could not create a GPU device: ") + SDL_GetError();
    return false;
}

SDL_Surface* renderDocument(GpuBackend& gpu, Document document, int width, int height, int frames, std::string& log) {
    Project& project = document.settings;
    ShaderParams& params = project.params;
    const CompileResult result = compileShader(document.source, project.shader, gpu.shaderFormat);
    log += result.log;
    if (!log.empty() && log.back() != '\n') log += '\n';
    std::string error;
    auto failed = [&](const std::string& what) {
        log += "error: " + what + "\n";
        return nullptr;
    };
    if (!result.ok) return failed("the shader does not compile");
    if (!gpu.setShader(result, error)) return failed("pipeline creation failed: " + error);
    applyInterface(params, result);
    // A missing mesh or texture counts too: the image would be wrong.
    Mesh mesh;
    if (!project.mesh.empty() && !loadMeshFile(project.mesh, project.fitMesh, mesh, error)) return failed("cannot load " + utf8(project.mesh) + ": " + error);
    if (!gpu.setMesh(mesh)) return failed("cannot load " + utf8(project.mesh) + ": " + SDL_GetError());
    for (uint32_t slot = 0; slot < kTextureSlots; ++slot) gpu.setTexture(slot, nullptr);
    for (const ShaderTexture& texture : params.textures) {
        const auto found = project.textures.find(texture.name);
        if (found == project.textures.end() || found->second.empty()) continue;
        SDL_Surface* image = SDL_LoadSurface(utf8(found->second).c_str());
        const bool ok = image && gpu.setTexture(texture.slot, image, texture.linear);
        SDL_DestroySurface(image);
        if (!ok) return failed("cannot load " + utf8(found->second) + ": " + SDL_GetError() + " (PNG and BMP are supported)");
    }
    if (!gpu.resizeViewport(uint32_t(width), uint32_t(height))) return failed(SDL_GetError());
    project.camera.viewProjection(float(width) / float(height), params.viewProjection);
    params.deltaTime = 1.0f / 60;
    gpu.restart();
    for (int i = 0; i < frames; ++i) {
        if (i > 0) params.time += params.deltaTime;
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(gpu.device);
        if (!commands) return failed(SDL_GetError());
        gpu.renderScene(commands, params, project.scene);
        SDL_SubmitGPUCommandBuffer(commands);
        if (i % 8 == 7) SDL_WaitForGPUIdle(gpu.device); // do not queue thousands of frames
    }
    SDL_Surface* image = gpu.readViewport();
    return image ? image : failed(SDL_GetError());
}

std::vector<std::pair<std::string, ExportResult>> sendDocuments(const BridgeProject& project, std::vector<Document> documents) {
    std::vector<std::pair<std::string, ExportResult>> results;
    for (Document& document : documents) {
        const Project& settings = document.settings;
        const std::string name = exportName(settings.shader);
        ExportResult& result = results.emplace_back(name, ExportResult{}).second;
        if (const CompileResult compiled = check(document); !compiled.ok) {
            result.message = "Could not send " + name + ": it does not compile.\n" + compiled.log;
            continue;
        }
        Mesh mesh;
        std::string error;
        const bool custom = settings.scene.mesh == MeshKind::Custom && !settings.mesh.empty();
        if (!custom) mesh = makeMesh(settings.scene.mesh == MeshKind::Custom ? MeshKind::Cube : settings.scene.mesh, settings.scene.subdivision);
        else if (!loadMeshFile(settings.mesh, settings.fitMesh, mesh, error)) {
            result.message = "Could not send " + name + ": cannot load " + utf8(settings.mesh) + ": " + error;
            continue;
        }
        result = sendToBridge(project, document.source, settings.shader, settings.params, settings.scene, mesh, settings.textures);
    }
    return results;
}

bool sendAndWait(const std::vector<Document>& documents, const std::string& only, int seconds, std::string& log) {
    bool ok = true, found = false;
    std::vector<std::pair<BridgeProject, std::string>> waiting;
    for (const BridgeProject& project : connectedProjects()) {
        if (!only.empty() && project.name != only) continue;
        found = true;
        for (const auto& [name, result] : sendDocuments(project, documents)) {
            log += (result.ok ? "" : "error: ") + result.message + "\n";
            ok = ok && result.ok;
            if (result.ok) waiting.emplace_back(project, name);
        }
    }
    if (!found) {
        log += "error: no matching engine project is open with the bridge plugin\n";
        return false;
    }
    for (int i = 0; i < seconds * 4 && !waiting.empty(); ++i) { // the first import can take the engine a while
        SDL_Delay(250);
        std::erase_if(waiting, [&](const auto& sent) {
            const auto reply = bridgeReply(sent.first, sent.second);
            if (!reply) return false;
            log += reply->message + "\n";
            ok = ok && reply->ok;
            return true;
        });
    }
    for (const auto& [project, name] : waiting) log += "error: no reply about " + name + " from " + describe(project) + " yet. It may still be importing.\n";
    return ok && waiting.empty();
}
