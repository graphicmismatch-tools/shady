// A flat square that faces you, for 2D patterns, logos and effects.
// @settings "mesh": "Quad", "subdivision": 0, "instances": 1, "sendInstances": false, "extrudeAmount": 0, "camera": [0, 0, 1.18]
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

// Fragment stage: colors are linear. s.uv is (0, 0) at the top left and (1, 1) at the bottom right.
float4 ShadeFragment(ShadySurface s, float time)
{
    return float4(s.uv.x, s.uv.y, 0.5, 1.0);
}
