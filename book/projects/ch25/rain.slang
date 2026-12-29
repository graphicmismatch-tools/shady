// Rain on glass
//
// Everything between the @portable markers is copied verbatim into the Unity,
// Unreal and Godot exports, so keep it to the HLSL/GLSL common subset:
//   - no semantics, casts like (float3)0, or mul()
//   - globals: only the parameters you add to Params, and the functions listed below
//   - write float literals as 1.0 and splats as float3(x, x, x)
//   - keep the structs and function signatures unchanged; ShadyInstance can be extended
//
// Functions from outside the section: SampleMain(uv) and one like it for every texture you add.
// PostProcess can also call SceneColor(uv) and SceneDepth(uv).

// @portable-begin
struct ShadyInstance
{
    float4 positionScale; // xyz = position, w = uniform scale
    float4 colorExtrude;  // rgb = tint,     w = extrusion along the normal
};

struct ShadyCompute
{
    uint id;
    uint count;
    uint frame; // 0 on the first frame: previous holds nothing yet
    float time;
    float deltaTime;
    float spread;
    float extrude;
};

struct ShadyVertex // object space
{
    float3 position;
    float3 normal;
    float2 uv;
    float extrude;
    uint id; // instance
};

struct ShadySurface
{
    float3 objectPosition; // before displacement, so it matches ShadyVertex.position
    float3 position;       // world space
    float3 normal;         // world space
    float3 view;           // towards the camera
    float2 uv;
    float3 albedo; // linear: instance tint * _BaseColor * _MainTex
    uint id;
};

struct ShadyMaterial // what LitSurface returns
{
    float3 color;    // linear
    float3 emission; // linear: light the object gives off itself
    float3 normal;   // world space
    float metallic;  // 0 or 1
    float roughness; // 0 = mirror, 1 = matte
    float alpha;
};

float2 Centered(float2 uv)
{
    return float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
}

