#pragma once

#include <algorithm>
#include <memory>

#include <Rendering/RHI/Descriptors/BindGroup.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Memory/UniformBuffer.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>

namespace SF::Engine
{
    struct WeatherParams
    {
        uint32_t resolution = 1024;
        float coverageScale = 4.0f;
        float heightScale   = 1.0f;  // << coverageScale; height varies more slowly
        float typeScale     = 0.25f; // << heightScale; whole fronts share a type
        float coverageBias  = 0.0f;
        float _pad[3]{}; // std140 cbuffer alignment
    };

    /**
     * @brief The cloud noise textures (base/detail volumes, curl, weather map). Static: generated once at
     * construction (blocking), left in the ShaderReadOnly resting layout, then only ever sampled. Because they never
     * change after startup the frame graph does not need to know about them; passes bind them directly.
     */
    class CloudNoiseLUTs
    {
    public:
        explicit CloudNoiseLUTs(uint32_t width = 32, uint32_t height = 32, uint32_t depth = 1)
        {
            using U = RHI::ImageUsageFlags;
            using F = RHI::ImageFormat;

            // Base/detail volumes carry a mip chain (generated in Bake) so the cloud march can sample the mip that
            // matches its step size instead of aliasing sub-step noise into per-pixel speckle. Transfer usage: the
            // chain is built with blits.
            constexpr auto kVolumeUsage = U::Storage | U::Sampled | U::TransferSrc | U::TransferDst;

            BaseNoiseTexture_ = std::make_unique<Image3d>(
                    Ui32Vec3{width, height, depth}, F::R8Unorm, RHI::ImageLayout::ShaderReadOnly, kVolumeUsage,
                    RHI::ImageFilter::Linear, RHI::SamplerAddressMode::Repeat, 1, false, true);

            DetailNoiseTexture_ = std::make_unique<Image3d>(
                    Ui32Vec3{width, height, depth}, F::R8Unorm, RHI::ImageLayout::ShaderReadOnly, kVolumeUsage,
                    RHI::ImageFilter::Linear, RHI::SamplerAddressMode::Repeat, 1, false, true);

            CurlNoiseTexture_ = std::make_unique<Image2d>(Ui32Vec2{width, height}, F::RGBA8Unorm,
                                                          RHI::ImageLayout::ShaderReadOnly, U::Storage | U::Sampled);

            WeatherTexture_ = std::make_unique<Image2d>(Ui32Vec2{params_.resolution, params_.resolution}, F::RGBA8Unorm,
                                                        RHI::ImageLayout::ShaderReadOnly, U::Storage | U::Sampled);

            uboD_ = std::make_unique<UniformBuffer>(sizeof(WeatherParams));
            uboD_->Update(params_);

            pipelineA_ = std::make_unique<ComputePipeline>("Shaders/Clouds/BaseNoise.shader"_asset);
            pipelineB_ = std::make_unique<ComputePipeline>("Shaders/Clouds/DetailNoise.shader"_asset);
            pipelineC_ = std::make_unique<ComputePipeline>("Shaders/Clouds/CurlNoise.shader"_asset);
            pipelineD_ = std::make_unique<ComputePipeline>("Shaders/Clouds/WeatherMap.shader"_asset);

            groupA_ = std::make_unique<BindGroup>(*pipelineA_);
            groupB_ = std::make_unique<BindGroup>(*pipelineB_);
            groupC_ = std::make_unique<BindGroup>(*pipelineC_);
            groupD_ = std::make_unique<BindGroup>(*pipelineD_);

            groupA_->Update(BaseNoiseTexture_->GetBindEntry(0, RHI::DescriptorType::StorageImage));
            groupB_->Update(DetailNoiseTexture_->GetBindEntry(0, RHI::DescriptorType::StorageImage));
            groupC_->Update(CurlNoiseTexture_->GetBindEntry(0, RHI::DescriptorType::StorageImage));
            const RHI::BindGroupEntry weather[] = {
                    WeatherTexture_->GetBindEntry(0, RHI::DescriptorType::StorageImage),
                    uboD_->GetBindEntry(1),
            };
            groupD_->Update(weather);

            Bake();
        }

        [[nodiscard]] Image3d *GetBaseTexture() const { return BaseNoiseTexture_.get(); }
        [[nodiscard]] Image3d *GetDetailTexture() const { return DetailNoiseTexture_.get(); }
        [[nodiscard]] Image2d *GetCurlTexture() const { return CurlNoiseTexture_.get(); }
        [[nodiscard]] Image2d *GetWeatherTexture() const { return WeatherTexture_.get(); }

