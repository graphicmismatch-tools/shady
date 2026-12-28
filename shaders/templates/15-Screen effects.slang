// Post-processing for the whole image: contrast, saturation, color fringes, vignette and film grain.
// @settings "mesh": "Cube", "instances": 25, "extrudeAmount": 0, "baseColor": [0.9, 0.55, 0.3, 1], "clearColor": [0.2, 0.3, 0.4], "camera": [0.7, 0.45, 10]
// @params
    float _Brightness; // @param 1.1 range(0, 3)
    float _Contrast; // @param 1.15 range(0.5, 2)
    float _Saturation; // @param 1.1 range(0, 2)
    float _Fringes; // @param 1.0 range(0, 5)
    float _Vignette; // @param 0.6 range(0, 1)
    float _Grain; // @param 0.15 range(0, 1)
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

// A random number from 0 to 1 that is always the same for the same point.
float HashOf(float3 p)
{
    float3 q = frac(p * float3(0.3183, 0.3679, 0.4142) + float3(0.11, 0.37, 0.71)) * 17.0;
    return frac(q.x * q.y * q.z * (q.x + q.y + q.z));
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

// Post-processing: runs over the finished image, including other objects.
float3 PostProcess(float2 uv, float2 texel, float time)
{
    float2 middle = uv - 0.5;
    float2 shift = middle * dot(middle, middle) * _Fringes * 0.1; // more towards the corners
    float3 color = float3(SceneColor(uv + shift).r, SceneColor(uv).g, SceneColor(uv - shift).b);

    color *= _Brightness;
    float gray = dot(color, float3(0.2126, 0.7152, 0.0722));
    color = lerp(float3(gray, gray, gray), color, _Saturation);
    color = 0.18 * pow(max(color, 0.0001) / 0.18, float3(_Contrast, _Contrast, _Contrast)); // around middle gray
    color *= 1.0 - _Vignette * smoothstep(0.2, 0.75, length(middle));
    float grain = HashOf(float3(floor(uv / texel), floor(time * 24.0))) - 0.5;
    return max(color * (1.0 + grain * _Grain), 0.0);
}
