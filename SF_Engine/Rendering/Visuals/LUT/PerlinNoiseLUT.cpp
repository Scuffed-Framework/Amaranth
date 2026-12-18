#include "PerlinNoiseLUT.hpp"
#include <Rendering/RHI/Descriptors/BindGroupBuilder.hpp>
#include <Rendering/RenderSystem.hpp>

namespace SF::Engine
{
    PerlinNoiseLUT::PerlinNoiseLUT(const uint32_t size)
    {
        texture_ = std::make_unique<Image2d>(UVec3{size, size, 0}, RHI::ImageFormat::R8Unorm, RHI::ImageLayout::General,
                                             RHI::ImageUsageFlags::Storage | RHI::ImageUsageFlags::Sampled);

        pipeline_ = std::make_unique<ComputePipeline>("Shaders/Noise/PerlinNoiseLUT.shader"_asset);

        descSet_ = std::make_unique<BindGroup>(*pipeline_);

        BindGroupWriteBuilder(*descSet_, *pipeline_)
                .Image(0, texture_->GetView(), RHI::ImageLayout::General, RHI::DescriptorType::StorageImage)
                .Build()
                .Apply();
    }

    void PerlinNoiseLUT::Bake(RHI::CommandList &cmd)
    {
        // On re-bake the image may already be SHADER_READ_ONLY_OPTIMAL; transition back.
        if (baked_)
        {

            Image::Barrier(cmd, *texture_, RHI::ImageLayout::ShaderReadOnly, RHI::ImageLayout::General, 1, 0, 1);
        }

        pipeline_->Bind(cmd);
        descSet_->Bind(cmd);

        auto ext = texture_->GetExtent();
        cmd.Dispatch(ext.x, ext.y, 1);

        Image::Barrier(cmd, *texture_, RHI::ImageLayout::General, RHI::ImageLayout::ShaderReadOnly, 1, 0, 1, 0);

        baked_ = true;
        texture_->SetLayout(RHI::ImageLayout::ShaderReadOnly);
    }

    PerlinWorleyNoiseLUT::PerlinWorleyNoiseLUT(uint32_t size) : size_(size)
    {
        texture_ = std::make_unique<Image3d>(UVec3{size_, size_, size_}, RHI::ImageFormat::RGBA8Unorm,
                                             RHI::ImageLayout::General,
                                             RHI::ImageUsageFlags::Storage | RHI::ImageUsageFlags::Sampled,
                                             RHI::ImageFilter::Linear, RHI::SamplerAddressMode::Repeat, 1, 1, false);
        CreatePipeline();
    }

    void PerlinWorleyNoiseLUT::CreatePipeline()
    {
        pipeline_ = std::make_unique<ComputePipeline>("Shaders/Noise/PerlinWorleyNoiseLUT.shader"_asset);
        descSet_  = std::make_unique<BindGroup>(*pipeline_);
        BindGroupWriteBuilder(*descSet_, *pipeline_)
                .Image(0, texture_->GetView(), RHI::ImageLayout::General, RHI::DescriptorType::StorageImage)
                .Build()
                .Apply();
    }

    void PerlinWorleyNoiseLUT::Bake(RHI::CommandList &cmd)
    {
        if (baked_)
            Image::TransitionImageLayout(texture_->GetImage(), RHI::ImageLayout::Undefined, RHI::ImageLayout::General,
                                         0, 0, 0, 0);

        pipeline_->Bind(cmd);
        descSet_->Bind(cmd);
        const uint32_t g = (size_ + 3) / 4;
        cmd.Dispatch(g, g, g);

        Image::TransitionImageLayout(texture_->GetImage(), RHI::ImageLayout::General, RHI::ImageLayout::ShaderReadOnly,
                                     0, 0, 0, 0);
        texture_->SetLayout(RHI::ImageLayout::ShaderReadOnly);
        baked_ = true;
    }
} // namespace SF::Engine
