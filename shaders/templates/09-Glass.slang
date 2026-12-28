// Tinted glass: clear in the middle, solid at the edges, with reflections from the engine.
// @settings "mesh": "Sphere", "subdivision": 1, "instances": 1, "sendInstances": false, "extrudeAmount": 0, "camera": [0.7, 0.4, 2.6], "blend": "Alpha", "cull": "Back", "baseColor": [0.75, 0.92, 0.95, 1], "clearColor": [0.25, 0.32, 0.4]
// @params
    float _Opacity; // @param 0.2 range(0, 1)
    float _EdgePower; // @param 2.5 range(0.5, 8)
    float _EdgeGlow; // @param 0.15 range(0, 1)
    float _Roughness; // @param 0.05 range(0.03, 1)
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

// Fragment stage: what the surface is like. The engine's lights do the rest; the preview uses a simple sun.
ShadyMaterial LitSurface(ShadySurface s, float time)
{
    float edge = pow(1.0 - saturate(dot(normalize(s.normal), normalize(s.view))), _EdgePower);
    ShadyMaterial m;
    m.color = s.albedo;
    m.emission = s.albedo * edge * _EdgeGlow;
    m.normal = normalize(s.normal);
    m.metallic = 0.0;
    m.roughness = _Roughness;
    m.alpha = lerp(_Opacity, 0.95, edge);
    return m;
}
