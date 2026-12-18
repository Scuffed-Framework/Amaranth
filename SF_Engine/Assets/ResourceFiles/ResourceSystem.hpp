#pragma once

#include "MountedResourceFile.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace SF::Engine
{
    //  MasterManifest, the build-wide registry (asset id -> package / segment / record, plus the name-hash
    //  lookup). The compiler emits it as plaintext EBML, the POSTPROCESSOR seals it and embeds it in the
    //  executable (or ships it next to it), the runtime opens it first thing at boot (ARP steps 1-3).
    namespace MasterManifest
    {
        // sealed = "SMMF" | nonce(12) | AEAD(plain) under the master key, AAD = "SMMF"
        std::vector<uint8_t> Seal(std::span<const uint8_t> plain, const RscKeyDeriver::BuildInfo &info);
        std::vector<uint8_t> Open(std::span<const uint8_t> sealed, const RscKeyDeriver::BuildInfo &info);
    } // namespace MasterManifest

    struct MasterEntry
    {
        UUID id;
        uint32_t packageIndex = 0;
        uint32_t segmentId    = 0;
        uint32_t recordIndex  = 0;
        uint64_t nameHash     = 0;
        std::string type;
    };

    struct MasterPackageInfo
    {
        UUID packageId;
        std::string fileName;
        uint64_t size = 0;
    };

    //  ResourceSystem, runtime side of the ARP.
    //
    //    Initialize()  : open + parse the master manifest              (steps 1, 3)
    //    ResolveName() : name/path -> stable AssetId via the registry   (step 2, production path)
    //    ReadAsset()   : AssetId -> package -> segment -> record, authenticate, decrypt, decompress (steps 3-7)
    //
    //  Packages are mounted lazily on first use. All read paths are thread-safe.
    class ResourceSystem
    {
    public:
        // `sealedManifest` is exactly what ArpPostProcessor::SealMasterManifest produced (or its plaintext, for
        // development builds, see `plaintextManifest`).
        bool Initialize(std::span<const uint8_t> manifestBytes, bool plaintextManifest,
                        const std::filesystem::path &packageDirectory, const RscKeyDeriver::BuildInfo &buildInfo,
                        const MountPolicy &policy);
        void Shutdown();

        [[nodiscard]] bool IsInitialized() const { return m_initialized; }
        [[nodiscard]] const std::string &LastError() const { return m_error; }

        [[nodiscard]] bool Exists(const UUID &id) const { return m_entries.contains(id); }
        [[nodiscard]] const MasterEntry *Find(const UUID &id) const;
        [[nodiscard]] std::optional<UUID> ResolveName(std::string_view name) const;
        [[nodiscard]] std::vector<const MasterEntry *> Entries() const;

        // Metadata without decrypting anything (dependencies, sizes, schema versions).
        [[nodiscard]] const ArpRecord *Describe(const UUID &id);

        // Empty on failure; see LastError()/GetPackageError().
        [[nodiscard]] std::vector<uint8_t> ReadAsset(const UUID &id);

    private:
        MountedRscFile *GetPackage(uint32_t index);

        std::string m_error;
        bool m_initialized = false;
        std::filesystem::path m_dir;
        RscKeyDeriver::BuildInfo m_buildInfo{};
        MountPolicy m_policy;

        std::vector<MasterPackageInfo> m_packages;
        std::unordered_map<UUID, MasterEntry, UUIDHash> m_entries;
        std::unordered_map<uint64_t, UUID> m_byNameHash;

        std::mutex m_mountMutex;
        std::vector<std::unique_ptr<MountedRscFile>> m_mounted; // parallel to m_packages, filled lazily
    };

    //  ArpPostProcessor, the platform-independent half of the POSTPROCESSOR stage: it seals the master manifest.
    //  Producing the executable (.exe/.desktop/.apk), embedding the sealed bytes into its protected section and
    //  baking BuildInfo + the signing public key into it is platform specific and lives in the platform packager.
    namespace ArpPostProcessor
    {
        bool SealMasterManifest(std::span<const uint8_t> plain, const RscKeyDeriver::BuildInfo &info,
                                const std::filesystem::path &outFile);
    } // namespace ArpPostProcessor
} // namespace SF::Engine
