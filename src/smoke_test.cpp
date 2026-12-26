#include "smoke_test.hpp"

#include "camera.hpp"
#include "exporters.hpp"
#include "editor.hpp"
#include "help.hpp"
#include "language_server.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

int runSmokeTest(GpuBackend& gpu, const fs::path& outDir) {
    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
        failures += !ok;
    };
    fs::create_directories(outDir);

    const fs::path file = resourcePath("shaders/default.slang");
    std::ifstream stream(file, std::ios::binary);
    const std::string source(std::istreambuf_iterator<char>(stream), {});
    ShaderParams params;
    params.time = 1;
    SceneOptions options;
    std::string error;

    // Renders one frame, saves it, and returns how many pixels differ from the clear color.
    auto draw = [&](const char* name) {
        OrbitCamera camera;
        camera.viewProjection(float(gpu.width) / float(gpu.height), params.viewProjection);
        SDL_GPUCommandBuffer* commands = SDL_AcquireGPUCommandBuffer(gpu.device);
        gpu.renderScene(commands, params, options);
        SDL_SubmitGPUCommandBuffer(commands);
        SDL_Surface* image = gpu.readViewport();
        if (!image) return 0;
        SDL_SaveBMP(image, (outDir / name).string().c_str());
        int covered = 0;
        const auto* pixels = static_cast<const uint32_t*>(image->pixels);
        for (int i = 1; i < image->w * image->h; ++i) covered += pixels[i] != pixels[0];
        SDL_DestroySurface(image);
        return covered;
    };

    CompileResult good = compileShader(source, file, gpu.shaderFormat);
    if (!good.log.empty()) std::printf("%s\n", good.log.c_str());
    check(good.ok && good.hasCompute, "default shader compiles");
    check(good.ok && gpu.setShader(good, error), "pipelines build");
    const int filled = draw("compute.bmp");
    check(filled > 10000, "compute + instancing draws");
    options.wireframe = true;
    const int wire = draw("wireframe.bmp");
    check(wire > 0 && wire != filled, "wireframe differs from fill");
    options.wireframe = false;
    options.runCompute = false;
    check(draw("cpu_grid.bmp") > 10000, "drawing without the compute pass works");
    options.runCompute = true;

    // Red texture on white instances: every lit pixel must lose its green and blue.
    SDL_Surface* red = SDL_CreateSurface(4, 4, SDL_PIXELFORMAT_RGBA32);
    SDL_FillSurfaceRect(red, nullptr, SDL_MapSurfaceRGBA(red, 255, 0, 0, 255));
    check(gpu.setTexture(red), "texture uploads");
    SDL_DestroySurface(red);
    options.runCompute = false;
    draw("texture.bmp");
    SDL_Surface* image = SDL_LoadSurface((outDir / "texture.bmp").string().c_str());
    Uint8 r = 0, g = 0, b = 0;
    if (image) SDL_ReadSurfacePixel(image, image->w / 2, image->h / 2, &r, &g, &b, nullptr);
    SDL_DestroySurface(image);
    std::printf("      center pixel %d %d %d\n", r, g, b);
    check(r > 100 && g == 0 && b == 0, "_MainTex is sampled");
    gpu.setTexture(nullptr);
    options.runCompute = true;

    params.instanceCount = GpuBackend::kMaxInstances;
    check(draw("max_instances.bmp") > filled, "maximum instance count draws");
    params.instanceCount = 1000;

    const int errorLine = int(std::count(source.begin(), source.end(), '\n')) + 1;
    const CompileResult broken = compileShader(source + "float broken = ;\n", file, gpu.shaderFormat);
    check(!broken.ok, "broken shader is rejected");
    check(broken.log.find("default.slang:" + std::to_string(errorLine)) != std::string::npos,
          "diagnostic names the original file and line");
    check(draw("after_error.bmp") == filled, "last good pipelines keep rendering");

    std::string noCompute = source;
    const size_t at = noCompute.find("#ifdef SHADY_STAGE_COMPUTE");
    const size_t otherwise = noCompute.find("#else", at);
    noCompute.erase(at, otherwise + 5 - at);
    noCompute.erase(noCompute.rfind("#endif"), 6);
    const CompileResult graphicsOnly = compileShader(noCompute, file, gpu.shaderFormat);
    check(graphicsOnly.ok && !graphicsOnly.hasCompute && gpu.setShader(graphicsOnly, error),
          "shader without a compute stage works");

    if (gpu.shaderFormat == SDL_GPU_SHADERFORMAT_SPIRV) {
        std::string extra = source;
        extra.replace(extra.find("float4 color = ShadeFragment"), 0, "if (extraBuffer[0] > 0.0) discard;\n    ");
        extra.insert(extra.find("[shader(\"fragment\")]"),
                     "[[vk::binding(3, 2)]] StructuredBuffer<float> extraBuffer;\n");
        check(!compileShader(extra, file, gpu.shaderFormat).ok, "unbound resources are rejected");
    }

    for (auto target : {ExportTarget::Unity, ExportTarget::Unreal, ExportTarget::Godot}) {
        const ExportResult result = exportShader(target, source, file, params, outDir / "out");
        std::printf("      %s\n", result.message.c_str());
        check(result.ok, "export");
    }
    check(!exportShader(ExportTarget::Unity, "void f() {}", file, params, outDir / "out").ok,
          "export without a portable section is refused");

    const auto blocks = parseMarkdown("---\nlayout: x\n---\nTitle\n===\ntwo\nlines\n- item\n  more\n\n```\n# code\n```\n|a|b|\n|-|-|\n");
    check(blocks.size() == 5 && blocks[0].kind == MarkdownBlock::Heading && blocks[1].text == "two lines" &&
              blocks[2].text == "item more" && blocks[3].text == "# code\n" && blocks[4].kind == MarkdownBlock::Table,
          "help markdown parses");
    HelpWindow help;
    help.load();
    const auto own = std::count_if(help.pages.begin(), help.pages.end(), [](const auto& page) { return !page.official; });
    std::printf("      %d Shady pages, %d official pages\n", int(own), int(help.pages.size() - own));
    check(own >= 6, "help pages load");
    const auto deadLinks = help.brokenLinks();
    for (const auto& link : deadLinks) std::printf("      broken link in %s\n", link.c_str());
    check(deadLinks.empty(), "help links resolve");

    const std::string sample = "/* a\nb */ float3 x = lerp(1.5e-3, _Time); // end";
    std::string kinds;
    for (const Token& token : tokenize(sample)) kinds += char('0' + int(token.kind));
    check(kinds == "1140050609" "001", "syntax tokens");
    check(inComputeSection(source, source.find("computeMain")) && !inComputeSection(source, source.find("vertexMain")),
          "compute section is detected");

    // Ask slangd for members twice (edits must stay in sync), then inside the compute stage.
    LanguageServer server;
    auto offers = [&](const char* before, const std::string& typed, bool compute, const char* expected) {
        std::string edited = source;
        const size_t place = edited.find(before);
        edited.insert(place, typed + "\n");
        server.setDocument(file, edited, compute);
        server.complete(place + typed.size());
        for (const Uint64 start = SDL_GetTicks(); !server.completionsReady && SDL_GetTicks() - start < 15000; SDL_Delay(5))
            server.poll();
        return std::any_of(server.completions.begin(), server.completions.end(),
                           [&](const Completion& item) { return item.label == expected; });
    };
    server.setDocument(file, source, false);
    check(offers("    return result;", "    result.", false, "positionScale"), "slangd completes members");
    check(offers("    float4 color = Shade", "    input.", false, "uv"), "slangd follows edits");
    check(offers("    if (id.x <", "    _Inst", true, "_InstancesOut"), "slangd sees the compute stage");

    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
