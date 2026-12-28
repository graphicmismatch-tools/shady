// A printed comic: dots in the shade and ink lines around everything.
// @settings "mesh": "Cube", "instances": 9, "instanceSpread": 1.7, "extrudeAmount": 0, "baseColor": [1, 0.8, 0.2, 1], "clearColor": [0.55, 0.8, 0.95], "camera": [0.6, 0.5, 7]
// @params
    float _Dots; // @param 5.0 range(2, 60)
    float3 _InkColor; // @param 0.75, 0.3, 0.45 color
    float _LineWidth; // @param 1.5 range(0.5, 5)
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

// Fragment stage: rows of dots that face the camera and grow in the dark.
float4 ShadeFragment(ShadySurface s, float time)
{
    float3 view = normalize(s.view);
    float3 right = normalize(cross(float3(0.0, 1.0, 0.001), view));
    float3 up = cross(view, right);
    float2 facing = float2(dot(s.position, right), dot(s.position, up)) * _Dots;
    float2 turned = float2(facing.x + facing.y, facing.y - facing.x) * 0.7071;
    float dots = length(frac(turned) - 0.5);

    float shade = 1.0 - SunOn(s.normal);
    float size = saturate(shade * 1.6 - 0.3) * 0.75;
    float printed = 1.0 - smoothstep(size - 0.04, size + 0.04, dots);
    return float4(lerp(s.albedo, s.albedo * _InkColor, printed * step(0.02, size)), 1.0);
}

// How strongly the distance bends here: high along the edges of objects.
float InkAt(float2 uv, float2 width)
{
    float center = SceneDepth(uv);
    float bend = abs(SceneDepth(uv + float2(width.x, 0.0)) + SceneDepth(uv - float2(width.x, 0.0)) - 2.0 * center);
    bend += abs(SceneDepth(uv + float2(0.0, width.y)) + SceneDepth(uv - float2(0.0, width.y)) - 2.0 * center);
    return smoothstep(0.01, 0.03, bend / center);
}

// Post-processing: runs over the finished image, so it also outlines other objects.
float3 PostProcess(float2 uv, float2 texel, float time)
{
    return lerp(SceneColor(uv), float3(0.01, 0.01, 0.02), InkAt(uv, texel * _LineWidth));
}
