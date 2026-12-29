// The snow globe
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

float SmoothMin(float a, float b, float k)
{
    float h = max(k - abs(a - b), 0.0) / k;
    return min(a, b) - h * h * k * 0.25;
}

float ConeDistance(float3 p, float radius, float height)  // tip at the top, foot at y = 0
{
    float2 q = float2(length(p.xz), p.y);
    float2 slope = normalize(float2(height, radius));
    return max(dot(q - float2(0.0, height), slope), -q.y);
}

float TreeDistance(float3 p, float size)
{
    p /= size;
    float d = ConeDistance(p - float3(0.0, 0.08, 0.0), 0.15, 0.2);
    d = min(d, ConeDistance(p - float3(0.0, 0.18, 0.0), 0.12, 0.17));
    d = min(d, ConeDistance(p - float3(0.0, 0.27, 0.0), 0.085, 0.14));
    return min(d, max(length(p.xz) - 0.022, abs(p.y - 0.04) - 0.06)) * size;
}

float GroundDistance(float3 p)
{
    return SmoothMin(length(p - float3(0.0, -1.42, 0.0)) - 1.2, length(p - float3(-0.2, -0.5, -0.16)) - 0.28, 0.12);
}

float WoodDistance(float3 p)
{
    float d = TreeDistance(p - float3(-0.21, -0.23, -0.12), 1.0);
    d = min(d, TreeDistance(p - float3(0.2, -0.26, -0.14), 0.75));
    d = min(d, TreeDistance(p - float3(0.02, -0.25, -0.27), 0.9));
    return min(d, TreeDistance(p - float3(-0.33, -0.27, 0.1), 0.5));
}

float SnowmanDistance(float3 p)
{
    float3 q = p - float3(0.08, -0.2, 0.12);
    float d = length(q) - 0.085;
    d = SmoothMin(d, length(q - float3(0.0, 0.105, 0.0)) - 0.062, 0.02);
    return SmoothMin(d, length(q - float3(0.0, 0.185, 0.0)) - 0.045, 0.015);
}

float DarkDistance(float3 p)  // hat, eyes and buttons
{
    float3 q = p - float3(0.08, -0.2, 0.12);
    float hat = max(length(q.xz) - 0.03, abs(q.y - 0.245) - 0.028);
    hat = min(hat, max(length(q.xz) - 0.05, abs(q.y - 0.218) - 0.005));
    float eyes = length(float3(abs(q.x) - 0.016, q.y - 0.195, q.z - 0.041)) - 0.007;
    float buttons = min(length(q - float3(0.0, 0.12, 0.062)) - 0.008, length(q - float3(0.0, 0.09, 0.06)) - 0.008);
    return min(hat, min(eyes, buttons));
}

float NoseDistance(float3 p)
{
    float3 q = p - float3(0.08, -0.018, 0.16);
    return ConeDistance(float3(q.x, q.z, q.y), 0.01, 0.05);
}

float GlobeDistance(float3 p)
{
    return min(min(GroundDistance(p), WoodDistance(p)), min(SnowmanDistance(p), min(DarkDistance(p), NoseDistance(p))));
}

float FlakesAt(float3 p, float3 ray, float time)
{
    float sum = 0.0;
    for (int i = 0; i < 7; i++)
    {
        float n = float(i);
        float3 q = p + ray * (0.06 + n * 0.09);  // seven sheets, one behind the other
        if (dot(q, q) > 0.235)
            break;
        float2 g = float2(dot(q, normalize(cross(ray, float3(0.0, 1.0, 0.0)))), q.y) * 13.0;
        g += float2(sin(time * 0.7 + n) * 0.4, time * (0.8 + 0.1 * n) + n * 3.7);
        float2 cell = floor(g);
        float2 place = 0.25 + 0.5 * frac(sin(float2(dot(cell, float2(127.1, 311.7)), dot(cell, float2(269.5, 183.3))) + n) * 43758.5453);
        sum += smoothstep(0.15, 0.05, length(frac(g) - place)) * step(0.45, frac(place.x * 57.0));
    }
    return saturate(sum);
}

ShadyInstance ComputeInstance(ShadyCompute c, ShadyInstance previous)
{
    ShadyInstance result = previous;
    result.positionScale = float4(0.0, c.id == 0u ? 0.1 : -0.42, 0.0, 1.0);
    result.colorExtrude = float4(1.0, 1.0, 1.0, 0.0);
    return result;
}

