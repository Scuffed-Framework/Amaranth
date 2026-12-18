#include "MultiScatterLUT.hpp"

namespace SF::Engine
{
    MultiScatterLUT::MultiScatterLUT(Image2d *transmittanceLUT, const uint32_t w, const uint32_t h)
    {
        texture_ = std::make_unique<Image2d>(Ui32Vec2{w, h}, RHI::ImageFormat::RGBA16Float,
                                             RHI::ImageLayout::ShaderReadOnly,
                                             RHI::ImageUsageFlags::Storage | RHI::ImageUsageFlags::Sampled,
                                             RHI::ImageFilter::Linear, RHI::SamplerAddressMode::ClampToEdge,
                                             /*arrayLayers=*/0, /*samples=*/1, /*anisotropic=*/false,
                                             /*mipmap=*/false);

        pipeline_ = std::make_unique<ComputePipeline>("Shaders/Atmosphere/MultiScatterLUT.shader"_asset);
        group_    = std::make_unique<BindGroup>(*pipeline_);

        const RHI::BindGroupEntry entries[] = {
                transmittanceLUT->GetBindEntry(0, RHI::DescriptorType::CombinedImageSampler),
                texture_->GetBindEntry(1, RHI::DescriptorType::StorageImage),
        };
        group_->Update(entries);
    }

    void MultiScatterLUT::Bake()
    {
        const Ui32Vec3 ext = texture_->GetExtent();

        RHI::MainDevice().ExecuteImmediate(
                RHI::QueueType::Graphics,
                [&](RHI::CommandList &cmd)
                {
                    Image::Barrier(cmd, *texture_, RHI::ImageLayout::ShaderReadOnly, RHI::ImageLayout::General);

                    pipeline_->Bind(cmd);
                    group_->Bind(cmd);
                    cmd.Dispatch(ext.x, ext.y, 1); // one workgroup per texel

                    Image::Barrier(cmd, *texture_, RHI::ImageLayout::General, RHI::ImageLayout::ShaderReadOnly);
                });
    }
} // namespace SF::Engine
