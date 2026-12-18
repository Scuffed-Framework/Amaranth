#include "ImGuiImplRhi.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <span>
#include <unordered_map>
#include <vector>

#include <Engine/Log/Log.hpp>
#include <Rendering/RHI/ImGuiBridge.hpp>
#include <Rendering/RHI/Shaders/Parser/Parser.hpp>
#include <Rendering/RHI/Shaders/Shader.hpp>

namespace RHI = ::SF::RHI;
namespace Eng = ::SF::Engine;

namespace
{
    // One vertex/index buffer pair per frame in flight, grown on demand. Destroy() is deferred by the device, so a
    // buffer that is replaced while an older frame still reads it stays alive until that frame retires.
    struct FrameBuffers
    {
        RHI::RhiBuffer vertex{};
        RHI::RhiBuffer index{};
        uint64_t vertexCapacity = 0;
        uint64_t indexCapacity  = 0;
    };

    // ImTextureData::BackendUserData for textures ImGui owns (the font atlas and anything else it asks us to create).
    struct AtlasTexture
    {
        RHI::RhiImage image{};
        RHI::RhiImageView view{};
        RHI::RhiBindGroup group{};
    };

    struct BackendData
    {
        ImGui_ImplRhi_InitInfo info;
        RHI::Device *device = nullptr;

        std::shared_ptr<Eng::Shader> shader;
        RHI::RhiBindLayout textureLayout{}; // set 0: binding 0 sampled image, binding 1 sampler
        RHI::RhiSampler sampler{};          // linear + clamp, used for atlas textures and null-sampler AddTexture

        RHI::ImageFormat colorFormat = RHI::ImageFormat::Undefined;
        RHI::ImageFormat depthFormat = RHI::ImageFormat::Undefined;
        uint32_t samples             = 1;
        std::unordered_map<uint64_t, RHI::RhiPipeline> pipelines;

        std::vector<FrameBuffers> frames;
        uint32_t framesInFlight = 1;
        bool bridgeInstalled    = false;
    };

    BackendData *GetBackendData()
    {
        return ImGui::GetCurrentContext() ? static_cast<BackendData *>(ImGui::GetIO().BackendRendererUserData)
                                          : nullptr;
    }

    // ImTextureID <-> bind group. A bind group handle is never {0, x} for a live group (index 0 is null), so the
    // packed value never collides with ImTexIdInvalid.
    uint64_t PackTexture(const RHI::RhiBindGroup group)
    {
        return (static_cast<uint64_t>(group.generation) << 32) | static_cast<uint64_t>(group.index);
    }

    RHI::RhiBindGroup UnpackTexture(const uint64_t id)
    {
        return RHI::RhiBindGroup{static_cast<uint32_t>(id & 0xFFFFFFFFull), static_cast<uint32_t>(id >> 32)};
    }

    // ------------------------------------------------------------------------------------------------ device objects

    bool CreateShader(BackendData *bd)
    {
        Eng::Shaders::ShaderParser parser;
        const auto parsed = parser.parse(bd->info.ShaderPath.string());
        if (!parsed)
        {
            Eng::Log::Error("[ImGui RHI] failed to parse '{}': {}", bd->info.ShaderPath.string(),
                            parser.getLastError());
            return false;
        }

        auto compiled = parser.compileAll(*parsed);
        if (!compiled)
        {
            Eng::Log::Error("[ImGui RHI] failed to compile '{}': {}", bd->info.ShaderPath.string(),
                            parser.getLastError());
            return false;
        }

        std::vector<Eng::Shader::StageBinary> stages;
        for (auto &c: *compiled)
        {
            if (c.stage == Eng::Shaders::ShaderStage::Compute)
                continue;
            stages.push_back({.stage = Eng::Shaders::toRhiStage(c.stage), .spirv = std::move(c.spirv)});
        }

        bd->shader = Eng::Shader::CreateFromStages(stages, "ImGui");
        if (!bd->shader || !bd->shader->HasStage(RHI::ShaderStage::Vertex) ||
            !bd->shader->HasStage(RHI::ShaderStage::Fragment))
        {
            Eng::Log::Error("[ImGui RHI] '{}' needs a vertex and a fragment entry point", bd->info.ShaderPath.string());
            bd->shader.reset();
            return false;
        }
        return true;
    }

