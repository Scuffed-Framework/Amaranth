#pragma once
#include <1stPartyLibs/EBML/Schema.hpp>
#include <1stPartyLibs/EBML/Serializer.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "Core/UUID.hpp"

namespace Amaranth
{
    //  .rsc container, version 3 (Asset-Resource-Protocol)
    //
    //  [ResourceFileHeader]             144 bytes, plaintext, always at offset 0
    //  [SEGMENT]  x segmentCount        physical order is shuffled when obfuscation is on
    //      [Key record]                 60 bytes: nonce | AEAD(segment key) under the master key (optional)
    //      [DATA]                       independently encrypted asset records
    //  [ROOT MANIFEST]                  EBML tree, AEAD-sealed under the master key; header[0..80) is its AAD
    //
    //  The runtime locates one asset (manifest -> segment -> record) and decrypts only that record.
    //
    //  Record pipeline (pack):   raw -> RscByteShuffler -> LZ4/ZSTD/None -> ChaCha20-Poly1305 (segment key)
    //  Record pipeline (unpack): the reverse, authenticated before anything is decompressed.
    //
    //  Key material: the master key comes from RscKeyDeriver::Derive(BuildInfo). BuildInfo is baked into the
    //  executable by the postprocessor, it is NOT stored in the .rsc. The header only carries buildId (a hash
    //  of BuildInfo) so a mismatching pairing fails fast instead of failing deep inside a decrypt.

    static constexpr char RSC_MAGIC[4]    = {'S', 'R', 'S', 'C'};
    static constexpr uint32_t RSC_VERSION = 3;

    // Guard rails for untrusted archives. Not format limits, raise them if real content needs it.
    static constexpr uint64_t RSC_MAX_SEGMENTS         = 1'000'000ull;
    static constexpr uint64_t RSC_MAX_RECORDS          = 4'000'000ull;
    static constexpr uint64_t RSC_MAX_MANIFEST_SIZE    = 1024ull * 1024 * 1024;
    static constexpr uint64_t RSC_MAX_ASSET_SIZE       = 4ull * 1024 * 1024 * 1024;
    static constexpr uint64_t RSC_DEFAULT_PACKAGE_SIZE = 512ull * 1024 * 1024; // "a standard RSC targets 512mb"
    static constexpr uint64_t RSC_DEFAULT_SEGMENT_SIZE = 64ull * 1024 * 1024;

    enum class RscCompression : uint8_t
    {
        None = 0,
        LZ4  = 1,
        ZSTD = 2,
    };

    enum RscHeaderFlags : uint32_t
    {
        RSCF_PayloadEncrypted  = 1u << 0, // AMARANTH_RSC_ENCRYPTION
        RSCF_SegmentKeys       = 1u << 1, // AMARANTH_RSC_SEGMENT_KEYS
        RSCF_ManifestEncrypted = 1u << 2, // AMARANTH_RSC_MANIFEST_ENCRYPTION
        RSCF_Signed            = 1u << 3, // AMARANTH_RSC_SIGNATURES
        RSCF_Obfuscated        = 1u << 4, // AMARANTH_RSC_OBFUSCATION
        RSCF_Streaming         = 1u << 5, // AMARANTH_RSC_STREAMING
    };

    // Mirrors the "Build Config" panel / AMARANTH_RSC_* switches in the ARP document.
    struct RscBuildConfig
    {
        bool payloadEncryption  = true;  // AMARANTH_RSC_ENCRYPTION
        bool segmentKeys        = true;  // AMARANTH_RSC_SEGMENT_KEYS
        bool manifestEncryption = true;  // AMARANTH_RSC_MANIFEST_ENCRYPTION
        bool signatures         = true;  // AMARANTH_RSC_SIGNATURES
        bool obfuscation        = true;  // AMARANTH_RSC_OBFUSCATION: random segment ids, shuffled order, no names
        bool memoryProtection   = false; // runtime-side, not a file property
        bool antiCheat          = false; // runtime-side, not a file property
        bool streaming          = true;  // AMARANTH_RSC_STREAMING

        uint64_t targetPackageSize = RSC_DEFAULT_PACKAGE_SIZE;
        uint64_t targetSegmentSize = RSC_DEFAULT_SEGMENT_SIZE;