// A number from 0 to 1 that looks random, but is always the same for the same p.
float HashOf(float2 p)
{
    return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

// Smooth random hills, from 0 to 1. One hill is about 1 wide.
float NoiseAt(float2 p)
{
    float2 cell = floor(p);
    float2 f = p - cell;
    f = f * f * (3.0 - 2.0 * f);
    float top = lerp(HashOf(cell), HashOf(cell + float2(1.0, 0.0)), f.x);
    float bottom = lerp(HashOf(cell + float2(0.0, 1.0)), HashOf(cell + float2(1.0, 1.0)), f.x);
    return lerp(top, bottom, f.y);
}

float HeightAt(float2 p)
{
    float sum = 0.0;
    float a = 0.5;
    float weight = 1.0;
    p = p * 0.75 + 7.1;
    for (int i = 0; i < 9; i++)
    {
        float ridge = 1.0 - abs(NoiseAt(p) * 2.0 - 1.0);
        ridge *= ridge * weight;
        weight = saturate(ridge * 1.8);  // smooth valleys, rough ridges
        sum += a * ridge;
        p = float2(p.x * 1.6 - p.y * 1.2, p.x * 1.2 + p.y * 1.6);
        a *= 0.5;
    }
    return (sum - 0.35) * _Relief;
}

float3 LandNormal(float2 p)                                            // from three heights
{
    float e = 0.004;
    float h = HeightAt(p);
    return normalize(float3(h - HeightAt(p + float2(e, 0.0)), e, h - HeightAt(p + float2(0.0, e))));
}

float2 HashAt2(float2 p)
{
    return frac(sin(float2(dot(p, float2(127.1, 311.7)), dot(p, float2(269.5, 183.3)))) * 43758.5453);
}

float3 DropAt(float2 p, float time)  // xy: shift, z: inside a drop?
{
    float2 cell = floor(p);
    float2 random = HashAt2(cell);
    float2 q = frac(p) - 0.5 - (random - 0.5) * 0.5;
    float age = frac(time * 0.12 + random.x * 7.0);  // grows, then vanishes
    float size = 0.24 * (0.4 + 0.6 * random.y) * smoothstep(0.0, 0.25, age) * smoothstep(1.0, 0.85, age);
    q.y *= q.y < 0.0 ? 0.75 : 1.1;  // pointed at the top
    float inside = smoothstep(size, size * 0.85, length(q));
    return float3(-q * inside * 3.0, inside);
}

// Compute stage: where an instance is, its size, its tint, and how far it extrudes.
ShadyInstance ComputeInstance(ShadyCompute c, ShadyInstance previous)
{
    ShadyInstance result = previous;
    result.positionScale = float4(0.0, 0.0, 0.0, 1.0);
    result.colorExtrude = float4(1.0, 1.0, 1.0, 0.0);
    return result;
}

float3 DisplaceVertex(ShadyVertex v, float time)
{
    float3 p = v.position;
    p.y += max(HeightAt(p.xz * _Size), _Lake) / _Size;
    return p;
}

float3 DisplaceNormal(ShadyVertex v, float time)
{
    return v.normal;
}

float4 ShadeFragment(ShadySurface s, float time)
{
    float2 p = s.position.xz;
    float h = HeightAt(p);
    float3 normal = LandNormal(p);
    float rough = NoiseAt(p * 14.0) * 0.6 + NoiseAt(p * 45.0) * 0.4 - 0.5;

    float3 rock = lerp(float3(0.17, 0.15, 0.14), float3(0.36, 0.32, 0.29), NoiseAt(float2(h * 45.0, p.x * 3.0)));
    float3 grass = lerp(float3(0.07, 0.13, 0.03), float3(0.18, 0.22, 0.06), NoiseAt(p * 8.0));
    float3 color = lerp(rock, grass, smoothstep(0.62, 0.78, normal.y + rough * 0.15) * (1.0 - smoothstep(_SnowLine - 0.15, _SnowLine, h)));
    float snow = smoothstep(_SnowLine - 0.03, _SnowLine + 0.05, h + rough * 0.12) * smoothstep(0.42, 0.6, normal.y + rough * 0.15);
    color = lerp(color, float3(0.88, 0.92, 1.0), snow);

    float3 sun = normalize(float3(-0.6, 0.55, 0.3));
    float3 light = float3(1.25, 1.1, 0.9) * saturate(dot(normal, sun)) + float3(0.16, 0.22, 0.32) * (normal.y * 0.5 + 0.5);
    color *= light;

    if (h < _Lake)
    {
        float3 water = normalize(float3(0.03 * sin(p.x * 60.0 + time), 1.0, 0.03 * sin(p.y * 75.0 - time)));
        float fresnel = 0.03 + 0.97 * pow(1.0 - saturate(dot(water, s.view)), 5.0);
        float depth = _Lake - h;
        color = lerp(lerp(float3(0.1, 0.25, 0.2), float3(0.01, 0.07, 0.1), saturate(depth * 8.0)), float3(0.5, 0.65, 0.8), fresnel);
        color += pow(saturate(dot(water, normalize(sun + s.view))), 300.0);
    }
    float3 haze = float3(0.264, 0.420, 0.604);
    return float4(lerp(color, haze, smoothstep(2.0, 4.3, length(p))), 1.0);
}

float3 PostProcess(float2 uv, float2 texel, float time)
{
    float2 p = float2(uv.x * texel.y / texel.x, uv.y);
    float3 drop = DropAt(p * 5.0, time);
    float3 small = DropAt(p * 14.0 + 3.3, time * 1.3);
    if (drop.z < 0.01)
        drop = small;

    float3 fogged = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < 40; i++)
    {
        float r = sqrt((float(i) + 0.5) / 40.0) * 0.022;
        float a = float(i) * 2.39996;
        fogged += SceneColor(uv + float2(cos(a) * texel.x / texel.y, sin(a)) * r);
    }
    fogged = fogged / 40.0 * 1.5 + float3(0.012, 0.016, 0.024);
    float3 through = SceneColor(uv + drop.xy * 0.35) * 1.6 + float3(0.03, 0.035, 0.05) * length(drop.xy);
    return lerp(fogged, through, drop.z);
}
// @portable-end

