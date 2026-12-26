# Getting started

Shady previews a `.slang` shader while you write it. The default shader already shows the full
chain: a compute stage fills a buffer with instances, the vertex stage places them, the fragment
stage colors them.

## First steps

1. Find `ShadeFragment` in the editor and change a number.
2. Press `Ctrl+R`. The viewport updates.
3. Break something on purpose. The log shows the file and line, and the last working shader keeps
   rendering.
4. Use *File > Save As* to start your own shader from the default one.

## Shortcuts

On macOS, use Cmd in place of Ctrl.

| Key | Action |
|-----|--------|
| Ctrl+R | Compile the editor text, saved or not |
| Ctrl+S | Save |
| Ctrl+O | Open |
| F1 | Show or hide this help |
| Shift+F1 | Search the help for the word under the text cursor |
| Drag in viewport | Orbit |
| Scroll in viewport | Zoom |

You can also drop a `.slang` file on the window to open it, or a PNG or BMP to use it as `_MainTex`.

## Scene controls

- **Mesh**: Cube, Sphere, Quad or Plane. All fit a 1 unit box around the origin. Plane is subdivided
  32 x 32, so it is the one to use for vertex displacement.
- **Instances**: 1 to 100000.
- **Compute pass**: off draws a flat, white grid made on the CPU. Handy for telling compute problems
  from vertex problems.
- **Wireframe**: has no effect on GPUs that do not support line fill.
- **Clear color**: viewport background.

## Uniform controls

| Control | Meaning in the default shader |
|---------|-------------------------------|
| _Time | Seconds. Advances while *Animate _Time* is on; drag to scrub |
| _BaseColor | Tint. Picked as sRGB, linear in the shader |
| _MainTex | Texture multiplied into the color. White until you load one |
| _Scale | Size of every instance |
| _InstanceSpread | Distance between instances |
| _ExtrudeAmount | How far vertices move along their normal |

## Editing in another editor

Shady watches the open file and recompiles when it changes on disk. If you also have unsaved edits
in Shady, they are kept and the log warns you; *File > Reload* discards them.

Next: [the shader contract](2-shader-contract.md), or the [Slang quick reference](4-slang-reference.md).
