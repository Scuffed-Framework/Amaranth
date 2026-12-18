#pragma once

#include <Rendering/RHI/Descriptors/BindGroup.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>
#include <memory>

namespace SF::Engine
{
    class PerlinNoiseLUT
    {
    public:
        explicit PerlinNoiseLUT(uint32_t size = 128);
        ~PerlinNoiseLUT() = default;

        [[nodiscard]] Image2d *GetTexture() const { return texture_.get(); }
        void Bake(RHI::CommandList &cmd);

    private:
        std::unique_ptr<Image2d> texture_;
        std::unique_ptr<ComputePipeline> pipeline_;
        std::unique_ptr<BindGroup> descSet_;
        uint32_t size_{};
        bool baked_ = false;
    };

    class PerlinWorleyNoiseLUT
    {
    public:
        explicit PerlinWorleyNoiseLUT(uint32_t size = 128);
        ~PerlinWorleyNoiseLUT() = default;

        [[nodiscard]] Image3d *GetTexture() const { return texture_.get(); }
        void Bake(RHI::CommandList &cmd);

    private:
        void CreatePipeline();

        std::unique_ptr<Image3d> texture_;
        std::unique_ptr<ComputePipeline> pipeline_;
        std::unique_ptr<BindGroup> descSet_;
        uint32_t size_;
        bool baked_ = false;
    };
} // namespace SF::Engine