// --- Shady host bindings -------------------------------------------------
// The SHADY_* macros come from the host because SDL_GPU wants different slots per
// stage and per backend. Entry point names are fixed.

[[vk::binding(0, SHADY_PARAMS_SET)]]
cbuffer Params : register(b0, SHADY_PARAMS_SPACE)
{
    float4x4 _ViewProjection;
    float4 _BaseColor;
    float _Time;
    float _Scale;
    float _InstanceSpread;
    float _ExtrudeAmount;
    uint _InstanceCount;
    uint _Frame;
    float _DeltaTime;
    float3 _CameraPosition;
    float2 _DepthParams;
    float2 _ViewportSize;
    float _Relief; // @param 0.8 range(0, 2)
    float _Size;   // @param 9 range(1, 20)
    float _SnowLine; // @param 0.12 range(-0.3, 0.6)
    float _Lake;     // @param -0.17 range(-0.4, 0.3)

    // Add your own here: each becomes a control in Shady and a property in the exports.
    // After @param: the default value, then optionally range(low, high) or color.
};

// Textures: slots 0 to 5, white until you load an image. SHADY_TEXTURE(Noise, 1) declares _NoiseTex
// and SampleNoise(uv), and adds a control. Add "// @param linear" when the image is data, not color.
// They work in every stage; before the fragment stage they read the full-size image.
#if defined(SHADY_STAGE_VERTEX) || defined(SHADY_STAGE_COMPUTE)
#define SHADY_SAMPLE(texture, uv) texture.SampleLevel(uv, 0)
#else
#define SHADY_SAMPLE(texture, uv) texture.Sample(uv)
#endif
#define SHADY_TEXTURE(name, slot) \
    [[vk::binding(slot, SHADY_TEXTURE_SET)]] Sampler2D _##name##Tex : register(t##slot, SHADY_TEXTURE_SPACE) : register(s##slot, SHADY_TEXTURE_SPACE); \
    float4 Sample##name(float2 uv) { return SHADY_SAMPLE(_##name##Tex, uv); }

SHADY_TEXTURE(Main, 0)

// The finished scene, for PostProcess only.
[[vk::binding(6, 2)]] Sampler2D _SceneColor : register(t6, space2) : register(s6, space2);
[[vk::binding(7, 2)]] Sampler2D _SceneDepth : register(t7, space2) : register(s7, space2);
float3 SceneColor(float2 uv) { return _SceneColor.SampleLevel(uv, 0).rgb; }
float SceneDepth(float2 uv) { return _DepthParams.y / (_SceneDepth.SampleLevel(uv, 0).r + _DepthParams.x); }

#ifdef SHADY_STAGE_COMPUTE

[[vk::binding(0, 1)]]
RWStructuredBuffer<ShadyInstance> _InstancesOut : register(SHADY_INSTANCES_OUT, space1);

[shader("compute")]
[numthreads(64, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= _InstanceCount)
        return;
    ShadyCompute c;
    c.id = id.x;
    c.count = _InstanceCount;
    c.frame = _Frame;
    c.time = _Time;
    c.deltaTime = _DeltaTime;
    c.spread = _InstanceSpread;
    c.extrude = _ExtrudeAmount;
    _InstancesOut[id.x] = ComputeInstance(c, _InstancesOut[id.x]);
}

#else

[[vk::binding(SHADY_INSTANCES_BINDING, 0)]]
StructuredBuffer<ShadyInstance> _Instances : register(SHADY_INSTANCES_IN, space0);

// Which instance to draw when: from far to near with alpha blending, otherwise 0, 1, 2, ...
[[vk::binding(SHADY_ORDER_BINDING, 0)]]
StructuredBuffer<uint> _Order : register(SHADY_ORDER_IN, space0);

// SDL_GPU's D3D12 backend requires TEXCOORDn for every vertex input.
struct VertexInput
{
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
};