    bool CreateTextureLayout(BackendData *bd)
    {
        const std::array<RHI::BindLayoutEntry, 2> entries{{
                {.binding = 0,
                 .type    = RHI::DescriptorType::SampledImage,
                 .count   = 1,
                 .stages  = RHI::ShaderStage::Fragment},
                {.binding = 1, .type = RHI::DescriptorType::Sampler, .count = 1, .stages = RHI::ShaderStage::Fragment},
        }};

        RHI::BindLayoutDesc desc;
        desc.entries   = entries;
        desc.debugName = "ImGui.TextureLayout";

        const auto layout = bd->device->CreateBindLayout(desc);
        if (!layout)
        {
            Eng::Log::Error("[ImGui RHI] CreateBindLayout failed: {}", RHI::ToString(layout.error()));
            return false;
        }
        bd->textureLayout = *layout;
        return true;
    }

    bool CreateSampler(BackendData *bd)
    {
        RHI::SamplerDesc desc;
        desc.magFilter     = RHI::ImageFilter::Linear;
        desc.minFilter     = RHI::ImageFilter::Linear;
        desc.mipmap        = RHI::MipmapMode::Linear;
        desc.u             = RHI::SamplerAddressMode::ClampToEdge;
        desc.v             = RHI::SamplerAddressMode::ClampToEdge;
        desc.w             = RHI::SamplerAddressMode::ClampToEdge;
        desc.maxAnisotropy = 1.f;
        desc.minLod        = 0.f;
        desc.maxLod        = 1000.f;
        desc.border        = RHI::BorderColor::TransparentBlack;

        const auto sampler = bd->device->CreateSampler(desc);
        if (!sampler)
        {
            Eng::Log::Error("[ImGui RHI] CreateSampler failed: {}", RHI::ToString(sampler.error()));
            return false;
        }
        bd->sampler = *sampler;
        return true;
    }

    // Pipelines declare attachment formats (dynamic rendering), so one pipeline per (color, depth, samples).
    RHI::RhiPipeline GetPipeline(BackendData *bd)
    {
        const uint64_t key = static_cast<uint64_t>(bd->colorFormat) | (static_cast<uint64_t>(bd->depthFormat) << 16) |
                             (static_cast<uint64_t>(bd->samples) << 32);
        if (const auto it = bd->pipelines.find(key); it != bd->pipelines.end())
            return it->second;

        RHI::GraphicsPipelineDesc gd;
        for (const RHI::RhiShader h: bd->shader->GetHandles())
            gd.shaders[gd.shaderCount++] = h;

        gd.layout.sets[0]       = bd->textureLayout;
        gd.layout.setCount      = 1;
        gd.layout.pushConstants = {.stages = RHI::ShaderStage::Vertex, .offset = 0, .size = sizeof(float) * 4};

        const RHI::VertexBinding binding{.binding = 0,
                                         .stride  = static_cast<uint32_t>(sizeof(ImDrawVert)),
                                         .rate    = RHI::VertexInputRate::PerVertex};
        const std::array<RHI::VertexAttribute, 3> attributes{{
                {.location = 0,
                 .binding  = 0,
                 .format   = RHI::VertexFormat::Float2,
                 .offset   = static_cast<uint32_t>(offsetof(ImDrawVert, pos))},
                {.location = 1,
                 .binding  = 0,
                 .format   = RHI::VertexFormat::Float2,
                 .offset   = static_cast<uint32_t>(offsetof(ImDrawVert, uv))},
                {.location = 2,
                 .binding  = 0,
                 .format   = RHI::VertexFormat::UByte4Norm,
                 .offset   = static_cast<uint32_t>(offsetof(ImDrawVert, col))},
        }};
        gd.vertexBindings   = std::span(&binding, 1);
        gd.vertexAttributes = attributes;

        gd.topology         = RHI::PrimitiveTopology::TriangleList;
        gd.raster.cullMode  = RHI::CullMode::None;
        gd.raster.frontFace = RHI::FrontFace::CounterClockwise;
        // depthStencil stays default: no depth test, no depth write.

        gd.blend[0] = {.enable    = true,
                       .srcColor  = RHI::BlendFactor::SrcAlpha,
                       .dstColor  = RHI::BlendFactor::OneMinusSrcAlpha,
                       .colorOp   = RHI::BlendOp::Add,
                       .srcAlpha  = RHI::BlendFactor::One,
                       .dstAlpha  = RHI::BlendFactor::OneMinusSrcAlpha,
                       .alphaOp   = RHI::BlendOp::Add,
                       .writeMask = RHI::ColorWriteMask::All};

        gd.formats.color[0]     = bd->colorFormat;
        gd.formats.colorCount   = 1;
        gd.formats.depthStencil = bd->depthFormat;
        gd.formats.samples      = bd->samples;
        gd.debugName            = "ImGui";

        const auto pipeline = bd->device->CreateGraphicsPipeline(gd);
        if (!pipeline)
        {
            Eng::Log::Error("[ImGui RHI] CreateGraphicsPipeline failed: {}", RHI::ToString(pipeline.error()));
            return {};
        }
        bd->pipelines.emplace(key, *pipeline);
        return *pipeline;
    }

