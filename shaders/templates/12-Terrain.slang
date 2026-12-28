// Hills from noise, with grass, rock on the slopes and snow on top. Lit by the engine.
// @settings "mesh": "Plane", "subdivision": 2, "instances": 1, "sendInstances": false, "extrudeAmount": 0, "scale": 10, "instanceSpread": 10, "camera": [0.7, 0.35, 11]
// @params
    float _Hills; // @param 5.0 range(1, 15)
    float _Height; // @param 0.35 range(0, 1)
    float _Seed; // @param 3.0
    float3 _GrassColor; // @param 0.35, 0.5, 0.2 color
    float3 _RockColor; // @param 0.45, 0.4, 0.37 color
    float _RockSlope; // @param 0.35 range(0, 1)
    float _SnowLine; // @param 0.62 range(0, 1)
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

// Vertex stage: the plane is 1 wide here; _Scale makes it larger afterwards.
float3 DisplaceVertex(ShadyVertex v, float time)
{
    float height = LayeredNoise(float3(v.position.x, 0.0, v.position.z) * _Hills + _Seed);
    return v.position + v.normal * (v.extrude + height * height * _Height);
}

// The normal of the displaced surface, found by displacing two points close by.
float3 DisplaceNormal(ShadyVertex v, float time)
{
    float3 side = abs(v.normal.y) < 0.9 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    float3 tangent = normalize(cross(side, v.normal));
    float3 bitangent = cross(v.normal, tangent);
    float3 center = DisplaceVertex(v, time);
    ShadyVertex a = v;
    ShadyVertex b = v;
    a.position += tangent * 0.002;
    b.position += bitangent * 0.002;
    float3 n = cross(DisplaceVertex(a, time) - center, DisplaceVertex(b, time) - center);
    return dot(n, n) > 0.0 ? normalize(n) : v.normal;
}

// Fragment stage: what the surface is like. The engine's lights do the rest; the preview uses a simple sun.
ShadyMaterial LitSurface(ShadySurface s, float time)
{
    float3 p = float3(s.objectPosition.x, 0.0, s.objectPosition.z);
    float3 normal = normalize(s.normal);
    float height = LayeredNoise(p * _Hills + _Seed);
    float detail = LayeredNoise(p * 90.0) - 0.5;
    float steep = smoothstep(_RockSlope - 0.08, _RockSlope + 0.08, 1.0 - normal.y + detail * 0.15);
    float snow = smoothstep(_SnowLine - 0.03, _SnowLine + 0.03, height + detail * 0.12) * (1.0 - steep);

    ShadyMaterial m;
    m.color = s.albedo * lerp(lerp(_GrassColor, _RockColor, steep), float3(0.9, 0.93, 1.0), snow) * (1.0 + detail * 0.6);
    m.emission = float3(0.0, 0.0, 0.0);
    m.normal = normal;
    m.metallic = 0.0;
    m.roughness = lerp(0.95, 0.6, snow);
    m.alpha = 1.0;
    return m;
}
