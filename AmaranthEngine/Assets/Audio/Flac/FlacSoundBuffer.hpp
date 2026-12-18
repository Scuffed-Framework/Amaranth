#pragma once
#include "../SoundBuffer.hpp"

namespace Amaranth
{
    class FlacSoundBuffer : public SoundBuffer::Registrar<FlacSoundBuffer>
    {
        inline static const bool Registered = Register(".flac");
        friend class SoundBuffer;

    public:
        static void Load(SoundBuffer &soundBuffer, const InputDataVariant &input);
    };
} // namespace Amaranth