struct Varyings
{
    float4 position : SV_Position;
    float3 normal : TEXCOORD0;
    float2 uv : TEXCOORD1;
    float3 color : TEXCOORD2;
    float3 objectPosition : TEXCOORD3;
    float3 worldPosition : TEXCOORD4;
    nointerpolation uint id : TEXCOORD5;
};

[shader("vertex")]
Varyings vertexMain(VertexInput input, uint drawId : SV_InstanceID)
{
    uint instanceId = _Order[drawId];
    ShadyInstance inst = _Instances[instanceId];
    ShadyVertex v;
    v.position = input.position;
    v.normal = input.normal;
    v.uv = input.uv;
    v.extrude = inst.colorExtrude.w;
    v.id = instanceId;
    float3 local = DisplaceVertex(v, _Time);
    float3 world = inst.positionScale.xyz + local * inst.positionScale.w * _Scale;

    Varyings output;
    output.position = mul(_ViewProjection, float4(world, 1.0));
    output.normal = DisplaceNormal(v, _Time);
    output.uv = input.uv;
    output.color = inst.colorExtrude.rgb;
    output.objectPosition = input.position;
    output.worldPosition = world;
    output.id = instanceId;
    return output;
}

// The viewport shows raw values, so encode here. The engines do this step themselves.
float3 LinearToSrgb(float3 c)
{
    c = saturate(c);
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

#ifdef SHADY_LIT // set when LitSurface is defined

// Stands in for the engine's lighting: one sun and an even sky, without shadows or reflections.
float3 PreviewLight(ShadyMaterial m, float3 view)
{
    float3 normal = normalize(m.normal);
    float3 light = normalize(float3(0.4, 0.8, 0.5));
    float3 middle = normalize(light + view);
    float nl = saturate(dot(normal, light));
    float nv = saturate(dot(normal, view)) + 0.0001;
    float nh = saturate(dot(normal, middle));
    float a = max(m.roughness * m.roughness, 0.002);
    float3 diffuse = m.color * (1.0 - m.metallic);
    float3 mirror = lerp(float3(0.04, 0.04, 0.04), m.color, m.metallic);
    float3 fresnel = mirror + (1.0 - mirror) * pow(1.0 - saturate(dot(view, middle)), 5.0);
    float spread = nh * nh * (a * a - 1.0) + 1.0;
    float highlight = a * a / (spread * spread) * 0.5 / lerp(2.0 * nl * nv, nl + nv, a); // GGX
    return m.emission + (diffuse + highlight * fresnel) * nl + (diffuse + mirror) * (0.25 + 0.1 * normal.y);
}

#endif

[shader("fragment")]
float4 fragmentMain(Varyings input, bool front : SV_IsFrontFace) : SV_Target
{
    ShadySurface s;
    s.objectPosition = input.objectPosition;
    s.position = input.worldPosition;
    s.normal = input.normal;
    s.view = normalize(_CameraPosition - input.worldPosition);
    s.uv = input.uv;
    s.albedo = input.color * _BaseColor.rgb * SampleMain(input.uv).rgb;
    s.id = input.id;
#ifdef SHADY_LIT
    if (!front) s.normal = -s.normal;
    ShadyMaterial m = LitSurface(s, _Time);
    float4 color = float4(PreviewLight(m, s.view), m.alpha);
#else
    float4 color = ShadeFragment(s, _Time);
#endif
#ifdef SHADY_POST
    return color; // postMain does the encoding
#else
    return float4(LinearToSrgb(color.rgb), color.a);
#endif
}

#ifdef SHADY_POST // set when PostProcess is defined

struct ScreenVaryings
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

[shader("vertex")]
ScreenVaryings postVertexMain(uint id : SV_VertexID) // one triangle that covers the screen
{
    ScreenVaryings output;
    output.uv = float2(float((id << 1) & 2), float(id & 2));
    output.position = float4(output.uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return output;
}

[shader("fragment")]
float4 postMain(ScreenVaryings input) : SV_Target
{
    return float4(LinearToSrgb(PostProcess(input.uv, 1.0 / _ViewportSize, _Time)), 1.0);
}

#endif
#endif