    bool CreateDeviceObjects(BackendData *bd)
    {
        return CreateShader(bd) && CreateTextureLayout(bd) && CreateSampler(bd);
    }

    // ------------------------------------------------------------------------------------------------ textures

    RHI::RhiBindGroup CreateTextureGroup(BackendData *bd, const RHI::RhiImageView view, const RHI::RhiSampler sampler,
                                         const RHI::ImageLayout layout, const char *debugName)
    {
        std::array<RHI::BindGroupEntry, 2> entries{};
        entries[0] = {.binding = 0, .type = RHI::DescriptorType::SampledImage, .view = view, .layout = layout};
        entries[1] = {.binding = 1, .type = RHI::DescriptorType::Sampler, .sampler = sampler};

        RHI::BindGroupDesc desc;
        desc.layout    = bd->textureLayout;
        desc.entries   = entries;
        desc.debugName = debugName;

        const auto group = bd->device->CreateBindGroup(desc);
        if (!group)
        {
            Eng::Log::Error("[ImGui RHI] CreateBindGroup failed: {}", RHI::ToString(group.error()));
            return {};
        }
        return *group;
    }

    void DestroyAtlasTexture(ImTextureData *tex)
    {
        if (auto *t = static_cast<AtlasTexture *>(tex->BackendUserData))
        {
            BackendData *bd = GetBackendData();
            bd->device->Destroy(t->group);
            bd->device->Destroy(t->view);
            bd->device->Destroy(t->image);
            delete t;

            // Clear identifiers and mark as destroyed (so InvalidateDeviceObjects-style paths can run mid-frame).
            tex->SetTexID(ImTexIdInvalid);
            tex->BackendUserData = nullptr;
        }
        tex->SetStatus(ImTextureStatus_Destroyed);
    }

    bool CreateAtlasTexture(BackendData *bd, ImTextureData *tex)
    {
        auto *t = new AtlasTexture();

        RHI::ImageDesc id;
        id.extent      = {static_cast<uint32_t>(tex->Width), static_cast<uint32_t>(tex->Height), 1u};
        id.type        = RHI::ImageType::Image2D;
        id.format      = RHI::ImageFormat::RGBA8Unorm;
        id.usage       = RHI::ImageUsageFlags::Sampled | RHI::ImageUsageFlags::TransferDst;
        id.memory      = RHI::MemoryUsage::DeviceLocal;
        id.samples     = 1;
        id.mipLevels   = 1;
        id.arrayLayers = 1;
        id.anisotropic = false;
        id.debugName   = "ImGui.Atlas";

        const auto image = bd->device->CreateImage(id);
        if (!image)
        {
            Eng::Log::Error("[ImGui RHI] CreateImage failed: {}", RHI::ToString(image.error()));
            delete t;
            return false;
        }
        t->image = *image;

        RHI::ImageViewDesc vd;
        vd.image        = t->image;
        const auto view = bd->device->CreateImageView(vd);
        if (!view)
        {
            Eng::Log::Error("[ImGui RHI] CreateImageView failed: {}", RHI::ToString(view.error()));
            bd->device->Destroy(t->image);
            delete t;
            return false;
        }
        t->view = *view;

        t->group = CreateTextureGroup(bd, t->view, bd->sampler, RHI::ImageLayout::ShaderReadOnly, "ImGui.Atlas");
        if (!t->group)
        {
            bd->device->Destroy(t->view);
            bd->device->Destroy(t->image);
            delete t;
            return false;
        }

        tex->SetTexID(PackTexture(t->group));
        tex->BackendUserData = t;
        return true;
    }

