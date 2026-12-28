# Getting started

Shady previews a `.slang` shader while you write it. The default shader already shows the full
chain: a compute stage fills a buffer with instances, the vertex stage places them, the fragment
stage colors them.

## First steps

1. Find `ShadeFragment` in the editor and change a number.
2. Press `Ctrl+R`. The viewport updates.
3. Break something on purpose. The log shows the file and line, and the last working shader keeps
   rendering.
4. Press `Ctrl+P`, type a name and choose *Create* to start your own project from the example, or pick
   another [template](9-templates.md) such as *Blank*, *PBR* or *Toon*.

## Shortcuts

On macOS, use Cmd in place of Ctrl.

| Key | Action |
|-----|--------|
| Ctrl+R | Compile the editor text, saved or not |
| Ctrl+S | Save the shader and the project |
| Ctrl+O | Open a project or shader |
| Ctrl+P | Show or hide the Projects window |
| Ctrl+Z, Ctrl+Y | Undo, redo |
| Ctrl+Space | Show suggestions |
| Tab, Enter | Insert the selected suggestion |
| Up, Down | Choose a suggestion |
| Esc | Close suggestions or parameter hints |
| F1 | Show or hide this help |
| Shift+F1 | Search the help for the word under the text cursor |
| Drag in viewport | Orbit |
| Scroll in viewport | Zoom |

You can also drop files on the window: a `.shady` or `.slang` file opens, a 3D model becomes the mesh, and
a PNG or BMP goes into the first texture.

## Projects

A project is a `.shady` file next to your `.slang` file. It remembers the mesh, textures, parameter values,
scene settings and camera. The Projects window (`Ctrl+P`) creates projects and lists recent ones.
*Remove* only takes a project off the list; the files stay.

- `Ctrl+S` saves both files. Moving the camera does not count as an unsaved change, but it is stored
  when you save.
- *File > Save Project As* turns the shader that is open into a project.
- A project can have several shaders, shown as tabs above the editor. **+** adds one, from a [template](9-templates.md) or a file; right-click a tab to remove it.
  Each has its own mesh, textures, values and camera. Saving saves all of them.
- You can still open a `.slang` file on its own. Its settings are then not saved.
- The default shader cannot be overwritten by accident: saving it asks for a new project.

See [the .shady format](7-shady-format.md) for the contents of the file.

## Suggestions while typing

The editor suggests names as you type, and members after a dot. The panel next to the list describes the
selected entry. Inside a call, the parameters appear above the line with the current one highlighted.

Suggestions come from `slangd`, the language server in the Slang download. It analyses your code on
this computer, using the same compiler as the preview. Nothing is sent anywhere and no AI is involved.
Without `slangd`, you still get keywords, common functions and the names used in the file.

## Scene controls

- **Mesh**: Cube, Sphere, Quad or Plane. All fit a 1 unit box around the origin. *Custom* loads your
  own model.
- **Subdivision**: adds vertices to a built-in mesh, for vertex displacement. Each step splits every edge
  in two. It may lower *Instances*.
- **Blend**: *Opaque* ignores alpha. *Alpha* mixes with what is behind, *Additive* adds light to it.
  With *Alpha*, instances are drawn from far to near. The triangles inside one instance are not sorted, so
  use *Cull faces: Back* for closed meshes.
- **Cull faces**: hides the back or the front of every triangle. *Back* is usual for closed meshes.
- **Fit to 1 unit**: scales and centers a custom mesh like the built-in ones. Turn it off to keep the
  coordinates from the file.
- **Instances**: 1 to 100000.
- **Compute pass**: off draws a flat, white grid made on the CPU. Handy for telling compute problems
  from vertex problems.
- **Wireframe**: has no effect on GPUs that do not support line fill.
- **Clear color**: viewport background.
- **Restart**: sets `_Time` to 0 and starts simulations over.

## Uniform controls

| Control | Meaning in the default shader |
|---------|-------------------------------|
| _Time | Seconds. Advances while *Animate _Time* is on; drag to scrub |
| _BaseColor | Tint. Picked as sRGB, linear in the shader |
| _Scale | Size of every instance |
| _InstanceSpread | Distance between instances |
| _ExtrudeAmount | How far vertices move along their normal |

## Textures

Each texture that the shader declares has a button to load a PNG or BMP, and *x* to clear it. An empty
texture is white. The default shader multiplies `_MainTex` into the color.
[Add more](2-shader-contract.md#textures) in the shader.

## Your own parameters

Add a member to `Params` in the shader and compile. It appears under **Parameters**:

```slang
float _RimPower;  // @param 3.0 range(0.5, 8)
float3 _RimColor; // @param 0.3, 0.6, 1.0 color
bool _Stripes;    // @param true
```

Right-click a control to reset it. The exact rules are in
[the shader contract](2-shader-contract.md#your-own-parameters).

## Custom meshes

Shady reads FBX, glTF (`.gltf` and `.glb`) and OBJ. All visible meshes in the file are merged into one, placed
as in the scene. Position, normal and the first UV set are used. Materials, bones and animation are
ignored, so a rigged character appears in its rest pose. Missing normals are computed.

FBX and glTF are converted to Y up and metres, which matters when *Fit to 1 unit* is off. Loading a detailed
mesh lowers *Instances* so that the preview stays responsive; you can raise it again.

## Editing in another editor

Shady watches the open file and recompiles when it changes on disk. If you also have unsaved edits
in Shady, they are kept and the log warns you; *File > Reload* discards them.

## Rendering without a window

```sh
shady --render waves.shady waves.png --size 800x600 --frames 120
```

This draws a project or shader to a PNG. It needs a GPU driver but no display, so it works in scripts. Each
frame advances 1/60 second, which gives simulations time to run. The exit code is 0 only if everything
compiled and loaded. `shady --help` lists all options.

Next: [the shader contract](2-shader-contract.md), or the [Slang quick reference](4-slang-reference.md).
