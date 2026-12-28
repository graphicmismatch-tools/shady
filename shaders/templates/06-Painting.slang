// Turns the whole image into brush strokes, with uneven paint on the object.
// @settings "mesh": "Sphere", "subdivision": 1, "instances": 1, "sendInstances": false, "extrudeAmount": 0, "camera": [0.7, 0.4, 2.6], "baseColor": [0.45, 0.65, 0.85, 1], "clearColor": [0.8, 0.72, 0.6]
// @params
    float _BrushSize; // @param 1.5 range(0.5, 4)
    float _PaintScale; // @param 7.0 range(1, 30)
    float _Unevenness; // @param 0.9 range(0, 2)
    float3 _WarmColor; // @param 1.0, 0.92, 0.75 color
    float3 _CoolColor; // @param 0.5, 0.45, 0.8 color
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

// 0 in the shade, 1 in full light.
float SunOn(float3 normal)
{
    return dot(normalize(normal), normalize(_SunDirection)) * 0.5 + 0.5;
}

// Fragment stage: warm light, cool shade, and paint that was not mixed evenly.
float4 ShadeFragment(ShadySurface s, float time)
{
    float uneven = LayeredNoise(s.objectPosition * _PaintScale) - 0.5;
    float sun = saturate(SunOn(s.normal) + uneven * _Unevenness);
    float3 light = lerp(_CoolColor, _WarmColor, smoothstep(0.2, 0.8, sun));
    return float4(s.albedo * light * (0.35 + 1.1 * sun), 1.0);
}

// Post-processing: a Kuwahara filter. Each pixel takes the average of the calmest of four squares around it.
float3 PostProcess(float2 uv, float2 texel, float time)
{
    float3 best = float3(0.0, 0.0, 0.0);
    float lowest = 1000000.0;
    for (int sector = 0; sector < 4; sector++)
    {
        float2 corner = float2(sector == 0 || sector == 2 ? -1.0 : 1.0, sector < 2 ? -1.0 : 1.0);
        float3 sum = float3(0.0, 0.0, 0.0);
        float3 squares = float3(0.0, 0.0, 0.0);
        for (int y = 0; y < 5; y++)
        {
            for (int x = 0; x < 5; x++)
            {
                float3 color = SceneColor(uv + corner * float2(float(x), float(y)) * texel * _BrushSize);
                sum += color;
                squares += color * color;
            }
        }
        float3 mean = sum / 25.0;
        float3 variance = squares / 25.0 - mean * mean;
        float total = variance.x + variance.y + variance.z;
        if (total < lowest)
        {
            lowest = total;
            best = mean;
        }
    }
    return best;
}
