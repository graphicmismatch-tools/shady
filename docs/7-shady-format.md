# The .shady format

A `.shady` file is JSON text, so it works well with version control. It stores settings only. The
shader, mesh and textures stay separate files.

```json
{
  "shady": 1,
  "shader": "waves.slang",
  "mesh": "Custom",
  "meshFile": "models/rock.fbx",
  "fitMesh": true,
  "texture": "",
  "textures": {"_NoiseTex": "noise.png"},
  "subdivision": 0,
  "blend": "Opaque",
  "cull": "None",
  "instances": 1000,
  "computePass": true,
  "wireframe": false,
  "clearColor": [0.06, 0.07, 0.09],
  "camera": [0.7, 0.6, 30],
  "animate": true,
  "time": 0,
  "baseColor": [1, 1, 1, 1],
  "scale": 1,
  "instanceSpread": 1.5,
  "extrudeAmount": 0.15,
  "parameters": {
    "_RimPower": [4.5, 0, 0, 0]
  }
}
```

| Key | Contents |
|-----|----------|
| `shady` | Format version. Shady refuses files from a newer version |
| `shader`, `meshFile`, `texture` | Paths relative to the `.shady` file. Only `shader` is required |
| `texture`, `textures` | `_MainTex`, and all other textures by name |
| `blend`, `cull` | `Opaque`, `Alpha` or `Additive`; `None`, `Back` or `Front` |
| `mesh` | `Cube`, `Sphere`, `Quad`, `Plane` or `Custom` |
| `camera` | Yaw and pitch in radians, then distance |
| `parameters` | Your own parameters that differ from their default, always as four numbers |

Colors are sRGB, as picked. Values that are missing or out of range use the default. Keys that Shady does not know
are dropped the next time it saves.
