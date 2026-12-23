#pragma once

#include <3rdPartyLibs/Rocket.hpp>
#include <Engine/Engine.hpp>
#include <miniaudio.h>

namespace Amaranth
{
    /**
     * @brief Module used for loading, managing and playing a variety of different sound types.
     */
    class Audio : public ModuleRegistrar<Audio>
    {
        REGISTER_MODULE_EX(Audio, Module::Stage::Pre, ModuleStartupStage::PreEngineInitComplete);

    public:
        enum class Type
        {
            Master,
            General,
            Effect,
            Music
        };

        Audio();
        ~Audio() override;

        bool Initialize() override { return true; }
        void Update() override;

        static void CheckResult(ma_result result);

        float GetGain(Type type) const;
        void SetGain(Type type, float volume);

        /// The underlying miniaudio engine, for creating ma_sound / ma_sound_group objects.
        ma_engine *GetEngine() const;

        /**
         * Called when a gain value has been modified.
         * @return The delegate.
         */
        rocket::signal<void(Type, float)> &OnGain() { return onGain; }

    private:
        struct _intern;
        std::unique_ptr<_intern> impl;

        std::map<Type, float> gains;

        rocket::signal<void(Type, float)> onGain;
    };
} // namespace Amaranth
