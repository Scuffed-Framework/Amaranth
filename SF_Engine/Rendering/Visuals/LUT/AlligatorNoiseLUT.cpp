#include "AlligatorNoiseLUT.hpp"
#include <Rendering/RenderSystem.hpp>

namespace SF::Engine
{
    AlligatorNoiseLUT::AlligatorNoiseLUT(uint32_t size)
    {
        texture_ = std::make_unique<Image3d>(UVec3{size, size, size}, RHI::ImageFormat::RGBA8Unorm,
                                             RHI::ImageLayout::General,
                                             RHI::ImageUsageFlags::Storage | RHI::ImageUsageFlags::Sampled);

        pipeline_ = std::make_unique<ComputePipeline>("Shaders/Noise/AlligatorNoiseLUT.shader"_asset);

        descSet_ = std::make_unique<BindGroup>(*pipeline_);

        RHI::BindGroupEntry entry{};
        entry.view    = texture_->GetView();
        entry.binding = 1;
        entry.layout  = RHI::ImageLayout::General;
        entry.type    = RHI::DescriptorType::StorageImage;

        descSet_->Update({entry});
    }

    void AlligatorNoiseLUT::Bake(RHI::CommandList &cmd)
    {
        // On re-bake the image may already be SHADER_READ_ONLY_OPTIMAL; transition back.
        if (baked_)
        {
            Image::Barrier(cmd, *texture_, RHI::ImageLayout::ShaderReadOnly, RHI::ImageLayout::General, 1, 0, 1, 0);
        }

        pipeline_->Bind(cmd);
        descSet_->Bind(cmd);

        auto ext = texture_->GetExtent();
        cmd.Dispatch(ext.x / 4, ext.y / 4, ext.z / 4);

        Image::Barrier(cmd, *texture_, RHI::ImageLayout::General, RHI::ImageLayout::ShaderReadOnly, 1, 0, 1, 0);

        baked_ = true;
        texture_->SetLayout(RHI::ImageLayout::ShaderReadOnly);
    }
} // namespace SF::Engine