    // Copies the rect (x, y, w, h) of tex->Pixels into the GPU image. `fresh` = the image has never been written
    // (contents are undefined, so there is nothing to preserve in the barrier).
    bool UploadAtlasRect(BackendData *bd, const AtlasTexture &t, const ImTextureData *tex, const int x, const int y,
                         const int w, const int h, const bool fresh)
    {
        RHI::Device &dev = *bd->device;

        const uint32_t pitch = static_cast<uint32_t>(w) * static_cast<uint32_t>(tex->BytesPerPixel);
        const uint64_t size  = static_cast<uint64_t>(pitch) * static_cast<uint64_t>(h);

        RHI::BufferDesc bdesc;
        bdesc.size               = size;
        bdesc.usage              = RHI::BufferUsageFlags::TransferSrc;
        bdesc.memory             = RHI::MemoryUsage::Upload;
        bdesc.persistentlyMapped = true;
        bdesc.debugName          = "ImGui.AtlasStaging";

        const auto staging = dev.CreateBuffer(bdesc);
        if (!staging)
        {
            Eng::Log::Error("[ImGui RHI] staging CreateBuffer failed: {}", RHI::ToString(staging.error()));
            return false;
        }

        std::byte *map = dev.GetMappedPointer(*staging);
        if (!map)
        {
            dev.Destroy(*staging);
            Eng::Log::Error("[ImGui RHI] staging buffer is not host mapped");
            return false;
        }
        for (int row = 0; row < h; ++row)
            std::memcpy(map + static_cast<size_t>(pitch) * row, tex->GetPixelsAt(x, y + row), pitch);
        dev.FlushMappedRange(*staging, 0, size);

        RHI::BufferImageCopy region;
        region.bufferOffset   = 0;
        region.bufferRowPitch = 0; // tightly packed
        region.mip            = 0;
        region.baseLayer      = 0;
        region.layerCount     = 1;
        region.imageOffset    = {static_cast<uint32_t>(x), static_cast<uint32_t>(y), 0u};
        region.imageExtent    = {static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1u};

        const RHI::Result r = dev.ExecuteImmediate(RHI::QueueType::Graphics,
                                                   [&](RHI::CommandList &cmd)
                                                   {
                                                       RHI::ImageBarrier barrier;
                                                       barrier.image  = t.image;
                                                       barrier.before = fresh ? RHI::ResourceState::Undefined
                                                                              : RHI::ResourceState::ShaderResource;
                                                       barrier.after  = RHI::ResourceState::CopyDest;
                                                       cmd.Barrier(std::span(&barrier, 1));

                                                       cmd.CopyBufferToImage(*staging, t.image, std::span(&region, 1));

                                                       barrier.before = RHI::ResourceState::CopyDest;
                                                       barrier.after  = RHI::ResourceState::ShaderResource;
                                                       cmd.Barrier(std::span(&barrier, 1));
                                                   });

        dev.Destroy(*staging);

        if (RHI::Failed(r))
        {
            Eng::Log::Error("[ImGui RHI] texture upload failed: {}", RHI::ToString(r));
            return false;
        }
        return true;
    }

    // ------------------------------------------------------------------------------------------------ buffers

