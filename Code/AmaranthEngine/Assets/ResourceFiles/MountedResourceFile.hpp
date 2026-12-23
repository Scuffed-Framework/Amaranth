#pragma once

#include "ResourceFileHeader.hpp"
#include "RscCodec.hpp"
#include "RscCrypto.hpp"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace Amaranth
{
    // What the executable insists on. The policy comes from trusted code (the exe), never from the .rsc, so a
    // downgraded or re-packed archive (flags cleared, signature stripped) is refused instead of accepted.
    struct MountPolicy
    {
        bool requireSignature          = true;
        RscSigner::PublicKey publicKey = {};
        bool requireManifestEncryption = true;
        bool requirePayloadEncryption  = true;
        bool verifyContentHash         = true; // BLAKE2b of the decoded payload vs the authenticated manifest

        static MountPolicy Production(const RscSigner::PublicKey &pk)
        {
            MountPolicy p;
            p.publicKey = pk;
            return p;
        }
        // Editor / dev builds that run with AMARANTH_RSC_* switches off.
        static MountPolicy Development()
        {
            MountPolicy p;
            p.requireSignature          = false;
            p.requireManifestEncryption = false;
            p.requirePayloadEncryption  = false;
            return p;
        }
    };

    //  MountedRscFile, runtime handle for one .rsc package.
    //
    //  Mount():
    //    1. map the file, validate the container header and every bound in it
    //    2. check buildId, enforce MountPolicy, verify the Ed25519 signature
    //    3. derive the master key, authenticate + decrypt the root manifest (header is its AAD)
    //    4. validate the segment directory (ranges, caps, duplicates) and build AssetId -> record index
    //    5. wipe the key. Nothing secret stays in memory at rest.
    //
    //  ReadAsset() (steps 5-7 of the ARP load sequence), per call and without touching any other record:
    //    re-derive master key -> unwrap the segment key -> decrypt + authenticate the one record ->
    //    decompress -> unshuffle -> check content hash -> wipe keys
    //
    //  Thread-safety: Mount()/Unmount() are not re-entrant. Everything else is const and lock-free, the mapped
    //  view is read-only and shared.
    class MountedRscFile
    {
    public:
        MountedRscFile() = default;
        ~MountedRscFile();

        MountedRscFile(const MountedRscFile &)            = delete;
        MountedRscFile &operator=(const MountedRscFile &) = delete;
        MountedRscFile(MountedRscFile &&other) noexcept;
        MountedRscFile &operator=(MountedRscFile &&other) noexcept;

        bool Mount(const std::filesystem::path &path, const RscKeyDeriver::BuildInfo &buildInfo,
                   const MountPolicy &policy = {});
        void Unmount();
        [[nodiscard]] bool IsMounted() const { return m_mounted; }
        [[nodiscard]] const std::string &LastError() const { return m_error; }

        [[nodiscard]] UUID GetPackageId() const;
        [[nodiscard]] uint32_t GetFlags() const { return m_header.flags; }
        [[nodiscard]] const std::filesystem::path &GetFilePath() const { return m_filePath; }

        [[nodiscard]] const ArpRecord *FindRecord(const UUID &id) const;
        [[nodiscard]] std::span<const ArpRecord> GetRecords() const { return {m_records.data(), m_records.size()}; }
        [[nodiscard]] std::span<const ArpSegment> GetSegments() const { return {m_segments.data(), m_segments.size()}; }

        // Empty vector on any failure (unknown id, bad bounds, tag mismatch, codec missing, hash mismatch ...)
        [[nodiscard]] std::vector<uint8_t> ReadAsset(const UUID &id) const;
        [[nodiscard]] std::vector<uint8_t> ReadRecord(const ArpRecord &record) const;

    private:
        bool Fail(std::string message);
        bool MapFile(const std::filesystem::path &path);
        void UnmapFile();
        bool ParseManifest(std::span<const uint8_t> plain);

        std::filesystem::path m_filePath;
        std::string m_error;
        ResourceFileHeader m_header{};
        std::vector<ArpSegment> m_segments;
        std::vector<ArpRecord> m_records; // grouped by segment, in recordIndex order
        std::unordered_map<UUID, uint32_t, UUIDHash> m_index;
        RscKeyDeriver::BuildInfo m_buildInfo{};
        MountPolicy m_policy;
        bool m_mounted = false;

        const uint8_t *m_mappedData = nullptr;
        uint64_t m_mappedSize       = 0;
#if defined(_WIN32)
        void *m_fileHandle    = nullptr;
        void *m_mappingHandle = nullptr;
#else
        int m_fileDescriptor = -1;
#endif
    };

} // namespace Amaranth
