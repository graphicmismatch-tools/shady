# Slang quick reference

Slang is close to HLSL: most HLSL code compiles unchanged. This page covers what you need day to day.
The full official guide is in the list on the left, under *Official Slang docs*, when Shady finds it
next to `slangc`.

## Types

| Kind | Examples |
|------|----------|
| Scalars | `bool`, `int`, `uint`, `float`, `half`, `double` |
| Vectors | `float2`, `float3`, `float4`, `int3`, `bool2` |
| Matrices | `float3x3`, `float4x4` (rows x columns) |
| Arrays | `float a[4];` |
| Buffers | `StructuredBuffer<T>`, `RWStructuredBuffer<T>`, `ByteAddressBuffer` |
| Textures | `Texture2D`, `SamplerState`, `Sampler2D` (both in one) |

```slang
float3 c = float3(1.0, 0.5, 0.0);
float3 grey = float3(0.5);  // one value for all components
float2 swizzled = c.zy;
c.xy *= 2.0;
var inferred = c * 2.0;     // type inferred, can change
let fixedValue = c.x;       // type inferred, cannot change
```

## Semantics

| Semantic | Stage | Meaning |
|----------|-------|---------|
| `SV_Position` | vertex out, fragment in | Clip position; pixel position in the fragment stage |
| `SV_InstanceID` | vertex in | Instance index |
| `SV_VertexID` | vertex in | Vertex index |
| `SV_Target` | fragment out | Output color |
| `SV_IsFrontFace` | fragment in | True on front faces |
| `SV_DispatchThreadID` | compute in | Global thread index |
| `SV_GroupThreadID` | compute in | Index inside the group |
| `TEXCOORD0`... | vertex out, fragment in | Your own interpolated values |

Add `nointerpolation` before a field to pass it without interpolation; integers need it.

## Common functions

| Group | Functions |
|-------|-----------|
| Range | `saturate`, `clamp`, `min`, `max`, `lerp`, `step`, `smoothstep` |
| Rounding | `floor`, `ceil`, `round`, `frac`, `fmod`, `sign`, `abs` |
| Power | `pow`, `sqrt`, `rsqrt`, `exp`, `exp2`, `log`, `log2` |
| Angles | `sin`, `cos`, `tan`, `atan2`, `radians`, `degrees` |
| Vectors | `dot`, `cross`, `length`, `distance`, `normalize`, `reflect`, `refract` |
| Matrices | `mul`, `transpose`, `determinant` |
| Fragment only | `ddx`, `ddy`, `fwidth`, `discard` |
| Conditions | `any`, `all`, `select(condition, a, b)` |

`pow` with a negative base is undefined, so use `pow(max(x, 0.0), y)`. For per-component choices on
vectors use `select`, not `?:`.

## Textures

```slang
float4 a = _MainTex.Sample(uv);            // fragment stage: picks the mip level
float4 b = _MainTex.SampleLevel(uv, 0.0);  // you pick it; also allowed inside branches
```

## Differences from GLSL

| GLSL | Slang |
|------|-------|
| `vec3`, `mat4` | `float3`, `float4x4` |
| `mix`, `fract` | `lerp`, `frac` |
| `mod(x, y)` | `x - y * floor(x / y)` |
| `m * v` | `mul(m, v)` |
| `texture(t, uv)` | `t.Sample(uv)` |
| `dFdx`, `dFdy` | `ddx`, `ddy` |
| `gl_InstanceID` | `SV_InstanceID` parameter |

In Slang, `m * v` on matrices multiplies component by component.

## Structs with methods

```slang
struct Wave
{
    float frequency;
    float amplitude;

    float at(float x) { return amplitude * sin(x * frequency); }
}

float useWave(float x)
{
    Wave wave = { 2.0, 0.5 };
    return wave.at(x);
}
```

Methods cannot change fields unless marked `[mutating]`.

## Interfaces and generics

Resolved at compile time, so they cost nothing at run time.

```slang
interface IShape
{
    float distance(float3 p);
}

struct Ball : IShape
{
    float radius;
    float distance(float3 p) { return length(p) - radius; }
}

float3 estimateNormal<T : IShape>(T shape, float3 p)
{
    float e = 0.001;
    float d = shape.distance(p);
    return normalize(float3(
        shape.distance(p + float3(e, 0.0, 0.0)) - d,
        shape.distance(p + float3(0.0, e, 0.0)) - d,
        shape.distance(p + float3(0.0, 0.0, e)) - d));
}
```

## Modules

Put shared code in `noise.slang` next to your shader, mark what others may use as `public`, and write
`import noise;`. Unlike `#include`, a module does not see the macros of the file importing it.

## Automatic derivatives

```slang
[Differentiable]
float curve(float x) { return x * x * x; }

float slope(float x)
{
    return fwd_diff(curve)(diffPair(x, 1.0)).d;
}
```

## Compute

```slang
[shader("compute")]
[numthreads(64, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= _InstanceCount) return;
    _InstancesOut[id.x].positionScale = float4(float(id.x) * _InstanceSpread, 0.0, 0.0, 1.0);
}
```

## Replacing a geometry shader

| Geometry shader use | Here |
|---------------------|------|
| Emit copies of a shape | More instances, placed by compute |
| Drop primitives | Set the instance scale to 0 |
| Push vertices or faces out | `DisplaceVertex` |
| Billboards | Quad mesh, turned to the camera in `vertexMain` |
