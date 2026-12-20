#pragma once

// dear imgui: Renderer Backend for the SF RHI
// Backend-neutral (Vulkan, D3D12, ...): everything goes through RHI::Device / RHI::CommandList. Use it with a
// platform backend (imgui_impl_sdl3).
//
// Implemented features:
//  [X] Renderer: User texture binding. ImTextureID is a packed RHI bind group; register images with
//      ImGui_ImplRhi_AddTexture() (RHI::ImGuiBridge is wired to it by Init).
//  [X] Renderer: Large meshes (ImGuiBackendFlags_RendererHasVtxOffset).
//  [X] Renderer: Dynamic font atlas (ImGuiBackendFlags_RendererHasTextures).
//  [X] Renderer: Selected render state exposed to draw callbacks via GetPlatformIO().Renderer_RenderState.
//  [ ] Renderer: Multi-viewport / platform windows.
//
// Usage:
//     ImGui_ImplRhi_InitInfo info;
//     info.ColorFormat = <format of the attachment ImGui draws into>;
//     info.DepthFormat = <format of the depth attachment of that rendering scope, Undefined if none>;
//     info.ShaderPath  = "Shaders/ImGui/ImGui.shader"; // ARP asset path (this is the default)
//     ImGui_ImplRhi_Init(info);
//
//     // per frame
//     ImGui_ImplRhi_NewFrame(); ImGui_ImplSDL3_NewFrame(); ImGui::NewFrame(); ...; ImGui::Render();
//     // inside an open BeginRendering()/EndRendering() scope that matches the formats above:
//     ImGui_ImplRhi_RenderDrawData(ImGui::GetDrawData(), cmd);
//
// RenderDrawData does NOT open a rendering scope and does NOT transition the target; it records into the scope the
// caller already opened (the frame graph does this for ImGuiSFERenderpass).

#include <cstdint>
#include <filesystem>

#include <Gui/ImGui/ocornut/imgui.h>
#include <Rendering/RHI/CommandList.hpp>
#include <Rendering/RHI/Device.hpp>
#include <Rendering/RHI/Types.hpp>

struct ImGui_ImplRhi_InitInfo
{
    /// Device to render with. nullptr = RHI::MainDevice().
    Amaranth::RHI::Device *Device = nullptr;

    /// Formats of the rendering scope ImGui is recorded into. The pipeline is built from these (dynamic rendering),
    /// and rebuilt/cached on ImGui_ImplRhi_SetTargetFormats().
    Amaranth::RHI::ImageFormat ColorFormat = Amaranth::RHI::ImageFormat::BGRA8Unorm;
    Amaranth::RHI::ImageFormat DepthFormat = Amaranth::RHI::ImageFormat::Undefined;
    uint32_t Samples                       = 1;

    /// ARP asset path of ImGui.shader (loaded through File::OpenAsset, same as every other engine shader).
    std::filesystem::path ShaderPath = "Shaders/ImGui/ImGui.shader";

    /// Point RHI::ImGuiBridge::AddTexture at ImGui_ImplRhi_AddTexture (engine Image -> ImTextureID).
    bool InstallImGuiBridge = true;
};

/// Passed to ImDrawCallbacks through ImGui::GetPlatformIO().Renderer_RenderState (valid only during
/// ImGui_ImplRhi_RenderDrawData).
struct ImGui_ImplRhi_RenderState
{
    Amaranth::RHI::CommandList *Cmd = nullptr;
};

bool ImGui_ImplRhi_Init(const ImGui_ImplRhi_InitInfo &info);
void ImGui_ImplRhi_Shutdown();
void ImGui_ImplRhi_NewFrame();

/// Records draw_data into `cmd`, which must be inside a rendering scope whose attachment formats match
/// ImGui_ImplRhi_InitInfo / ImGui_ImplRhi_SetTargetFormats. Also uploads any pending font-atlas/texture updates
/// (blocking, via Device::ExecuteImmediate; they only happen when the atlas changes).
void ImGui_ImplRhi_RenderDrawData(ImDrawData *draw_data, Amaranth::RHI::CommandList &cmd);

/// Called by RenderDrawData for every ImTextureData that is not ImTextureStatus_OK. Exposed in case you want to
/// flush texture updates before opening the rendering scope.
void ImGui_ImplRhi_UpdateTexture(ImTextureData *tex);

/// Switch the attachment formats ImGui renders into (swapchain format / HDR toggle). Pipelines are cached per
/// format combination.
void ImGui_ImplRhi_SetTargetFormats(Amaranth::RHI::ImageFormat color,
                                    Amaranth::RHI::ImageFormat depth = Amaranth::RHI::ImageFormat::Undefined,
                                    uint32_t samples                 = 1);

/// Registers an image view for use as ImTextureID (ImGui::Image). A null sampler selects the backend's linear/clamp
/// sampler. The sampler and view must outlive the registration. Returns ImTexIdInvalid on failure.
uint64_t ImGui_ImplRhi_AddTexture(Amaranth::RHI::RhiSampler sampler, Amaranth::RHI::RhiImageView view,
                                  Amaranth::RHI::ImageLayout layout = Amaranth::RHI::ImageLayout::ShaderReadOnly);

/// Releases an ID from ImGui_ImplRhi_AddTexture (deferred destruction). Never call it for atlas textures: ImGui owns
/// those.
void ImGui_ImplRhi_RemoveTexture(uint64_t tex_id);

/// ImDrawList::AddCallback() sentinel: re-binds pipeline, buffers, viewport and push constants after a callback that
/// changed render state.
void ImGui_ImplRhi_DrawCallback_ResetRenderState(const ImDrawList *, const ImDrawCmd *);
