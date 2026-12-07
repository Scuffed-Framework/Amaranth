#include "Noise/PerlinWorleyNoise.si"
#include "Noise/AlligatorNoise.si"

[[vk::binding(0, 0)]]
[[vk::image_format("r8")]]
RWTexture3D<float> outNoise;

const static float kCurlStrength = 0.3;

[numthreads(4, 4, 4)]
void main(uint3 globalThreadID : SV_DispatchThreadID)
{
    int3 coord = int3(globalThreadID.xyz);
    int3 size;
    outNoise.GetDimensions(size.x, size.y, size.z);

    if (any(coord >= size))
        return;

    float3 uvw = (float3(coord) + 0.5) / float3(size);
    float al_lo = alligatorFBM(uvw, 4.0, true);

    outNoise[coord] = al_lo;
}