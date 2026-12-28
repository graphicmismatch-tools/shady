// A texture and a color that ignore light, with tiling and scrolling.
// @settings "mesh": "Cube", "instances": 1, "sendInstances": false, "extrudeAmount": 0, "camera": [0.7, 0.4, 2.6]
// @params
    float4 _Color; // @param 1.0, 0.75, 0.3, 1.0 color
    float2 _Tiling; // @param 1.0
    float2 _Scroll; // @param 0.0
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

// Fragment stage: colors are linear. _Color is used in place of _BaseColor, because that is already mixed with the
// texture at its normal size.
float4 ShadeFragment(ShadySurface s, float time)
{
    float4 texel = SampleMain(s.uv * _Tiling + _Scroll * time);
    return texel * _Color;
}
