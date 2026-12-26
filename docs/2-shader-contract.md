# Shader contract

What Shady expects from a shader, and what it provides. `shaders/default.slang` follows all of it, so
the easiest start is a copy of that file.

## Entry points

The names are fixed.

| Function | Attribute | Required |
|----------|-----------|----------|
| `vertexMain` | `[shader("vertex")]` | yes |
| `fragmentMain` | `[shader("fragment")]` | yes |
| `computeMain` | `[shader("compute")]` | no |

`computeMain` is dispatched as `(ceil(count / X), 1, 1)`, where X is the first `numthreads` value.
Write `numthreads` with plain numbers, because Shady reads it from the source. The last group can
run past the end, so check `id.x < _InstanceCount` before writing.

## Resources

| Resource | Stages | Contents |
|----------|--------|----------|
| `Params` cbuffer | all | The uniform controls |
| `_InstancesOut` | compute | Writable instance buffer |
| `_Instances` | vertex | The same buffer, read-only |
| `_MainTex` | fragment | Texture and sampler: linear filtering, repeat, mipmaps |

Nothing else is bound. On Vulkan, using another resource is reported as a compile error. Resource
names are yours to change; the bindings are not. So copy the declarations as they are.

## Params

Shady fills these members, matched by name. The order does not matter, and you can leave out any you do
not use:

```slang
float4x4 _ViewProjection; // use as mul(_ViewProjection, float4(world, 1.0))
float4 _BaseColor;        // linear
float _Time;
float _Scale;
float _InstanceSpread;
float _ExtrudeAmount;
uint _InstanceCount;
```

## Your own parameters

Every other member of `Params` becomes a control. The types can be `float`, `float2`, `float3`, `float4`,
`int`, `uint` and `bool`. Other types compile, but stay zero and give a warning.

A `// @param` comment on the same line is optional and sets, in this order:

| Part | Example | Meaning |
|------|---------|---------|
| Default | `0.5`, `1, 0.5, 0`, `true` | One number fills every component. Without it: 0 |
| `range(low, high)` | `range(0, 1)` | Shows a slider |
| `color` | `color` | Shows a color picker, for `float3` and `float4`. Picked as sRGB, linear in the shader |

The parameters are globals. Use them by name anywhere, also in the portable section: the exports declare
them for each engine. If you rename one, it starts again from its default. All of `Params` together can
be at most 4096 bytes.

## Instance layout

Two `float4`, 32 bytes: `positionScale` and `colorExtrude`. With no compute stage, or with *Compute
pass* off, Shady writes a grid with scale 1, white color and the current `_ExtrudeAmount`.

## Vertex input

| Semantic | Type | Contents |
|----------|------|----------|
| `TEXCOORD0` | float3 | Position |
| `TEXCOORD1` | float3 | Normal |
| `TEXCOORD2` | float2 | UV |
| `SV_InstanceID` | uint | Instance index |

Positions use `TEXCOORD0` rather than `POSITION` because SDL_GPU's D3D12 backend requires it.

## The SHADY_ macros

SDL_GPU wants different binding slots for each stage and each graphics API. Shady compiles every
stage separately and passes the right slots as macros:

| Macro | Use |
|-------|-----|
| `SHADY_PARAMS_SET`, `SHADY_PARAMS_SPACE` | Slot of the `Params` cbuffer |
| `SHADY_INSTANCES_IN` | Register of `_Instances` |
| `SHADY_INSTANCES_OUT` | Register of `_InstancesOut` |
| `SHADY_STAGE_VERTEX`, `SHADY_STAGE_FRAGMENT`, `SHADY_STAGE_COMPUTE` | Defined while compiling that stage |

Shady's own editor knows these macros. Other editors will report them as undefined.

## Includes and modules

`#include` and `import` look in the folder of the open file, then in Shady's `shaders` folder. Only
the open file is watched for changes; press `Ctrl+R` after editing an included one.

## Colors and coordinates

- Colors are linear. `fragmentMain` converts to sRGB at the very end, because the viewport shows raw
  values.
- World space is right-handed with Y up. Clip depth goes from 0 (near) to 1 (far).
- Back faces are drawn. There is no blending, so alpha has no visible effect.
