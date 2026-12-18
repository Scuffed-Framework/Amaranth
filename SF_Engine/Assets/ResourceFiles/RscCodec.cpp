#include "RscCodec.hpp"

#include <climits>

#include <lz4.h>
#include <lz4hc.h>
#include <zstd.h>

namespace SF::Engine::RscCodec
{
    Compressed Compress(std::span<const uint8_t> src, RscCompression requested)
    {
        Compressed out;
        out.codec = RscCompression::None;

        switch (requested)
        {
            case RscCompression::LZ4:
            {
                if (src.size() <= static_cast<size_t>(LZ4_MAX_INPUT_SIZE))
                {
                    const int bound = LZ4_compressBound(static_cast<int>(src.size()));
                    std::vector<uint8_t> dst(static_cast<size_t>(bound));
                    const int sz = LZ4_compress_HC(reinterpret_cast<const char *>(src.data()),
                                                   reinterpret_cast<char *>(dst.data()), static_cast<int>(src.size()),
                                                   bound, LZ4HC_CLEVEL_DEFAULT);
                    if (sz > 0 && static_cast<size_t>(sz) < src.size())
                    {
                        dst.resize(static_cast<size_t>(sz));
                        out.data  = std::move(dst);
                        out.codec = RscCompression::LZ4;
                        return out;
                    }
                }
                break;
            }
            case RscCompression::ZSTD:
            {
                const size_t bound = ZSTD_compressBound(src.size());
                std::vector<uint8_t> dst(bound);
                const size_t sz = ZSTD_compress(dst.data(), bound, src.data(), src.size(), ZSTD_CLEVEL_DEFAULT);
                if (!ZSTD_isError(sz) && sz < src.size())
                {
                    dst.resize(sz);
                    out.data  = std::move(dst);
                    out.codec = RscCompression::ZSTD;
                    return out;
                }
                break;
            }
            default:
                break;
        }

        out.data.assign(src.begin(), src.end());
        return out;
    }

    bool Decompress(std::vector<uint8_t> &&in, RscCompression codec, uint64_t rawSize, std::vector<uint8_t> &out)
    {
        if (rawSize > RSC_MAX_ASSET_SIZE) // refuse decompression bombs before allocating
            return false;

        switch (codec)
        {
            case RscCompression::None:
                if (in.size() != rawSize)
                    return false;
                out = std::move(in);
                return true;

            case RscCompression::LZ4:
            {
                if (in.size() > static_cast<size_t>(INT_MAX) || rawSize > static_cast<uint64_t>(INT_MAX))
                    return false;
                out.resize(static_cast<size_t>(rawSize));
                const int r = LZ4_decompress_safe(reinterpret_cast<const char *>(in.data()),
                                                  reinterpret_cast<char *>(out.data()), static_cast<int>(in.size()),
                                                  static_cast<int>(out.size()));
                return r >= 0 && static_cast<uint64_t>(r) == rawSize;
            }

            case RscCompression::ZSTD:
            {
                out.resize(static_cast<size_t>(rawSize));
                const size_t r = ZSTD_decompress(out.data(), out.size(), in.data(), in.size());
                return !ZSTD_isError(r) && r == rawSize;
            }
        }
        return false;
    }
} // namespace SF::Engine::RscCodec
