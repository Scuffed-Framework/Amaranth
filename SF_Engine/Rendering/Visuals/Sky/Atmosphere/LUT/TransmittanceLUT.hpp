#pragma once

#include <memory>

#include <Rendering/RHI/Descriptors/BindGroup.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RHI/Pipelines/ComputePipeline.hpp>

namespace SF::Engine
{
    /// Atmosphere transmittance LUT (rgba16f). Static for a given atmosphere: baked once, blocking, at startup.
    class TransmittanceLUT
    {
    public:
        // 256x64 is the standard starter size
        explicit TransmittanceLUT(uint32_t width = 256, uint32_t height = 64);

        /// The baked texture (resting layout: ShaderReadOnly). Pass to the LUTs / passes that sample it.
        [[nodiscard]] Image2d *GetTexture() const { return texture_.get(); }

        /// (Re)bakes the LUT and blocks until it completes. Call at init or when atmosphere parameters change;
        /// never per frame.
        void Bake();

    private:
        std::unique_ptr<Image2d> texture_;
        std::unique_ptr<ComputePipeline> pipeline_;
        std::unique_ptr<BindGroup> group_;
    };
} // namespace SF::Engine
