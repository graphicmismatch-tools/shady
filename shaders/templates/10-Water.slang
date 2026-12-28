// A moving water surface with waves, ripples and foam, lit by the engine.
// @settings "mesh": "Plane", "subdivision": 2, "instances": 1, "sendInstances": false, "extrudeAmount": 0, "scale": 10, "instanceSpread": 10, "camera": [0.7, 0.35, 11]
// @params
    float3 _DeepColor; // @param 0.02, 0.2, 0.35 color
    float3 _ShallowColor; // @param 0.15, 0.65, 0.7 color
    float _Waves; // @param 2.0 range(0.5, 6)
    float _WaveHeight; // @param 0.02 range(0, 0.06)
    float _WaveSpeed; // @param 1.5 range(0, 5)
    float _Ripples; // @param 0.8 range(0, 3)
    float _Foam; // @param 0.2 range(0, 1)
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

// Four waves in different directions. About -1 to 1.
float WaveAt(float2 p, float time)
{
    float t = time * _WaveSpeed;
    float2 q = p * _Waves * 6.2832;
    float height = 0.45 * sin(q.x * 0.8 + q.y * 0.3 + t);
    height += 0.28 * sin(q.x * -0.5 + q.y * 1.2 + t * 1.3 + 1.0);
    height += 0.17 * sin(q.x * 1.7 + q.y * 1.4 + t * 1.8 + 2.0);
    return height + 0.1 * sin(q.x * -2.6 + q.y * 1.9 + t * 2.4);
}

// Vertex stage: the plane is 1 wide here; _Scale makes it larger afterwards.
float3 DisplaceVertex(ShadyVertex v, float time)
{
    return v.position + v.normal * (v.extrude + WaveAt(v.position.xz, time) * _WaveHeight);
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
    float2 p = s.objectPosition.xz;
    float3 q = float3(p.x * 60.0, time * 0.8, p.y * 60.0);
    float ripple = SmoothNoise(q);
    float2 slope = float2(SmoothNoise(q + float3(0.3, 0.0, 0.0)) - ripple, SmoothNoise(q + float3(0.0, 0.0, 0.3)) - ripple);
    float3 normal = normalize(normalize(s.normal) - float3(slope.x, 0.0, slope.y) * _Ripples);

    float height = WaveAt(p, time) * 0.5 + 0.5;
    float edge = pow(1.0 - saturate(dot(normal, normalize(s.view))), 4.0);
    float foam = smoothstep(1.0 - _Foam, 1.05 - _Foam * 0.5, height + 0.35 * (LayeredNoise(q * 1.7) - 0.5));

    ShadyMaterial m;
    m.color = s.albedo * lerp(lerp(_DeepColor, _ShallowColor, height * height), float3(0.9, 0.95, 1.0), foam);
    m.emission = _ShallowColor * edge * 0.25;
    m.normal = normal;
    m.metallic = 0.0;
    m.roughness = lerp(0.08, 0.7, foam);
    m.alpha = 1.0;
    return m;
}
