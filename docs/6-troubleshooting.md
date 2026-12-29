# Troubleshooting

## Could not start slangc

Shady runs `slangc` as a separate program. Run `cmake -P cmake/get_slangc.cmake` in the project folder
to download the tested version, or point the `SLANGC` environment variable at your own copy.

## Compile errors

| Message | Likely cause |
|---------|--------------|
| `undefined identifier 'SHADY_...'` | A macro name is misspelled; see [the contract](2-shader-contract.md) |
| `no function found matching entry point` | An entry point was renamed. The names are fixed |
| `uses a resource Shady does not bind` | Only `Params`, the instance buffer and [2D textures in slots 0 to 5](2-shader-contract.md#textures) exist |
| `explicit binding overlap` | Two resources share a slot |
| `failed to load downstream compiler 'dxc'` | Windows with D3D12: put `dxcompiler.dll` and `dxil.dll` next to `slangc.exe` |

## A parameter does not appear

Compile first (`Ctrl+R`). It has to be a member of `Params`, with one of
[the supported types](2-shader-contract.md#your-own-parameters); the log warns about others.

## A mesh does not load

The log says why. Common reasons:

- glTF with Draco or meshopt compression is not supported. Turn compression off when exporting.
- A `.gltf` file often needs a `.bin` file next to it. Copy both, or export a `.glb`.
- The file has only curves, points or lights. Convert them to a mesh first.

## A project opens without its mesh or texture

The files were moved or renamed. Paths are stored relative to the `.shady` file, so move the whole
folder together, or load the files again and save.

## The viewport is empty

- Turn *Compute pass* off. If a white grid appears, the compute stage writes bad positions.
- Check that `_Scale` is not 0, and press *Reset camera*, or *Front view* for a flat *Quad*.
- Try *Wireframe*, and set *Instances* to 1.
- Dividing by zero or taking the square root of a negative number gives NaN, which makes geometry
  vanish.

## Some instances flicker or stay stuck

The compute stage has to write every instance on every frame. If it uses `previous`, set all of it when
`c.frame` is 0, and press *Restart*.

## Displacement barely shows, or looks faceted

The mesh has too few vertices. Raise *Subdivision*, or load a denser mesh.

## The app freezes or loses the GPU

A very long loop in a shader can hang the graphics driver. Save before trying heavy loops, and give
every loop a fixed upper limit.

## Exported colors look different

Colors are linear inside `ShadeFragment`. In Unity, set the project to the Linear color space. The
preview adds no tonemapping or effects of its own, so turn those off in the engine to compare.

## Choosing the graphics API

Set `SDL_GPU_DRIVER` to `vulkan`, `direct3d12` or `metal` before starting Shady. The menu bar shows
the one in use.

## Suggestions only show basic words

`slangd` was not found or stopped working. It must be in the same folder as `slangc`; the download
script puts it there. Suggestions also get worse near code that does not parse yet, such as an unclosed
bracket.

## The official Slang docs are missing from the help

Shady reads them from `share/doc/slang`, next to the `bin` folder of `slangc`. Some system packages
leave them out; the download script includes them.
