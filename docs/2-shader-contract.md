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
| `postVertexMain`, `postMain` | `[shader("vertex")]`, `[shader("fragment")]` | with `PostProcess` |

`computeMain` is dispatched as `(ceil(count / X), 1, 1)`, where X is the first `numthreads` value.
Write `numthreads` with plain numbers, because Shady reads it from the source. The last group can
run past the end, so check `id.x < _InstanceCount` before writing.

## Resources

| Resource | Stages | Contents |
|----------|--------|----------|
| `Params` cbuffer | all | The uniform controls |
| `_InstancesOut` | compute | Instance buffer. Before you write it, it holds the last frame's values |
| `_Instances` | vertex | The same buffer, read-only |
| `_Order` | vertex | Which instance to draw when. From far to near with *Blend: Alpha*, otherwise 0, 1, 2, ... |
| Slots 0 to 5 | all | Your textures: linear filtering, repeat, mipmaps |
| `_SceneColor`, `_SceneDepth` | post | The finished scene, in slots 6 and 7 |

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
uint _Frame;              // counts up from 0 since the last restart
float _DeltaTime;         // seconds since the last frame, 0 while paused
float3 _CameraPosition;
float2 _DepthParams;      // used by SceneDepth
float2 _ViewportSize;     // pixels
```

## Textures

```slang
SHADY_TEXTURE(Main, 0)
SHADY_TEXTURE(Noise, 1) // @param linear
```

The second line declares `_NoiseTex` in slot 1, a function `SampleNoise(uv)`, and a control to load the
image. Slots go from 0 to 5. Images are read as sRGB colors; `linear` turns that off, for normal maps,
masks and other data. The macro is defined in the default shader.

The functions work in every stage. `ComputeInstance`, `DisplaceVertex` and `DisplaceNormal` read the
full-size image, because only fragment shaders can pick a mip level.

## Engine lighting

`ShadeFragment` returns a finished color, so the engine's lights do not change it. Define `LitSurface` in the portable
section to describe the surface instead, and leave the light to the engine:

```slang
ShadyMaterial LitSurface(ShadySurface s, float time)
{
    ShadyMaterial m;
    m.color = s.albedo;
    m.emission = float3(0.0, 0.0, 0.0);
    m.normal = normalize(s.normal);
    m.metallic = 0.0;
    m.roughness = 0.5;
    m.alpha = 1.0;
    return m;
}
```

| Member | Meaning |
|--------|---------|
| `color` | Linear. The color of metal's reflections, or of anything else's surface |
| `emission` | Linear. Light the object gives off itself, added to the rest |
| `normal` | World space. Bend it for bumps |
| `metallic` | 0 or 1 |
| `roughness` | 0 is a mirror, 1 is matte |
| `alpha` | Counts when *Blend* is not *Opaque* |

Set all of them. `ShadeFragment` is not used then, and you can delete it. `s.normal` points towards the camera on back
faces too.

Shady shows the surface under one sun and an even sky, without shadows or reflections. This is a rough guide: the
engine's lights decide the final look. `SHADY_LIT` is defined while the function exists.

A shader made before version 0.5 also needs the `ShadyMaterial` struct in its portable section. For the preview, copy
`PreviewLight` and `fragmentMain` from the default shader too.

## Post-processing

Define this in the portable section, and Shady draws the scene to a texture first:

```slang
float3 PostProcess(float2 uv, float2 texel, float time)
{
    return SceneColor(uv);
}
```

`uv` goes from 0 to 1 with 0 at the top, and `texel` is the size of one pixel. `SceneColor(uv)` is
linear and can be brighter than 1. `SceneDepth(uv)` is the distance from the camera in world units,
measured along its view direction. See the [recipes](5-recipes.md#outlines).

`SHADY_POST` is defined while the function exists. `fragmentMain` then has to return linear color.

## State between frames

`ComputeInstance` gets the value it returned for the same instance in the last frame, as `previous`. Add
`float4` members to `ShadyInstance` to remember more; the first two have to stay. When `c.frame` is 0,
`previous` holds nothing useful, so set everything.

The state starts over after compiling, changing *Instances*, or pressing *Restart*. See the
[bouncing recipe](5-recipes.md#bouncing-instances).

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

`positionScale` and `colorExtrude`, two `float4`, then any `float4` members you add, up to 256 bytes in total. With no compute stage, or with *Compute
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
| `SHADY_INSTANCES_BINDING`, `SHADY_ORDER_BINDING`, `SHADY_ORDER_IN` | Slots of `_Instances` and `_Order` |
| `SHADY_TEXTURE_SET`, `SHADY_TEXTURE_SPACE` | Slot of the textures, used by `SHADY_TEXTURE` |
| `SHADY_STAGE_VERTEX`, `SHADY_STAGE_FRAGMENT`, `SHADY_STAGE_COMPUTE`, `SHADY_STAGE_POST` | Defined while compiling that stage |
| `SHADY_POST`, `SHADY_LIT` | Defined in every stage if there is a `PostProcess` or `LitSurface` function |

Shady's own editor knows these macros. Other editors will report them as undefined.

## Includes and modules

`#include` and `import` look in the folder of the open file, then in Shady's `shaders` folder. Only
the open file is watched for changes; press `Ctrl+R` after editing an included one.

## Colors and coordinates

- Colors are linear. `fragmentMain` converts to sRGB at the very end, because the viewport shows raw
  values.
- World space is right-handed with Y up. Clip depth goes from 0 (near) to 1 (far).
- Back faces are drawn and alpha is ignored, unless you change *Cull faces* and *Blend*.
- Without `PostProcess`, blending works on sRGB values, so it looks slightly different from the engines.

## Shaders from before version 0.3

They still work, and still export. To use the newer features, start from a new project and move your code
over: `DisplaceVertex`, `ShadeFragment` and `ComputeInstance` now take a struct that holds the old values
and more, for example `s.uv` in place of `uv`.
