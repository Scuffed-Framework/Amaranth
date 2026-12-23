#include "SoundBuffer.hpp"

#include <Math/Math.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <random>
#include "AudioInput.hpp"

namespace Amaranth
{
    std::unordered_map<std::string, std::weak_ptr<SoundBuffer>> SoundBuffer::cache;
    std::mutex SoundBuffer::cacheMutex;

    std::shared_ptr<SoundBuffer> SoundBuffer::Create(const InputDataVariant &input)
    {
        // Only file-backed inputs are cached (keyed by full path). A memory span is a non-owning view, so its
        // address is not a safe identity: the block could be freed and reused with different contents.
        const auto *filePtr = std::get_if<File *>(&input);
        if (filePtr == nullptr || *filePtr == nullptr)
            return std::make_shared<SoundBuffer>(input, true);

        const std::string key = std::filesystem::path((*filePtr)->GetFullPath()).string();

        std::lock_guard lock(cacheMutex);

        if (const auto it = cache.find(key); it != cache.end())
        {
            if (auto existing = it->second.lock())
                return existing;
            cache.erase(it); // expired
        }

        auto soundBuffer = std::make_shared<SoundBuffer>(input, true);
        cache[key]       = soundBuffer;
        return soundBuffer;
    }

    SoundBuffer::SoundBuffer(const InputDataVariant &input, const bool load) : input(input)
    {
        if (load)
            Load();
    }

    void SoundBuffer::Load()
    {
        const auto src = AudioInput::Resolve(input); // logs on failure
        if (!src)
            return;

        if (src->extension.empty())
        {
            std::cerr << "Cannot determine audio format for " << src->Describe() << std::endl;
            return;
        }

        auto &registry = Registry();
        const auto it  = registry.find(src->extension);
        if (it == registry.end())
        {
            std::cerr << "No loader registered for file extension: " << src->extension << std::endl;
            return;
        }

        try
        {
            it->second.first(*this, input);
        } catch (const std::exception &e)
        {
            std::cerr << "Failed to load sound buffer from " << src->Describe() << ": " << e.what() << std::endl;
        }
    }

    std::shared_ptr<SoundBuffer> SoundBuffer::CreateWave(int waveType, float frequency, float durationSeconds,
                                                         std::uint32_t sampleRate)
    {
        auto sb = std::make_shared<SoundBuffer>(InputDataVariant{}, /*load=*/false);

        const auto sampleCount = static_cast<size_t>(durationSeconds * static_cast<float>(sampleRate));
        std::vector<int16_t> samples(sampleCount);

        thread_local std::mt19937 rng{std::random_device{}()};
        std::uniform_real_distribution<float> noiseDist(-1.0f, 1.0f);

        for (size_t i = 0; i < sampleCount; ++i)
        {
            const float t     = static_cast<float>(i) / static_cast<float>(sampleRate);
            const float phase = t * frequency;
            float value       = 0.0f;

            switch (waveType)
            {
                case ExtraAudioWaves::Wave_Sine:
                    value = std::sin(2.0f * Pi * phase);
                    break;
                case ExtraAudioWaves::Wave_Square:
                    value = std::fmod(phase, 1.0f) < 0.5f ? 1.0f : -1.0f;
                    break;
                case ExtraAudioWaves::Wave_Triangle:
                    value = 4.0f * std::fabs(std::fmod(phase + 0.75f, 1.0f) - 0.5f) - 1.0f;
                    break;
                case ExtraAudioWaves::Wave_Sawtooth:
                    value = 2.0f * std::fmod(phase, 1.0f) - 1.0f;
                    break;
                case ExtraAudioWaves::Wave_WhiteNoise:
                    value = noiseDist(rng);
                    break;
                default:
                    std::cerr << "CreateWave: unknown wave type " << waveType << std::endl;
                    return nullptr;
            }

            samples[i] = static_cast<int16_t>(std::clamp(value, -1.0f, 1.0f) * 32767.0f);
        }

        PCMData data{.Samples = std::move(samples), .SampleRate = sampleRate, .ChannelCount = 1};
        if (!sb->SetPCM(std::move(data)))
            return nullptr;

        return sb;
    }

    bool SoundBuffer::SetPCM(PCMData data)
    {
        if (data.Empty() || data.SampleRate == 0 || data.ChannelCount < 1 || data.ChannelCount > 2)
        {
            Log::Error("SetPCM: invalid PCM data");
            return false;
        }

        pcm = std::move(data);
        return true;
    }

    void SoundBuffer::SerializeImportSettings(XMLNode &node) const
    {
        node.SetAttribute("defaultGain", settings.defaultGain);
        node.SetAttribute("defaultLoop", settings.defaultLoop);
        node.SetAttribute("busType", settings.busType);
    }

    void SoundBuffer::DeserializeImportSettings(const XMLNode &node)
    {
        node.GetAttribute("defaultGain", settings.defaultGain);
        node.GetAttribute("defaultLoop", settings.defaultLoop);
        node.GetAttribute("busType", settings.busType);
    }

    bool SoundBuffer::EnsureLoaded()
    {
        if (HasPCM()) // already decoded (ReleasePCM() makes this false again, so it reloads)
            return true;

        if (assetPath.empty() || !std::filesystem::exists(assetPath))
        {
            Log::Error("SoundBuffer '{}': source file is missing: {}", name, assetPath.string());
            return false;
        }

        // Runs the registered loader for the extension; decode failures are reported to stderr and leave pcm empty.
        Load();

        if (!HasPCM())
        {
            Log::Error("SoundBuffer '{}': decoded to zero samples (unsupported or corrupt file).", name);
            return false;
        }

        Channels        = pcm.ChannelCount;
        SampleRate      = pcm.SampleRate;
        DurationSeconds = pcm.DurationSeconds();
        return true;
    }
} // namespace Amaranth