    bool EnsureBuffer(RHI::Device &dev, RHI::RhiBuffer &buffer, uint64_t &capacity, const uint64_t needed,
                      const RHI::BufferUsageFlags usage, const char *name)
    {
        if (buffer && capacity >= needed)
            return true;

        if (buffer)
            dev.Destroy(buffer);
        buffer   = {};
        capacity = 0;

        // 1.5x growth, 64 KiB floor, so a UI that slowly grows doesn't reallocate every frame.
        const uint64_t newCapacity = std::max<uint64_t>(64 * 1024, needed + needed / 2);

        RHI::BufferDesc desc;
        desc.size               = newCapacity;
        desc.usage              = usage;
        desc.memory             = RHI::MemoryUsage::Dynamic;
        desc.persistentlyMapped = true;
        desc.debugName          = name;

        const auto created = dev.CreateBuffer(desc);
        if (!created)
        {
            Eng::Log::Error("[ImGui RHI] {} CreateBuffer({} bytes) failed: {}", name, newCapacity,
                            RHI::ToString(created.error()));
            return false;
        }
        buffer   = *created;
        capacity = newCapacity;
        return true;
    }
} // namespace

// ==================================================================================================== public API

bool ImGui_ImplRhi_Init(const ImGui_ImplRhi_InitInfo &info)
{
    ImGuiIO &io = ImGui::GetIO();
    IM_ASSERT(io.BackendRendererUserData == nullptr && "Already initialized a renderer backend!");

    RHI::Device *device = info.Device ? info.Device : (RHI::HasMainDevice() ? &RHI::MainDevice() : nullptr);
    if (!device)
    {
        Eng::Log::Error("[ImGui RHI] no RHI device (pass one in InitInfo or call RHI::SetMainDevice first)");
        return false;
    }

    auto *bd           = new BackendData();
    bd->info           = info;
    bd->device         = device;
    bd->colorFormat    = info.ColorFormat;
    bd->depthFormat    = info.DepthFormat;
    bd->samples        = info.Samples;
    bd->framesInFlight = std::max(1u, device->GetFramesInFlight());
    bd->frames.resize(bd->framesInFlight);

    io.BackendRendererUserData = bd;
    io.BackendRendererName     = "imgui_impl_rhi";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset; // 64k+ vertex meshes with 16-bit indices
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;  // dynamic font atlas

    ImGuiPlatformIO &platformIo = ImGui::GetPlatformIO();
    const uint32_t maxTex       = device->GetLimits().maxImageDimension2D;
    if (maxTex != 0)
    {
        platformIo.Renderer_TextureMaxWidth  = static_cast<int>(maxTex);
        platformIo.Renderer_TextureMaxHeight = static_cast<int>(maxTex);
    }

    if (!CreateDeviceObjects(bd))
    {
        ImGui_ImplRhi_Shutdown();
        return false;
    }

    if (info.InstallImGuiBridge)
    {
        RHI::ImGuiBridge::AddTexture = [](const RHI::RhiSampler sampler, const RHI::RhiImageView view,
                                          const RHI::ImageLayout layout) -> uint64_t
        { return ImGui_ImplRhi_AddTexture(sampler, view, layout); };
        bd->bridgeInstalled = true;
    }
    return true;
}

void ImGui_ImplRhi_Shutdown()
{
    BackendData *bd = GetBackendData();
    IM_ASSERT(bd != nullptr && "No renderer backend to shutdown, or already shutdown?");
    if (!bd)
        return;

    ImGuiIO &io                 = ImGui::GetIO();
    ImGuiPlatformIO &platformIo = ImGui::GetPlatformIO();
    RHI::Device &dev            = *bd->device;

    if (bd->bridgeInstalled)
        RHI::ImGuiBridge::AddTexture = nullptr;

    // Nothing recorded by this backend may still be executing when its resources go away.
    dev.WaitIdle();

    // Textures ImGui created through us and nobody else references any more.
    for (ImTextureData *tex: platformIo.Textures)
        if (tex->RefCount == 1)
            DestroyAtlasTexture(tex);

    for (FrameBuffers &fb: bd->frames)
    {
        if (fb.vertex)
            dev.Destroy(fb.vertex);
        if (fb.index)
            dev.Destroy(fb.index);
    }
    for (const auto &[key, pipeline]: bd->pipelines)
        dev.Destroy(pipeline);
    if (bd->sampler)
        dev.Destroy(bd->sampler);
    if (bd->textureLayout)
        dev.Destroy(bd->textureLayout);
    bd->shader.reset();

    io.BackendRendererName     = nullptr;
    io.BackendRendererUserData = nullptr;
    io.BackendFlags &= ~(ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures);
    platformIo.ClearRendererHandlers();
    delete bd;
}

