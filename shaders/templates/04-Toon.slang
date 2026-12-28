// Cartoon shading: flat bands of light, a hard highlight and a bright rim.
// @settings "mesh": "Sphere", "subdivision": 1, "instances": 1, "sendInstances": false, "extrudeAmount": 0, "camera": [0.7, 0.4, 2.6], "baseColor": [0.95, 0.35, 0.3, 1]
// @params
    int _Bands; // @param 3 range(2, 6)
    float _Softness; // @param 0.06 range(0.01, 1)
    float3 _ShadeColor; // @param 0.45, 0.35, 0.65 color
    float _Highlight; // @param 0.02 range(0, 0.2)
    float3 _RimColor; // @param 1.0, 0.9, 0.7 color
    float _Rim; // @param 0.38 range(0, 1)
    float3 _SunDirection; // @param 0.4, 0.8, 0.5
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

// 0 in the shade, 1 in full light.
float SunOn(float3 normal)
{
    return dot(normalize(normal), normalize(_SunDirection)) * 0.5 + 0.5;
}

// Fragment stage: colors are linear.
float4 ShadeFragment(ShadySurface s, float time)
{
    float3 normal = normalize(s.normal);
    float3 view = normalize(s.view);
    float sun = SunOn(normal);

    float level = sun * float(_Bands);
    float band = saturate((floor(level) + smoothstep(1.0 - _Softness, 1.0, frac(level))) / max(float(_Bands) - 1.0, 1.0));
    float3 color = s.albedo * lerp(_ShadeColor, float3(1.0, 1.0, 1.0), band);

    float3 middle = normalize(normalize(_SunDirection) + view);
    float highlight = saturate(dot(normal, middle));
    color += smoothstep(1.0 - _Highlight, 1.0 - _Highlight * 0.8, highlight) * 0.6;

    float rim = (1.0 - saturate(dot(normal, view))) * sun;
    color += _RimColor * smoothstep(1.0 - _Rim, 1.02 - _Rim, rim);
    return float4(color, 1.0);
}
