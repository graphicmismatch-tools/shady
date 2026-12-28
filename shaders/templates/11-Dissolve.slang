// Burns away in a noise pattern with a glowing edge. Animate _Amount from 0 to 1.
// @settings "mesh": "Sphere", "subdivision": 1, "instances": 1, "sendInstances": false, "extrudeAmount": 0, "camera": [0.7, 0.4, 2.6], "blend": "Alpha", "cull": "Back", "baseColor": [0.5, 0.55, 0.65, 1]
// @params
    float _Amount; // @param 0.45 range(0, 1)
    float _PatternScale; // @param 6.0 range(1, 30)
    float _EdgeWidth; // @param 0.08 range(0.001, 0.3)
    float3 _EdgeColor; // @param 1.0, 0.45, 0.1 color
    float _EdgeGlow; // @param 3.0 range(0, 20)
// @code
// Compute stage: places the instances in rows. A single one stays in the middle.
ShadyInstance ComputeInstance(ShadyCompute c, ShadyInstance previous)
{
    float side = ceil(sqrt(float(c.count)) - 0.001); // GPUs round a little: sqrt(9.0) can be over 3
    float row = floor((float(c.id) + 0.5) / side);
    float2 ground = (float2(float(c.id) - row * side, row) - 0.5 * (side - 1.0)) * c.spread;

    ShadyInstance result = previous;
    result.positionScale = float4(ground.x, 0.0, ground.y, 1.0);
    result.colorExtrude = float4(1.0, 1.0, 1.0, c.extrude);
    return result;
}

// Vertex stage: moves vertices, in object space.
float3 DisplaceVertex(ShadyVertex v, float time)
{
    return v.position + v.normal * v.extrude;
}

float3 DisplaceNormal(ShadyVertex v, float time)
{
    return v.normal;
}

// A random number from 0 to 1 that is always the same for the same point.
float HashOf(float3 p)
{
    float3 q = frac(p * float3(0.3183, 0.3679, 0.4142) + float3(0.11, 0.37, 0.71)) * 17.0;
    return frac(q.x * q.y * q.z * (q.x + q.y + q.z));
}

// Soft blobs, from 0 to 1.
float SmoothNoise(float3 p)
{
    float3 cell = floor(p);
    float3 f = p - cell;
    f = f * f * (3.0 - 2.0 * f);
    float2 o = float2(0.0, 1.0);
    float low = lerp(lerp(HashOf(cell), HashOf(cell + o.yxx), f.x), lerp(HashOf(cell + o.xyx), HashOf(cell + o.yyx), f.x), f.y);
    float high = lerp(lerp(HashOf(cell + o.xxy), HashOf(cell + o.yxy), f.x), lerp(HashOf(cell + o.xyy), HashOf(cell + o.yyy), f.x), f.y);
    return lerp(low, high, f.z);
}

// The same with finer and finer detail on top.
float LayeredNoise(float3 p)
{
    return 0.5 * SmoothNoise(p) + 0.27 * SmoothNoise(p * 2.03) + 0.15 * SmoothNoise(p * 4.1) + 0.08 * SmoothNoise(p * 8.3);
}

// Fragment stage: what the surface is like. The engine's lights do the rest; the preview uses a simple sun.
ShadyMaterial LitSurface(ShadySurface s, float time)
{
    float pattern = saturate((LayeredNoise(s.objectPosition * _PatternScale + float(s.id) * 7.0) - 0.2) / 0.6);
    float left = pattern - _Amount * (1.0 + _EdgeWidth) + _EdgeWidth; // below 0 it is gone
    float glow = _Amount > 0.0 ? 1.0 - smoothstep(0.0, _EdgeWidth, left) : 0.0;

    ShadyMaterial m;
    m.color = s.albedo;
    m.emission = _EdgeColor * glow * _EdgeGlow;
    m.normal = normalize(s.normal);
    m.metallic = 0.0;
    m.roughness = 0.6;
    m.alpha = _Amount > 0.0 ? step(0.0, left) : 1.0;
    return m;
}