        [[nodiscard]] uint32_t HeaderFlags() const
        {
            uint32_t f = 0;
            if (payloadEncryption)
                f |= RSCF_PayloadEncrypted;
            if (payloadEncryption && segmentKeys)
                f |= RSCF_SegmentKeys;
            if (manifestEncryption)
                f |= RSCF_ManifestEncrypted;
            if (signatures)
                f |= RSCF_Signed;
            if (obfuscation)
                f |= RSCF_Obfuscated;
            if (streaming)
                f |= RSCF_Streaming;
            return f;
        }
    };

#pragma pack(push, 1)
    struct ResourceFileHeader
    {
        char magic[4];             //  0  "SRSC"
        uint32_t version;          //  4  RSC_VERSION
        uint32_t flags;            //  8  RscHeaderFlags
        uint32_t segmentCount;     // 12
        uint8_t packageId[16];     // 16
        uint64_t buildId;          // 32  hash of BuildInfo (fast mismatch check, not secret)
        uint64_t manifestOffset;   // 40
        uint64_t manifestSize;     // 48  bytes stored (includes the 16-byte tag when sealed)
        uint8_t manifestNonce[12]; // 56
        uint8_t pad[4];            // 68  must be 0
        uint64_t totalSize;        // 72  exact file size, validated against the mapping
        uint8_t signature[64];     // 80  Ed25519 over header[0..80) || stored manifest bytes
        // Total: 144
    };
#pragma pack(pop)
    static_assert(sizeof(ResourceFileHeader) == 144, "Header size mismatch");
    static constexpr size_t RSC_SIGNED_HEADER_BYTES = offsetof(ResourceFileHeader, signature); // 80

    // One asset record (a row of the authenticated segment directory).
    struct ArpRecord
    {
        UUID assetId;
        uint64_t nameHash = 0;          // FNV-1a of the asset name/path (name->id registry, never a lookup key on disk)
        std::string type;               // asset class name, "ConcreteType" in the sidecar
        std::string name;               // only present in non-obfuscated builds
        uint64_t offset            = 0; // relative to the segment's data start
        uint64_t storedSize        = 0; // bytes in the file (includes the Poly1305 tag when encrypted)
        uint64_t rawSize           = 0; // bytes after the whole pipeline is reversed
        RscCompression compression = RscCompression::None;
        uint8_t shuffleStride      = 1;
        uint8_t flags              = 0;
        uint32_t schemaVersion     = 1;
        uint32_t importerVersion   = 0;
        std::array<uint8_t, 32> contentHash{}; // BLAKE2b-256 of the raw payload
        std::vector<UUID> dependencies;

        uint32_t segmentIndex = 0; // runtime only, index into the mounted segment list
        uint32_t recordIndex  = 0; // runtime only, index inside its segment (part of the nonce / AAD)
    };

    struct ArpSegment
    {
        uint32_t segmentId   = 0;
        uint64_t keyOffset   = 0; // absolute
        uint64_t keySize     = 0; // 0 when segment keys are disabled
        uint64_t dataOffset  = 0; // absolute
        uint64_t dataSize    = 0;
        uint32_t keyId       = 0;
        uint32_t firstRecord = 0; // runtime only
        uint32_t recordCount = 0; // runtime only
    };

    inline uint64_t HashAssetName(std::string_view name)
    {
        constexpr uint64_t FNV_OFFSET = 14695981039346656037ULL;
        constexpr uint64_t FNV_PRIME  = 1099511628211ULL;
        uint64_t hash                 = FNV_OFFSET;
        for (unsigned char c: name)
        {
            hash ^= static_cast<uint64_t>(c);
            hash *= FNV_PRIME;
        }
        return hash;
    }

    // All ids are 2-byte (0x40xx-0x7Fxx), clear of the EBML header ids in Identifier.hpp.
    namespace ArpIds
    {
        using ::Amaranth::EBML::Identifier;

        // TBF: temporary build file written by the preprocessor
        inline constexpr Identifier TbfRoot{0x5200};
        inline constexpr Identifier TbfVersion{0x5201};
        inline constexpr Identifier TbfAssetId{0x5202};
        inline constexpr Identifier TbfType{0x5203};
        inline constexpr Identifier TbfName{0x5204};
        inline constexpr Identifier TbfSchema{0x5205};
        inline constexpr Identifier TbfImporterVersion{0x5206};
        inline constexpr Identifier TbfSourceHash{0x5207};
        inline constexpr Identifier TbfDependencies{0x5208}; // concatenated 16-byte ids
        inline constexpr Identifier TbfBuildSettings{0x5210};
        inline constexpr Identifier TbfCompression{0x5211};
        inline constexpr Identifier TbfShuffleStride{0x5212};
        inline constexpr Identifier TbfStreamable{0x5213};
        inline constexpr Identifier TbfPayload{0x5220};

