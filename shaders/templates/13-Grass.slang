// A field of blades that bend in the wind. Every instance is one blade.
// @settings "mesh": "Quad", "subdivision": 3, "cull": "None", "instances": 8000, "extrudeAmount": 0, "camera": [0.7, 0.35, 7]
// @params
    float _Gap; // @param 0.035 range(0.01, 0.2)
    float _Length; // @param 0.7 range(0.1, 2)
    float _Width; // @param 0.06 range(0.01, 0.3)
    float _Wind; // @param 0.8 range(0, 2)
    float3 _RootColor; // @param 0.1, 0.25, 0.08 color
    float3 _TipColor; // @param 0.55, 0.75, 0.25 color
// @code
// A random number from 0 to 1 that is always the same for the same point.
float HashOf(float3 p)
{
    float3 q = frac(p * float3(0.3183, 0.3679, 0.4142) + float3(0.11, 0.37, 0.71)) * 17.0;
    return frac(q.x * q.y * q.z * (q.x + q.y + q.z));
}

// Where a blade grows: a spiral that fills a circle, shaken up a little.
float2 SpotOf(uint id)
{
    float n = float(id);
    float angle = n * 2.39996;
    float2 shake = float2(HashOf(float3(n, 1.0, 0.0)), HashOf(float3(n, 2.0, 0.0))) - 0.5;
    return (float2(cos(angle), sin(angle)) * sqrt(n) + shake) * _Gap;
}

// Compute stage: a place, size and tint for every blade.
ShadyInstance ComputeInstance(ShadyCompute c, ShadyInstance previous)
{
    float n = float(c.id);
    float2 spot = SpotOf(c.id);
    ShadyInstance result = previous;
    result.positionScale = float4(spot.x, 0.0, spot.y, 0.6 + 0.6 * HashOf(float3(n, 3.0, 0.0)));
    result.colorExtrude = float4(lerp(float3(0.75, 0.9, 0.6), float3(1.1, 1.05, 0.7), HashOf(float3(n, 4.0, 0.0))), 0.0);
    return result;
}

// Vertex stage: turns the square into a thin blade, facing any way, and lets it bend.
float3 DisplaceVertex(ShadyVertex v, float time)
{
    float up = v.position.y + 0.5; // 0 at the root, 1 at the tip
    float angle = HashOf(float3(float(v.id), 5.0, 0.0)) * 6.2832;
    float width = v.position.x * _Width * (1.0 - up * 0.92);
    float2 spot = SpotOf(v.id);
    float gust = 0.6 + 0.4 * sin(spot.x * 1.3 + spot.y * 0.7 - time * 2.0) + 0.15 * sin(time * 7.0 + float(v.id));
    float2 bend = float2(cos(angle + 1.5708), sin(angle + 1.5708)) * 0.15 + float2(0.35, 0.18) * gust * _Wind;
    return float3(cos(angle) * width + bend.x * up * up, up * _Length, sin(angle) * width + bend.y * up * up);
}

// Mostly upwards, so that the field is lit like the ground below it.
float3 DisplaceNormal(ShadyVertex v, float time)
{
    float angle = HashOf(float3(float(v.id), 5.0, 0.0)) * 6.2832;
    return normalize(float3(-sin(angle) * 0.4, 1.0, cos(angle) * 0.4));
}

// Fragment stage: what the surface is like. The engine's lights do the rest; the preview uses a simple sun.
ShadyMaterial LitSurface(ShadySurface s, float time)
{
    float up = s.objectPosition.y + 0.5;
    float3 normal = normalize(s.normal);
    ShadyMaterial m;
    m.color = s.albedo * lerp(_RootColor, _TipColor, up);
    m.emission = float3(0.0, 0.0, 0.0);
    m.normal = normal.y < 0.0 ? -normal : normal; // the same light on both sides
    m.metallic = 0.0;
    m.roughness = 0.8;
    m.alpha = 1.0;
    return m;
}
