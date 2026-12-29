// An infinite temple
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

float BoxDistance(float3 p, float3 size, float round_)
{
    float3 q = abs(p) - size + round_;
    return length(max(q, 0.0)) + min(max(q.x, max(q.y, q.z)), 0.0) - round_;
}

float WorldDistance(float3 p, float time)
{
    float3 q = p;
    q.xz -= 2.0 * floor(p.xz / 2.0 + 0.5);  // a column every 2 units
    float2 ring = q.xz / max(length(q.xz), 0.0001);
    float x2 = ring.x * ring.x;
    // cos of 6 times the angle
    float flutes = 32.0 * x2 * x2 * x2 - 48.0 * x2 * x2 + 18.0 * x2 - 1.0;
    flutes = 2.0 * flutes * flutes - 1.0;  // cos of 12 times the angle
    float column = length(q.xz) - 0.2 + 0.02 * q.y - 0.012 * flutes;
    float d = max(column, q.y - 2.0);
    d = min(d, BoxDistance(q - float3(0.0, 0.08, 0.0), float3(0.32, 0.08, 0.32), 0.03));
    d = min(d, BoxDistance(q - float3(0.0, 2.0, 0.0), float3(0.3, 0.1, 0.3), 0.04));

    // 0 to 2, centered between columns
    float3 half_ = p - float3(2.0, 0.0, 2.0) * floor(p / 2.0);
    float vault = 3.0 - p.y;
    float archX = length(float2(half_.x - 1.0, max(p.y - 2.1, 0.0))) - 0.8;
    float archZ = length(float2(half_.z - 1.0, max(p.y - 2.1, 0.0))) - 0.8;
    float stone = max(2.1 - p.y, max(-archX, -archZ));
    d = min(d, max(stone, -vault - 0.4));
    return min(min(d, p.y), vault + 0.4) * 0.8;
}

float March(float3 eye, float3 ray, float time)  // how far until we hit something
{
    float t = 0.0;
    for (int i = 0; i < 100; i++)
    {
        float d = WorldDistance(eye + ray * t, time);
        if (d < 0.0005 * t || t > 40.0)
            break;
        t += d;
    }
    return t;
}

float3 RayAt(float2 p, float3 eye, float3 target)
{
    float3 forward = normalize(target - eye);
    float3 right = normalize(cross(forward, float3(0.0, 1.0, 0.0)));
    float3 up = cross(right, forward);
    return normalize(forward * 2.0 + right * p.x + up * p.y);
}

float3 NormalAt(float3 p, float time)
{
    float2 e = float2(0.0008, 0.0);
    return normalize(float3(WorldDistance(p + e.xyy, time) - WorldDistance(p - e.xyy, time),
                            WorldDistance(p + e.yxy, time) - WorldDistance(p - e.yxy, time),
                            WorldDistance(p + e.yyx, time) - WorldDistance(p - e.yyx, time)));
}

float3 SkyAt(float3 ray)
{
    return lerp(float3(0.75, 0.8, 0.85), float3(0.2, 0.4, 0.7), pow(saturate(ray.y), 0.6));
}

float ShadowAt(float3 p, float3 sun, float time)  // 0 in shadow, 1 in the light
{
    float light = 1.0;
    float t = 0.02;
    for (int i = 0; i < 50; i++)
    {
        float d = WorldDistance(p + sun * t, time);
        light = min(light, 12.0 * d / t);  // 12: how small the sun is
        t += clamp(d, 0.01, 0.25);
        if (light < 0.005 || t > 8.0)
            break;
    }
    light = saturate(light);
    return light * light * (3.0 - 2.0 * light);
}

float OpenAt(float3 p, float3 normal, float time)  // 1 in the open, less in corners
{
    float blocked = 0.0;
    float weight = 1.0;
    for (int i = 1; i <= 5; i++)
    {
        float way = 0.05 * float(i);
        blocked += (way - WorldDistance(p + normal * way, time)) * weight;
        weight *= 0.75;
    }
    return saturate(1.0 - 1.8 * blocked);
}

float3 PaintAt(float3 p, float time)
{
    float2 tile = floor(p.xz);
    float dark = frac((tile.x + tile.y) * 0.5) * 2.0;
    float3 marble = float3(0.62, 0.55, 0.45);
    return p.y < 0.02 ? lerp(marble * 0.4, marble, dark) : marble;
}

float3 LightScene(float3 eye, float3 ray, float time)
{
    float t = March(eye, ray, time);
    float3 p = eye + ray * t;
    float3 normal = NormalAt(p, time);
    float open_ = OpenAt(p, normal, time);
    float3 lamp = eye + float3(-0.6, 0.6, -4.5);  // a lamp that flies ahead
    float3 way = lamp - p;
    float d2 = dot(way, way);
    float direct = saturate(dot(normal, way / sqrt(d2)));
    float3 color = PaintAt(p, time) * (float3(1.0, 0.6, 0.3) * direct * 6.0 / (d2 + 1.0) + float3(0.1, 0.14, 0.22) * open_);
    float3 far = float3(0.05, 0.07, 0.12);
    color = lerp(far, color, exp(-t * 0.11));
    float miss = length(cross(lamp - eye, ray));  // how closely the ray passes the lamp
    if (length(lamp - eye) < t)
        color += float3(1.0, 0.6, 0.3) * 0.02 / (miss * miss + 0.01);
    return color;
}

float SmoothMin(float a, float b, float k)
{
    float h = max(k - abs(a - b), 0.0) / k;
    return min(a, b) - h * h * k * 0.25;
}

// Compute stage: where an instance is, its size, its tint, and how far it extrudes.
ShadyInstance ComputeInstance(ShadyCompute c, ShadyInstance previous)
{
    ShadyInstance result = previous;
    result.positionScale = float4(0.0, 0.0, 0.0, 1.0);
    result.colorExtrude = float4(1.0, 1.0, 1.0, 0.0);
    return result;
}

// Vertex stage: moves vertices, in object space.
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
    float3 eye = float3(1.0 + 0.2 * sin(time * 0.5), 1.2, -time);
    float3 ray = RayAt(Centered(s.uv), eye, eye + float3(0.12, 0.03, -1.0));
    return float4(LightScene(eye, ray, time), 1.0);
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
