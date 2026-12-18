#pragma once

#include <cassert>
#include <memory>

#include "AerialPerspectiveLUT.hpp"
#include "MultiScatterLUT.hpp"
#include "SkyViewLUT.hpp"
#include "TransmittanceLUT.hpp"

namespace SF::Engine
{
    struct AtmosphereFrameUBO;

    /**
     * @brief Process-wide atmosphere LUTs. The transmittance and multi-scatter LUTs are static and baked here, at
     * Init(). The sky-view and aerial-perspective LUTs are re-baked every frame by AtmosphereSFERenderpass as part of
     * the frame graph (SceneRenderer imports them into the graph as "skyview_lut", "aerial_color", "aerial_trans" and
     * "aerial_range").
     *
     * Init() needs the RHI main device and SharedSamplers (the LUT pipelines use them), i.e. RenderSystem::PostInit().
     */
    class AtmoLUTs
    {
    public:
        struct NoInit
        {
        };
        explicit AtmoLUTs(NoInit) {}

        AtmoLUTs()
        {
            transmittanceLUT_ = std::make_unique<TransmittanceLUT>(256, 64);
            transmittanceLUT_->Bake();

            multiScatterLUT_ = std::make_unique<MultiScatterLUT>(transmittanceLUT_->GetTexture(), 32, 32);
            multiScatterLUT_->Bake();

            skyViewLUT_ = std::make_unique<SkyViewLUT>(transmittanceLUT_->GetTexture(), multiScatterLUT_->GetTexture(),
                                                       128, 128);

            aerialPerspectiveLUT_ = std::make_unique<AerialPerspectiveLUT>(transmittanceLUT_->GetTexture(),
                                                                           multiScatterLUT_->GetTexture());
            aerialPerspectiveLUT_->BakeImmediate(AtmosphereFrameUBO());
        }

        ~AtmoLUTs() = default;

        AtmoLUTs(const AtmoLUTs &)            = delete;
        AtmoLUTs &operator=(const AtmoLUTs &) = delete;
        AtmoLUTs(AtmoLUTs &&)                 = delete;
        AtmoLUTs &operator=(AtmoLUTs &&)      = delete;

        [[nodiscard]] TransmittanceLUT *GetTransmittanceLUT() const { return transmittanceLUT_.get(); }
        [[nodiscard]] MultiScatterLUT *GetMultiScatterLUT() const { return multiScatterLUT_.get(); }
        [[nodiscard]] SkyViewLUT *GetSkyViewLUT() const { return skyViewLUT_.get(); }
        [[nodiscard]] AerialPerspectiveLUT *GetAerialPerspectiveLUT() const { return aerialPerspectiveLUT_.get(); }

        static void Init()
        {
            assert(!s_Instance && "AtmoLUTs::Init called twice");
            s_Instance = std::make_unique<AtmoLUTs>();
        }

        static void Shutdown()
        {
            // Call before device/instance teardown.
            s_Instance.reset();
        }

        static AtmoLUTs &Get()
        {
            assert(s_Instance && "AtmoLUTs::Get called before Init (or after Shutdown)");
            return *s_Instance;
        }

        static bool IsInitialized() { return s_Instance != nullptr; }

    private:
        std::unique_ptr<TransmittanceLUT> transmittanceLUT_;
        std::unique_ptr<MultiScatterLUT> multiScatterLUT_;
        std::unique_ptr<SkyViewLUT> skyViewLUT_;
        std::unique_ptr<AerialPerspectiveLUT> aerialPerspectiveLUT_;

        static inline std::unique_ptr<AtmoLUTs> s_Instance;
    };
} // namespace SF::Engine
