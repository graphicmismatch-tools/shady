// A glowing, see-through projection with scan lines and glitches.
// @settings "mesh": "Sphere", "subdivision": 1, "instances": 1, "sendInstances": false, "extrudeAmount": 0, "camera": [0.7, 0.4, 2.6], "blend": "Additive", "cull": "Back"
// @params
    float3 _GlowColor; // @param 0.25, 0.85, 1.0 color
    float _EdgePower; // @param 2.0 range(0.5, 8)
    float _Lines; // @param 24.0 range(2, 100)
    float _Glitch; // @param 0.15 range(0, 1)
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

// A random number from 0 to 1 that is always the same for the same point.
float HashOf(float3 p)
{
    float3 q = frac(p * float3(0.3183, 0.3679, 0.4142) + float3(0.11, 0.37, 0.71)) * 17.0;
    return frac(q.x * q.y * q.z * (q.x + q.y + q.z));
}

// Vertex stage: now and then, thin slices jump sideways.
float3 DisplaceVertex(ShadyVertex v, float time)
{
    float moment = floor(time * 12.0);
    float slice = floor(v.position.y * 14.0);
    float jump = step(1.0 - _Glitch * 0.3, HashOf(float3(slice, moment, 1.0))) * (HashOf(float3(slice, moment, 2.0)) - 0.5);
    return v.position + v.normal * v.extrude + float3(jump * 0.3, 0.0, 0.0);
}

float3 DisplaceNormal(ShadyVertex v, float time)
{
    return v.normal;
}

// Fragment stage: added to what is behind it, so black is invisible.
float4 ShadeFragment(ShadySurface s, float time)
{
    float edge = pow(1.0 - saturate(dot(normalize(s.normal), normalize(s.view))), _EdgePower);
    float lines = 0.5 + 0.5 * sin(s.position.y * _Lines * 6.2832 - time * 6.0);
    float sweep = pow(frac(s.position.y * 0.5 - time * 0.3), 12.0);
    float flicker = 0.92 + 0.08 * HashOf(float3(floor(time * 24.0), 3.0, 4.0));
    float glow = (0.12 + edge * 1.4 + sweep * 0.6) * lerp(0.45, 1.0, lines) * flicker;
    return float4(s.albedo * _GlowColor * glow, 1.0);
}
