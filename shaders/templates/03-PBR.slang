// A physically based material, lit by the engine: color, normal, roughness, metallic, occlusion and emission maps.
// @settings "mesh": "Sphere", "subdivision": 1, "instances": 1, "sendInstances": false, "extrudeAmount": 0, "camera": [0.7, 0.4, 2.6], "baseColor": [0.8, 0.25, 0.15, 1]
// @params
    float _Metallic; // @param 0.0 range(0, 1)
    float _Roughness; // @param 0.4 range(0, 1)
    float _NormalStrength; // @param 1.0 range(0, 2)
    bool _NormalDirectX; // @param false
    float _OcclusionStrength; // @param 1.0 range(0, 1)
    float3 _EmissionColor; // @param 1.0, 1.0, 1.0 color
    float _EmissionStrength; // @param 0.0 range(0, 10)
    float _Opacity; // @param 1.0 range(0, 1)
// @textures
SHADY_TEXTURE(Normal, 1) // @param linear
SHADY_TEXTURE(Roughness, 2) // @param linear
SHADY_TEXTURE(Metallic, 3) // @param linear
SHADY_TEXTURE(Occlusion, 4) // @param linear
SHADY_TEXTURE(Emission, 5)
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

// Bends the normal by the map. It gets the texture's direction from the screen, so the mesh needs no tangents.
float3 BumpedNormal(ShadySurface s)
{
    float3 n = normalize(s.normal);
    float3 map = SampleNormal(s.uv).xyz;
    if (map.x + map.y + map.z > 2.99)
        return n; // white: no map is loaded
    map = map * 2.0 - 1.0;
    float3 px = ddx(s.position);
    float3 py = ddy(s.position);
    float2 tx = ddx(s.uv);
    float2 ty = ddy(s.uv);
    float side = dot(cross(px, py), n) < 0.0 ? -1.0 : 1.0; // screen y points down in some engines
    float3 a = cross(py, n) * side;
    float3 b = cross(n, px) * side;
    float3 tangent = a * tx.x + b * ty.x;
    float3 bitangent = a * tx.y + b * ty.y;
    float size = _NormalStrength / sqrt(max(max(dot(tangent, tangent), dot(bitangent, bitangent)), 1e-20));
    if (_NormalDirectX)
        map.y = -map.y;
    return normalize(tangent * size * map.x - bitangent * size * map.y + n * map.z);
}

// Fragment stage: what the surface is like. The engine's lights do the rest; the preview uses a simple sun.
// Every map is white until you load one, so the values below then count alone.
ShadyMaterial LitSurface(ShadySurface s, float time)
{
    ShadyMaterial m;
    m.color = s.albedo * lerp(1.0, SampleOcclusion(s.uv).r, _OcclusionStrength);
    m.emission = SampleEmission(s.uv).rgb * _EmissionColor * _EmissionStrength;
    m.normal = BumpedNormal(s);
    m.metallic = saturate(SampleMetallic(s.uv).r * _Metallic);
    m.roughness = clamp(SampleRoughness(s.uv).r * _Roughness, 0.03, 1.0);
    m.alpha = SampleMain(s.uv).a * _Opacity;
    return m;
}
