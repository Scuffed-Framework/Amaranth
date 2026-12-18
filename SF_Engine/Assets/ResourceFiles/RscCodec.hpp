#pragma once

#include "ResourceFileHeader.hpp"

#include <span>
#include <vector>

namespace SF::Engine
{
    //  Compression back-ends plus the id bindings shared by packer and loader.
    //  Define HAVE_LZ4 / HAVE_ZSTD (and link the libs) to enable a codec. A codec that is not compiled in is never
    //  silently faked: the packer falls back to None and records that, the loader refuses to decode.
    namespace RscCodec
    {
        struct Compressed
        {
            std::vector<uint8_t> data;
            RscCompression codec = RscCompression::None; // what was actually applied
        };

        // Falls back to None when the codec is unavailable or the result would not be smaller.
        [[nodiscard]] Compressed Compress(std::span<const uint8_t> src, RscCompression requested);

        // `rawSize` comes from the authenticated manifest; the output must match it exactly.
        [[nodiscard]] bool Decompress(std::vector<uint8_t> &&in, RscCompression codec, uint64_t rawSize,
                                      std::vector<uint8_t> &out);
    } // namespace RscCodec

    // Everything the AEAD layer needs to bind a record (or key record) to its place in the archive. Changing any
    // of these on disk, or moving a blob to another slot, makes the Poly1305 tag fail.
    namespace ArpBinding
    {
        inline std::array<uint8_t, 24> NonceMaterial(const uint8_t packageId[16], uint32_t segmentId,
                                                     uint32_t recordIndex)
        {
            std::array<uint8_t, 24> m{};
            std::memcpy(m.data(), packageId, 16);
            std::memcpy(m.data() + 16, &segmentId, 4);
            std::memcpy(m.data() + 20, &recordIndex, 4);
            return m;
        }

        inline std::array<uint8_t, 40> RecordAad(const uint8_t packageId[16], uint32_t segmentId, uint32_t recordIndex,
                                                 const UUID &asset)
        {
            std::array<uint8_t, 40> a{};
            std::memcpy(a.data(), packageId, 16);
            std::memcpy(a.data() + 16, &segmentId, 4);
            std::memcpy(a.data() + 20, &recordIndex, 4);
            std::memcpy(a.data() + 24, asset.Bytes(), 16);
            return a;
        }

        inline std::array<uint8_t, 24> KeyAad(const uint8_t packageId[16], uint32_t segmentId, uint32_t keyId)
        {
            std::array<uint8_t, 24> a{};
            std::memcpy(a.data(), packageId, 16);
            std::memcpy(a.data() + 16, &segmentId, 4);
            std::memcpy(a.data() + 20, &keyId, 4);
            return a;
        }
    } // namespace ArpBinding
} // namespace SF::Engine
