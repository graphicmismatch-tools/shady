// Only the functions every shader needs. They do nothing yet.
// @settings "mesh": "Sphere", "subdivision": 1, "instances": 1, "sendInstances": false, "extrudeAmount": 0, "camera": [0.7, 0.4, 2.6]
// @code
// Compute stage: where an instance is, its size, its tint, and how far it extrudes.
ShadyInstance ComputeInstance(ShadyCompute c, ShadyInstance previous)
{
    ShadyInstance result = previous;
    result.positionScale = float4(0.0, 0.0, 0.0, 1.0);
    result.colorExtrude = float4(1.0, 1.0, 1.0, 0.0);
    return result;
}

// Vertex stage: moves vertices, in object space.
float3 DisplaceVertex(ShadyVertex v, float time)
{
    return v.position;
}

float3 DisplaceNormal(ShadyVertex v, float time)
{
    return v.normal;
}

// Fragment stage: colors are linear.
float4 ShadeFragment(ShadySurface s, float time)
{
    return float4(s.albedo, 1.0);
}
