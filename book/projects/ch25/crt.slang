// CRT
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

float HashOf3(float3 p)
{
    float3 q = frac(p * float3(0.3183, 0.3679, 0.4142) + float3(0.11, 0.37, 0.71)) * 17.0;
    return frac(q.x * q.y * q.z * (q.x + q.y + q.z));
}

float NoiseAt3(float3 p)
{
    float3 cell = floor(p);
    float3 f = p - cell;
    f = f * f * (3.0 - 2.0 * f);
    float2 o = float2(0.0, 1.0);
    float front = lerp(lerp(HashOf3(cell), HashOf3(cell + o.yxx), f.x), lerp(HashOf3(cell + o.xyx), HashOf3(cell + o.yyx), f.x), f.y);
    float back = lerp(lerp(HashOf3(cell + o.xxy), HashOf3(cell + o.yxy), f.x), lerp(HashOf3(cell + o.xyy), HashOf3(cell + o.yyy), f.x), f.y);
    return lerp(front, back, f.z);
}

float LayeredNoise3(float3 p)
{
    float sum = 0.0;
    float height = 0.5;
    for (int i = 0; i < 5; i++)
    {
        sum += height * NoiseAt3(p);
        p = float3(p.x * 1.6 - p.y * 1.2, p.x * 1.2 + p.y * 1.6, p.z * 1.7) + 3.7;
        height *= 0.5;
    }
    return sum;
}

float LandAt(float3 p)
{
    float bend = LayeredNoise3(p * 3.0 + 5.0);
    return LayeredNoise3(p * 3.2 + bend * 1.6);                         // domain warping
}

float3 GroundColor(float3 p, float land)                                // p has length 1
{
    float above = land - _SeaLevel;
    if (above < 0.0)
        return lerp(float3(0.02, 0.2, 0.3), float3(0.005, 0.03, 0.12), smoothstep(0.0, 0.08, -above));
    float climate = abs(p.y) + (LayeredNoise3(p * 6.0) - 0.5) * 0.5;     // 0 hot, 1 cold
    float3 color = lerp(float3(0.5, 0.33, 0.14), float3(0.06, 0.16, 0.03), smoothstep(0.1, 0.35, climate));
    color = lerp(color, float3(0.22, 0.2, 0.12), smoothstep(0.45, 0.65, climate));
    return lerp(color, float3(0.25, 0.2, 0.16), smoothstep(0.08, 0.16, above));
}

float CloudsAt(float3 p, float time)
{
    float a = time * 0.02;
    float3 q = float3(p.x * cos(a) - p.z * sin(a), p.y * 1.8, p.x * sin(a) + p.z * cos(a));
    float bend = LayeredNoise3(q * 2.5 + 3.0);
    return smoothstep(1.02 - _Clouds, 1.3 - _Clouds, LayeredNoise3(q * 4.0 + bend * 2.2) + 0.12);
}

ShadyInstance ComputeInstance(ShadyCompute c, ShadyInstance previous)
{
    ShadyInstance result = previous;
    result.positionScale = float4(0.0, 0.0, 0.0, c.id == 0u ? 1.0 : 1.12);
    result.colorExtrude = float4(1.0, 1.0, 1.0, 0.0);
    return result;
}

float3 DisplaceVertex(ShadyVertex v, float time)
{
    return v.position;
}

float3 DisplaceNormal(ShadyVertex v, float time)
{
    return v.normal;
}

float4 ShadeFragment(ShadySurface s, float time)
{
    float3 normal = normalize(s.normal);
    float3 sun = normalize(float3(-0.3, 0.35, 0.8));
    float facing = saturate(dot(normal, s.view));
    float day = dot(normal, sun);

    if (s.id == 1u)  // the air around the planet
    {
        float height = 0.56 * sqrt(1.0 - facing * facing) - 0.496;
        if (height < 0.0)
            discard;
        float glow = exp(-height * 70.0) * smoothstep(-0.35, 0.4, day);
        return float4(float3(0.35, 0.6, 1.0), glow * 0.9);
    }

    float3 p = normalize(s.objectPosition);
    float land = LandAt(p);
    float3 color = GroundColor(p, land);
    float ice = smoothstep(0.8, 0.86, abs(p.y) + (LayeredNoise3(p * 5.0) - 0.5) * 0.25);
    color = lerp(color, float3(0.85, 0.9, 0.95), ice);
    float sea = land < _SeaLevel ? 1.0 - ice : 0.0;

    float clouds = CloudsAt(p, time);
    float shadow = CloudsAt(normalize(p + sun * 0.02), time);
    float light = smoothstep(-0.05, 0.9, day) * 1.7;
    color *= light * (1.0 - 0.6 * shadow);
    color += sea * pow(saturate(dot(normal, normalize(sun + s.view))), 60.0) * float3(1.0, 0.85, 0.6) * 0.5 * (1.0 - clouds);
    color = lerp(color, float3(1.0, 1.0, 1.0) * light * 0.75, clouds * 0.9);

    float towns = smoothstep(0.55, 0.8, NoiseAt3(p * 45.0)) * smoothstep(0.45, 0.6, NoiseAt3(p * 9.0));
    color += float3(1.0, 0.65, 0.25) * towns * (1.0 - sea) * (1.0 - ice) * smoothstep(0.05, -0.15, day) * (1.0 - clouds) * 1.5;
    // air in front
    color += float3(0.25, 0.5, 1.0) * pow(1.0 - facing, 3.0) * smoothstep(-0.2, 0.5, day) * 0.7;
    return float4(color, 1.0);
}

float3 PostProcess(float2 uv, float2 texel, float time)
{
    float2 q = uv - 0.5;
    q *= 1.0 + _Curve * (dot(q, q) - 0.1);
    float2 glass = q + 0.5;
    float2 grid = float2(floor(_Lines * texel.y / texel.x + 0.5), _Lines);
    float2 cell = (floor(glass * grid) + 0.5) / grid;

    float fringe = 0.0025;
    float3 color;
    color.r = SceneColor(cell + float2(fringe, 0.0)).r;
    color.g = SceneColor(cell).g;
    color.b = SceneColor(cell - float2(fringe, 0.0)).b;

    float2 inside = frac(glass * grid);
    float beam = 0.35 + 0.85 * sin(inside.y * 3.1416);
    float3 stripe = 0.6 + 0.6 * cos((inside.x - float3(0.17, 0.5, 0.83)) * 6.2832);
    color *= beam * stripe * 1.7;
    color *= 0.95 + 0.05 * sin(uv.y * 8.0 - time * 5.0);
    float2 border = 0.5 - abs(q);
    color *= smoothstep(0.0, 0.012, min(border.x, border.y));
    return color * (1.0 - dot(q, q) * 0.8);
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
    float _SeaLevel; // @param 0.5 range(0.2, 0.8)
    float _Clouds; // @param 0.5 range(0, 1)
    float _Lines;  // @param 150.0 range(60, 400)
    float _Curve;  // @param 0.18 range(0, 0.5)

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
