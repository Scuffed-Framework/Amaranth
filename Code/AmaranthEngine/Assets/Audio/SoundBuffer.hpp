#pragma once

#include <Assets/AssetTraits.hpp>
#include <LowLevel/FileSystem/File.hpp>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>
#include "Audio.hpp"


namespace Amaranth
{
    // TODO: Replace /Flac, /Wav, /Opus & Ogg, /MPeg with miniaudio

    struct ExtraAudioWaves
    {
        static constexpr int Wave_Sine       = 0x1001;
        static constexpr int Wave_Square     = 0x1002;
        static constexpr int Wave_Triangle   = 0x1003;
        static constexpr int Wave_Sawtooth   = 0x1004;
        static constexpr int Wave_WhiteNoise = 0x1005;
    };

    struct AudioImportSettings
    {
        float defaultGain = 1.0f;
        bool defaultLoop  = false;
        int busType       = static_cast<int>(Audio::Type::General); // Audio::Type
    };

    // TODO: replace all write methods with some sort of EBML write. loading audio types is for editor
    /**
     * @brief Factory base for registering sound buffer loaders by file extension.
     */
    template<typename Base>
    class SoundBufferFactory
    {
    public:
        using TLoadMethod  = std::function<void(Base &, const InputDataVariant &)>;
        using TWriteMethod = std::function<void(const Base &, const std::filesystem::path &)>;
        using TRegistryMap = std::unordered_map<std::string, std::pair<TLoadMethod, TWriteMethod>>;

        virtual ~SoundBufferFactory() = default;

        /**
         * @brief Gets the registry of file extension to loader/writer functions.
         */
        static TRegistryMap &Registry()
        {
            static TRegistryMap impl;
            return impl;
        }

        /**
         * @brief CRTP helper for registering derived loaders.
         */
        template<typename T>
        class Registrar
        {
        protected:
            /**
             * @brief Registers load/write methods for given file extensions.
             * @param names File extensions (e.g., ".wav", ".ogg").
             */
            template<typename... Args>
            static bool Register(Args &&...names)
            {
                TWriteMethod write; // empty = this format can't be written
                if constexpr (HasWriteMember<T>::value)
                {
                    // Catches a typo'd signature loudly instead of silently dropping the writer.
                    static_assert(
                            HasValidWrite<T, Base>::value,
                            "T::Write exists but doesn't match void(const SoundBuffer&, const filesystem::path&)");
                    write = &T::Write;
                }

                ((SoundBufferFactory::Registry()[std::string(names)] = make_pair(TLoadMethod(&T::Load), write)), ...);
                return true;
            }
        };
    };

    /**
     * @brief Resource representing an OpenAL sound buffer.
     *
     * Contains decoded audio data loaded from disk. Multiple AudioClip instances
     * can share the same SoundBuffer.
     */
    // TODO: we are going to pull the same move in video, convert everything to mka, add PCM
    class SoundBuffer : public SoundBufferFactory<SoundBuffer>, NoCopy, public AssetBase
    {
        AMARANTH_RTTI(SoundBuffer, AssetBase)
    public: // Data
        float DurationSeconds{};
        uint8_t Channels{};
        uint32_t SampleRate{};

    public: // Members
        SoundBuffer() = default;

        /**
         * @breif 16 bit decoded PCM
         */
        struct PCMData
        {
            std::vector<std::int16_t> Samples; // Duration is Samples/SampleRate
            uint32_t SampleRate  = 0;
            uint8_t ChannelCount = 0;

            [[nodiscard]] bool Empty() const { return Samples.empty(); }
            [[nodiscard]] size_t FrameCount() const { return ChannelCount ? Samples.size() / ChannelCount : 0; }
            [[nodiscard]] float DurationSeconds() const
            {
                return SampleRate ? static_cast<float>(FrameCount()) / static_cast<float>(SampleRate) : 0.f;
            }
        };

        /**
         * @brief Creates or retrieves a cached sound buffer.
         *
         * File inputs are cached by full path. Memory inputs (std::span) are non-owning views, so they are
         * decoded immediately and never cached. A void* carries no size and cannot be decoded.
         * @param input File* or memory span holding an encoded audio file.
         * @return Shared pointer to the sound buffer.
         */
        static std::shared_ptr<SoundBuffer> Create(const InputDataVariant &input);

        /**
         * @brief Creates a buffer filled with a procedurally generated waveform.
         */
        static std::shared_ptr<SoundBuffer> CreateWave(int waveType, float frequency = 440.0f,
                                                       float durationSeconds = 1.0f, std::uint32_t sampleRate = 44100);

        /**
         * @brief Constructs a sound buffer.
         * @param input Path to the audio file.
         * @param load If true, loads the file immediately. Otherwise, call Load() later.
         */
        explicit SoundBuffer(const InputDataVariant &input, bool load = true);
        ~SoundBuffer() override = default;

        [[nodiscard]] std::type_index GetTypeIndex() const { return typeid(SoundBuffer); }

        [[nodiscard]] const InputDataVariant &GetInput() const { return input; }

        /**
         * @brief Loads audio data from file using registered loader.
         */
        void Load();

        bool SetPCM(PCMData data);

        [[nodiscard]] const PCMData &GetPCM() const { return pcm; }
        [[nodiscard]] bool HasPCM() const { return !pcm.Empty(); }

        /** Frees the CPU-side copy (the AL buffer stays valid). Use in shipped builds. */
        void ReleasePCM() { std::vector<std::int16_t>().swap(pcm.Samples); }

    public: // Data
        InputDataVariant input;
        PCMData pcm; // stuff that is serialized on build

        static std::unordered_map<std::string, std::weak_ptr<SoundBuffer>> cache;
        static std::mutex cacheMutex;

        AudioImportSettings settings;

    public: // Assets
        bool EnsureLoaded() override;
        void Save() override { SaveMeta(); }
        bool Load(const InputDataVariant & /*payload*/) override { return EnsureLoaded(); }
        void SerializeImportSettings(XMLNode &node) const override;
        void DeserializeImportSettings(const XMLNode &node) override;
    };
} // namespace Amaranth
