# Templates

What a new project or shader can start from. Each one brings its own mesh, camera and values, and
exports to Unity, Unreal and Godot like any other shader.

- New project: `Ctrl+P`, then choose one in *Start from*.
- New shader in the open project: **+** next to the tabs, or *File > New Shader in Project*. *Copy of the open
  shader* there starts from the code, values and mesh you are looking at.
- [AI tools](8-mcp.md): the `template` argument of `create_project` and `add_shader`.

| Template | What it is |
|----------|------------|
| Example | A wave of 1000 cubes that shows every stage. |
| Blank | Only the functions every shader needs. They do nothing yet. |
| Canvas | A flat square that faces you, for 2D patterns, logos and effects. |
| Unlit texture | A texture and a color that ignore light, with tiling and scrolling. |
| PBR | A physically based material, lit by the engine: color, normal, roughness, metallic, occlusion and emission maps. |
| Toon | Cartoon shading: flat bands of light, a hard highlight and a bright rim. |
| Comic | A printed comic: dots in the shade and ink lines around everything. |
| Painting | Turns the whole image into brush strokes, with uneven paint on the object. |
| Retro pixels | Big pixels, few colors and dithering, like an old game console. |
| Hologram | A glowing, see-through projection with scan lines and glitches. |
| Glass | Tinted glass: clear in the middle, solid at the edges, with reflections from the engine. |
| Water | A moving water surface with waves, ripples and foam, lit by the engine. |
| Dissolve | Burns away in a noise pattern with a glowing edge. Animate _Amount from 0 to 1. |
| Terrain | Hills from noise, with grass, rock on the slopes and snow on top. Lit by the engine. |
| Grass | A field of blades that bend in the wind. Every instance is one blade. |
| Particles | A fountain. Every instance remembers its position and speed between frames. |
| Screen effects | Post-processing for the whole image: contrast, saturation, color fringes, vignette and film grain. |

PBR, Glass, Water, Dissolve, Terrain and Grass describe a surface and leave the light to the engine, see
[engine lighting](2-shader-contract.md). The others decide the final color themselves.

## PBR maps

Load your images under *Textures*. Maps you leave empty are white, so only the values count.

| Texture | Reads |
|---------|-------|
| Main | Base color; alpha is the opacity, once *Blend* is *Alpha* |
| Normal | OpenGL style. Turn on `_NormalDirectX` if bumps look like dents |
| Roughness, Metallic, Occlusion | The red channel |
| Emission | Color. Raise `_EmissionStrength` to see it |

## Add your own

Every `.slang` file in the `shaders/templates` folder of Shady is a template. It holds only what differs
from `shaders/default.slang`:

```slang
// One line that describes it.
// @settings {"mesh": "Sphere", "instances": 1}
// @instance
    float4 speed;
// @params
    float _Speed; // @param 1.0 range(0, 5)
// @textures
SHADY_TEXTURE(Detail, 1)
// @code
ShadyInstance ComputeInstance(ShadyCompute c, ShadyInstance previous)
...
```

`@settings` takes the keys of [the .shady format](7-shady-format.md). Leave out `@instance`, `@params` and
`@textures` if you do not need them. `@code` comes last and has all the functions. A number and a dash in
front of the file name set the order in the list.
