#pragma once

#include <memory>

#include <Rendering/RHI/Descriptors/BindGroup.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>

namespace SF::Engine
{
    /// Multiple-scattering LUT (rgba16f). Static: baked once, blocking, after the transmittance LUT.
    class MultiScatterLUT
    {
    public:
        /// `transmittanceLUT` must already be baked (resting layout ShaderReadOnly).
        explicit MultiScatterLUT(Image2d *transmittanceLUT, uint32_t width = 32, uint32_t height = 32);

        [[nodiscard]] Image2d *GetTexture() const { return texture_.get(); }

        /// (Re)bakes the LUT and blocks until it completes.
        void Bake();

    private:
        std::unique_ptr<Image2d> texture_;
        std::unique_ptr<ComputePipeline> pipeline_;
        std::unique_ptr<BindGroup> group_;
    };
} // namespace SF::Engine
