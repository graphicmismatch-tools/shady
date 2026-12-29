# Exporting

There are two ways to get a shader into an engine. The bridge sets everything up for you. The *Export* menu
writes files that you put together yourself.

## The bridge

A small plugin in your Unity, Unreal or Godot project receives shaders from Shady. It imports the files, creates
the materials, and builds one object to drag into a scene, with your mesh, textures and values.

1. Choose **Send > Install bridge plugin...** and pick the folder of the engine project. This is needed once
   per project, and again after updating Shady if it asks for that.
2. Open the project in its editor. After a few seconds it appears in the **Send** menu.
   - Unreal loads new plugins only when it starts, so restart it if it was open.
   - If Godot was open, turn on *Shady Bridge* in *Project > Project Settings > Plugins*.
3. Click the project in the **Send** menu. Shady's log says when the object is ready, or shows the errors that
   the engine found.

| Engine | Object | Needs |
|--------|--------|-------|
| Unity | `Assets/Shady/<name>/<name>.prefab` | URP |
| Unreal | `/Game/Shady/<name>/BP_<name>` | Tested with 5.8. No C++ |
| Godot | `res://shady/<name>/<name>.tscn` | 4.4 or later, Forward+ or Mobile |

`Ctrl+E` sends to the last project again. While *Update on save* is on, saving does the same. *Send all
shaders* includes the other shaders of the project.

### With or without instances

Turn off **Send > Send instances** to get one ordinary object instead of a crowd. `ComputeInstance` is not used
then, and the material works on any other mesh too. The choice is saved with each shader in the project.

### Parameters

All values arrive as they are in Shady, and can be changed in the engine:

| Engine | Where |
|--------|-------|
| Unity | The materials `<name>.mat` and `<name>_post.mat`. The number of instances is on the prefab |
| Unreal | The material instances `MI_<name>` and `MI_<name>_Post`. *InstanceCount* there has to match the number of instances in the Blueprint |
| Godot | The object in the scene. Without instances: its material `<name>.tres`; a post effect has its own on the object |

### Engine lighting

A shader with [`LitSurface`](2-shader-contract.md#engine-lighting) arrives as a lit material: it receives the lights,
shadows, reflections and fog of your scene. This works in the bridge and in the *Export* menu.

| Engine | Lit by |
|--------|--------|
| Unity | URP's standard lighting. Baked lightmaps, decals and adaptive probe volumes are not included |
| Unreal | A *Default Lit* material. *IgnoreExposure* only affects `emission`; the rest follows the exposure like other objects |
| Godot | The standard lighting of a spatial shader |

Shaders without it look the same in any light. Both kinds cast shadows.

### Colors, axes and units

The plugins convert these, so that the functions in your shader get the same numbers as in Shady:

- Shady calculates with linear sRGB colors. In Unity projects set to *Gamma*, colors and textures are converted on
  the way in and out; only blending differs. In Unreal, the result is converted to the project's working color space.
- Unreal scales everything by the exposure of the view. The materials undo that, so 1 is as bright as in Shady. Set
  *IgnoreExposure* to 0 to let the object react to exposure like a lamp. Unreal's tone mapping still applies.
- Textures marked `// @param linear` are imported as data, without color conversion.
- Unity is left-handed, so X is mirrored. Unreal is Z-up and in centimetres. `uv.y` is 0 at the top everywhere.

- Sending again replaces the files, materials and object in that folder. Make changes on the object in your
  scene, or in a copy.
- Instances appear when the game runs. In Unreal, and without instances, objects also show in the editor.
- `PostProcess` is part of the object: it affects the whole image while the object is in the scene. In Unity this
  needs Unity 6. The camera's post-processing settings do not matter.
- Unreal runs `ComputeInstance` for every vertex, in the material. It cannot keep values between frames there, so
  simulations stand still. It does not sort instances for *Blend: Alpha* either. For those, use the compute shader
  from the *Export* menu.
- Two shaders with the same file name replace each other.

From a script: `shady --install-bridge <folder>` and `shady --send <project.shady> [engine project name]`, which
sends all shaders of the project.

To install a plugin without Shady, download `shady-engine-plugins.zip` from the release and copy the contents of the
`unity`, `unreal` or `godot` folder into your project. In Godot, also turn the plugin on.

Shady and the plugins exchange files in `.shady/bridge` in your home folder. Nothing goes over the network.

## The Export menu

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
- `ShadeFragment` or `LitSurface`, called once per pixel, with linear colors

Optional: `DisplaceNormal`, called once per vertex, and `PostProcess`, called once per pixel of the image.

Keep the signatures unchanged. You can add helper functions. **Code outside the section is not
exported**, so a change made only in `vertexMain` stays in Shady.

## Writing code that works everywhere

Unity and Unreal read the section as HLSL, Godot reads it as GLSL. These rules keep it valid in both:

| Avoid | Use |
|-------|-----|
| `(float3)0` | `float3(0.0, 0.0, 0.0)` |
| `float x = 1;` | `float x = 1.0;` |
| `pow(color, 2.2)` with a vector | `pow(color, float3(2.2, 2.2, 2.2))` |
| `mul(m, v)`, matrices | Vector math, `dot`, `cross` |
| `static const` globals | Local variables |
| `_MainTex`, buffers, `_Time`, `_Scale`, `_InstanceCount` and the other controls of the preview | `SampleMain(uv)`, the function parameters, or [your own parameters](2-shader-contract.md#your-own-parameters) |
| Calling a function that is defined further down | Put helpers above the code that uses them |
| `_Count == 7` when `_Count` is a `uint` | `_Count == 7u` |
| Generics, interfaces, `let`, `var` | Plain functions and structs |
| `fmod`, `atan2`, `rsqrt` | `x - y * floor(x / y)`, or avoid |
| `half`, `int2`, `uint3`, `bool2` | `float`, `float2`, `float3`, `float4`, `int`, `uint` |

`lerp`, `frac`, `saturate`, `ddx` and `ddy` are fine: the Godot templates define them. The last two work only in
`ShadeFragment`, `LitSurface` and `PostProcess`.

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

With `PostProcess`, there is also a `_post.shader`. Make a material from it, enter the parameters there again, and
assign it to the script's *Post Material*. Before Unity 6, add a *Full Screen Pass Renderer Feature* with
that material to the URP renderer asset instead, and set its *Requirements* to *Depth*.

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
