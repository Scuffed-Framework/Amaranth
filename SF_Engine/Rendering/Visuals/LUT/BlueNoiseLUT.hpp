#pragma once

#include <Rendering/RHI/Descriptors/BindGroup.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>
#include <memory>

namespace SF::Engine
{
    class BlueNoiseLUT
    {
    public:
        explicit BlueNoiseLUT(uint32_t size = 128);
        ~BlueNoiseLUT() = default;

        [[nodiscard]] Image2d *GetTexture() const { return texture_.get(); }
        void Bake(RHI::CommandList &cmd);

    private:
        void CreatePipeline();

        std::unique_ptr<Image2d> texture_;
        std::unique_ptr<ComputePipeline> pipeline_;
        std::unique_ptr<BindGroup> descSet_;
        uint32_t size_;
        bool baked_ = false;
    };
} // namespace SF::Engine
