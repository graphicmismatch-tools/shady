#include "smoke_test.hpp"

#include "bridge.hpp"
#include "camera.hpp"
#include "exporters.hpp"
#include "editor.hpp"
#include "help.hpp"
#include "json.hpp"
#include "language_server.hpp"
#include "mcp.hpp"
#include "project.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <utility>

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
    OrbitCamera camera;
    auto draw = [&](const char* name) {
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

    // The tests below change a copy of the default shader. If that no longer contains the text they
    // look for, this reports it, and the test goes on with the unchanged copy.
    enum Edit { Before, After, Instead };
    auto edit = [&](std::string& text, const std::string& find, const std::string& with, Edit how = Before) {
        const size_t at = text.find(find);
        if (at == std::string::npos) return check(false, ("default.slang still contains: " + find).c_str());
        text.replace(how == After ? at + find.size() : at, how == Instead ? find.size() : 0, with);
    };
    auto centerPixel = [&](const char* name) {
        draw(name);
        SDL_Surface* shot = SDL_LoadSurface((outDir / name).string().c_str());
        Uint8 rgb[3] = {};
        if (shot) SDL_ReadSurfacePixel(shot, shot->w / 2, shot->h / 2, &rgb[0], &rgb[1], &rgb[2], nullptr);
        SDL_DestroySurface(shot);
        return std::array<int, 3>{rgb[0], rgb[1], rgb[2]};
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
    check(gpu.setTexture(0, red), "texture uploads");
    SDL_DestroySurface(red);
    options.runCompute = false;
    const auto [r, g, b] = centerPixel("texture.bmp");
    std::printf("      center pixel %d %d %d\n", r, g, b);
    check(r > 100 && g == 0 && b == 0, "_MainTex is sampled");
    gpu.setTexture(0, nullptr);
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
    edit(noCompute, "void computeMain(", "void unused(", Instead);
    edit(noCompute, "[shader(\"compute\")]", "", Instead);
    edit(noCompute, "[numthreads(64, 1, 1)]", "", Instead);
    const CompileResult graphicsOnly = compileShader(noCompute, file, gpu.shaderFormat);
    check(graphicsOnly.ok && !graphicsOnly.hasCompute && gpu.setShader(graphicsOnly, error),
          "shader without a compute stage works");

    if (gpu.shaderFormat == SDL_GPU_SHADERFORMAT_SPIRV) {
        std::string extra = source;
        edit(extra, "float4 color = ShadeFragment", "if (extraBuffer[0] > 0.0) discard;\n    ");
        edit(extra, "[shader(\"fragment\")]", "[[vk::binding(3, 2)]] StructuredBuffer<float> extraBuffer;\n");
        check(!compileShader(extra, file, gpu.shaderFormat).ok, "unbound resources are rejected");
    }

    // Every parameter type, with offsets that differ between the graphics APIs. The fragment is
    // red only if each one arrives with exactly the expected value.
    std::string custom = source;
    edit(custom, "    float _Ambient;",
         "    float3 _Tint; // @param 1, 0, 0 color\n    bool _On; // @param true\n    int _Steps; // @param -3 range(-5, 5)\n"
         "    float2 _Offset; // @param 0.25, 4\n    uint _Mask; // @param 7\n    float4 _Fill; // @param 0.5\n");
    edit(custom, "    return float4(s.albedo * lerp(_Ambient, 1.0, diffuse), 1.0);",
         "    bool good = _On && _Steps == -3 && _Offset.x == 0.25 && _Offset.y == 4.0 && _Mask == 7u && _Fill.w == 0.5 && s.albedo.b > 0.0;\n"
         "    return float4(good ? _Tint : float3(0.0, 1.0, 0.0), 1.0);", Instead);
    edit(custom, "    return result;", // no blue unless the compute stage sees them too
         "    if (!(_On && _Steps == -3 && _Offset.y == 4.0 && _Mask == 7u && _Fill.w == 0.5)) result.colorExtrude.z = 0.0;\n");
    const CompileResult withParams = compileShader(custom, file, gpu.shaderFormat);
    if (!withParams.log.empty()) std::printf("%s\n", withParams.log.c_str());
    check(withParams.ok && gpu.setShader(withParams, error), "shader with custom parameters compiles");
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
    const auto exportWithParams = [&](ExportTarget target) { return exportShader(target, custom, outDir / "params_all.slang", params, options, outDir / "out").ok; };
    check(exportWithParams(ExportTarget::Unity) && exportWithParams(ExportTarget::Unreal) && exportWithParams(ExportTarget::Godot),
          "export with custom parameters");

    // What reaches the functions. Each test paints the center red when its condition holds.
    auto paints = [&](const char* name, const std::string& condition, const std::string& extra, auto&& change) {
        std::string text = source;
        edit(text, "    return float4(s.albedo * lerp(_Ambient, 1.0, diffuse), 1.0);",
             "    return float4(" + condition + " ? float3(1.0, 0.0, 0.0) : float3(0.0, 1.0, 0.0), 1.0);", Instead);
        edit(text, "// @portable-end", extra);
        change(text);
        const CompileResult result = compileShader(text, file, gpu.shaderFormat);
        if (!result.log.empty()) std::printf("%s\n", result.log.c_str());
        return result.ok && gpu.setShader(result, error) && centerPixel((std::string(name) + ".bmp").c_str()) == std::array{255, 0, 0};
    };
    const auto nothing = [](std::string&) {};
    params.fields.clear();
    options.runCompute = false; // instance 0 sits at the origin with scale 1
    params.extrudeAmount = 0;
    params.instanceCount = 1;
    options.mesh = MeshKind::Sphere;
    check(paints("inputs", "(abs(length(s.position) - 0.5) < 0.01 && length(s.position - s.objectPosition) < 0.0001 && "
                           "dot(s.view, normalize(s.normal)) > 0.9 && s.id == 0u && s.uv.x > 0.0)", "", nothing), "shading gets positions, view and id");
    check(paints("normals", "(normalize(s.normal).y > 0.9 && normalize(s.normal).x < -0.2)", "",
                 [&](std::string& text) { // tilts a plane, so its normal has to tilt as well
                     options.mesh = MeshKind::Plane;
                     edit(text, "    return v.position + v.normal * v.extrude;", "    return v.position + float3(0.0, v.position.x * 0.3, 0.0);", Instead);
                 }), "normals follow the displacement");
    options.mesh = MeshKind::Cube;

    SDL_Surface* gray = SDL_CreateSurface(4, 4, SDL_PIXELFORMAT_RGBA32);
    SDL_FillSurfaceRect(gray, nullptr, SDL_MapSurfaceRGBA(gray, 128, 128, 128, 255));
    check(gpu.setTexture(1, gray, false) && gpu.setTexture(5, gray, true) &&
              paints("textures", "(abs(SampleA(s.uv).r - 0.216) < 0.01 && abs(SampleB(s.uv).r - 0.502) < 0.01)", "",
                     [&](std::string& text) { edit(text, "SHADY_TEXTURE(Main, 0)", "\nSHADY_TEXTURE(A, 1)\nSHADY_TEXTURE(B, 5) // @param linear", After); }),
          "extra textures, sRGB and linear");
    gpu.setTexture(1, nullptr);
    gpu.setTexture(5, nullptr);
    SDL_DestroySurface(gray);

    // The state member counts frames, and has to survive from one frame to the next.
    options.runCompute = true;
    std::string counting = source;
    edit(counting, "    // Add float4 members here", "    float4 state;\n");
    edit(counting, "    return result;", "    result.state = c.frame == 0u ? float4(1.0, 0.0, 0.0, 0.0) : previous.state + 1.0;\n"
                                         "    result.colorExtrude = result.state.x == float(c.frame + 1u) ? float4(1.0, 1.0, 1.0, 0.0) : float4(0.0, 0.0, 0.0, 0.0);\n"
                                         "    if (result.state.x < 4.0) result.colorExtrude.y = 0.0;\n");
    edit(counting, "lerp(_Ambient, 1.0, diffuse)", "1.0", Instead);
    const CompileResult counts = compileShader(counting, file, gpu.shaderFormat);
    if (!counts.log.empty()) std::printf("%s\n", counts.log.c_str());
    check(counts.ok && counts.instanceStride == 48 && gpu.setShader(counts, error), "ShadyInstance can be extended");
    std::array<int, 3> frames[5];
    for (int i = 0; i < 5; ++i) {
        if (i == 4) gpu.restart();
        frames[i] = centerPixel("state.bmp");
    }
    const std::array early{255, 0, 255}, late{255, 255, 255};
    check(frames[0] == early && frames[2] == early && frames[3] == late, "compute reads the previous frame");
    check(frames[4] == early, "restart clears the state");

    // Post: the background is far away and the cube in the middle about 30 units.
    check(paints("post", "true", "float3 PostProcess(float2 uv, float2 texel, float time)\n{\n"
                 "    bool cube = SceneDepth(uv) > 28.0 && SceneDepth(uv) < 31.0 && SceneColor(uv).r > 0.99 && abs(texel.x * 1280.0 - 1.0) < 0.01;\n"
                 "    bool sky = SceneDepth(uv) > 1000.0 && SceneColor(uv).b < 0.01;\n"
                 "    return cube ? float3(1.0, 0.0, 0.0) : sky ? float3(0.0, 0.0, 1.0) : float3(0.0, 1.0, 0.0);\n}\n", nothing), "post pass reads color and depth");
    SDL_Surface* post = SDL_LoadSurface((outDir / "post.bmp").string().c_str());
    Uint8 corner[3] = {};
    if (post) SDL_ReadSurfacePixel(post, 3, 3, &corner[0], &corner[1], &corner[2], nullptr);
    SDL_DestroySurface(post);
    check(corner[0] == 0 && corner[1] == 0 && corner[2] == 255, "post pass covers the background");

    // Lit: a glowing red surface. ShadeFragment may be left out then.
    std::string lit = source;
    const std::string glow = "ShadyMaterial LitSurface(ShadySurface s, float time)\n{\n    ShadyMaterial m;\n    m.color = float3(0.0, 0.0, 0.0);\n"
                             "    m.emission = float3(1.0, 0.0, 0.0);\n    m.normal = s.normal;\n    m.metallic = 0.0;\n    m.roughness = 1.0;\n    m.alpha = 1.0;\n    return m;\n}\n";
    edit(lit, "// @portable-end", glow);
    edit(lit, "float4 ShadeFragment(", "float4 Unused(", Instead);
    const CompileResult glows = compileShader(lit, file, gpu.shaderFormat);
    if (!glows.log.empty()) std::printf("%s\n", glows.log.c_str());
    const auto shine = glows.ok && gpu.setShader(glows, error) ? centerPixel("lit.bmp") : std::array{0, 0, 0};
    check(glows.hasLit && !good.hasLit && shine[0] == 255 && shine[1] < 100 && shine[1] == shine[2], "LitSurface replaces ShadeFragment");
    const std::pair<ExportTarget, const char*> litFiles[] = {{ExportTarget::Unity, "unity/lit.shader"}, {ExportTarget::Unreal, "unreal/README.md"}, {ExportTarget::Godot, "godot/lit.gdshader"}};
    for (const auto& [target, written] : litFiles) {
        auto calls = [&](const std::string& text) {
            const bool ok = exportShader(target, text, outDir / "lit.slang", params, options, outDir / "out").ok;
            std::ifstream stream(outDir / "out" / "lit" / written, std::ios::binary);
            const std::string all(std::istreambuf_iterator<char>(stream), {});
            return std::pair(ok && all.find("ShadyLight(") != std::string::npos, ok && all.find("ShadyShade(") != std::string::npos);
        };
        check(calls(lit) == std::pair(true, false) && calls(source) == std::pair(false, true), "export is lit by the engine only with LitSurface");
    }

    // Blending: half of white over a black background, in the preview's sRGB values.
    options.runCompute = false;
    options.mesh = MeshKind::Quad;
    const SDL_FColor background = std::exchange(options.clearColor, SDL_FColor{0, 0, 0, 1});
    std::string glass = source;
    edit(glass, "    return float4(s.albedo * lerp(_Ambient, 1.0, diffuse), 1.0);", "    return float4(1.0, 1.0, 1.0, 0.5);", Instead);
    const CompileResult half = compileShader(glass, file, gpu.shaderFormat);
    check(half.ok && gpu.setShader(half, error) && centerPixel("opaque.bmp") == std::array{255, 255, 255}, "alpha is ignored when opaque");
    options.blend = Blend::Alpha;
    const int blended = centerPixel("alpha.bmp")[0];
    options.clearColor = {0.25f, 0.25f, 0.25f, 1};
    options.blend = Blend::Additive;
    const int added = centerPixel("additive.bmp")[0];
    check(std::abs(blended - 128) <= 1 && std::abs(added - 191) <= 2, "alpha and additive blending");
    options.blend = Blend::Opaque;
    options.clearColor = background;

    // Every stage reads a texture: the quad is only red if the vertex and compute stage saw it.
    SDL_Surface* gray2 = SDL_CreateSurface(4, 4, SDL_PIXELFORMAT_RGBA32);
    SDL_FillSurfaceRect(gray2, nullptr, SDL_MapSurfaceRGBA(gray2, 128, 128, 128, 255));
    gpu.setTexture(1, gray2, true);
    SDL_DestroySurface(gray2);
    options.runCompute = true;
    check(paints("texture_stages", "(abs(s.albedo.g - 0.502) < 0.01 && length(s.position - s.objectPosition) < 0.01)", "", [&](std::string& text) {
              edit(text, "SHADY_TEXTURE(Main, 0)", "\nSHADY_TEXTURE(Data, 1) // @param linear", After);
              edit(text, "    return result;", "    result.positionScale = float4(0.0, 0.0, 0.0, 1.0);\n    result.colorExtrude = SampleData(float2(0.5, 0.5));\n");
              edit(text, "    return v.position + v.normal * v.extrude;", "    return v.position * (SampleData(v.uv).r + 0.498);", Instead);
          }), "vertex and compute read textures");
    gpu.setTexture(1, nullptr);

    // 1000 half transparent layers in scrambled order. Drawn from far to near, the nearest one
    // makes up half of the color, the next a quarter; here those are red and green.
    std::string layers = source;
    edit(layers, "    return float4(s.albedo * lerp(_Ambient, 1.0, diffuse), 1.0);", "    return float4(s.albedo, 0.5);", Instead);
    edit(layers, "    return result;",
         "    uint place = (c.id * 7u) % c.count; // each depth once, 0 is the nearest\n"
         "    result.positionScale = float4(normalize(_CameraPosition) * (5.0 - float(place) * 0.01), 10.0);\n"
         "    result.colorExtrude = place == 0u ? float4(1.0, 0.0, 0.0, 0.0) : place == 1u ? float4(0.0, 1.0, 0.0, 0.0) : float4(0.0, 0.0, 0.0, 0.0);\n");
    const CompileResult stack = compileShader(layers, file, gpu.shaderFormat);
    if (!stack.log.empty()) std::printf("%s\n", stack.log.c_str());
    bool inOrder = stack.ok && gpu.setShader(stack, error);
    for (uint32_t count : {1000u, 64u, 3u, 1u}) {
        params.instanceCount = count;
        options.blend = Blend::Alpha;
        options.clearColor = {0, 0, 0, 1};
        const auto [r2, g2, b2] = centerPixel("sorted.bmp");
        inOrder = inOrder && std::abs(r2 - 128) <= 1 && std::abs(g2 - (count > 1 ? 64 : 0)) <= 1 && b2 == 0;
        options.blend = Blend::Opaque;
        inOrder = inOrder && centerPixel("unsorted.bmp") == std::array{255, 0, 0};
    }
    check(inOrder, "blended instances are drawn from far to near");
    options.clearColor = background;
    options.runCompute = false;
    params.instanceCount = 1;

    // Closed meshes look the same without their back faces, and different without their front ones.
    gpu.setShader(good, error);
    bool culls = true;
    for (int level : {0, 2}) {
        options.subdivision = level;
        for (MeshKind kind : {MeshKind::Cube, MeshKind::Sphere}) {
            options.mesh = kind;
            std::array<int, 3> pixel[3];
            int covered[3];
            for (int i = 0; i < 3; ++i) {
                options.cull = Cull(i);
                pixel[i] = centerPixel("cull.bmp");
                covered[i] = draw("cull.bmp");
            }
            culls = culls && pixel[0] == pixel[1] && pixel[0] != pixel[2] && covered[0] == covered[1];
        }
    }
    options.cull = Cull::None;
    check(culls, "face culling");
    check(makeMesh(MeshKind::Cube, 3).indices.size() == 6 * 64 * 6 && makeMesh(MeshKind::Plane, 0).indices.size() == 32 * 32 * 6 &&
              gpu.triangles(MeshKind::Cube) == 6 * 16 * 2, "built-in meshes subdivide");
    options.subdivision = 0;
    options.mesh = MeshKind::Cube;
    params.extrudeAmount = 0.15f;
    params.instanceCount = 1000;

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
    // Mirroring in X leaves the front of the quad at +Z, so the triangles have to turn around.
    bool front = load("mirrored.gltf", gltf(R"({"mesh":0,"scale":[-1,1,1]})", 4), true) && mesh.vertices[0].normal[2] > 0.999f;
    for (size_t t = 0; front && t < mesh.indices.size(); t += 3) {
        const float *p = mesh.vertices[mesh.indices[t]].position, *q = mesh.vertices[mesh.indices[t + 1]].position, *r = mesh.vertices[mesh.indices[t + 2]].position;
        front = (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0]) > 0;
    }
    check(front, "mirrored meshes keep their front");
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
    project.textures = {{"_MainTex", outDir / "p" / "a.png"}, {"_NoiseTex", outDir / "n.png"}};
    project.scene.subdivision = 3;
    project.scene.blend = Blend::Additive;
    project.scene.cull = Cull::Back;
    project.scene.sendInstances = false;
    const std::string saved = writeProject({project}, 0, outDir / "p");
    std::vector<Project> several;
    size_t shown = 9;
    auto read = [&](const std::string& text, const fs::path& folder, Project& first) {
        if (!readProject(text, folder, several, shown, error)) return false;
        first = several[0];
        return true;
    };
    Project loaded;
    check(read(saved, outDir / "p", loaded) && several.size() == 1 && shown == 0 && !loaded.scene.sendInstances && writeProject({loaded}, 0, outDir / "p") == saved &&
              loaded.shader == project.shader && loaded.mesh == project.mesh && loaded.params.scale == project.params.scale &&
              loaded.params.custom == project.params.custom && !loaded.fitMesh &&
              loaded.textures == project.textures && loaded.scene.subdivision == 3 && loaded.scene.blend == Blend::Additive && loaded.scene.cull == Cull::Back, "project survives saving and loading");
    check(saved.find("../models/m.obj") != std::string::npos, "project paths are relative");
    Project second = project;
    second.shader = outDir / "p" / "b.slang";
    second.params.custom.clear();
    const std::string both = writeProject({project, second}, 1, outDir / "p");
    check(read(both, outDir / "p", loaded) && several.size() == 2 && shown == 1 && several[1].shader == second.shader && loaded.params.custom == project.params.custom &&
              writeProject(several, shown, outDir / "p") == both, "a project keeps several shaders");
    check(!read("{}", outDir, loaded) && !read("", outDir, loaded) && !read(R"({"shady": 3, "shader": "a"})", outDir, loaded) &&
              !read(R"({"shady": 2, "shaders": []})", outDir, loaded) && !read(R"({"shady": 2, "shaders": [{}]})", outDir, loaded), "other files are not projects");
    check(read(R"({"shady":2,"active":7,"shaders":[{"shader":"a"}]})", outDir, loaded) && shown == 0, "the active shader exists");
    check(read(R"({"shady":1,"shader":"a","instances":1e99,"scale":"x","camera":[1,9,0],"parameters":{"_A":[1e300,2,3,4,5,6]}})", outDir, loaded) &&
              loaded.params.instanceCount == 1000 && loaded.params.scale == 1 && loaded.camera.pitch < 1.6f && loaded.camera.distance == 0.5f &&
              loaded.params.custom["_A"] == std::array<float, 4>{0, 2, 3, 4}, "out of range project values are contained");
    std::error_code ec;
    const fs::path home = fs::absolute(outDir) / "projects";
    fs::remove_all(home, ec);
    // Every template compiles without warnings, draws, and exports.
    for (const Template& item : templates()) {
        std::string text, problem;
        Project start;
        bool works = readTemplate(item.name, text, start, problem) && !item.about.empty();
        const fs::path path = outDir / (exportName(item.name) + ".slang");
        const CompileResult result = compileShader(text, path, gpu.shaderFormat);
        works = works && result.ok && result.log.empty() && gpu.setShader(result, problem);
        for (const ShaderField& field : result.fields)
            if (!isBuiltinParam(field.name)) start.params.fields.push_back(field);
        std::swap(params, start.params);
        std::swap(options, start.scene);
        const OrbitCamera view = std::exchange(camera, start.camera);
        works = works && draw((path.stem().string() + ".bmp").c_str()) > 2000;
        for (auto target : {ExportTarget::Unity, ExportTarget::Unreal, ExportTarget::Godot}) works = works && exportShader(target, text, path, params, options, outDir / "out").ok;
        camera = view;
        std::swap(params, start.params);
        std::swap(options, start.scene);
        if (!works) std::printf("%s%s\n", result.log.c_str(), problem.c_str());
        check(works, ("template: " + item.name).c_str());
    }
    const fs::path created = createProject(home, "My project", source, error);
    check(fs::exists(created) && fs::exists(home / "My project" / "My project.slang"), "project is created");
    check(createProject(home, "My project", source, error).empty() && createProject(home, "../x", source, error).empty() &&
              createProject("", "x", source, error).empty(), "existing folders and bad names are refused");

    params.fields.clear();
    for (const ShaderField& field : good.fields)
        if (!isBuiltinParam(field.name)) params.fields.push_back(field);
    for (auto target : {ExportTarget::Unity, ExportTarget::Unreal, ExportTarget::Godot}) {
        const ExportResult result = exportShader(target, source, file, params, options, outDir / "out");
        std::printf("      %s\n", result.message.c_str());
        check(result.ok, "export");
    }
    check(!exportShader(ExportTarget::Unity, "void f() {}", file, params, options, outDir / "out").ok,
          "export without a portable section is refused");

    // Shaders from before 0.3 have other signatures; the exports have to call those.
    const std::string old = "// @portable-begin\nstruct ShadyInstance { float4 positionScale; float4 colorExtrude; };\n"
                            "ShadyInstance ComputeInstance(uint id, uint count, float time, float spread, float extrude);\n"
                            "float3 DisplaceVertex(float3 position, float3 normal, float extrude, float time);\n"
                            "float4 ShadeFragment(float3 normal, float2 uv, float3 albedo, float time);\n// @portable-end\n";
    auto exported = [&](const std::string& text, const char* find) {
        exportShader(ExportTarget::Unity, text, outDir / "signatures.slang", params, options, outDir / "out");
        std::ifstream written(outDir / "out" / "signatures" / "unity" / "signatures.hlsl", std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(written), {}).find(find) != std::string::npos;
    };
    check(exported(old, "return ComputeInstance(id, count, time, spread, extrude);") && exported(old, "return DisplaceVertex(position, normal, extrude, time);") &&
              exported(old, "return ShadeFragment(normal, uv, albedo, time);") && exported(source, "return ComputeInstance(c, previous);") &&
              exported(source, "return DisplaceVertex(v, time);") && exported(source, "return ShadeFragment(s, time);"), "exports call old and new signatures");

    // The bridge, with this test in place of the plugins.
    const fs::path mail = outDir / "bridge", game = outDir / "game";
    fs::remove_all(mail);
    fs::remove_all(game);
    auto put = [](const fs::path& path, const std::string& text) {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << text;
    };
    auto get = [](const fs::path& path) {
        std::ifstream stream(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };
    check(!installBridge(outDir).ok, "bridge plugin needs an engine project");
    put(game / "project.godot", "[editor_plugins]\n\nenabled=PackedStringArray(\"res://addons/other/plugin.cfg\")\n");
    const bool installed = installBridge(game).ok && installBridge(game).ok && fs::exists(game / "addons" / "shady" / "plugin.gd");
    check(installed && get(game / "project.godot") == "[editor_plugins]\n\nenabled=PackedStringArray(\"res://addons/shady/plugin.cfg\", \"res://addons/other/plugin.cfg\")\n",
          "bridge plugin is installed and enabled once");
    put(game / "Packages" / "manifest.json", "com.unity.render-pipelines.universal");
    for (const char* engine : {"Unity", "Unreal", "Godot"})
        put(mail / engine / "project.json", std::string("{\"protocol\": 2, \"engine\": \"") + engine + "\", \"name\": \"game\", \"version\": \"1\", \"path\": \"" + game.generic_string() + "\"}");
    put(mail / "closed" / "project.json", "{\"protocol\": 2, \"engine\": \"Godot\"}");
    fs::last_write_time(mail / "closed" / "project.json", fs::file_time_type::clock::now() - std::chrono::minutes(1));
    std::vector<BridgeProject> connected = connectedProjects(mail);
    bool delivered = connected.size() == 3;
    ShaderParams plain = params;
    plain.textures = {{"_MainTex", 0, false}};
    std::string versions[2];
    for (int round = 0; round < 2; ++round, plain.scale += 1)
        for (const BridgeProject& project : connected) {
            const ExportResult sent = sendToBridge(project, source, file, plain, options, makeMesh(MeshKind::Cube), {{"_MainTex", resourcePath("docs/1-getting-started.md")}});
            const fs::path box = project.box / "inbox" / "default_shader";
            Json manifest;
            delivered = delivered && sent.ok && parseJson(get(box / "shady.json"), manifest) && manifest["name"].text == "default_shader" &&
                        manifest["textures"].items.size() == 1 && fs::exists(box / manifest["textures"].items[0]["file"].text) &&
                        fs::exists(box / "default_shader.obj") && !fs::exists(project.box / "sending" / "default_shader");
            if (!sent.ok) std::printf("      %s\n", sent.message.c_str());
            versions[round] = manifest["version"].text;
        }
    check(delivered && versions[0] != versions[1], "bridge delivers shaders to open projects");
    if (!connected.empty()) {
        put(connected[0].box / "outbox" / "a.json", "{\"ok\": false, \"message\": \"line 3\"}");
        const auto reply = bridgeReply(connected[0], "a");
        check(reply && !reply->ok && reply->message.ends_with("error: line 3") && !bridgeReply(connected[0], "a"), "bridge passes on what the engine says");
        // Without instances there is nothing to compute, and only a post pass needs a script.
        SceneOptions one = options;
        one.sendInstances = false;
        bool ordinary = true;
        for (const BridgeProject& project : connected) {
            const fs::path box = project.box / "inbox" / "default_shader";
            ordinary = ordinary && sendToBridge(project, source, file, plain, one, makeMesh(MeshKind::Cube), {}).ok &&
                       get(box / "shady.json").find("\"instances\": false") != std::string::npos && !fs::exists(box / "default_shader.compute") &&
                       !fs::exists(box / "default_shaderRenderer.cs") && !fs::exists(box / "default_shader.gd") && !fs::exists(box / "default_shader_compute.glsl") &&
                       (project.engine != ExportTarget::Godot || (get(box / "default_shader.tscn").find("type=\"MeshInstance3D\"") != std::string::npos &&
                                                                  get(box / "default_shader.gdshader").find("INSTANCE_CUSTOM") == std::string::npos));
        }
        check(ordinary, "bridge can leave out the instances");
        connected[0].current = false;
        check(!sendToBridge(connected[0], source, file, plain, options, {}, {}).ok, "an outdated bridge plugin is refused");
    }

    // MCP, with an old and a new client.
    const fs::path mcpHome = fs::absolute(outDir) / "mcp";
    fs::remove_all(mcpHome);
    const std::string mcpProject = jsonQuote((mcpHome / "a" / "a.shady").generic_string());
    Json answer;
    auto ask = [&](const std::string& method, const std::string& arguments) {
        answer = {};
        const std::string text = answerMcp("{\"jsonrpc\": \"2.0\", \"id\": \"x\", \"method\": \"" + method + "\", \"params\": {" + arguments + "}}");
        return text.find('\n') == std::string::npos && parseJson(text, answer) && answer["id"].text == "x" && answer["result"].type == Json::Object;
    };
    auto tool = [&](const char* name, const std::string& arguments) {
        return ask("tools/call", std::string("\"name\": \"") + name + "\", \"arguments\": {" + arguments + "}") && answer["result"]["isError"].number == 0;
    };
    const std::string modern = R"("_meta": {"io.modelcontextprotocol/protocolVersion": "2026-07-28", "io.modelcontextprotocol/clientCapabilities": {}})";
    check(ask("initialize", R"("protocolVersion": "2025-06-18")") && answer["result"]["protocolVersion"].text == "2025-06-18" && ask("tools/list", "") &&
              answer["result"]["tools"].items.size() == 13 && answer["result"]["resultType"].type == Json::Null && answerMcp(R"({"method": "notifications/initialized"})").empty(), "MCP handshake");
    check(ask("server/discover", modern) && answer["result"]["supportedVersions"].items.size() == 1 && ask("tools/list", modern) && answer["result"]["resultType"].text == "complete" &&
              !ask("tools/list", R"("_meta": {"io.modelcontextprotocol/protocolVersion": "1900-01-01", "io.modelcontextprotocol/clientCapabilities": {}})") && answer["error"]["code"].number == -32022, "MCP without a handshake");
    createProject(mcpHome, "a", source, error);
    check(tool("add_shader", "\"project\": " + mcpProject + ", \"name\": \"b\"") && !tool("add_shader", "\"project\": " + mcpProject + ", \"name\": \"../b\"") && !tool("add_shader", "\"project\": " + mcpProject + ", \"name\": \"c\", \"template\": \"none\"") &&
              tool("update_project", "\"project\": " + mcpProject + R"(, "shader": "b", "settings": {"mesh": "Sphere", "instances": 7, "parameters": {"_Ambient": 1}})") &&
              !tool("update_project", "\"project\": " + mcpProject + R"(, "settings": {"mush": 1})") && readProject(get(mcpHome / "a" / "a.shady"), mcpHome / "a", several, shown, error) &&
              several.size() == 2 && several[1].scene.mesh == MeshKind::Sphere && several[1].params.instanceCount == 7 && several[1].params.custom["_Ambient"][0] == 1 &&
              several[0].params.instanceCount == 1000, "MCP changes projects");
    check(!tool("write_shader", "\"project\": " + mcpProject + R"(, "shader": "b", "source": "oops")") && answer["result"]["content"].items[0]["text"].text.find("error") != std::string::npos &&
              tool("write_shader", "\"project\": " + mcpProject + ", \"shader\": \"b\", \"source\": " + jsonQuote(source)) && !tool("compile", R"("project": "/missing.shady")"), "MCP reports compile errors");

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
        if (place == std::string::npos) return false;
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
    check(offers("    if (id.x >=", "    _Inst", true, "_InstancesOut"), "slangd sees the compute stage");

    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