float3 DisplaceVertex(ShadyVertex v, float time)
{
    if (v.id == 0u)
        return v.position;
    float3 p = v.position * 2.0;  // the base: a ball pressed into a cylinder
    float r = max(length(p.xz), 0.0001);
    float y = clamp(p.y * 1.6, -1.0, 1.0);
    float radius = min(r * 1.6, 1.0) * lerp(0.46, 0.38, y * 0.5 + 0.5);
    return float3(p.x / r * radius, y * 0.12, p.z / r * radius);
}

float3 DisplaceNormal(ShadyVertex v, float time)
{
    float3 p = v.position * 2.0;
    if (v.id == 0u)
        return v.normal;
    return abs(p.y) > 0.78 ? float3(0.0, p.y > 0.0 ? 1.0 : -1.0, 0.0) : normalize(float3(p.x, 0.12, p.z));
}

float4 ShadeFragment(ShadySurface s, float time)
{
    float3 normal = normalize(s.normal);
    float3 sun = normalize(float3(-0.45, 0.75, 0.5));
    if (s.id == 1u)                                                           // the wooden base
    {
        float rings = 0.8 + 0.2 * sin(s.objectPosition.y * 90.0 + 2.0 * sin(s.uv.x * 40.0));
        float3 wood = float3(0.24, 0.085, 0.03) * rings;
        float gold = step(abs(s.position.y + 0.4), 0.022) * step(normal.y, 0.9);
        wood = lerp(wood, float3(0.8, 0.5, 0.15), gold);
        float shine = pow(saturate(dot(normal, normalize(sun + s.view))), 40.0);
        return float4(wood * (saturate(dot(normal, sun)) + 0.2) + shine * 0.35, 1.0);
    }
    float3 p = s.objectPosition;
    float3 ray = normalize(refract(-s.view, normal, 0.92));
    // evening sky
    float3 color = lerp(float3(0.1, 0.16, 0.33), float3(0.35, 0.42, 0.6), saturate(0.5 - ray.y * 1.5 - p.y * 0.5));
    float t = 0.0;
    float3 q = p;
    for (int i = 0; i < 90; i++)
    {
        q = p + ray * t;
        float d = GlobeDistance(q);
        if (d < 0.0008)
        {
            float2 e = float2(0.0008, 0.0);
            float3 n = normalize(float3(GlobeDistance(q + e.xyy), GlobeDistance(q + e.yxy), GlobeDistance(q + e.yyx)) - d);
            float light = 1.0;
            float w = 0.012;
            for (int j = 0; j < 24; j++)                                      // soft shadow
            {
                float room = GlobeDistance(q + n * 0.003 + sun * w);
                light = min(light, 9.0 * room / w);
                w += clamp(room, 0.008, 0.06);
            }
            float direct = saturate(dot(n, sun)) * saturate(light);
            float3 paint = float3(0.85, 0.89, 0.97);
            if (WoodDistance(q) < 0.0015)
                paint = lerp(float3(0.02, 0.1, 0.05), paint, smoothstep(0.42, 0.62, n.y + 0.2 * sin(q.x * 90.0) * sin(q.z * 80.0)));
            if (DarkDistance(q) < 0.0015)
                paint = float3(0.015, 0.015, 0.02);
            if (NoseDistance(q) < 0.0015)
                paint = float3(1.0, 0.3, 0.02);
            color = paint * (float3(1.15, 0.95, 0.75) * direct + float3(0.2, 0.27, 0.45) * (0.6 + 0.4 * n.y));
            break;
        }
        t += d * 0.9;
        if (dot(q, q) > 0.26)
            break;
    }
    color = lerp(color, float3(0.95, 0.97, 1.0), FlakesAt(p, ray, time) * 0.85);

    float fresnel = 0.03 + 0.97 * pow(1.0 - saturate(dot(normal, s.view)), 4.0);
    float3 mirror = reflect(-s.view, normal);
    float window = smoothstep(0.93, 0.945, dot(mirror, sun)) * 0.8 + smoothstep(0.975, 0.98, dot(mirror, normalize(float3(0.7, 0.3, 0.6)))) * 0.25;
    color = lerp(color, lerp(float3(0.12, 0.13, 0.2), float3(0.6, 0.7, 0.9), mirror.y * 0.5 + 0.5), fresnel) + window;
    return float4(color, 1.0);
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
