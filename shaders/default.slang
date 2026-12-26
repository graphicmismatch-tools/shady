// Shady default shader: compute -> instance buffer -> vertex -> fragment.
//
// Everything between the @portable markers is copied verbatim into the Unity,
// Unreal and Godot exports, so keep it to the HLSL/GLSL common subset:
//   - no resources, semantics, casts like (float3)0, or mul()
//   - the only globals you can use are the parameters you add to Params
//   - write float literals as 1.0 and splats as float3(x, x, x)
//   - keep the struct and the three function signatures unchanged

// @portable-begin
struct ShadyInstance
{
    float4 positionScale; // xyz = position, w = uniform scale
    float4 colorExtrude;  // rgb = tint,     w = extrusion along the normal
};

// Compute stage: lay instances out on a grid with a travelling wave.
ShadyInstance ComputeInstance(uint id, uint count, float time, float spread, float extrude)
{
    float side = ceil(sqrt(float(count)));
    float row = floor(float(id) / side);
    float column = float(id) - row * side;
    float2 cell = float2(column, row) - 0.5 * (side - 1.0);
    float2 ground = cell * spread;

    float wave = 0.5 + 0.5 * sin(time * 2.0 - length(cell) * 0.6);
    float3 low = float3(0.15, 0.35, 0.95);
    float3 high = float3(1.0, 0.55, 0.2);

    ShadyInstance result;
    result.positionScale = float4(ground.x, wave * spread * 0.5, ground.y, 0.6 + 0.4 * wave);
    result.colorExtrude = float4(lerp(low, high, wave), extrude * wave);
    return result;
}

// Vertex stage: object-space displacement (this is what replaces geometry shaders).
float3 DisplaceVertex(float3 position, float3 normal, float extrude, float time)
{
    return position + normal * extrude;
}

// Fragment stage: normal is in world space; colors are linear.
// albedo already includes the instance tint, _BaseColor and _MainTex.
float4 ShadeFragment(float3 normal, float2 uv, float3 albedo, float time)
{
    float3 lightDirection = normalize(float3(0.4, 0.8, 0.5));
    float diffuse = saturate(dot(normalize(normal), lightDirection));
    return float4(albedo * lerp(_Ambient, 1.0, diffuse), 1.0);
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

    // Add your own here: each becomes a control in Shady and a property in the exports.
    // After @param: the default value, then optionally range(low, high) or color.
    float _Ambient; // @param 0.25 range(0, 1)
};

#ifdef SHADY_STAGE_COMPUTE

[[vk::binding(0, 1)]]
RWStructuredBuffer<ShadyInstance> _InstancesOut : register(SHADY_INSTANCES_OUT, space1);

[shader("compute")]
[numthreads(64, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x < _InstanceCount)
        _InstancesOut[id.x] = ComputeInstance(id.x, _InstanceCount, _Time, _InstanceSpread, _ExtrudeAmount);
}

#else

[[vk::binding(0, 0)]]
StructuredBuffer<ShadyInstance> _Instances : register(SHADY_INSTANCES_IN, space0);

// The one texture slot. White until you load an image. Fragment stage only.
[[vk::binding(0, 2)]]
Sampler2D _MainTex : register(t0, space2) : register(s0, space2);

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
};

[shader("vertex")]
Varyings vertexMain(VertexInput input, uint instanceId : SV_InstanceID)
{
    ShadyInstance inst = _Instances[instanceId];
    float3 local = DisplaceVertex(input.position, input.normal, inst.colorExtrude.w, _Time);
    float3 world = inst.positionScale.xyz + local * inst.positionScale.w * _Scale;

    Varyings output;
    output.position = mul(_ViewProjection, float4(world, 1.0));
    output.normal = input.normal;
    output.uv = input.uv;
    output.color = inst.colorExtrude.rgb;
    return output;
}

// The viewport shows raw values, so encode here. The engines do this step themselves.
float3 LinearToSrgb(float3 c)
{
    c = saturate(c);
    return select(c <= 0.0031308, c * 12.92, 1.055 * pow(c, 1.0 / 2.4) - 0.055);
}

[shader("fragment")]
float4 fragmentMain(Varyings input) : SV_Target
{
    float3 albedo = input.color * _BaseColor.rgb * _MainTex.Sample(input.uv).rgb;
    float4 color = ShadeFragment(input.normal, input.uv, albedo, _Time);
    return float4(LinearToSrgb(color.rgb), color.a);
}

#endif
