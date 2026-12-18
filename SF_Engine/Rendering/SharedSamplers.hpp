#pragma once

#include <array>
#include <cstdint>

#include <Rendering/RHI/Device.hpp>

namespace SF::Engine
{
    /**
     * @brief The engine's shared immutable samplers, exposed to shaders as bind set 1 (10 sampler bindings).
     *
     * Binding order (matches the shaders): 0 point clamp-edge, 1 point clamp-border(0,0,0,0), 2 point repeat,
     * 3 linear clamp-edge, 4 linear clamp-border(0,0,0,0), 5 linear repeat, 6 linear clamp-border(1,1,1,1),
     * 7 point clamp-border(1,1,1,1), 8 linear clamp-edge + mip filter, 9 linear repeat + mip filter.
     *
     * CreateSamplers() must run after the RHI main device exists and before any Pipeline is built.
     */
    class SharedSamplers
    {
    public:
        static void CreateSamplers();
        static void DestroySamplers();

        static RHI::RhiSampler GetLinearClampSampler() { return samplers_[3]; }
        static RHI::RhiSampler GetLinearRepeatSampler() { return samplers_[5]; }
        static RHI::RhiSampler GetNearestClampSampler() { return samplers_[0]; }
        static RHI::RhiSampler GetNearestRepeatSampler() { return samplers_[2]; }

        /// Layout every pipeline uses for set 1. Null before CreateSamplers().
        static RHI::RhiBindLayout GetSharedSamplerSetLayout() { return layout_; }

        /// Binds the shared sampler group at `setIndex` (default 1). Bind the pipeline first.
        static void Bind(RHI::CommandList &cmd, uint32_t setIndex = 1);

        static constexpr uint32_t kSamplerCount = 10;

    private:
        // Indices 0..9 in binding order. Entries 0 and 2 double as the "nearest clamp/repeat" getters above.
        static inline std::array<RHI::RhiSampler, kSamplerCount> samplers_{};
        static inline RHI::RhiBindLayout layout_{};
        static inline RHI::RhiBindGroup group_{};
    };
} // namespace SF::Engine
