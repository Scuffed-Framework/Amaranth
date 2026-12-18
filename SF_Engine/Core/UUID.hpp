#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iomanip>
#include <random>
#include <sstream>
#include <string>

#include "StlExtensions.hpp"


namespace SF::Engine
{
    class UUID
    {
        std::array<uint8_t, 16> data;

        // Thread-safe random number generator (non-constexpr)
        static std::mt19937 &get_random_engine()
        {
            thread_local std::mt19937 engine(std::random_device{}() ^ reinterpret_cast<uintptr_t>(&engine));
            return engine;
        }

        static uint8_t random_byte()
        {
            static std::uniform_int_distribution<uint16_t> dist(0, 255);
            return static_cast<uint8_t>(dist(get_random_engine()));
        }


    public:
        // Default constructor (creates null UUID) - constexpr
        constexpr UUID() : data{0} {}

        // Constexpr constructor from array - needed for literal type
        constexpr UUID(const std::array<uint8_t, 16> &arr) : data(arr) {}

        // Constexpr constructor from initializer list
        constexpr UUID(std::initializer_list<uint8_t> init) : data{0}
        {
            size_t i = 0;
            for (const auto val: init)
            {
                if (i < 16)
                    data[i++] = val;
            }
        }

    private:
        static constexpr uint8_t ParseHexByte(char high, char low)
        {
            return (HexCharToByte(high) << 4) | HexCharToByte(low);
        }

    public:
        constexpr UUID(const char (&part1)[9], const char (&part2)[5], const char (&part3)[5], const char (&part4)[5],
                       const char (&part5)[13]) :
            data{ParseHexByte(part1[0], part1[1]),  ParseHexByte(part1[2], part1[3]), ParseHexByte(part1[4], part1[5]),
                 ParseHexByte(part1[6], part1[7]),  ParseHexByte(part2[0], part2[1]), ParseHexByte(part2[2], part2[3]),
                 ParseHexByte(part3[0], part3[1]),  ParseHexByte(part3[2], part3[3]), ParseHexByte(part4[0], part4[1]),
                 ParseHexByte(part4[2], part4[3]),  ParseHexByte(part5[0], part5[1]), ParseHexByte(part5[2], part5[3]),
                 ParseHexByte(part5[4], part5[5]),  ParseHexByte(part5[6], part5[7]), ParseHexByte(part5[8], part5[9]),
                 ParseHexByte(part5[10], part5[11])}
        {
            for (const char c: part1)
                if (c == '\0')
                    break;
                else if (HexCharToByte(c) == 0 && c != '0')
                    throw "Invalid UUID";
        }

        // Constexpr copy constructor
        constexpr UUID(const UUID &other) = default;

        // Constexpr assignment
        constexpr UUID &operator=(const UUID &other) = default;

        static UUID Generate()
        {
            UUID uuid;

            // Fill with random bytes
            for (auto &byte: uuid.data)
            {
                byte = random_byte();
            }

            // Set version to 4 (random)
            uuid.data[6] = (uuid.data[6] & 0x0F) | 0x40;

            // Set variant to RFC 4122
            uuid.data[8] = (uuid.data[8] & 0x3F) | 0x80;

            return uuid;
        }

        // Create from existing bytes - NOT constexpr
        static UUID FromBytes(const uint8_t bytes[16])
        {
            UUID uuid;
            std::memcpy(uuid.data.data(), bytes, 16);
            return uuid;
        }

        // Create from string (can throw std::invalid_argument) - NOT constexpr
        static UUID FromString(const std::string &str)
        {
            if (str.length() != 36)
            {
                throw std::invalid_argument("Invalid UUID string length");
            }

            std::array<uint8_t, 16> arr{};
            size_t idx = 0;

            for (size_t i = 0; i < 36; ++i)
            {
                if (str[i] == '-')
                    continue;

                if (i >= 35 || !isxdigit(static_cast<unsigned char>(str[i])) ||
                    !isxdigit(static_cast<unsigned char>(str[i + 1])))
                {
                    throw std::invalid_argument("Invalid UUID format");
                }

                std::string byteStr = str.substr(i, 2);
                arr[idx++]          = static_cast<uint8_t>(std::stoul(byteStr, nullptr, 16));
                i++; // Skip second hex digit
            }

            return {arr};
        }

        // Constexpr version for compile-time string parsing
        template<size_t N>
        static constexpr UUID FromStringConstexpr(const char (&str)[N])
        {
            static_assert(N == 37, "UUID string must be exactly 36 characters plus null terminator");

            std::array<uint8_t, 16> arr{};
            size_t idx = 0;

            for (size_t i = 0; i < 36; ++i)
            {
                if (str[i] == '-')
                    continue;

                // Check bounds and validate hex chars
                if (i >= 35 ||
                    !((str[i] >= '0' && str[i] <= '9') || (str[i] >= 'a' && str[i] <= 'f') ||
                      (str[i] >= 'A' && str[i] <= 'F')) ||
                    !((str[i + 1] >= '0' && str[i + 1] <= '9') || (str[i + 1] >= 'a' && str[i + 1] <= 'f') ||
                      (str[i + 1] >= 'A' && str[i + 1] <= 'F')))
                {
                    return {}; // Return null UUID on error
                }

                const uint8_t high = HexCharToByte(str[i]);
                const uint8_t low  = HexCharToByte(str[i + 1]);
                arr[idx++]         = (high << 4) | low;
                i++; // Skip second hex digit
            }

            return {arr};
        }