        // RSC root manifest (sealed inside every package)
        inline constexpr Identifier Manifest{0x5100};
        inline constexpr Identifier ManifestVersion{0x5101};
        inline constexpr Identifier PackageId{0x5102};
        inline constexpr Identifier BuildId{0x5103};
        inline constexpr Identifier BuildTimestamp{0x5104};
        inline constexpr Identifier Segment{0x5110};
        inline constexpr Identifier SegmentId{0x5111};
        inline constexpr Identifier SegKeyOffset{0x5112};
        inline constexpr Identifier SegKeySize{0x5113};
        inline constexpr Identifier SegKeyId{0x5114};
        inline constexpr Identifier SegDataOffset{0x5115};
        inline constexpr Identifier SegDataSize{0x5116};
        inline constexpr Identifier Record{0x5120};
        inline constexpr Identifier RecAssetId{0x5121};
        inline constexpr Identifier RecNameHash{0x5122};
        inline constexpr Identifier RecType{0x5123};
        inline constexpr Identifier RecOffset{0x5124};
        inline constexpr Identifier RecStoredSize{0x5125};
        inline constexpr Identifier RecRawSize{0x5126};
        inline constexpr Identifier RecCompression{0x5127};
        inline constexpr Identifier RecShuffleStride{0x5128};
        inline constexpr Identifier RecFlags{0x5129};
        inline constexpr Identifier RecSchema{0x512A};
        inline constexpr Identifier RecImporterVersion{0x512B};
        inline constexpr Identifier RecContentHash{0x512C};
        inline constexpr Identifier RecDependencies{0x512D};
        inline constexpr Identifier RecName{0x512E};

        // Master manifest: build-wide asset id -> (package, segment, record) registry
        inline constexpr Identifier Master{0x5300};
        inline constexpr Identifier MasterVersion{0x5301};
        inline constexpr Identifier MasterBuildId{0x5302};
        inline constexpr Identifier MasterPackage{0x5310};
        inline constexpr Identifier MasterPackageId{0x5311};
        inline constexpr Identifier MasterPackageFile{0x5312};
        inline constexpr Identifier MasterPackageSize{0x5313};
        inline constexpr Identifier MasterAsset{0x5320};
        inline constexpr Identifier MasterAssetId{0x5321};
        inline constexpr Identifier MasterAssetPackage{0x5322};
        inline constexpr Identifier MasterAssetSegment{0x5323};
        inline constexpr Identifier MasterAssetRecord{0x5324};
        inline constexpr Identifier MasterAssetNameHash{0x5325};
        inline constexpr Identifier MasterAssetType{0x5326};
    } // namespace ArpIds

    static constexpr uint32_t ARP_MANIFEST_VERSION = 1;
    static constexpr uint32_t ARP_TBF_VERSION      = 1;
    static constexpr uint32_t ARP_MASTER_VERSION   = 1;

    // The EBML parser needs to know which ids are masters/ints/strings. One schema covers all three documents.
    inline ::Amaranth::EBML::Schema GenerateBuildSchema()
    {
        using K = ::Amaranth::EBML::Element::Kind;
        using namespace ArpIds;
        ::Amaranth::EBML::Schema s;

        for (auto id: {TbfRoot, TbfBuildSettings, Manifest, Segment, Record, Master, MasterPackage, MasterAsset})
            s.set(id, K::Master);

        for (auto id: {TbfVersion,         TbfSchema,         TbfImporterVersion, TbfCompression,
                       TbfShuffleStride,   TbfStreamable,     ManifestVersion,    BuildId,
                       BuildTimestamp,     SegmentId,         SegKeyOffset,       SegKeySize,
                       SegKeyId,           SegDataOffset,     SegDataSize,        RecNameHash,
                       RecOffset,          RecStoredSize,     RecRawSize,         RecCompression,
                       RecShuffleStride,   RecFlags,          RecSchema,          RecImporterVersion,
                       MasterVersion,      MasterBuildId,     MasterPackageSize,  MasterAssetPackage,
                       MasterAssetSegment, MasterAssetRecord, MasterAssetNameHash})
            s.set(id, K::UInt);

        for (auto id: {TbfType, TbfName, RecType, RecName, MasterPackageFile, MasterAssetType})
            s.set(id, K::Utf8);

        for (auto id: {TbfAssetId, TbfSourceHash, TbfDependencies, TbfPayload, PackageId, RecAssetId, RecContentHash,
                       RecDependencies, MasterPackageId, MasterAssetId})
            s.set(id, K::Binary);

        return s;
    }

} // namespace Amaranth
