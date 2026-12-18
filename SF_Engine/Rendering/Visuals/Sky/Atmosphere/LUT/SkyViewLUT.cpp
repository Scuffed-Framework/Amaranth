#include "SkyViewLUT.hpp"

namespace SF::Engine
{
    SkyViewLUT::SkyViewLUT(Image2d *transmittanceLUT, Image2d *multiScatterLUT, const uint32_t w, const uint32_t h)
    {
        texture_ = std::make_unique<Image2d>(Ui32Vec2{w, h}, RHI::ImageFormat::RGBA16Float,
                                             RHI::ImageLayout::ShaderReadOnly,
                                             RHI::ImageUsageFlags::Storage | RHI::ImageUsageFlags::Sampled,
                                             RHI::ImageFilter::Linear, RHI::SamplerAddressMode::ClampToEdge,
                                             /*arrayLayers=*/0, /*samples=*/1, /*anisotropic=*/false,
                                             /*mipmap=*/false);

        ubo_      = std::make_unique<UniformBuffer>(sizeof(SkyViewPushConstants));
        pipeline_ = std::make_unique<ComputePipeline>("Shaders/Atmosphere/SkyViewLUT.shader"_asset);
        group_    = std::make_unique<BindGroup>(*pipeline_);

        const RHI::BindGroupEntry entries[] = {
                transmittanceLUT->GetBindEntry(0, RHI::DescriptorType::CombinedImageSampler),
                multiScatterLUT->GetBindEntry(1, RHI::DescriptorType::CombinedImageSampler),
                texture_->GetBindEntry(2, RHI::DescriptorType::StorageImage),
                ubo_->GetBindEntry(3),
        };
        group_->Update(entries);
    }

    void SkyViewLUT::Record(RHI::CommandList &cmd)
    {
        ubo_->Update(push_); // params via UBO instead of push constants

        pipeline_->Bind(cmd);
        group_->Bind(cmd);

        const Ui32Vec3 ext = texture_->GetExtent();
        cmd.Dispatch((ext.x + 7) / 8, (ext.y + 7) / 8, 1);
    }
} // namespace SF::Engine
