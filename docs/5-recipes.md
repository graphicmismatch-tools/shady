# Recipes

Each one replaces a function inside the portable section of the default shader, so it also exports.

## Ripple across a plane

Pick the *Plane* mesh, set *Instances* to 1 and `_Scale` to about 20.

```slang
float3 DisplaceVertex(float3 position, float3 normal, float extrude, float time)
{
    float wave = sin(length(position.xz) * 40.0 - time * 4.0);
    return position + normal * wave * 0.02;
}
```

The normal is not updated, so the lighting stays flat.

## Rim light

Add two parameters to `Params`:

```slang
float3 _RimColor; // @param 0.6, 0.8, 1.0 color
float _RimPower;  // @param 3.0 range(0.5, 8)
```

```slang
float4 ShadeFragment(float3 normal, float2 uv, float3 albedo, float time)
{
    float3 n = normalize(normal);
    float3 view = normalize(float3(0.5, 0.6, 0.6));
    float rim = pow(1.0 - saturate(dot(n, view)), _RimPower);
    return float4(albedo * 0.3 + _RimColor * rim, 1.0);
}
```

## Stripes from UVs

```slang
float4 ShadeFragment(float3 normal, float2 uv, float3 albedo, float time)
{
    float stripe = step(0.5, frac(uv.x * 8.0 + time * 0.2));
    return float4(albedo * lerp(0.2, 1.0, stripe), 1.0);
}
```

## Spiral of instances

```slang
ShadyInstance ComputeInstance(uint id, uint count, float time, float spread, float extrude)
{
    float t = float(id) / float(count);
    float angle = float(id) * 2.39996;
    float radius = sqrt(float(id)) * spread * 0.5;

    ShadyInstance result;
    result.positionScale = float4(cos(angle + time * 0.2) * radius, 0.0, sin(angle + time * 0.2) * radius, 1.0 - t * 0.7);
    result.colorExtrude = float4(lerp(float3(1.0, 0.8, 0.3), float3(0.6, 0.1, 0.5), t), extrude);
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

Call it with `float(id)`, and add a different constant for each value you need: `hash(float(id) + 17.0)`.
