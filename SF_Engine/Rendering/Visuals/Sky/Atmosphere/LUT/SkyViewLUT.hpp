#pragma once

#include <memory>

#include <Math/Math.hpp>
#include <Rendering/RHI/Descriptors/BindGroup.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Memory/UniformBuffer.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>

#include "../AtmosphereParams.hpp"

namespace SF::Engine
{
    struct SkyViewPushConstants
    {
        Vec4 sunDir;
        Vec4 camPos;
        float bottomRadius;
        float topRadius;
        Vec4 pad0_;
    };

    /**
     * @brief Sky-view LUT (rgba16f), re-baked every frame.
     *
     * Not baked by this class: AtmosphereSFERenderpass declares the texture as a graph resource it writes and calls
     * Record() inside its execute function. The graph owns the layout transitions and barriers around it, so
     * Record() is "bind + dispatch" and nothing else.
     */
    class SkyViewLUT
    {
    public:
        explicit SkyViewLUT(Image2d *transmittanceLUT, Image2d *multiScatterLUT, uint32_t width = 128,
                            uint32_t height = 128);

        [[nodiscard]] Image2d *GetTexture() const { return texture_.get(); }
        void SetParams(const SkyViewPushConstants &p) { push_ = p; }

        /// Uploads the params UBO and dispatches. The texture must be in the General layout (the graph does that).
        void Record(RHI::CommandList &cmd);

    private:
        std::unique_ptr<Image2d> texture_;
        std::unique_ptr<ComputePipeline> pipeline_;
        std::unique_ptr<BindGroup> group_;
        std::unique_ptr<UniformBuffer> ubo_; // replaces push constants
        SkyViewPushConstants push_{};
    };
} // namespace SF::Engine
