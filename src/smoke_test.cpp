#include "smoke_test.hpp"

#include "camera.hpp"
#include "exporters.hpp"
#include "editor.hpp"
#include "help.hpp"
#include "language_server.hpp"
#include "project.hpp"

#include <algorithm>
#include <array>
#include <cmath>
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

    // Every parameter type, with offsets that differ between the graphics APIs. The fragment is
    // red only if each one arrives with exactly the expected value.
    std::string custom = source;
    custom.insert(custom.find("    float _Ambient;"),
                  "    float3 _Tint; // @param 1, 0, 0 color\n    bool _On; // @param true\n    int _Steps; // @param -3 range(-5, 5)\n"
                  "    float2 _Offset; // @param 0.25, 4\n    uint _Mask; // @param 7\n    float4 _Fill; // @param 0.5\n");
    const std::string plain = "    return float4(albedo * lerp(_Ambient, 1.0, diffuse), 1.0);";
    custom.replace(custom.find(plain), plain.size(),
                   "    bool good = _On && _Steps == -3 && _Offset.x == 0.25 && _Offset.y == 4.0 && _Mask == 7u && _Fill.w == 0.5 && albedo.b > 0.0;\n"
                   "    return float4(good ? _Tint : float3(0.0, 1.0, 0.0), 1.0);");
    const std::string done = "    return result;"; // no blue unless the compute stage sees them too
    custom.insert(custom.find(done),
                  "    if (!(_On && _Steps == -3 && _Offset.y == 4.0 && _Mask == 7u && _Fill.w == 0.5)) result.colorExtrude.z = 0.0;\n");
    const CompileResult withParams = compileShader(custom, file, gpu.shaderFormat);
    if (!withParams.log.empty()) std::printf("%s\n", withParams.log.c_str());
    check(withParams.ok && gpu.setShader(withParams, error), "shader with custom parameters compiles");
    auto centerPixel = [&](const char* name) {
        draw(name);
        SDL_Surface* shot = SDL_LoadSurface((outDir / name).string().c_str());
        Uint8 rgb[3] = {};
        if (shot) SDL_ReadSurfacePixel(shot, shot->w / 2, shot->h / 2, &rgb[0], &rgb[1], &rgb[2], nullptr);
        SDL_DestroySurface(shot);
        return std::array<int, 3>{rgb[0], rgb[1], rgb[2]};
    };
    params.instanceCount = 1;
    check(centerPixel("parameters.bmp") == std::array{255, 0, 0}, "custom parameters reach every stage");
    params.custom["_Steps"] = {2};
    check(centerPixel("parameters_changed.bmp") == std::array{0, 255, 0}, "changing a parameter has an effect");
    params.custom.clear();
    params.instanceCount = 1000;
    for (const ShaderField& field : withParams.fields)
        if (!isBuiltinParam(field.name)) params.fields.push_back(field);
    check(params.fields.size() == 7 && params.fields[0].color && params.fields[2].min == -5 && params.fields[5].initial[3] == 0.5f,
          "@param comments are read");
    const auto exportWithParams = [&](ExportTarget target) { return exportShader(target, custom, outDir / "params_all.slang", params, outDir / "out").ok; };
    check(exportWithParams(ExportTarget::Unity) && exportWithParams(ExportTarget::Unreal) && exportWithParams(ExportTarget::Godot),
          "export with custom parameters");

    // The same 20 unit quad, without normals, in every mesh format. The glTF one is 10 units
    // and scaled by its node. Fitted, all of them span 1 unit.
    Mesh mesh;
    auto load = [&](const char* name, const std::string& text, bool fit) {
        std::ofstream(outDir / name, std::ios::binary) << text;
        return loadMeshFile(outDir / name, fit, mesh, error);
    };
    auto isQuad = [&](float size) {
        float low = 1e9f, high = -1e9f;
        for (const Vertex& vertex : mesh.vertices) {
            low = std::min(low, vertex.position[0]);
            high = std::max(high, vertex.position[0]);
            if (vertex.normal[2] < 0.999f || std::abs(vertex.position[2]) > 1e-4f) return false;
        }
        return mesh.indices.size() == 6 && mesh.vertices.size() == 4 && std::abs(high - low - size) < 1e-4f;
    };
    const std::string obj = "# quad\r\nv 0 0 0\r\nv 20 0 0\nv 20 20 0\nv 0 20 0\nvt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n";
    check(load("quad.obj", obj + "f 1/1 2/2 3/3 4/4\n", false) && isQuad(20) && load("quad.obj", obj + "f -4/1 -3/2 -2/3 -1/4\n", true) &&
              isQuad(1) && mesh.vertices[0].uv[1] == 1, "OBJ loads");
    const std::string fbx = R"(; FBX 7.4.0 project file
