# Recipes

Each one replaces a function inside the portable section of the default shader, so it also exports.

## Ripple across a plane

Pick the *Plane* mesh, set *Instances* to 1 and `_Scale` to about 20.

```slang
float3 DisplaceVertex(ShadyVertex v, float time)
{
    float wave = sin(length(v.position.xz) * 40.0 - time * 4.0);
    return v.position + v.normal * wave * 0.02;
}
```

The default shader's `DisplaceNormal` makes the lighting follow the waves.

## Rim light

Add two parameters to `Params`:

```slang
float3 _RimColor; // @param 0.6, 0.8, 1.0 color
float _RimPower;  // @param 3.0 range(0.5, 8)
```

```slang
float4 ShadeFragment(ShadySurface s, float time)
{
    float rim = pow(1.0 - saturate(dot(normalize(s.normal), normalize(s.view))), _RimPower);
    return float4(s.albedo * 0.3 + _RimColor * rim, 1.0);
}
```

## Stripes from UVs

```slang
float4 ShadeFragment(ShadySurface s, float time)
{
    float stripe = step(0.5, frac(s.uv.x * 8.0 + time * 0.2));
    return float4(s.albedo * lerp(0.2, 1.0, stripe), 1.0);
}
```

## Spiral of instances

```slang
ShadyInstance ComputeInstance(ShadyCompute c, ShadyInstance previous)
{
    float t = float(c.id) / float(c.count);
    float angle = float(c.id) * 2.39996 + c.time * 0.2;
    float radius = sqrt(float(c.id)) * c.spread * 0.5;

    ShadyInstance result = previous;
    result.positionScale = float4(cos(angle) * radius, 0.0, sin(angle) * radius, 1.0 - t * 0.7);
    result.colorExtrude = float4(lerp(float3(1.0, 0.8, 0.3), float3(0.6, 0.1, 0.5), t), c.extrude);
    return result;
}
```

## Random values

A small hash that works in every export:

```slang
float hash(float n)
{
    return frac(sin(n) * 43758.5453);
}
```

Call it with `float(c.id)`, `float(v.id)` or `float(s.id)`, and add a different constant for each value you need:
`hash(float(s.id) + 17.0)`.

## Bouncing instances

A simulation: every frame continues from the last one. Add a member to `ShadyInstance`:

```slang
    float4 velocity;
```

It uses `hash` from above. *Restart* drops everything again.

```slang
ShadyInstance ComputeInstance(ShadyCompute c, ShadyInstance previous)
{
    ShadyInstance result = previous;
    if (c.frame == 0u)
    {
        float side = ceil(sqrt(float(c.count)) - 0.001); // GPUs round a little: sqrt(9.0) can be over 3
        float row = floor((float(c.id) + 0.5) / side);
        float2 ground = (float2(float(c.id) - row * side, row) - 0.5 * (side - 1.0)) * c.spread;
        result.positionScale = float4(ground.x, 4.0 + 6.0 * hash(float(c.id)), ground.y, 1.0);
        result.colorExtrude = float4(1.0, 0.6, 0.3, 0.0);
        result.velocity = float4(0.0, 0.0, 0.0, 0.0);
    }
    result.velocity.y -= 9.8 * c.deltaTime;
    result.positionScale.y += result.velocity.y * c.deltaTime;
    if (result.positionScale.y < 0.0)
    {
        result.positionScale.y = 0.0;
        result.velocity.y = abs(result.velocity.y) * 0.8;
    }
    return result;
}
```

## A different shape for every instance

Mixing the instance number into the noise gives each one its own dents. `ShadySurface.objectPosition` is
the same position that `DisplaceVertex` got, so the color lines up with them. Raise *Subdivision* to see
the shape.

```slang
float Dent(float3 position, uint id)
{
    float3 p = position * 6.0 + float(id) * 1.7;
    return smoothstep(0.2, 0.8, sin(p.x) * sin(p.y + 1.0) * sin(p.z + 2.0) + 0.5);
}

float3 DisplaceVertex(ShadyVertex v, float time)
{
    return v.position * (1.0 - 0.2 * Dent(v.position, v.id));
}

float4 ShadeFragment(ShadySurface s, float time)
{
    float light = lerp(0.2, 1.0, saturate(dot(normalize(s.normal), normalize(float3(0.4, 0.8, 0.5)))));
    float3 paint = lerp(s.albedo, float3(0.35, 0.2, 0.1), Dent(s.objectPosition, s.id));
    return float4(paint * light, 1.0);
}
```