        /// (Re)generates every texture and blocks until done.
        void Bake()
        {
            RHI::MainDevice().ExecuteImmediate(
                    RHI::QueueType::Graphics,
                    [this](RHI::CommandList &cmd)
                    {
                        using L         = RHI::ImageLayout;
                        Image *images[] = {BaseNoiseTexture_.get(), DetailNoiseTexture_.get(), CurlNoiseTexture_.get(),
                                           WeatherTexture_.get()};
                        for (Image *img: images)
                            Image::Barrier(cmd, *img, L::ShaderReadOnly, L::General);

                        const auto ext0 = BaseNoiseTexture_->GetExtent();
                        const auto ext1 = DetailNoiseTexture_->GetExtent();
                        const auto ext2 = CurlNoiseTexture_->GetExtent();
                        const auto ext3 = WeatherTexture_->GetExtent();

                        pipelineA_->Bind(cmd);
                        groupA_->Bind(cmd);
                        cmd.Dispatch((ext0.x + 7) / 8, (ext0.y + 7) / 8, ext0.z);

                        pipelineB_->Bind(cmd);
                        groupB_->Bind(cmd);
                        cmd.Dispatch((ext1.x + 7) / 8, (ext1.y + 7) / 8, ext1.z);

                        pipelineC_->Bind(cmd);
                        groupC_->Bind(cmd);
                        cmd.Dispatch((ext2.x + 7) / 8, (ext2.y + 7) / 8, 1);

                        pipelineD_->Bind(cmd);
                        groupD_->Bind(cmd);
                        cmd.Dispatch((ext3.x + 7) / 8, (ext3.y + 7) / 8, 1);

                        GenerateMipsAndFinish(cmd, *BaseNoiseTexture_);
                        GenerateMipsAndFinish(cmd, *DetailNoiseTexture_);

                        Image::Barrier(cmd, *CurlNoiseTexture_, L::General, L::ShaderReadOnly);
                        Image::Barrier(cmd, *WeatherTexture_, L::General, L::ShaderReadOnly);
                    });
        }

    private:
        // Blit-chain mip generation for a 3D volume whose mip 0 was just written by a compute shader (the whole
        // image is in the General/UnorderedAccess state). Leaves EVERY level in the resting sampled state, visible to
        // fragment AND compute readers (the cloud raymarch is a compute pass).
        static void GenerateMipsAndFinish(RHI::CommandList &cmd, const Image3d &img)
        {
            using S = RHI::ResourceState;

            const Ui32Vec3 ext    = img.GetExtent();
            const uint32_t levels = img.GetMipLevels();

            const auto barrier = [&](const S before, const S after, const uint32_t baseMip, const uint32_t mipCount)
            {
                RHI::ImageBarrier b;
                b.image          = img.GetImage();
                b.before         = before;
                b.after          = after;
                b.range.baseMip  = baseMip;
                b.range.mipCount = mipCount;
                cmd.Barrier(std::span(&b, 1));
            };

            if (levels <= 1)
            {
                barrier(S::UnorderedAccess, S::ShaderResource, 0, 1);
                return;
            }

            // mip 0: compute write -> blit source; the rest of the chain: free to overwrite.
            barrier(S::UnorderedAccess, S::CopySource, 0, 1);
            barrier(S::UnorderedAccess, S::CopyDest, 1, levels - 1);

            auto sx = ext.x, sy = ext.y, sz = ext.z;
            for (uint32_t i = 1; i < levels; ++i)
            {
                const uint32_t dx = std::max(sx >> 1, 1u);
                const uint32_t dy = std::max(sy >> 1, 1u);
                const uint32_t dz = std::max(sz >> 1, 1u);

                RHI::ImageBlit blit;
                blit.srcMip = i - 1;
                blit.dstMip = i;
                blit.srcMax = {sx, sy, sz};
                blit.dstMax = {dx, dy, dz};
                blit.filter = RHI::ImageFilter::Linear;
                cmd.BlitImage(img.GetImage(), img.GetImage(), std::span(&blit, 1));

                // This level is the source of the next blit, and every level must be a copy source for the final
                // transition.
                barrier(S::CopyDest, S::CopySource, i, 1);

                sx = dx;
                sy = dy;
                sz = dz;
            }

            // Whole chain -> sampled
            barrier(S::CopySource, S::ShaderResource, 0, levels);
        }

        std::unique_ptr<Image3d> BaseNoiseTexture_;
        std::unique_ptr<Image3d> DetailNoiseTexture_;
        std::unique_ptr<Image2d> CurlNoiseTexture_;
        std::unique_ptr<Image2d> WeatherTexture_;

        std::unique_ptr<ComputePipeline> pipelineA_;
        std::unique_ptr<ComputePipeline> pipelineB_;
        std::unique_ptr<ComputePipeline> pipelineC_;
        std::unique_ptr<ComputePipeline> pipelineD_;

        std::unique_ptr<BindGroup> groupA_;
        std::unique_ptr<BindGroup> groupB_;
        std::unique_ptr<BindGroup> groupC_;
        std::unique_ptr<BindGroup> groupD_;

        WeatherParams params_;
        std::unique_ptr<UniformBuffer> uboD_;
    };
} // namespace SF::Engine
