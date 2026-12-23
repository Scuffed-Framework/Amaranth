#include "AudioClip.hpp"

#include <iostream>

namespace Amaranth
{
    static std::unique_ptr<AudioClip::Voice> CreateVoice(const SoundBuffer &buffer)
    {
        ma_engine *engine = Audio::Get()->GetEngine();
        if (!engine || !buffer.HasPCM())
            return nullptr;

        const auto &pcm = buffer.GetPCM();
        auto voice      = std::make_unique<AudioClip::Voice>();

        // Each clip gets its own read cursor over the shared samples (referenced, not copied).
        ma_audio_buffer_config config = ma_audio_buffer_config_init(ma_format_s16, pcm.ChannelCount, pcm.FrameCount(),
                                                                    pcm.Samples.data(), nullptr);
        config.sampleRate             = pcm.SampleRate;

        ma_result result = ma_audio_buffer_init(&config, &voice->dataSource);
        if (result != MA_SUCCESS)
        {
            Audio::CheckResult(result);
            return nullptr;
        }
        voice->dataSourceInit = true;

        result = ma_sound_init_from_data_source(engine, &voice->dataSource, 0, nullptr, &voice->sound);
        if (result != MA_SUCCESS)
        {
            Audio::CheckResult(result);
            return nullptr;
        }
        voice->soundInit = true;
        return voice;
    }

    AudioClip::AudioClip(const InputDataVariant &input, const Audio::Type &type, bool begin, bool loop, float gain,
                         float pitch) : buffer(SoundBuffer::Create(input)), type(type), gain(gain), pitch(pitch)
    {
        if (!buffer)
        {
            std::cerr << "AudioClip: failed to create SoundBuffer from input" << std::endl;
            return;
        }

        voice = CreateVoice(*buffer);

        SetGain(gain);
        SetPitch(pitch);

        if (begin)
            Play(loop);
    }

    AudioClip::AudioClip(std::shared_ptr<SoundBuffer> buffer, const Audio::Type &type, bool begin, bool loop,
                         float gain, float pitch) : buffer(std::move(buffer)), type(type), gain(gain), pitch(pitch)
    {
        if (!this->buffer)
        {
            std::cerr << "AudioClip: constructed with a null SoundBuffer" << std::endl;
            return;
        }

        voice = CreateVoice(*this->buffer);

        SetGain(gain);
        SetPitch(pitch);

        if (begin)
            Play(loop);
    }

    AudioClip::AudioClip(AudioClip &&other) noexcept :
        buffer(std::move(other.buffer)), voice(std::move(other.voice)), position(other.position),
        direction(other.direction), velocity(other.velocity), type(other.type), gain(other.gain), pitch(other.pitch),
        length(other.length)
    {
    }

    AudioClip &AudioClip::operator=(AudioClip &&other) noexcept
    {
        if (this != &other)
        {
            buffer    = std::move(other.buffer);
            voice     = std::move(other.voice); // old voice is uninitialized by its destructor
            position  = other.position;
            direction = other.direction;
            velocity  = other.velocity;
            type      = other.type;
            gain      = other.gain;
            pitch     = other.pitch;
            length    = other.length;
        }
        return *this;
    }

    // Defined here so Voice is a complete type.
    AudioClip::~AudioClip() = default;

    void AudioClip::Play(bool loop)
    {
        if (!voice)
            return;

        ma_sound_set_looping(&voice->sound, loop ? MA_TRUE : MA_FALSE);
        ma_sound_seek_to_pcm_frame(&voice->sound, 0); // alSourcePlay on a stopped source restarts from the beginning
        Audio::CheckResult(ma_sound_start(&voice->sound));

        SetGain(gain);
    }

    void AudioClip::Pause() const
    {
        if (!IsPlaying())
            return;

        // ma_sound_stop keeps the cursor, so this behaves like a pause.
        Audio::CheckResult(ma_sound_stop(&voice->sound));
    }

    void AudioClip::Resume()
    {
        if (!voice || IsPlaying())
            return;

        Audio::CheckResult(ma_sound_start(&voice->sound));

        SetGain(gain);
    }

    void AudioClip::Stop() const
    {
        if (!voice)
            return;

        ma_sound_stop(&voice->sound);
        ma_sound_seek_to_pcm_frame(&voice->sound, 0);
    }

    bool AudioClip::IsPlaying() const
    {
        return voice && ma_sound_is_playing(&voice->sound) && !ma_sound_at_end(&voice->sound);
    }

    void AudioClip::SetPosition(const Vec3 &position)
    {
        this->position = position;
        if (voice)
            ma_sound_set_position(&voice->sound, position.x, position.y, position.z);
    }

    void AudioClip::SetDirection(const Vec3 &direction)
    {
        this->direction = direction;
        if (voice)
            ma_sound_set_direction(&voice->sound, direction.x, direction.y, direction.z);
    }

    void AudioClip::SetVelocity(const Vec3 &velocity)
    {
        this->velocity = velocity;
        if (voice)
            ma_sound_set_velocity(&voice->sound, velocity.x, velocity.y, velocity.z);
    }

    void AudioClip::SetGain(float gain)
    {
        this->gain = gain;
        if (voice)
            ma_sound_set_volume(&voice->sound, gain * Audio::Get()->GetGain(type));
    }

    void AudioClip::SetPitch(float pitch)
    {
        this->pitch = pitch;
        if (voice)
            ma_sound_set_pitch(&voice->sound, pitch);
    }
} // namespace Amaranth