## Normal map

Declare a second texture next to `SHADY_TEXTURE(Main, 0)`, then load the image in the new control:

```slang
SHADY_TEXTURE(Normal, 1) // @param linear
```

This works out the texture's direction from the screen, so the mesh needs no tangents:

```slang
float3 BumpedNormal(ShadySurface s)
{
    float3 n = normalize(s.normal);
    float3 px = ddx(s.position);
    float3 py = ddy(s.position);
    float2 tx = ddx(s.uv);
    float2 ty = ddy(s.uv);
    float side = dot(cross(px, py), n) < 0.0 ? -1.0 : 1.0; // screen y points down in some engines
    float3 a = cross(py, n) * side;
    float3 b = cross(n, px) * side;
    float3 tangent = a * tx.x + b * ty.x;
    float3 bitangent = a * tx.y + b * ty.y;
    float size = 1.0 / sqrt(max(max(dot(tangent, tangent), dot(bitangent, bitangent)), 1e-20));
    float3 map = SampleNormal(s.uv).xyz * 2.0 - 1.0;
    return normalize(tangent * size * map.x - bitangent * size * map.y + n * map.z);
}
```

Use `BumpedNormal(s)` in `ShadeFragment` in place of `normalize(s.normal)`. If bumps look like dents,
the map is made for DirectX: change `- bitangent` to `+ bitangent`.

## Height map

Displaces the mesh by a second texture. Raise *Subdivision* so there are enough vertices.

```slang
SHADY_TEXTURE(Height, 1) // @param linear

float3 DisplaceVertex(ShadyVertex v, float time)
{
    return v.position + v.normal * (v.extrude + SampleHeight(v.uv).r * 0.2);
}
```

## Glass

Set *Blend* to *Alpha* and *Cull faces* to *Back*.

```slang
float4 ShadeFragment(ShadySurface s, float time)
{
    float edge = pow(1.0 - saturate(dot(normalize(s.normal), normalize(s.view))), 2.0);
    return float4(lerp(s.albedo, float3(1.0, 1.0, 1.0), edge), lerp(0.2, 0.9, edge));
}
```

## Outlines

Darkens pixels where the distance changes abruptly. Defining `PostProcess` is enough to turn the extra
pass on.

```slang
float3 PostProcess(float2 uv, float2 texel, float time)
{
    float center = SceneDepth(uv);
    float bend = abs(SceneDepth(uv + float2(texel.x, 0.0)) + SceneDepth(uv - float2(texel.x, 0.0)) - 2.0 * center);
    bend += abs(SceneDepth(uv + float2(0.0, texel.y)) + SceneDepth(uv - float2(0.0, texel.y)) - 2.0 * center);
    return SceneColor(uv) * (1.0 - smoothstep(0.01, 0.03, bend / center));
}
```

## Kuwahara filter

A painterly look for the whole image: each pixel takes the average of the calmest of four squares around it.

```slang
float3 PostProcess(float2 uv, float2 texel, float time)
{
    float3 best = float3(0.0, 0.0, 0.0);
    float lowest = 1000000.0;
    for (int sector = 0; sector < 4; sector++)
    {
        float2 corner = float2(sector == 0 || sector == 2 ? -1.0 : 1.0, sector < 2 ? -1.0 : 1.0);
        float3 sum = float3(0.0, 0.0, 0.0);
        float3 squares = float3(0.0, 0.0, 0.0);
        for (int y = 0; y < 5; y++)
        {
            for (int x = 0; x < 5; x++)
            {
                float3 color = SceneColor(uv + corner * float2(float(x), float(y)) * texel);
                sum += color;
                squares += color * color;
            }
        }
        float3 mean = sum / 25.0;
        float3 variance = squares / 25.0 - mean * mean;
        float total = variance.x + variance.y + variance.z;
        if (total < lowest)
        {
            lowest = total;
            best = mean;
        }
    }
    return best;
}
```
