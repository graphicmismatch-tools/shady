// Big pixels, few colors and dithering, like an old game console.
// @settings "mesh": "Cube", "instances": 1, "sendInstances": false, "extrudeAmount": 0, "camera": [0.7, 0.4, 2.6], "baseColor": [0.4, 0.8, 0.45, 1], "clearColor": [0.12, 0.1, 0.25]
// @params
    float _PixelSize; // @param 5.0 range(1, 20)
    int _Levels; // @param 7 range(2, 16)
    float _Dithering; // @param 0.7 range(0, 1)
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
    float sun = SunOn(s.normal);
    return float4(s.albedo * sun * sun, 1.0);
}

// The order in which the pixels of a 4 by 4 block change color.
float Pair(float2 p)
{
    float2 q = floor(p);
    return frac(q.x * 0.5 + q.y * q.y * 0.75);
}

float DitherAt(float2 pixel)
{
    return Pair(pixel * 0.5) * 0.25 + Pair(pixel);
}

// Post-processing: runs over the finished image.
float3 PostProcess(float2 uv, float2 texel, float time)
{
    float2 block = floor(uv / (texel * _PixelSize));
    float3 color = SceneColor((block + 0.5) * texel * _PixelSize);
    color = pow(saturate(color), float3(0.4545, 0.4545, 0.4545)); // even steps for the eye
    float steps = float(_Levels) - 1.0;
    color = floor(color * steps + lerp(0.5, DitherAt(block), _Dithering)) / steps;
    return pow(saturate(color), float3(2.2, 2.2, 2.2));
}
