// Tileable curl noise (a divergence-free 3-vector field), baked once into an RGBA8 2D texture, rgb = curl * kCurlNorm * 0.5 + 0.5.
// CloudCommon.si samples it at kCurlTilesPerKm tiles per km and uses it to DISPLACE the base and detail noise look-ups, so billows swirl
// and roll instead of sitting on the noise lattice. It used to be a non-tileable 1-octave field that nothing ever read as a vector.
//
// Vector potential psi = three independent TILEABLE gradient-noise fields (Noise/PerlinWorleyNoise.si, wraps on an integer period),
// 3 octaves at 4/8/16 cells per tile; curl = grad x psi by central differences.
#include "Noise/PerlinWorleyNoise.si"

[[vk::binding(0, 0)]] [[vk::image_format("rgba8")]]
RWTexture2D<float4> outCurlNoise;

#define kCurlFreq 4.0     // lattice cells per tile of the lowest octave: MUST be an integer so the texture tiles
#define kCurlOctaves 3
#define kCurlEps 0.004    // finite-difference step, in tile units
#define kCurlNorm 0.2     // curl magnitude ~ a few units; this maps it to roughly +-0.5 so 8 bit storage is not clipped
#define kCurlSliceZ 0.37  // the 3D field is sliced at a fixed z: a 2D texture of a full 3D curl vector

float3 potential(float3 p)
{
    float3 psi = float3(0.0, 0.0, 0.0);
    float amp = 1.0;
    float freq = kCurlFreq;
    for (int o = 0; o < kCurlOctaves; o++)
    {
        const float3 x = p * freq;
        // Different lattice offsets decorrelate the three components (offsets do not break tiling: the lattice index wraps by freq)
        psi.x += amp * gradientNoise(x + float3(0.0, 0.0, 0.0), freq);
        psi.y += amp * gradientNoise(x + float3(17.3, 41.1, 5.7), freq);
        psi.z += amp * gradientNoise(x + float3(91.7, 13.9, 63.1), freq);
        amp *= 0.5;
        freq *= 2.0;
    }
    return psi;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    int2 res;
    outCurlNoise.GetDimensions(res.x, res.y);

    if (any(id.xy >= res)) return;

    const float2 uv = (float2(id.xy) + 0.5) / float2(res);
    const float3 p = float3(uv, kCurlSliceZ);

    const float3 dx = (potential(p + float3(kCurlEps, 0, 0)) - potential(p - float3(kCurlEps, 0, 0))) / (2.0 * kCurlEps);
    const float3 dy = (potential(p + float3(0, kCurlEps, 0)) - potential(p - float3(0, kCurlEps, 0))) / (2.0 * kCurlEps);
    const float3 dz = (potential(p + float3(0, 0, kCurlEps)) - potential(p - float3(0, 0, kCurlEps))) / (2.0 * kCurlEps);

    // curl = grad x psi
    const float3 curl = float3(
        dy.z - dz.y,
        dz.x - dx.z,
        dx.y - dy.x);

    outCurlNoise[id.xy] = float4(saturate(curl * kCurlNorm * 0.5 + 0.5), 1.0);
}