void ImGui_ImplRhi_NewFrame()
{
    BackendData *bd = GetBackendData();
    IM_ASSERT(bd != nullptr && "Context or backend not initialized? Did you call ImGui_ImplRhi_Init()?");
    if (!bd)
        return;

    // The frames-in-flight count is a cvar at the engine layer; follow it so texture destruction stays safe.
    bd->framesInFlight = std::max(1u, bd->device->GetFramesInFlight());
}

void ImGui_ImplRhi_SetTargetFormats(const RHI::ImageFormat color, const RHI::ImageFormat depth, const uint32_t samples)
{
    BackendData *bd = GetBackendData();
    IM_ASSERT(bd != nullptr);
    if (!bd)
        return;
    bd->colorFormat = color;
    bd->depthFormat = depth;
    bd->samples     = samples;
}

void ImGui_ImplRhi_UpdateTexture(ImTextureData *tex)
{
    if (tex->Status == ImTextureStatus_OK)
        return;

    BackendData *bd = GetBackendData();
    IM_ASSERT(bd != nullptr);
    if (!bd)
        return;

    if (tex->Status == ImTextureStatus_WantCreate && tex->BackendUserData == nullptr)
    {
        IM_ASSERT(tex->Format == ImTextureFormat_RGBA32);
        if (!CreateAtlasTexture(bd, tex))
            return; // stays WantCreate, retried next frame
    }

    if (tex->Status == ImTextureStatus_WantCreate || tex->Status == ImTextureStatus_WantUpdates)
    {
        auto *t           = static_cast<AtlasTexture *>(tex->BackendUserData);
        const bool create = tex->Status == ImTextureStatus_WantCreate;

        // Full texture on create (also clears it), the dirty rect on update. We only ever write regions that
        // have never been sampled before, so no extra sync against in-flight frames is needed.
        const int x = create ? 0 : tex->UpdateRect.x;
        const int y = create ? 0 : tex->UpdateRect.y;
        const int w = create ? tex->Width : tex->UpdateRect.w;
        const int h = create ? tex->Height : tex->UpdateRect.h;

        if (!UploadAtlasRect(bd, *t, tex, x, y, w, h, create))
            return;
        tex->SetStatus(ImTextureStatus_OK);
    }

    if (tex->Status == ImTextureStatus_WantDestroy && tex->UnusedFrames >= static_cast<int>(bd->framesInFlight))
        DestroyAtlasTexture(tex);
}

uint64_t ImGui_ImplRhi_AddTexture(RHI::RhiSampler sampler, const RHI::RhiImageView view, const RHI::ImageLayout layout)
{
    BackendData *bd = GetBackendData();
    if (!bd || !view)
        return ImTexIdInvalid;

    const RHI::RhiBindGroup group =
            CreateTextureGroup(bd, view, sampler ? sampler : bd->sampler, layout, "ImGui.UserTexture");
    return group ? PackTexture(group) : ImTexIdInvalid;
}

void ImGui_ImplRhi_RemoveTexture(const uint64_t tex_id)
{
    BackendData *bd = GetBackendData();
    if (!bd || tex_id == ImTexIdInvalid)
        return;
    bd->device->Destroy(UnpackTexture(tex_id));
}

void ImGui_ImplRhi_DrawCallback_ResetRenderState(const ImDrawList *, const ImDrawCmd *)
{
    // Intentionally empty: RenderDrawData compares against this address and re-runs its state setup.
}

