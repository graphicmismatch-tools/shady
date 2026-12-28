// A fountain. Every instance remembers its position and speed between frames.
// @settings "mesh": "Cube", "instances": 3000, "extrudeAmount": 0, "scale": 0.07, "camera": [0.7, 0.3, 9]
// @instance
    float4 speed; // xyz = metres per second, w = age
// @params
    float _Power; // @param 6.5 range(0, 20)
    float _Spread; // @param 1.3 range(0, 5)
    float _Gravity; // @param 9.8 range(0, 20)
    float _Bounce; // @param 0.5 range(0, 1)
    float _Life; // @param 2.0 range(0.2, 6)
    float3 _YoungColor; // @param 0.6, 0.9, 1.0 color
    float3 _OldColor; // @param 0.15, 0.3, 0.9 color
// @code
// A random number from 0 to 1 that is always the same for the same point.
float HashOf(float3 p)
{
    float3 q = frac(p * float3(0.3183, 0.3679, 0.4142) + float3(0.11, 0.37, 0.71)) * 17.0;
    return frac(q.x * q.y * q.z * (q.x + q.y + q.z));
}

// Speed at the start, a little different for each one.
float3 StartSpeed(uint id, float seed)
{
    float angle = HashOf(float3(float(id), seed, 1.0)) * 6.2832;
    float reach = sqrt(HashOf(float3(float(id), seed, 2.0))) * _Spread;
    return float3(cos(angle) * reach, _Power * (0.8 + 0.2 * HashOf(float3(float(id), seed, 3.0))), sin(angle) * reach);
}

// Compute stage: every frame continues from the last one. speed.w is the age in seconds.
ShadyInstance ComputeInstance(ShadyCompute c, ShadyInstance previous)
{
    ShadyInstance result = previous;
    if (c.frame == 0u) // starts with the fountain already running
    {
        float age = HashOf(float3(float(c.id), 0.0, 0.0)) * _Life;
        float3 start = StartSpeed(c.id, 0.0);
        result.positionScale = float4(start * age - float3(0.0, 0.5 * _Gravity * age * age, 0.0), 1.0);
        result.speed = float4(start - float3(0.0, _Gravity * age, 0.0), age);
    }
    result.speed.y -= _Gravity * c.deltaTime;
    result.speed.w += c.deltaTime;
    result.positionScale.xyz += result.speed.xyz * c.deltaTime;
    if (result.positionScale.y < 0.0 && result.speed.y < 0.0) // bounces on the ground
    {
        result.positionScale.y = 0.0;
        result.speed.xyz = float3(result.speed.x, -result.speed.y * _Bounce, result.speed.z);
    }
    if (result.speed.w > _Life)
    {
        result.positionScale = float4(0.0, 0.0, 0.0, 1.0);
        result.speed = float4(StartSpeed(c.id, floor(c.time * 60.0)), result.speed.w - _Life);
    }
    float age = saturate(result.speed.w / _Life);
    result.positionScale.w = 1.0 - age * age;
    result.colorExtrude = float4(lerp(_YoungColor, _OldColor, age), c.extrude);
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

// Fragment stage: colors are linear.
float4 ShadeFragment(ShadySurface s, float time)
{
    float sun = dot(normalize(s.normal), normalize(float3(0.4, 0.8, 0.5))) * 0.5 + 0.5;
    return float4(s.albedo * lerp(0.4, 1.0, sun), 1.0);
}