        // Alternative: Use a raw pointer with length check
        static constexpr UUID FromStringConstexpr(const char *str)
        {
            // We can't verify length at compile-time with raw pointer
            // So we'll just parse what we get
            std::array<uint8_t, 16> arr{};
            size_t idx = 0;

            for (size_t i = 0; i < 36 && str[i] != '\0'; ++i)
            {
                if (str[i] == '-')
                    continue;

                // Check if we have enough characters
                if (i >= 35 || str[i + 1] == '\0')
                {
                    return {};
                }

                uint8_t high = HexCharToByte(str[i]);
                uint8_t low  = HexCharToByte(str[i + 1]);
                arr[idx++]   = (high << 4) | low;
                i++; // Skip second hex digit
            }

            if (idx != 16)
            {
                return {}; // Didn't parse enough bytes
            }

            return {arr};
        }

        // Comparison operators - constexpr
        constexpr bool operator==(const UUID &other) const
        {
            for (size_t i = 0; i < 16; ++i)
            {
                if (data[i] != other.data[i])
                    return false;
            }
            return true;
        }

        constexpr bool operator!=(const UUID &other) const { return !(*this == other); }

        constexpr bool operator<(const UUID &other) const
        {
            for (size_t i = 0; i < 16; ++i)
            {
                if (data[i] != other.data[i])
                {
                    return data[i] < other.data[i];
                }
            }
            return false;
        }

        // Check if null UUID (all zeros) - constexpr
        [[nodiscard]] constexpr bool IsNull() const
        {
            return std::ranges::all_of(data, [](auto byte) { return byte == 0; });
        }

        // Convert to string (format: xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx)
        [[nodiscard]] std::string ToString() const
        {
            std::stringstream ss;
            ss << std::hex << std::setfill('0');

            // First 4 bytes
            for (int i = 0; i < 4; ++i)
            {
                ss << std::setw(2) << static_cast<int>(data[i]);
            }
            ss << '-';

            // Next 2 bytes
            for (int i = 4; i < 6; ++i)
            {
                ss << std::setw(2) << static_cast<int>(data[i]);
            }
            ss << '-';

            // Next 2 bytes
            for (int i = 6; i < 8; ++i)
            {
                ss << std::setw(2) << static_cast<int>(data[i]);
            }
            ss << '-';

            // Next 2 bytes
            for (int i = 8; i < 10; ++i)
            {
                ss << std::setw(2) << static_cast<int>(data[i]);
            }
            ss << '-';

            // Last 6 bytes
            for (int i = 10; i < 16; ++i)
            {
                ss << std::setw(2) << static_cast<int>(data[i]);
            }

            return ss.str();
        }

        // Upper-case string version
        [[nodiscard]] std::string ToUpperString() const
        {
            auto str = ToString();
            std::ranges::transform(str, str.begin(), ::toupper);
            return str;
        }

        // Access raw bytes - constexpr
        [[nodiscard]] constexpr const uint8_t *Bytes() const { return data.data(); }
        [[nodiscard]] constexpr size_t Size() const { return data.size(); }

        // For use in std::unordered_map
        struct Hash
        {
            size_t operator()(const UUID &uuid) const
            {
                // Use std::hash on the underlying bytes
                size_t hash     = 0;
                const auto *ptr = reinterpret_cast<const uint64_t *>(uuid.data.data());
                std::hash<uint64_t> hasher;
                hash ^= hasher(ptr[0]) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
                hash ^= hasher(ptr[1]) + 0x9e3779b9 + (hash << 6) + (hash >> 2);
                return hash;
            }
        };

    private:
        static constexpr uint64_t SplitMix64(uint64_t &state)
        {
            uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
            z          = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
            z          = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
            return z ^ (z >> 31);
        }

    public:
        [[nodiscard]] static consteval UUID ConstevalGenerate(const uint64_t seed)
        {
            UUID uuid;
            uint64_t state = seed;

            for (size_t i = 0; i < 16; i += 8)
            {
                const uint64_t value = SplitMix64(state);

                for (size_t j = 0; j < 8; ++j)
                {
                    uuid.data[i + j] = static_cast<uint8_t>(value >> (j * 8));
                }
            }

            // UUID v4 version
            uuid.data[6] = (uuid.data[6] & 0x0F) | 0x40;

            // RFC 4122 variant
            uuid.data[8] = (uuid.data[8] & 0x3F) | 0x80;

            return uuid;
        }
    };

    consteval UUID operator""_uuid(const char *str, size_t len)
    {
        if (len != 36)
        {
            return {};
        }

        // Use the constexpr parsing function
        return UUID::FromStringConstexpr(str);
    }

    constexpr auto NullUUID = UUID();
    constexpr auto UUID_Max =
            UUID({0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF});

    // Common/well-known UUIDs
    constexpr auto UUID_Namespace_DNS  = "6ba7b810-9dad-11d1-80b4-00c04fd430c8"_uuid;
    constexpr auto UUID_Namespace_URL  = "6ba7b811-9dad-11d1-80b4-00c04fd430c8"_uuid;
    constexpr auto UUID_Namespace_OID  = "6ba7b812-9dad-11d1-80b4-00c04fd430c8"_uuid;
    constexpr auto UUID_Namespace_X500 = "6ba7b814-9dad-11d1-80b4-00c04fd430c8"_uuid;

    struct UUIDHash
    {
        size_t operator()(const UUID &id) const noexcept
        {
            uint64_t v;
            std::memcpy(&v, id.Bytes(), 8);
            return static_cast<size_t>(v);
        }
    };
} // namespace SF::Engine

template<>
struct std::hash<SF::Engine::UUID>
{
    size_t operator()(const SF::Engine::UUID &uuid) const noexcept { return SF::Engine::UUID::Hash{}(uuid); }
}; // namespace std
