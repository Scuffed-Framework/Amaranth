#pragma once

#include <memory>

#include <Rendering/RHI/Descriptors/BindGroup.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Memory/UniformBuffer.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>

#include "../AtmosphereParams.hpp"

namespace SF::Engine
{
    //  aerialPerspColorRGBTransR_  rgba16f  3-D   .rgb = inscatter, .a = T.r
    //  aerialPerspTransGB_         rg16f    3-D   .rg  = T.gb
    //  aerialPerspRange_           r32f     2-D   per-XY-texel distToTravel
    //
    //  Re-baked every frame by AtmosphereSFERenderpass, which declares the three images as graph resources it
    //  writes and calls Record() from its execute function; the graph provides the transitions and barriers
    //  (consumers read the volume from compute (Atmosphere.shader, RaymarchClouds.shader) as well as fragment
    //  shaders, which is simply what "sampled" means to the graph).
    //  The bake is cheap: 4x4 workgroups x 32 slice iterations = negligible GPU time.
    class AerialPerspectiveLUT
    {
    public:
        explicit AerialPerspectiveLUT(Image2d *transmittanceLUT, Image2d *msLUT, uint32_t width = 32,
                                      uint32_t height = 32, uint32_t depth = 32) :
            width_(width), height_(height), depth_(depth)
        {
            using U = RHI::ImageUsageFlags;

            ubo_ = std::make_unique<UniformBuffer>(sizeof(AtmosphereFrameUBO));

            aerialPerspColorRGBTransR_ =
                    std::make_unique<Image3d>(Ui32Vec3{width_, height_, depth_}, RHI::ImageFormat::RGBA16Float,
                                              RHI::ImageLayout::ShaderReadOnly, U::Storage | U::Sampled);

            aerialPerspTransGB_ =
                    std::make_unique<Image3d>(Ui32Vec3{width_, height_, depth_}, RHI::ImageFormat::RG16Float,
                                              RHI::ImageLayout::ShaderReadOnly, U::Storage | U::Sampled);

            aerialPerspRange_ = std::make_unique<Image2d>(Ui32Vec2{width_, height_}, RHI::ImageFormat::R32Float,
                                                          RHI::ImageLayout::ShaderReadOnly, U::Storage | U::Sampled);

            pipeline_ = std::make_unique<ComputePipeline>("Shaders/Atmosphere/AerialPerspectiveLUT.shader"_asset);
            group_    = std::make_unique<BindGroup>(*pipeline_);

            const RHI::BindGroupEntry entries[] = {
                    ubo_->GetBindEntry(0),
                    aerialPerspColorRGBTransR_->GetBindEntry(1, RHI::DescriptorType::StorageImage),
                    aerialPerspTransGB_->GetBindEntry(2, RHI::DescriptorType::StorageImage),
                    aerialPerspRange_->GetBindEntry(3, RHI::DescriptorType::StorageImage),
                    transmittanceLUT->GetBindEntry(4, RHI::DescriptorType::CombinedImageSampler),
                    msLUT->GetBindEntry(5, RHI::DescriptorType::CombinedImageSampler),
            };
            group_->Update(entries);
        }

        [[nodiscard]] Image3d *GetAerialPerspectiveColorRGBTransR() const { return aerialPerspColorRGBTransR_.get(); }
        [[nodiscard]] Image3d *GetAerialPerspectiveTransGB() const { return aerialPerspTransGB_.get(); }
        [[nodiscard]] Image2d *GetAerialPerspectiveRange() const { return aerialPerspRange_.get(); }

        /// Uploads the frame data and dispatches. The three images must be in the General layout (the graph does
        /// that around AtmosphereSFERenderpass).
        void Record(RHI::CommandList &cmd, const AtmosphereFrameUBO &frameData)
        {
            ubo_->Update(frameData);

            pipeline_->Bind(cmd);
            group_->Bind(cmd);
            cmd.Dispatch((width_ + 7) / 8, (height_ + 7) / 8, 1);
        }

        /// Blocking bake for startup, so the volumes hold valid data before the first frame samples them.
        void BakeImmediate(const AtmosphereFrameUBO &frameData)
        {
            RHI::MainDevice().ExecuteImmediate(
                    RHI::QueueType::Graphics,
                    [&](RHI::CommandList &cmd)
                    {
                        using L = RHI::ImageLayout;
                        Image::Barrier(cmd, *aerialPerspColorRGBTransR_, L::ShaderReadOnly, L::General);
                        Image::Barrier(cmd, *aerialPerspTransGB_, L::ShaderReadOnly, L::General);
                        Image::Barrier(cmd, *aerialPerspRange_, L::ShaderReadOnly, L::General);

                        Record(cmd, frameData);

                        Image::Barrier(cmd, *aerialPerspColorRGBTransR_, L::General, L::ShaderReadOnly);
                        Image::Barrier(cmd, *aerialPerspTransGB_, L::General, L::ShaderReadOnly);
                        Image::Barrier(cmd, *aerialPerspRange_, L::General, L::ShaderReadOnly);
                    });
        }

    private:
        uint32_t width_, height_, depth_;

        std::unique_ptr<UniformBuffer> ubo_;
        std::unique_ptr<Image3d> aerialPerspColorRGBTransR_;
        std::unique_ptr<Image3d> aerialPerspTransGB_;
        std::unique_ptr<Image2d> aerialPerspRange_;
        std::unique_ptr<ComputePipeline> pipeline_;
        std::unique_ptr<BindGroup> group_;
    };
} // namespace SF::Engine
