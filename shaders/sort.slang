// Shady runs this before drawing with alpha blending: it orders the instances from far to near.
// A bitonic network: each dispatch compares pairs that do not overlap. Partners past the end count
// as nearest, so any number of instances works. The Unity and Godot exports contain the same steps.

[[vk::binding(0, 0)]] StructuredBuffer<float4> _Instances : register(SHADY_SORT_IN, space0);
[[vk::binding(0, 1)]] RWStructuredBuffer<uint> _Order : register(SHADY_SORT_OUT, space1);
[[vk::binding(0, 2)]] cbuffer Sort : register(b0, space2)
{
    float4 _Forward; // view direction
    uint _Count;
    uint _Stride; // of ShadyInstance, in float4
    uint _Block;  // 0: write 0, 1, 2, ...
    uint _Flip;   // compare with the mirrored position in the block, not the other half
};

[shader("compute")]
[numthreads(64, 1, 1)]
void sortMain(uint3 id : SV_DispatchThreadID)
{
    if (_Block == 0)
    {
        if (id.x < _Count) _Order[id.x] = id.x;
        return;
    }
    uint half = _Block / 2, offset = id.x % half, start = id.x / half * _Block;
    uint a = start + offset;
    uint b = _Flip != 0 ? start + _Block - 1 - offset : a + half;
    if (b >= _Count) return;
    uint first = _Order[a], second = _Order[b];
    if (dot(_Forward.xyz, _Instances[first * _Stride].xyz) >= dot(_Forward.xyz, _Instances[second * _Stride].xyz)) return;
    _Order[a] = second;
    _Order[b] = first;
}
