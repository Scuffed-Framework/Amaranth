#include "BlueNoiseLUT.hpp"
#include <Rendering/RenderSystem.hpp>

#include "Rendering/RHI/Descriptors/BindGroupBuilder.hpp"

namespace SF::Engine
{
    BlueNoiseLUT::BlueNoiseLUT(uint32_t size) : size_(size)
    {
        texture_ = std::make_unique<Image2d>(UVec2{size_, size_}, RHI::ImageFormat::R16Float, RHI::ImageLayout::General,
                                             RHI::ImageUsageFlags::Storage | RHI::ImageUsageFlags::Sampled,
                                             RHI::ImageFilter::Linear, RHI::SamplerAddressMode::Repeat, 1, 1, false);
        CreatePipeline();
    }

    void BlueNoiseLUT::CreatePipeline()
    {
        pipeline_ = std::make_unique<ComputePipeline>("Shaders/Noise/BlueNoiseLUT.shader"_asset);
        descSet_  = std::make_unique<BindGroup>(*pipeline_);
        BindGroupWriteBuilder(*descSet_, *pipeline_)
                .Image(0, texture_->GetView(), RHI::ImageLayout::General, RHI::DescriptorType::StorageImage)
                .Build()
                .Apply();
    }

    void BlueNoiseLUT::Bake(RHI::CommandList &cmd)
    {
        if (baked_)
            Image::TransitionImageLayout(texture_->GetImage(), RHI::ImageLayout::Undefined, RHI::ImageLayout::General,
                                         0, 0, 0, 0);

        pipeline_->Bind(cmd);
        descSet_->Bind(cmd);
        cmd.Dispatch((size_ + 7) / 8, (size_ + 7) / 8, 1);

        Image::TransitionImageLayout(texture_->GetImage(), RHI::ImageLayout::General, RHI::ImageLayout::ShaderReadOnly,
                                     0, 0, 0, 0);

        texture_->SetLayout(RHI::ImageLayout::ShaderReadOnly);
        baked_ = true;
    }
} // namespace SF::Engine
