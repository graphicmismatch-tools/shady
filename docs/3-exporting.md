# Exporting

The **Export** menu writes templates to `out/<shader_name>/` in the project folder. If only a shader is
open, `out` is created in the folder Shady was started from. The log prints the full path. Exporting again overwrites those files, so copy them into your
project before you change them.

Current control values become the defaults in the exported files, and so do *Blend* and *Cull faces*.
Textures and meshes are not copied; assign them in the engine. That includes *Subdivision*: use a mesh
with enough vertices.

## The portable section

Shady does not translate shaders. It copies everything between `// @portable-begin` and
`// @portable-end` into each template as it is. That section must define:

- the `ShadyInstance` struct
- `ComputeInstance`, called once per instance
- `DisplaceVertex`, called once per vertex, in object space
- `ShadeFragment`, called once per pixel, with linear colors

Optional: `DisplaceNormal`, called once per vertex, and `PostProcess`, called once per pixel of the image.

Keep the signatures unchanged. You can add helper functions. **Code outside the section is not
exported**, so a change made only in `vertexMain` stays in Shady.

## Writing code that works everywhere

Unity and Unreal read the section as HLSL, Godot reads it as GLSL. These rules keep it valid in both:

| Avoid | Use |
|-------|-----|
| `(float3)0` | `float3(0.0, 0.0, 0.0)` |
| `float x = 1;` | `float x = 1.0;` |
| `mul(m, v)`, matrices | Vector math, `dot`, `cross` |
| `static const` globals | Local variables |
| `_MainTex`, buffers, `_Time` | `SampleMain(uv)`, the function parameters, or [your own parameters](2-shader-contract.md#your-own-parameters) |
| Calling a function that is defined further down | Put helpers above the code that uses them |
| `_Count == 7` when `_Count` is a `uint` | `_Count == 7u` |
| Generics, interfaces, `let`, `var` | Plain functions and structs |
| `fmod`, `atan2`, `rsqrt` | `x - y * floor(x / y)`, or avoid |
| `half`, `int2`, `uint3`, `bool2` | `float`, `float2`, `float3`, `float4`, `int`, `uint` |

`lerp`, `frac`, `saturate`, `ddx` and `ddy` are fine: the Godot templates define them. The last two work only in
`ShadeFragment` and `PostProcess`.

## Your own parameters

| Engine | They become |
|--------|-------------|
| Unity | Material properties, also passed to the compute shader |
| Godot | Shader uniforms and `param_...` inspector values on the script |
| Unreal | `In...` parameters of the compute shader. In material and Niagara nodes, assign them first; see the exported README |

## Unity URP

Files: `.hlsl`, `.compute`, `.shader`, and a `Renderer.cs` script.

1. Copy the folder into `Assets`.
2. Create a material from the shader `Shady/<name>`.
3. Add the script to a GameObject and assign the compute shader, material and mesh.
4. Press Play.

With `PostProcess`, there is also a `_post.shader`. Make a material from it, then add a *Full Screen Pass
Renderer Feature* to the URP renderer asset with that material. Set its *Requirements* to *Depth*, and
enter the parameters there again, because it is a separate material.

The project should use the Linear color space. The same shader also works on ordinary renderers, with
standard GPU instancing; use a separate material for that, because the script turns on the
`_SHADY_COMPUTE` keyword on its own. With *Blend: Alpha*, the script sorts for the camera tagged *MainCamera*. Shadow, depth and depth-normals passes are included.

## Unreal Engine

Files: `.ush`, `.usf`, and a README covering RDG, Niagara and material Custom nodes. The compute
template converts to Z-up centimetres. Copy the files into the project's `Shaders` folder. Materials need no C++.

With `PostProcess`, there is also a `_post.ush`, and the README explains how to build the post process
material. With *Blend: Alpha*, let Niagara's Mesh Renderer sort by view depth.

The compute shader, materials and post process material were tested in Unreal 5.8. The Niagara steps were not.

## Godot 4

Files: `.gdshader`, a compute `.glsl`, and a `.gd` script. Needs Godot 4.4 or later with the Forward+
or Mobile renderer.

1. Copy all files into one folder of the project.
2. Add a `MultiMeshInstance3D` and attach the script.
3. Set mesh, texture and values in the inspector, then run.

With `PostProcess`, there are also `_post.glsl` and `_post.gd`. The script adds this effect to the active
camera's compositor, and it sees blended objects too. With *Blend: Alpha*, the script sorts for that camera.

The compute shader writes straight into the MultiMesh's GPU buffer, so nothing is read back.
