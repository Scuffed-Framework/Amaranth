#include "Audio.hpp"

#include <Scene/SceneManager.hpp>
#include <algorithm>

#include <Rendering/Camera/CameraController.hpp>

namespace Amaranth
{
    struct Audio::_intern
    {
        ma_context context{};
        ma_engine engine{};
        bool contextInit = false;
        bool engineInit  = false;
    };

    Audio::Audio() : impl(std::make_unique<_intern>())
    {
        if (ma_context_init(nullptr, 0, nullptr, &impl->context) != MA_SUCCESS)
        {
            Log::Error("Failed to create miniaudio context");
            return;
        }
        impl->contextInit = true;

        // List available playback devices
        ma_device_info *playbackInfos;
        ma_uint32 playbackCount;
        ma_device_info *captureInfos;
        ma_uint32 captureCount;
        if (ma_context_get_devices(&impl->context, &playbackInfos, &playbackCount, &captureInfos, &captureCount) ==
            MA_SUCCESS)
        {
            for (ma_uint32 i = 0; i < playbackCount; ++i)
                Log::Info("Audio Device: {}", playbackInfos[i].name);
        }

        ma_engine_config config = ma_engine_config_init();
        config.pContext         = &impl->context;

        if (ma_engine_init(&config, &impl->engine) != MA_SUCCESS)
        {
            Log::Error("Failed to initialize miniaudio engine");
            ma_context_uninit(&impl->context);
            impl->contextInit = false;
            return;
        }
        impl->engineInit = true;

        char name[MA_MAX_DEVICE_NAME_LENGTH + 1] = {};
        ma_device_get_name(ma_engine_get_device(&impl->engine), ma_device_type_playback, name, sizeof(name), nullptr);
        Log::Info("Selected Audio Device: \"{}\"", name);
    }

    Audio::~Audio()
    {
        if (impl->engineInit)
            ma_engine_uninit(&impl->engine);
        if (impl->contextInit)
            ma_context_uninit(&impl->context);
    }

    ma_engine *Audio::GetEngine() const { return impl->engineInit ? &impl->engine : nullptr; }

    void Audio::Update()
    {
        if (!impl->engineInit)
            return;

        auto scene = SceneManager::Get()->GetScene();
        if (!scene)
            return;

        ma_engine *engine = &impl->engine;

        // Master gain
        ma_engine_set_volume(engine, GetGain(Type::Master));

        auto *cam     = CameraController::Get().GetActive();
        auto position = cam->GetPosition();
        auto front    = cam->GetFront();

        auto velocity = cam->GetVelocity();

        ma_engine_listener_set_position(engine, 0, position.x, position.y, position.z);
        // Camera doesn't track velocity, so use zero
        ma_engine_listener_set_velocity(engine, 0, velocity.x, velocity.y, velocity.z);
        ma_engine_listener_set_direction(engine, 0, front.x, front.y, front.z);
        ma_engine_listener_set_world_up(engine, 0, 0.0f, 1.0f, 0.0f);
    }

    void Audio::CheckResult(ma_result result)
    {
        if (result == MA_SUCCESS)
            return;

        Log::Error("miniaudio Error: {} ({})", ma_result_description(result), static_cast<int>(result));
    }

    float Audio::GetGain(Type type) const
    {
        if (const auto it = gains.find(type); it != gains.end())
            return it->second;
        return 1.0f;
    }

    void Audio::SetGain(Type type, float volume)
    {
        volume = std::clamp(volume, 0.0f, 1.0f);
        gains.insert_or_assign(type, volume);
        onGain(type, volume);
    }
} // namespace Amaranth
