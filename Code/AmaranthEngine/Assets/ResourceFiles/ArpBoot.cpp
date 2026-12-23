#include "ArpBoot.hpp"

#include <Engine/Engine.hpp>
#include <Engine/Log/Log.hpp>

#include <sodium.h>

#include <fstream>
#include <string_view>

#ifndef ARP_BUILD_TIMESTAMP
    #define ARP_BUILD_TIMESTAMP 0ull // set by CMake (see AmaranthEngine/CMakeLists.txt)
#endif

namespace Amaranth
{
    namespace fs = std::filesystem;

    namespace
    {
        constexpr uint32_t Fnv1a(const std::string_view s)
        {
            uint32_t h = 2166136261u;
            for (const char c: s)
            {
                h ^= static_cast<uint8_t>(c);
                h *= 16777619u;
            }
            return h;
        }

#if defined(_PLATFORM_WINDOWS)
        constexpr std::string_view kOs = "windows";
#elif defined(_PLATFORM_MACOS)
        constexpr std::string_view kOs = "macos";
#elif defined(_PLATFORM_ANDROID)
        constexpr std::string_view kOs = "android";
#elif defined(_PLATFORM_LINUX)
        constexpr std::string_view kOs = "linux";
#else
        constexpr std::string_view kOs = "unknown";
#endif

#if defined(__x86_64__) || defined(_M_X64)
        constexpr std::string_view kArch = "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
        constexpr std::string_view kArch = "aarch64";
#else
        constexpr std::string_view kArch = "unknown";
#endif

        bool ReadFile(const fs::path &path, std::vector<uint8_t> &out)
        {
            std::ifstream f(path, std::ios::binary | std::ios::ate);
            if (!f)
                return false;
            const std::streamsize size = f.tellg();
            if (size <= 0)
                return false;
            out.resize(static_cast<size_t>(size));
            f.seekg(0);
            return static_cast<bool>(f.read(reinterpret_cast<char *>(out.data()), size));
        }

#if defined(AMARANTH_RSC_PRODUCTION)
        #ifndef ARP_PUBLIC_KEY_HEX
            #error "AMARANTH_RSC_PRODUCTION needs -DARP_PUBLIC_KEY_HEX=\"<64 hex chars of the Ed25519 public key>\""
        #endif
        bool ParsePublicKey(RscSigner::PublicKey &out)
        {
            constexpr std::string_view hex = ARP_PUBLIC_KEY_HEX;
            return hex.size() == out.size() * 2 &&
                   sodium_hex2bin(out.data(), out.size(), hex.data(), hex.size(), nullptr, nullptr, nullptr) == 0;
        }
#endif
    } // namespace

    RscKeyDeriver::BuildInfo CurrentBuildInfo()
    {
        RscKeyDeriver::BuildInfo info{};
        info.buildTimestamp = ARP_BUILD_TIMESTAMP;
        info.engineVersion  = (static_cast<uint32_t>(Engine_VERSION_MAJOR) << 16) |
                              (static_cast<uint32_t>(Engine_VERSION_MINOR) << 8) |
                              static_cast<uint32_t>(Engine_VERSION_PATCH);
        info.platformSalt   = Fnv1a(kOs) ^ (Fnv1a(kArch) * 31u);
        return info;
    }

    std::unique_ptr<ResourceSystem> ArpMountPackagedBuild(const fs::path &directory)
    {
#if defined(AMARANTH_RSC_PRODUCTION)
        constexpr bool plaintext = false;
        const fs::path manifest  = directory / "master.sealed";

        RscSigner::PublicKey publicKey{};
        if (!ParsePublicKey(publicKey))
        {
            Log::Error("ARP: ARP_PUBLIC_KEY_HEX is not a valid Ed25519 public key");
            return nullptr;
        }
        const MountPolicy policy = MountPolicy::Production(publicKey);
#else
        constexpr bool plaintext = true;
        const fs::path manifest  = directory / "master.manifest";
        const MountPolicy policy = MountPolicy::Development();
#endif

        std::error_code ec;
        if (!fs::exists(manifest, ec))
        {
            Log::Info("ARP: no '{}', running on loose files", manifest.filename().string());
            return nullptr;
        }

        std::vector<uint8_t> bytes;
        if (!ReadFile(manifest, bytes))
        {
            Log::Error("ARP: cannot read '{}'", manifest.string());
            return nullptr;
        }

        auto resources = std::make_unique<ResourceSystem>();
        if (!resources->Initialize(bytes, plaintext, directory, CurrentBuildInfo(), policy))
        {
            Log::Error("ARP: failed to open '{}': {}", manifest.string(), resources->LastError());
            return nullptr;
        }

        Log::Info("ARP: mounted '{}' ({} assets)", manifest.filename().string(), resources->Entries().size());
        return resources;
    }
} // namespace Amaranth
