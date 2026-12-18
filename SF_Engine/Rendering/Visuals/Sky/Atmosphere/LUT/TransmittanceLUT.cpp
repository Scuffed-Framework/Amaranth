#include "TransmittanceLUT.hpp"

namespace SF::Engine
{
    TransmittanceLUT::TransmittanceLUT(const uint32_t w, const uint32_t h)
    {
        texture_ = std::make_unique<Image2d>(Ui32Vec2{w, h}, RHI::ImageFormat::RGBA16Float,
                                             RHI::ImageLayout::ShaderReadOnly,
                                             RHI::ImageUsageFlags::Storage | RHI::ImageUsageFlags::Sampled,
                                             RHI::ImageFilter::Linear, RHI::SamplerAddressMode::ClampToEdge,
                                             /*arrayLayers=*/0, /*samples=*/1, /*anisotropic=*/false,
                                             /*mipmap=*/false);

        pipeline_ = std::make_unique<ComputePipeline>("Shaders/Atmosphere/TransmittanceLUT.shader"_asset);
        group_    = std::make_unique<BindGroup>(*pipeline_);

        // Storage image at set=0, binding=0
        group_->Update(texture_->GetBindEntry(0, RHI::DescriptorType::StorageImage));
    }

    void TransmittanceLUT::Bake()
    {
        const Ui32Vec2 size = texture_->GetSize();

        RHI::MainDevice().ExecuteImmediate(
                RHI::QueueType::Graphics,
                [&](RHI::CommandList &cmd)
                {
                    Image::Barrier(cmd, *texture_, RHI::ImageLayout::ShaderReadOnly, RHI::ImageLayout::General);

                    pipeline_->Bind(cmd);
                    group_->Bind(cmd);
                    cmd.Dispatch((size.x + 7) / 8, (size.y + 7) / 8, 1);

                    Image::Barrier(cmd, *texture_, RHI::ImageLayout::General, RHI::ImageLayout::ShaderReadOnly);
                });
    }
} // namespace SF::Engine
