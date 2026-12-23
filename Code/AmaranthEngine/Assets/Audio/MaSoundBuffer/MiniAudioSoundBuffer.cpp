#include "MiniAudioSoundBuffer.hpp"

#include <iostream>
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
#include <vector>
#include "../AudioInput.hpp"

namespace Amaranth
{
    namespace
    {
        template<typename Src>
        bool InitDecoder(const Src &src, const ma_decoder_config &config, ma_decoder &decoder)
        {
            ma_result result;
            if (src.IsFile())
            {
#ifdef _WIN32
                result = ma_decoder_init_file_w(src.path.c_str(), &config, &decoder);
#else
                result = ma_decoder_init_file(src.path.c_str(), &config, &decoder);
#endif
            } else
            {
                result = ma_decoder_init_memory(src.memory.data(), src.memory.size(), &config, &decoder);
            }
            return result == MA_SUCCESS;
        }
    } // namespace

    void MiniaudioSoundBuffer::Load(SoundBuffer &soundBuffer, const InputDataVariant &input)
    {
        const auto src = AudioInput::Resolve(input);
        if (!src)
            return;

        auto makeConfig = [](ma_uint32 channels)
        {
            return ma_decoder_config_init(ma_format_s16, channels, 0); // rate 0 = native rate
        };

        ma_decoder decoder{};
        if (!InitDecoder(*src, makeConfig(0), decoder)) // 0 = native channel count
        {
            std::cerr << "miniaudio: failed to open " << src->Describe() << std::endl;
            return;
        }

        ma_format format;
        ma_uint32 channels, sampleRate;
        ma_decoder_get_data_format(&decoder, &format, &channels, &sampleRate, nullptr, 0);

        // PCMData supports mono/stereo only: re-open and let miniaudio downmix anything wider.
        if (channels > 2)
        {
            ma_decoder_uninit(&decoder);
            if (!InitDecoder(*src, makeConfig(2), decoder))
            {
                std::cerr << "miniaudio: failed to reopen as stereo: " << src->Describe() << std::endl;
                return;
            }
            channels = 2;
        }

        std::vector<int16_t> samples;
        ma_uint64 totalFrames = 0;
        if (ma_decoder_get_length_in_pcm_frames(&decoder, &totalFrames) == MA_SUCCESS && totalFrames > 0)
            samples.reserve(static_cast<size_t>(totalFrames) * channels);

        // Length can be unknown (streams, some ogg), so read until the decoder runs dry.
        constexpr ma_uint64 ChunkFrames = 4096;
        std::vector<int16_t> chunk(ChunkFrames * channels);
        for (;;)
        {
            ma_uint64 framesRead   = 0;
            const ma_result result = ma_decoder_read_pcm_frames(&decoder, chunk.data(), ChunkFrames, &framesRead);
            samples.insert(samples.end(), chunk.begin(), chunk.begin() + static_cast<size_t>(framesRead) * channels);
            if (result != MA_SUCCESS || framesRead == 0)
                break; // MA_AT_END or error
        }

        ma_decoder_uninit(&decoder);

        if (samples.empty())
        {
            std::cerr << "miniaudio decoded zero samples from " << src->Describe() << std::endl;
            return;
        }

        soundBuffer.SetPCM({.Samples      = std::move(samples),
                            .SampleRate   = sampleRate,
                            .ChannelCount = static_cast<uint8_t>(channels)});
    }
} // namespace Amaranth
