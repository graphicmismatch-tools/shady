// Kuwahara filter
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

float RandomOf(uint id, uint salt)  // 0 to 1, the same in every stage
{
    uint h = (id + salt * 65537u) * 747796405u + 1403630843u;
    h = ((h >> ((h >> 28u) + 4u)) ^ h) * 277803737u;
    h = (h >> 22u) ^ h;
    return float(h >> 8u) / 16777216.0;
}

float2 RootOf(uint id, uint count)
{
    float n = ceil(sqrt(float(count)) - 0.001);
    float row = floor((float(id) + 0.5) / n);
    float2 cell = float2(float(id) - row * n, row);
    return ((cell + float2(RandomOf(id, 1u), RandomOf(id, 2u))) / n - 0.5) * _Size;
}

float3 BladeAt(float3 position, float bend)
{
    float t = position.y + 0.5;
    float width = _Width * (1.0 - t * t) + 0.004;
    return float3(position.x * width, t - 0.35 * bend * bend * t * t, bend * t * t);
}

float GustAt(float2 p, float time)
{
    float big = NoiseAt3(float3(p.x * 0.9 - time * 0.9, time * 0.2, p.y * 0.9));
    float small = NoiseAt3(float3(p.x * 2.7 - time * 1.8, 3.0, p.y * 2.7));
    return big * 0.75 + small * 0.25;
}

bool IsFlower(uint id)
{
    return id != 0u && RandomOf(id, 8u) < _Flowers;
}

ShadyInstance ComputeInstance(ShadyCompute c, ShadyInstance previous)
{
    float2 root = RootOf(c.id, c.count);
    float patch_ = NoiseAt3(float3(root.x * 1.2, 0.0, root.y * 1.2));  // lush and dry places
    ShadyInstance result = previous;
    result.positionScale = float4(root.x, 0.0, root.y, (0.16 + 0.22 * patch_) * (0.7 + 0.6 * RandomOf(c.id, 3u)));
    float3 color = lerp(float3(0.3, 0.42, 0.06), float3(0.12, 0.34, 0.05), patch_);
    color = lerp(color, float3(0.55, 0.5, 0.15), step(0.9, RandomOf(c.id, 4u)));
    result.colorExtrude = float4(color * (0.8 + 0.4 * RandomOf(c.id, 5u)), 0.25 + 0.5 * RandomOf(c.id, 6u));
    if (c.id == 0u)                                                                // the ground
    {
        result.positionScale = float4(0.0, 0.0, 0.0, _Size);
        result.colorExtrude = float4(0.05, 0.1, 0.02, 0.0);
    }
    return result;
}

float3 DisplaceVertex(ShadyVertex v, float time)
{
    if (v.id == 0u)
        return float3(v.position.x, 0.0, -v.position.y);
    float t = v.position.y + 0.5;
    float3 p = BladeAt(v.position, v.extrude);
    if (IsFlower(v.id))
        p = float3(v.position.x * 0.4, t * 1.15, 0.1 * t * t);
    // towards us
    float a = IsFlower(v.id) ? RandomOf(v.id, 7u) * 1.2 + 0.2 : RandomOf(v.id, 7u) * 6.2832;
    p = float3(p.x * cos(a) + p.z * sin(a), p.y, p.z * cos(a) - p.x * sin(a));
    float2 root = RootOf(v.id, uint(_Blades));
    float push = (GustAt(root, time) - 0.25) * 1.6 * _Wind;
    push += 0.06 * _Wind * sin(time * 9.0 + float(v.id));
    p.x += push * t * t;
    p.y -= 0.3 * push * push * t * t;
    return p;
}

float3 DisplaceNormal(ShadyVertex v, float time)
{
    float a = RandomOf(v.id, 7u) * 6.2832;
    return v.id == 0u ? float3(0.0, 1.0, 0.0) : float3(-sin(a), 0.4, cos(a));
}

float4 ShadeFragment(ShadySurface s, float time)
{
    float t = s.id == 0u ? 0.0 : 1.0 - s.uv.y;
    float3 paint = s.albedo;
    if (IsFlower(s.id))
    {
        // from the center of the flower
        float2 q = float2((s.uv.x - 0.5) * 0.4, (t - 0.84) * 1.15);
        float r = length(q);
        float x = q.x / max(r, 0.0001);  // cosine of the angle
        float petals = 0.115 + 0.055 * (32.0 * pow(x, 6.0) - 48.0 * pow(x, 4.0) + 18.0 * x * x - 1.0);
        bool stem = abs(q.x) < 0.007 && q.y < 0.0;
        if (r > petals && !stem)
            discard;
        if (r < petals)
        {
            float kind = RandomOf(s.id, 9u);
            float3 petal = kind < 0.4 ? float3(0.9, 0.05, 0.03) : (kind < 0.75 ? float3(0.85, 0.85, 0.95) : float3(0.4, 0.15, 0.8));
            paint = lerp(petal * 0.45, petal, smoothstep(0.02, 0.13, r));
            if (r < 0.035)
                paint = float3(0.95, 0.65, 0.05);
        }
        else
            paint = float3(0.12, 0.3, 0.05);
    }
    float3 sun = normalize(float3(-0.5, 0.55, -0.6));
    float3 normal = normalize(s.normal);
    if (dot(normal, s.view) < 0.0)
        normal = -normal;
    normal = normalize(lerp(normal, float3(0.0, 1.0, 0.0), 0.6));
    float direct = saturate(dot(normal, sun));
    float through = pow(saturate(dot(-s.view, sun) * 0.5 + 0.5), 3.0) * t;
    float3 light = float3(1.3, 1.15, 0.8) * direct + float3(0.3, 0.4, 0.55);
    float3 color = paint * light * lerp(0.15, 1.0, t * t * 0.7 + t * 0.3);
    color += paint * float3(1.5, 1.4, 0.4) * through * 1.1;
    float away = -dot(s.position.xz, normalize(s.view.xz)) / _Size;  // behind the middle
    return float4(lerp(color, float3(0.214, 0.42, 0.69), smoothstep(0.15, 0.5, away) * 0.85), 1.0);
}

float3 PostProcess(float2 uv, float2 texel, float time)
{
    float3 best = float3(0.0, 0.0, 0.0);
    float calmest = 1000.0;
    for (int side = 0; side < 4; side++)
    {
        float2 corner = float2(side == 0 || side == 2 ? -1.0 : 1.0, side < 2 ? -1.0 : 1.0);
        float3 sum = float3(0.0, 0.0, 0.0);
        float3 squares = float3(0.0, 0.0, 0.0);
        for (int y = 0; y <= 4; y++)
        {
            for (int x = 0; x <= 4; x++)
            {
                float3 color = SceneColor(uv + corner * float2(float(x), float(y)) * texel);
                sum += color;
                squares += color * color;
            }
        }
        float3 mean = sum / 25.0;
        float3 variance = abs(squares / 25.0 - mean * mean);
        float restless = variance.r + variance.g + variance.b;
        if (restless < calmest)
        {
            calmest = restless;
            best = mean;
        }
    }
    return best;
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
    float _Width; // @param 0.07 range(0.01, 0.3)
    float _Size;  // @param 5.0 range(1, 12)
    float _Wind;   // @param 0.5 range(0, 1.5)
    float _Blades; // @param 15000
    float _Flowers; // @param 0.035 range(0, 0.3)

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
