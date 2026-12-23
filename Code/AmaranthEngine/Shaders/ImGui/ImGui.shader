// ImGui.shader
//
// Dear ImGui renderer for ImGuiImplRhi (Gui/ImGui/ImGuiImplRhi.cpp).
//
//   set 0, binding 0   Texture2D     (font atlas / user texture)
//   set 0, binding 1   SamplerState
//   push constants     scale + translate (vertex stage), maps ImGui display space to clip space
//
// Vertex layout is ImDrawVert: float2 pos, float2 uv, R8G8B8A8_UNORM col. The pipeline blends with straight alpha
// (src.a, 1 - src.a); the shader outputs vertex colour * texel.
//
// Colour space: ImGui colours are authored for a UNORM target. Rendering into an *_SRGB backbuffer will look washed
// out unless the colours are linearised first.

struct PushConstants
{
    float2 scale;
    float2 translate;
};

[[vk::push_constant]]
ConstantBuffer<PushConstants> pc;

[[vk::binding(0, 0)]]
Texture2D<float4> uiTexture;

[[vk::binding(1, 0)]]
SamplerState uiSampler;

struct VSInput
{
    float2 pos : POSITION;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};

struct VSOutput
{
    float4 position : SV_POSITION;
    float4 col      : COLOR0;
    float2 uv       : TEXCOORD0;
};

[shader("vertex")]
VSOutput vsMain(VSInput input)
{
    VSOutput output;
    output.position = float4(input.pos * pc.scale + pc.translate, 0.0, 1.0);
    output.col      = input.col;
    output.uv       = input.uv;
    return output;
}

[shader("fragment")]
float4 fsMain(VSOutput input) : SV_Target
{
    return input.col * uiTexture.Sample(uiSampler, input.uv);
}
