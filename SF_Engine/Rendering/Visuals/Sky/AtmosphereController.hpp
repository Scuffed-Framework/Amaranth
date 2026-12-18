#pragma once
#include <Controllers/Controller.hpp>
#include <Math/KVP.hpp>
#include <Rendering/Renderer.hpp>
#include "Atmosphere/AtmosphereSFERenderpass.hpp"
#include "Clouds/CloudSFERenderpass.hpp"

#include <memory>
#include <string>
#include <vector>

namespace SF::Engine
{
    struct AtmosphereEntry
    {
        std::string name                     = "Earth";
        std::shared_ptr<AtmosphereData> data = nullptr;
        AtmosphereSFERenderpass *atmosphere  = nullptr;
        CloudSFERenderpass *clouds           = nullptr;
        Vec3 planetPos                       = {0.0f, 0.0f, 0.0f};
        bool active                          = true;

        // The graphics halves that blend the compute passes' results into "hdr".
        AtmosphereCompositePass *atmosphereComposite = nullptr;
        CloudBlitPass *cloudBlit                     = nullptr;
    };

    /**
     * @brief Owns the atmosphere + cloud passes of every planet and feeds them their per-frame camera/sun data.
     *
     * Each planet is four instance passes in the renderer's frame graph, added in this order:
     *   Atmosphere -> AtmosphereComposite -> Clouds -> CloudBlit
     * The graph orders passes that write the same image ("hdr") by declaration order, so add planets BEFORE the
     * passes that must see the sky in "hdr" (SSR, transparents, the composite). SceneRenderer does that in Start().
     * A planet added later still works, but its composite lands after everything declared so far.
     *
     * Requires the images "gbuf_depth", "hdr", "skyview_lut", "aerial_color", "aerial_trans" and "aerial_range" to
     * exist in the graph when a planet is added.
     */
    class AtmosphereController : public StaticController<AtmosphereController>
    {
    public:
        explicit AtmosphereController(Renderer &renderer) : renderer_(renderer) {}

        AtmosphereController(Renderer &renderer,
                             const std::vector<KeyValuePair<std::string, std::shared_ptr<AtmosphereData>>> &params) :
            renderer_(renderer)
        {
            entries_.reserve(params.size());
            for (const auto &[name, d]: params)
                AddAtmosphere(name, *d);
        }

        void Update(float /*DeltaTime*/) override
        {
            // this would be for clouds->SetFrameData(...);
        }

        void SetFrameData(const Mat4 &invProj, const Mat4 &invView, const Vec3 &cameraPos, const Vec3 &sunDir,
                          const Vec2 &screenSize) const
        {
            for (auto &entry: entries_)
            {
                if (!entry.active || !entry.atmosphere)
                    continue;

                entry.atmosphere->SetFrameData(invProj, invView, cameraPos, entry.planetPos, sunDir, screenSize);

                if (entry.clouds != nullptr)
                    entry.clouds->SetFrameData(invProj, invView, cameraPos, entry.planetPos, sunDir, screenSize);
            }
        }

        /// Inactive planets get no frame data and their passes are disabled (culled by the graph).
        void SetActive(const std::string &name, const bool active)
        {
            if (AtmosphereEntry *entry = Find(name))
            {
                entry->active = active;
                SetPassesEnabled(*entry, active);
            }
        }

        void SetPlanetPosition(const std::string &name, const Vec3 &pos)
        {
            if (AtmosphereEntry *entry = Find(name))
                entry->planetPos = pos;
        }

        void AddAtmosphere(const std::string &name, const AtmosphereData &data, const Vec3 &planetPos = {})
        {
            // Graph image names are derived from the instance name and must be unique for the life of the graph
            // (a removed planet's images stay registered), so every planet gets a serial.
            const std::string key = name + "_" + std::to_string(serial_++);

            auto sharedData = std::make_shared<AtmosphereData>(data);

            auto *atmosphere = renderer_.AddPassInstance<AtmosphereSFERenderpass>("Atmosphere_" + key, key,
                                                                                  sharedData->params);
            auto *atmosphereComposite =
                    renderer_.AddPassInstance<AtmosphereCompositePass>("AtmosphereComposite_" + key, *atmosphere);
            auto *clouds    = renderer_.AddPassInstance<CloudSFERenderpass>("Clouds_" + key, sharedData, key);
            auto *cloudBlit = renderer_.AddPassInstance<CloudBlitPass>("CloudBlit_" + key, *clouds);

            entries_.push_back(AtmosphereEntry{.name                = name,
                                               .data                = sharedData,
                                               .atmosphere          = atmosphere,
                                               .clouds              = clouds,
                                               .planetPos           = planetPos,
                                               .active              = true,
                                               .atmosphereComposite = atmosphereComposite,
                                               .cloudBlit           = cloudBlit});
        }

        /// Stops rendering the planet. Its passes stay owned by the renderer, disabled: the cloud pass's UI
        /// panel registration holds a raw `this`, so destroying the pass would leave a dangling draw function.
        void RemoveAtmosphere(const std::string &name)
        {
            for (auto it = entries_.begin(); it != entries_.end();)
            {
                if (it->name != name)
                {
                    ++it;
                    continue;
                }
                SetPassesEnabled(*it, false);
                it = entries_.erase(it);
            }
        }

        [[nodiscard]] bool Empty() const { return entries_.empty(); }

        /// The first active planet's atmosphere (what the reflection probe captures), or nullptr.
        [[nodiscard]] AtmosphereSFERenderpass *Primary() const
        {
            for (const auto &entry: entries_)
                if (entry.active && entry.atmosphere)
                    return entry.atmosphere;
            return nullptr;
        }

        AtmosphereEntry *Find(const std::string &name)
        {
            for (auto &entry: entries_)
                if (entry.name == name)
                    return &entry;
            return nullptr;
        }

    private:
        static void SetPassesEnabled(const AtmosphereEntry &entry, const bool enabled)
        {
            if (entry.atmosphere)
                entry.atmosphere->SetEnabled(enabled);
            if (entry.atmosphereComposite)
                entry.atmosphereComposite->SetEnabled(enabled);
            if (entry.clouds)
                entry.clouds->SetEnabled(enabled);
            if (entry.cloudBlit)
                entry.cloudBlit->SetEnabled(enabled);
        }

        Renderer &renderer_;
        uint32_t serial_ = 0;
        std::vector<AtmosphereEntry> entries_;
    };
} // namespace SF::Engine