void ImGui_ImplRhi_RenderDrawData(ImDrawData *draw_data, RHI::CommandList &cmd)
{
    // Avoid rendering when minimized; scale coordinates for retina displays (screen != framebuffer coordinates).
    const int fb_width  = static_cast<int>(draw_data->DisplaySize.x * draw_data->FramebufferScale.x);
    const int fb_height = static_cast<int>(draw_data->DisplaySize.y * draw_data->FramebufferScale.y);
    if (fb_width <= 0 || fb_height <= 0)
        return;

    BackendData *bd = GetBackendData();
    IM_ASSERT(bd != nullptr && "Did you call ImGui_ImplRhi_Init()?");
    if (!bd)
        return;

    // Catch up with texture updates. Usually the list has one element with an OK status: nothing to do.
    if (draw_data->Textures != nullptr)
        for (ImTextureData *tex: *draw_data->Textures)
            if (tex->Status != ImTextureStatus_OK)
                ImGui_ImplRhi_UpdateTexture(tex);

    if (draw_data->TotalVtxCount <= 0 || draw_data->TotalIdxCount <= 0)
        return;

    RHI::Device &dev                = *bd->device;
    const RHI::RhiPipeline pipeline = GetPipeline(bd);
    if (!pipeline)
        return;

    // ---- upload vertices/indices into this frame slot's buffers
    const uint32_t slot = dev.GetFrameSlot();
    if (slot >= bd->frames.size())
        bd->frames.resize(slot + 1);
    FrameBuffers &fb = bd->frames[slot];

    const uint64_t vertexBytes = static_cast<uint64_t>(draw_data->TotalVtxCount) * sizeof(ImDrawVert);
    const uint64_t indexBytes  = static_cast<uint64_t>(draw_data->TotalIdxCount) * sizeof(ImDrawIdx);
    if (!EnsureBuffer(dev, fb.vertex, fb.vertexCapacity, vertexBytes, RHI::BufferUsageFlags::Vertex,
                      "ImGui.Vertices") ||
        !EnsureBuffer(dev, fb.index, fb.indexCapacity, indexBytes, RHI::BufferUsageFlags::Index, "ImGui.Indices"))
        return;

    auto *vtxDst = reinterpret_cast<ImDrawVert *>(dev.GetMappedPointer(fb.vertex));
    auto *idxDst = reinterpret_cast<ImDrawIdx *>(dev.GetMappedPointer(fb.index));
    if (!vtxDst || !idxDst)
    {
        Eng::Log::Error("[ImGui RHI] vertex/index buffers are not host mapped");
        return;
    }
    for (const ImDrawList *drawList: draw_data->CmdLists)
    {
        std::memcpy(vtxDst, drawList->VtxBuffer.Data, drawList->VtxBuffer.Size * sizeof(ImDrawVert));
        std::memcpy(idxDst, drawList->IdxBuffer.Data, drawList->IdxBuffer.Size * sizeof(ImDrawIdx));
        vtxDst += drawList->VtxBuffer.Size;
        idxDst += drawList->IdxBuffer.Size;
    }
    dev.FlushMappedRange(fb.vertex, 0, vertexBytes);
    dev.FlushMappedRange(fb.index, 0, indexBytes);

    // ---- render state shared with draw callbacks
    ImGui_ImplRhi_RenderState renderState;
    renderState.Cmd                 = &cmd;
    ImGuiPlatformIO &platformIo     = ImGui::GetPlatformIO();
    platformIo.Renderer_RenderState = &renderState;

    // Visible ImGui space runs from DisplayPos (top left) to DisplayPos + DisplaySize (bottom right). DisplayPos is
    // (0, 0) for single-viewport apps.
    const auto setupRenderState = [&]
    {
        cmd.BindGraphicsPipeline(pipeline);

        const RHI::RhiBuffer vertexBuffers[1] = {fb.vertex};
        const uint64_t vertexOffsets[1]       = {0};
        cmd.BindVertexBuffers(0, vertexBuffers, vertexOffsets);
        cmd.BindIndexBuffer(fb.index, 0, sizeof(ImDrawIdx) == 2 ? RHI::IndexType::U16 : RHI::IndexType::U32);

        cmd.SetViewport(RHI::Viewport{0.f, 0.f, static_cast<float>(fb_width), static_cast<float>(fb_height), 0.f, 1.f});

        float constants[4];
        constants[0] = 2.0f / draw_data->DisplaySize.x; // scale
        constants[1] = 2.0f / draw_data->DisplaySize.y;
        constants[2] = -1.0f - draw_data->DisplayPos.x * constants[0]; // translate
        constants[3] = -1.0f - draw_data->DisplayPos.y * constants[1];
        cmd.PushConstants(RHI::ShaderStage::Vertex, 0, std::as_bytes(std::span<const float>(constants, 4)));
    };
    setupRenderState();

    // Project scissor/clipping rectangles into framebuffer space.
    const SF::Engine::Vec2 clipOff   = draw_data->DisplayPos;
    const SF::Engine::Vec2 clipScale = draw_data->FramebufferScale;

    // Render command lists. All buffers are merged into one, so we keep our own offsets into them.
    RHI::RhiBindGroup lastTexture{};
    int globalVtxOffset = 0;
    int globalIdxOffset = 0;
    for (const ImDrawList *drawList: draw_data->CmdLists)
    {
        for (int i = 0; i < drawList->CmdBuffer.Size; ++i)
        {
            const ImDrawCmd *pcmd = &drawList->CmdBuffer[i];

            if (pcmd->UserCallback != nullptr)
            {
                bool reset = pcmd->UserCallback == ImGui_ImplRhi_DrawCallback_ResetRenderState;
#ifdef ImDrawCallback_ResetRenderState
                reset = reset || pcmd->UserCallback == ImDrawCallback_ResetRenderState;
#endif
                if (reset)
                    setupRenderState();
                else
                    pcmd->UserCallback(drawList, pcmd);

                lastTexture = {}; // a callback may have rebound anything
                continue;
            }

            SF::Engine::Vec2 clipMin((pcmd->ClipRect.x - clipOff.x) * clipScale.x,
                                     (pcmd->ClipRect.y - clipOff.y) * clipScale.y);
            SF::Engine::Vec2 clipMax((pcmd->ClipRect.z - clipOff.x) * clipScale.x,
                                     (pcmd->ClipRect.w - clipOff.y) * clipScale.y);

            // Clamp to the framebuffer: scissors may not extend out of bounds.
            clipMin.x = std::max(clipMin.x, 0.0f);
            clipMin.y = std::max(clipMin.y, 0.0f);
            clipMax.x = std::min(clipMax.x, static_cast<float>(fb_width));
            clipMax.y = std::min(clipMax.y, static_cast<float>(fb_height));
            if (clipMax.x <= clipMin.x || clipMax.y <= clipMin.y)
                continue;

            const uint64_t texId = pcmd->GetTexID();
            if (texId == ImTexIdInvalid)
                continue;

            cmd.SetScissor(RHI::Rect2D{static_cast<int32_t>(clipMin.x), static_cast<int32_t>(clipMin.y),
                                       static_cast<uint32_t>(clipMax.x - clipMin.x),
                                       static_cast<uint32_t>(clipMax.y - clipMin.y)});

            const RHI::RhiBindGroup texture = UnpackTexture(texId);
            if (texture != lastTexture)
            {
                cmd.BindGroup(0, texture);
                lastTexture = texture;
            }

            cmd.DrawIndexed(pcmd->ElemCount, 1, pcmd->IdxOffset + globalIdxOffset,
                            static_cast<int32_t>(pcmd->VtxOffset) + globalVtxOffset, 0);
        }
        globalIdxOffset += drawList->IdxBuffer.Size;
        globalVtxOffset += drawList->VtxBuffer.Size;
    }
    platformIo.Renderer_RenderState = nullptr;

    // Our last scissor would leak into whatever records next in this scope: restore a full-target one.
    cmd.SetScissor(RHI::Rect2D{0, 0, static_cast<uint32_t>(fb_width), static_cast<uint32_t>(fb_height)});
}
