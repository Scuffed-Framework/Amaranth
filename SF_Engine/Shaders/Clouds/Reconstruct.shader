#include "Clouds/CloudCommon.si"

// World position from uv + (reverse-z) depth.
// NO Y flip: must match Atmosphere.shader / RaymarchClouds.shader (ndc = uv*2-1).
// The old code flipped Y here AND when reprojecting, which only cancels for a static camera;
// under motion it reprojected the mirrored pixel -> stair-step streaks and ghosting.
float3 getWorldPosFromUV(float2 uv, float depth)
{
    // Keep w away from 0 for "no cloud" (depth==0 -> infinitely far).
    float safeDepth = max(depth, 1e-5);

    float4 clipSpace = float4(uv.x * 2.0f - 1.0f, uv.y * 2.0f - 1.0f, safeDepth, 1.0);
    float4 viewPosH = mul(kAtmo.invProj, clipSpace);
    float3 viewSpacePos = viewPosH.xyz / viewPosH.w;
    float4 worldPos = mul(kAtmo.invView, float4(viewSpacePos, 1.0));
    return worldPos.xyz;
}

bool isInRange(float2 value, float2 minVal, float2 maxVal)
{
    return all(value >= minVal) && all(value <= maxVal);
}

[shader("compute")]
[numthreads(8,8,1)]
void main(uint3 dispatchThreadID : SV_DispatchThreadID)
{
    int2 texSize;
    imageCloudReconstructionTexture.GetDimensions(texSize.x, texSize.y);
    int2 workPos = int2(dispatchThreadID.xy);

    if(workPos.x >= texSize.x || workPos.y >= texSize.y)
    {
        return;
    }

    const float2 uv = (float2(workPos) + float2(0.5f)) / float2(texSize);

    int2 renderTexSize;
    inCloudRenderTexture.GetDimensions(renderTexSize.x, renderTexSize.y);
    const int2 readPos = min(workPos / 4, renderTexSize - 1);

    // Bilinear, not Load(): a nearest per-4x4-block depth gives every block its own reprojection parallax, so when the camera
    // moves near/inside cloud (small, fast-varying depth) the history is fetched with block-shaped offsets: the stair-step blocks.
    float traceCloudDepth = inCloudDepthTexture.SampleLevel(linearClampEdgeSampler, uv, 0).r;

    // Reproject to get prev uv (same convention both ways: no flip).
    float3 worldPosCur = getWorldPosFromUV(uv, traceCloudDepth);
    float4 projPosPrev = mul(kCam.prevViewProjection, float4(worldPosCur, 1.0));
    float3 projPosPrevH = projPosPrev.xyz / projPosPrev.w;
    float2 uvPrev = projPosPrevH.xy * 0.5 + 0.5;

    const bool bPrevUvValid = projPosPrev.w > 0.0 && isInRange(uvPrev, float2(0.0), float2(1.0));

    float4 color = float4(0.0);
    float4 fog = float4(0.0);
    float depthZ = 0.0;

    // Current low-res frame, bilinearly upsampled: always-available fallback.
    float4 curBilinear = inCloudRenderTexture.SampleLevel(linearClampEdgeSampler, uv, 0);
    float4 curFogBilinear = inCloudFogRenderTexture.SampleLevel(linearClampEdgeSampler, uv, 0);

    if(bPrevUvValid)
    {
        float4 curColor = inCloudRenderTexture.Load(int3(readPos, 0));
        float4 curFog = inCloudFogRenderTexture.Load(int3(readPos, 0));
        float curDepthZ = inCloudDepthTexture.Load(int3(readPos, 0)).r;

        uint bayerIndex = kCloud.frameIndex.x % 16;
        int bayerValue = kBayer4x4[bayerIndex];
        int2 bayerOffset = int2(bayerValue % 4, bayerValue / 4);
        int2 workDeltaPos = workPos % 4;
        const bool bUpdateEvaluate = (workDeltaPos.x == bayerOffset.x) && (workDeltaPos.y == bayerOffset.y);

        // The freshly evaluated pixel used to REPLACE its history with the raw (jittered) sample, so 1 pixel in 16 carried a full
        // single-frame noise value for 16 frames: the dither-dot speckle. It is now blended like the rest, with a higher current
        // weight, and takes the exact (nearest) sample instead of the bilinear one.
        {
            // Bilinear for both: the nearest quarter-res texel (Load) made the freshly-evaluated pixel a 4x4 block of its own
            // value, which is the stair-stepped edge. The update pixel still gets the higher weight below.
            const float4 curSample    = curBilinear;
            const float4 curFogSample = curFogBilinear;
            // Catmull-Rom history fetch (takram): bilinear blurs the history a little every frame and the blur accumulates.
            float4 hist = textureCatmullRom(inCloudReconstructionTextureHistory, uvPrev);
            float4 histFog = textureCatmullRom(inCloudFogReconstructionTextureHistory, uvPrev);
            float histDepth = inCloudDepthReconstructionTextureHistory.SampleLevel(linearClampEdgeSampler, uvPrev, 0).r;

            // Neighbourhood clamp: pull history into the range of the current low-res neighbourhood so stale cloud (disoccluded /
            // moved) can't smear. Standard TAA ghost rejection.
            // The bounds are built from BILINEAR taps one low-res texel apart (a plus-shaped footprint), not from Load()ed 3x3 texels:
            // Load() gives every 4x4 block of pixels its own constant min/max, and when that clamp is active (always, once the march is
            // noisy or the camera moves) the blocks show up as large shimmering squares. Bilinear taps vary continuously with uv.
            const float2 qTexel = 1.0 / float2(renderTexSize);
            float4 c1 = inCloudRenderTexture.SampleLevel(linearClampEdgeSampler, uv + float2(qTexel.x, 0.0), 0);
            float4 c2 = inCloudRenderTexture.SampleLevel(linearClampEdgeSampler, uv - float2(qTexel.x, 0.0), 0);
            float4 c3 = inCloudRenderTexture.SampleLevel(linearClampEdgeSampler, uv + float2(0.0, qTexel.y), 0);
            float4 c4 = inCloudRenderTexture.SampleLevel(linearClampEdgeSampler, uv - float2(0.0, qTexel.y), 0);
            float4 f1 = inCloudFogRenderTexture.SampleLevel(linearClampEdgeSampler, uv + float2(qTexel.x, 0.0), 0);
            float4 f2 = inCloudFogRenderTexture.SampleLevel(linearClampEdgeSampler, uv - float2(qTexel.x, 0.0), 0);
            float4 f3 = inCloudFogRenderTexture.SampleLevel(linearClampEdgeSampler, uv + float2(0.0, qTexel.y), 0);
            float4 f4 = inCloudFogRenderTexture.SampleLevel(linearClampEdgeSampler, uv - float2(0.0, qTexel.y), 0);
            float4 nMin = min(min(min(curSample, c1), min(c2, c3)), c4);
            float4 nMax = max(max(max(curSample, c1), max(c2, c3)), c4);
            float4 fMin = min(min(min(curFogSample, f1), min(f2, f3)), f4);
            float4 fMax = max(max(max(curFogSample, f1), max(f2, f3)), f4);
            // Generous expansion keeps temporal accumulation (denoising) alive.
            float4 nPad = (nMax - nMin) * 0.5 + 0.002;
            float4 fPad = (fMax - fMin) * 0.5 + 0.002;
            hist = clamp(hist, nMin - nPad, nMax + nPad);
            histFog = clamp(histFog, fMin - fPad, fMax + fPad);

            // Current frame: BILINEAR. Catmull-Rom is right for the full-res history, but on the sparse quarter-res current frame it turns
            // every lone noisy texel into a cross-shaped stamp (the "+" dots along the cloud edges).
            const float4 curSharp    = curSample;
            const float4 curFogSharp = curFogSample;

            // Motion-adaptive blend, but capped: the old 0.08 + motion*0.15 hit 1.0 at a few pixels of motion, i.e. any flying
            // speed threw the history away and showed the raw (jittered, quarter-res) march: the noise that more march steps hid.
            float motionPx = length((uvPrev - uv) * float2(texSize));
            float curW = clamp(0.06 + motionPx * 0.04, 0.06, 0.4);
            if (bUpdateEvaluate)
                curW = max(curW, 0.25);

            color = lerp(hist, curSharp, curW);
            fog = lerp(histFog, curFogSharp, curW);
            depthZ = lerp(histDepth, curDepthZ, curW);
        }
    }
    else
    {
        // No valid history: just show the current frame.
        color = curBilinear;
        fog = curFogBilinear;
        depthZ = inCloudDepthTexture.SampleLevel(linearClampEdgeSampler, uv, 0).r;
    }

    if (any(anyBadFloat(color)))
    {
        color = float4(0.0, 0.0, 0.0, 1.0);
    }
    if (any(anyBadFloat(fog)))
    {
        fog = float4(0.0, 0.0, 0.0, 1.0);
    }
    if (anyBadFloat(depthZ))
    {
        depthZ = 0.0;
    }

    imageCloudReconstructionTexture[workPos] = color;
    imageCloudFogReconstructionTexture[workPos] = fog;
    imageCloudDepthReconstructionTexture[workPos] = float4(depthZ, 0.0, 0.0, 0.0);
}
