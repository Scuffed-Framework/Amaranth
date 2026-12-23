#include "Clouds/CloudCommon.si"
#include "../Atmosphere/Atmosphere.si"

// Writes a PREMULTIPLIED cloud layer into a private RT (binding 0, imageHdrSceneColor).
// CloudSFERenderpass::Render() then blends that RT into "hdr" with a fullscreen draw:
//   finalRGB = srcRGB + dstRGB * (1 - srcA)
// so we output rgb = in-scattered light, a = 1 - transmittance.
// Never touch "hdr" from here: stage 1's render pass clears it after PreRender.
// (Old per-pixel god-ray loop removed: it marched along camPos/|camPos| rather than the view
//  ray, mixed km and m, and contributed ~nothing. Fog is already evaluated in the raymarch.)

[shader("compute")]
[numthreads(8, 8, 1)]
void main(uint3 dispatchThreadID : SV_DispatchThreadID)
{
    int2 texSize;
    imageHdrSceneColor.GetDimensions(texSize.x, texSize.y);
    int2 workPos = int2(dispatchThreadID.xy);

    if (workPos.x >= texSize.x || workPos.y >= texSize.y)
    {
        return;
    }

    const float2 uv = (float2(workPos) + float2(0.5f)) / float2(texSize);

    float sceneZ = inDepth.SampleLevel(pointClampEdgeSampler, uv, 0).x;

    float4 cloudColor = inCloudReconstructionTexture.SampleLevel(linearClampEdgeSampler, uv, 0);
    float4 fogColor = inCloudFogReconstructionTexture.SampleLevel(linearClampEdgeSampler, uv, 0);

    if (anyBadFloat(cloudColor))
    {
        cloudColor = float4(0.0, 0.0, 0.0, 1.0);
    }
    if (anyBadFloat(fogColor))
    {
        fogColor = float4(0.0, 0.0, 0.0, 1.0);
    }

    float4 outColor = float4(0.0, 0.0, 0.0, 0.0);

    // The raymarch already clips every ray at its own pixel's scene depth (cloud behind geometry is dropped, cloud in front of it
    // is kept), so cloud is correct on geometry pixels as-is. The extra "cloud hit nearer than surface" test that used to live here
    // read the reconstructed cloud depth, which is blocky (one value per 4x4 quarter-res texel) and 0 at every gap/edge texel, so it
    // punched stair-stepped holes at cloud edges through which the geometry (and its haze) showed. Set to 1 to bring it back.
#define CLOUD_COMPOSITE_DEPTH_TEST 0
    bool drawCloud = true;
#if CLOUD_COMPOSITE_DEPTH_TEST
    if (sceneZ > 0.0f)
    {
        const float cloudZ = inCloudDepthReconstructionTexture.SampleLevel(pointClampEdgeSampler, uv, 0).x;
        drawCloud = cloudZ > sceneZ;
    }
#endif

    if (drawCloud)
    {
        float3 rgb = cloudColor.rgb;
        float trans = cloudColor.a;

        // Tonemap the cloud's own colour, NOT the premultiplied value. rgb is radiance x opacity; 1-exp(-x) is concave, so applying it
        // to the premultiplied value squashed the opaque core but left partially covered edge pixels nearly linear: after the blend the
        // rim came out brighter than the body ("edges too bright"). Un-premultiply, tonemap, re-premultiply.
        {
            const float cloudAlpha = saturate(1.0 - trans);
            const float3 cloudCol = rgb / max(cloudAlpha, 1e-3);
            rgb = (1.0 - exp(-cloudCol * kCloudExposure)) * cloudAlpha;
        }

        if (fogColor.a >= 0.0f)
        {
            rgb = rgb * fogColor.a + (1.0 - exp(-max(float3(0.0f), fogColor.rgb) * kCloudExposure));
            trans *= fogColor.a;
        }

        outColor = float4(rgb, saturate(1.0 - trans));
    }

    // Debug: 1 = write the raw alphas into RGB so one RenderDoc pixel-pick on cloud_composite_* shows all of them
    //   R = reconstructed cloud transmittance, G = reconstructed fog transmittance, B = final composite alpha (1 - R*G)
    // Alpha is forced to 1, so the blit paints this over hdr: expect a flat debug image, only for looking at values.
#define CLOUD_COMPOSITE_DEBUG 0
#if CLOUD_COMPOSITE_DEBUG == 1
    outColor = float4(cloudColor.a, fogColor.a, outColor.a, 1.0);
#endif

    imageHdrSceneColor[workPos] = outColor;
}
