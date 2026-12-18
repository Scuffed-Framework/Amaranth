#pragma once

#include <Rendering/RHI/Descriptors/BindGroup.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>
#include <memory>

namespace SF::Engine
{
    class AlligatorNoiseLUT
    {
    public:
        explicit AlligatorNoiseLUT(uint32_t size = 128);
        ~AlligatorNoiseLUT() = default;

        [[nodiscard]] Image3d *GetTexture() const { return texture_.get(); }
        void Bake(RHI::CommandList &cmd);

    private:
        std::unique_ptr<Image3d> texture_;
        std::unique_ptr<ComputePipeline> pipeline_;
        std::unique_ptr<BindGroup> descSet_;
        uint32_t size_{};
        bool baked_ = false;
    };

} // namespace SF::Engine