FBXHeaderExtension: { FBXVersion: 7400 }
GlobalSettings: { Properties70: { P: "UnitScaleFactor", "double", "Number", "",100 } }
Objects: {
  Geometry: 1, "Geometry::quad", "Mesh" {
    Vertices: *12 { a: 0,0,0,20,0,0,20,20,0,0,20,0 }
    PolygonVertexIndex: *4 { a: 0,1,2,-4 }
  }
  Model: 2, "Model::quad", "Mesh" { }
}
Connections: {
  C: "OO",1,2
  C: "OO",2,0
}
)";
    check(load("quad.fbx", fbx, false) && isQuad(20) && load("quad.fbx", fbx, true) && isQuad(1), "FBX loads");
    auto gltf = [](const std::string& nodes, int count) {
        return R"({"asset":{"version":"2.0"},"nodes":[)" + nodes + R"(],"meshes":[{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}],
"accessors":[{"bufferView":0,"componentType":5126,"count":)" + std::to_string(count) + R"(,"type":"VEC3"},{"bufferView":1,"componentType":5123,"count":6,"type":"SCALAR"}],
"bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":12}],"buffers":[{"byteLength":60,
"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAAAgQQAAAAAAAAAAAAAgQQAAIEEAAAAAAAAAAAAAIEEAAAAAAAABAAIAAAACAAMA"}]})";
    };
    check(load("quad.gltf", gltf(R"({"scale":[2,2,2],"children":[1]},{"mesh":0})", 4), false) && isQuad(20) &&
              load("quad.gltf", gltf(R"({"mesh":0})", 4), true) && isQuad(1), "glTF loads");
    // Damaged files: bad indices, a node cycle, an accessor past its buffer, truncated and empty files.
    bool rejected = !load("bad.gltf", gltf(R"({"children":[1]},{"children":[0],"mesh":0})", 4), true) && !load("bad.gltf", gltf(R"({"mesh":0})", 400), true) &&
                    !load("bad.gltf", gltf(R"({"mesh":0})", 2), true) && !load("bad.gltf", gltf(R"({"mesh":7})", 4), true);
    for (const char* name : {"bad.obj", "bad.fbx", "bad.glb", "bad.gltf"})
        for (const std::string& text : {std::string(), std::string("glTF\x02\0\0\0\xff\xff\xff\x7f", 12), fbx.substr(0, 300), std::string("Kaydara FBX Binary  \0\x1a\0\x20\x1d\0\0", 28)})
            rejected = rejected && !load(name, text, true) && !error.empty();
    check(rejected && !loadMeshFile(outDir / "missing.fbx", true, mesh, error), "damaged meshes are refused");
    load("quad.fbx", fbx, true);
    gpu.setShader(good, error);
    options.runCompute = false;
    params.instanceCount = 1;
    options.mesh = MeshKind::Quad;
    const int quad = draw("quad.bmp");
    options.mesh = MeshKind::Custom;
    const int cube = draw("custom_empty.bmp");
    check(gpu.setMesh(mesh) && draw("custom_mesh.bmp") == quad && quad != cube, "custom mesh draws");
    params.instanceCount = 1000;

    // .shady files: a round trip, then damaged ones.
    Project project;
    project.shader = outDir / "p" / "a \"b\".slang";
    project.mesh = outDir / "models" / "m.obj";
    project.params.custom["_Tint"] = {0.1f, 1e-7f, -3};
    project.params.scale = 1.0f / 3;
    project.scene.mesh = MeshKind::Custom;
    project.camera.pitch = 0.123456789f;
    project.fitMesh = false;
    const std::string saved = writeProject(project, outDir / "p");
    Project loaded;
    check(readProject(saved, outDir / "p", loaded, error) && writeProject(loaded, outDir / "p") == saved &&
              loaded.shader == project.shader && loaded.mesh == project.mesh && loaded.params.scale == project.params.scale &&
              loaded.params.custom == project.params.custom && !loaded.fitMesh, "project survives saving and loading");
    check(saved.find("../models/m.obj") != std::string::npos, "project paths are relative");
    check(!readProject("{}", outDir, loaded, error) && !readProject("", outDir, loaded, error) &&
              !readProject(R"({"shady": 2, "shader": "a"})", outDir, loaded, error), "other files are not projects");
    check(readProject(R"({"shady":1,"shader":"a","instances":1e99,"scale":"x","camera":[1,9,0],"parameters":{"_A":[1e300,2,3,4,5,6]}})", outDir, loaded, error) &&
              loaded.params.instanceCount == 1000 && loaded.params.scale == 1 && loaded.camera.pitch < 1.6f && loaded.camera.distance == 0.5f &&
              loaded.params.custom["_A"] == std::array<float, 4>{0, 2, 3, 4}, "out of range project values are contained");
    std::error_code ec;
    const fs::path home = fs::absolute(outDir) / "projects";
    fs::remove_all(home, ec);
    const fs::path created = createProject(home, "My project", source, error);
    check(fs::exists(created) && fs::exists(home / "My project" / "My project.slang"), "project is created");
    check(createProject(home, "My project", source, error).empty() && createProject(home, "../x", source, error).empty() &&
              createProject("", "x", source, error).empty(), "existing folders and bad names are refused");

    params.fields.clear();
    for (const ShaderField& field : good.fields)
        if (!isBuiltinParam(field.name)) params.fields.push_back(field);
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
    check(own >= 7, "help pages load");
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
