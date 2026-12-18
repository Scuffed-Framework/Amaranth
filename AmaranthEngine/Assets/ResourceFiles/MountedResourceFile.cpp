#include "MountedResourceFile.hpp"

#include <sodium.h>

#include <cstring>
#include <unordered_set>

#if defined(_WIN32)
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <Windows.h>
#else
    #include <fcntl.h>
    #include <sys/mman.h>
    #include <sys/stat.h>
    #include <unistd.h>
#endif

namespace Amaranth
{
    namespace E = ::Amaranth::EBML;

    namespace
    {
        // Overflow-safe "[offset, offset+length) lies inside [0, limit)".
        bool RangeInside(uint64_t offset, uint64_t length, uint64_t limit)
        {
            return offset <= limit && length <= limit - offset;
        }

        bool Overlaps(uint64_t aOff, uint64_t aLen, uint64_t bOff, uint64_t bLen)
        {
            return aLen != 0 && bLen != 0 && aOff < bOff + bLen && bOff < aOff + aLen;
        }
    } // namespace

    MountedRscFile::~MountedRscFile() { Unmount(); }

    MountedRscFile::MountedRscFile(MountedRscFile &&other) noexcept { *this = std::move(other); }

    MountedRscFile &MountedRscFile::operator=(MountedRscFile &&other) noexcept
    {
        if (this == &other)
            return *this;
        Unmount();

        m_filePath   = std::move(other.m_filePath);
        m_error      = std::move(other.m_error);
        m_header     = other.m_header;
        m_segments   = std::move(other.m_segments);
        m_records    = std::move(other.m_records);
        m_index      = std::move(other.m_index);
        m_buildInfo  = other.m_buildInfo;
        m_policy     = other.m_policy;
        m_mounted    = other.m_mounted;
        m_mappedData = other.m_mappedData;
        m_mappedSize = other.m_mappedSize;
#if defined(_WIN32)
        m_fileHandle          = other.m_fileHandle;
        m_mappingHandle       = other.m_mappingHandle;
        other.m_fileHandle    = nullptr;
        other.m_mappingHandle = nullptr;
#else
        m_fileDescriptor       = other.m_fileDescriptor;
        other.m_fileDescriptor = -1;
#endif
        other.m_mappedData = nullptr;
        other.m_mappedSize = 0;
        other.m_mounted    = false;
        return *this;
    }

    bool MountedRscFile::Fail(std::string message)
    {
        m_error = std::move(message);
        UnmapFile();
        m_segments.clear();
        m_records.clear();
        m_index.clear();
        m_mounted = false;
        return false;
    }

    UUID MountedRscFile::GetPackageId() const
    {
        UUID id;
        std::memcpy((void *) id.Bytes(), m_header.packageId, 16);
        return id;
    }

    bool MountedRscFile::Mount(const std::filesystem::path &path, const RscKeyDeriver::BuildInfo &buildInfo,
                               const MountPolicy &policy)
    {
        Unmount();
        m_error.clear();

        if (sodium_init() < 0)
            return Fail("libsodium failed to initialise");
        if (!MapFile(path))
            return Fail("cannot map '" + path.string() + "'");
        if (m_mappedSize < sizeof(ResourceFileHeader))
            return Fail("file too small for a container header");

        ResourceFileHeader header{};
        std::memcpy(&header, m_mappedData, sizeof(header));

        if (std::memcmp(header.magic, RSC_MAGIC, 4) != 0)
            return Fail("bad magic");
        if (header.version != RSC_VERSION)
            return Fail("unsupported container version");
        for (uint8_t b: header.pad)
            if (b != 0)
                return Fail("reserved header bytes are not zero");
        if (header.segmentCount > RSC_MAX_SEGMENTS)
            return Fail("segment count exceeds sanity cap");
        if (header.totalSize != m_mappedSize)
            return Fail("file size does not match header (truncated or padded)");
        if (header.manifestSize > RSC_MAX_MANIFEST_SIZE || header.manifestOffset < sizeof(ResourceFileHeader) ||
            !RangeInside(header.manifestOffset, header.manifestSize, m_mappedSize))
            return Fail("manifest range out of bounds");
        if (header.buildId != RscKeyDeriver::BuildId(buildInfo))
            return Fail("package was built for a different BuildInfo");

        if (policy.requirePayloadEncryption && !(header.flags & RSCF_PayloadEncrypted))
            return Fail("policy requires payload encryption");
        if (policy.requireManifestEncryption && !(header.flags & RSCF_ManifestEncrypted))
            return Fail("policy requires manifest encryption");
        if (policy.requireSignature && !(header.flags & RSCF_Signed))
            return Fail("policy requires a signed package");

        const std::span<const uint8_t> manifestStored(m_mappedData + header.manifestOffset,
                                                      static_cast<size_t>(header.manifestSize));

        // Signature covers the header prefix and the stored manifest. The manifest in turn authenticates every
        // segment range and record, so a valid signature pins the whole directory.
        if (policy.requireSignature)
        {
            RscSigner::Signature sig;
            std::memcpy(sig.data(), header.signature, sig.size());
            std::vector<uint8_t> msg(RSC_SIGNED_HEADER_BYTES + manifestStored.size());
            std::memcpy(msg.data(), &header, RSC_SIGNED_HEADER_BYTES);
            std::memcpy(msg.data() + RSC_SIGNED_HEADER_BYTES, manifestStored.data(), manifestStored.size());
            if (!RscSigner::Verify(msg, sig, policy.publicKey))
                return Fail("package signature is invalid");
        }

        std::vector<uint8_t> manifest;
        if (header.flags & RSCF_ManifestEncrypted)
        {
            auto key = RscKeyDeriver::Derive(buildInfo);
            RscNonce nonce{};
            std::memcpy(nonce.bytes, header.manifestNonce, sizeof(nonce.bytes));
            const std::span<const uint8_t> aad(reinterpret_cast<const uint8_t *>(&header), RSC_SIGNED_HEADER_BYTES);
            manifest = RscCipher::Decrypt(manifestStored, key, nonce, aad);
            RscKeyDeriver::Wipe(key);
            if (manifest.empty())
                return Fail("manifest authentication failed (tampered, or wrong key)");
        } else
        {
            manifest.assign(manifestStored.begin(), manifestStored.end());
        }

        m_header    = header;
        m_buildInfo = buildInfo;
        m_policy    = policy;
        if (!ParseManifest(manifest))
            return false; // ParseManifest already called Fail()

        m_filePath = path;
        m_mounted  = true;
        return true;
    }

    bool MountedRscFile::ParseManifest(std::span<const uint8_t> plain)
    {
        using namespace ArpIds;
        try
        {
            static const E::Schema schema = GenerateBuildSchema();
            auto parsed                   = E::parse_element(plain, schema);
            const E::Element &root        = parsed.element;
            if (root.id() != Manifest || parsed.consumed != plain.size())
                return Fail("manifest root is malformed");

            auto need = [&](const E::Element &parent, E::Identifier id) -> const E::Element &
            {
                const E::Element *e = parent.find(id);
                if (!e)
                    throw std::runtime_error("manifest is missing a required element");
                return *e;
            };
            auto toId = [](const std::vector<uint8_t> &raw) -> UUID
            {
                if (raw.size() != 16)
                    throw std::runtime_error("bad id length");
                UUID id;
                std::memcpy((void *) id.Bytes(), raw.data(), 16);
                return id;
            };

            if (need(root, ManifestVersion).as_uint() != ARP_MANIFEST_VERSION)
                return Fail("unsupported manifest version");
            if (std::memcmp(toId(need(root, PackageId).raw()).Bytes(), m_header.packageId, 16) != 0)
                return Fail("manifest/package id mismatch");
            if (need(root, BuildId).as_uint() != m_header.buildId)
                return Fail("manifest/build id mismatch");

            const bool segKeys       = (m_header.flags & RSCF_SegmentKeys) != 0;
            const bool encrypted     = (m_header.flags & RSCF_PayloadEncrypted) != 0;
            const uint64_t minStored = encrypted ? RscCipher::TAG_BYTES + 1 : 1;

            std::unordered_set<uint32_t> segmentIds;
            for (const E::Element &child: root.children())
            {
                if (child.id() != Segment)
                    continue;
                if (m_segments.size() >= m_header.segmentCount)
                    return Fail("more segments than the header declares");

                ArpSegment seg;
                const uint64_t sid = need(child, SegmentId).as_uint();
                if (sid == 0 || sid > UINT32_MAX || !segmentIds.insert(static_cast<uint32_t>(sid)).second)
                    return Fail("bad or duplicate segment id");
                seg.segmentId  = static_cast<uint32_t>(sid);
                seg.keyOffset  = need(child, SegKeyOffset).as_uint();
                seg.keySize    = need(child, SegKeySize).as_uint();
                seg.keyId      = static_cast<uint32_t>(need(child, SegKeyId).as_uint());
                seg.dataOffset = need(child, SegDataOffset).as_uint();
                seg.dataSize   = need(child, SegDataSize).as_uint();

                if (seg.keySize != (segKeys ? RscKeyWrap::RECORD_BYTES : 0))
                    return Fail("segment key record size disagrees with header flags");

                // segment bytes must sit between the header and the manifest, in range, not on top of either
                for (auto [off, len]: {std::pair{seg.keyOffset, seg.keySize}, std::pair{seg.dataOffset, seg.dataSize}})
                {
                    if (len == 0)
                        continue;
                    if (off < sizeof(ResourceFileHeader) || !RangeInside(off, len, m_mappedSize) ||
                        Overlaps(off, len, m_header.manifestOffset, m_header.manifestSize))
                        return Fail("segment range out of bounds");
                }

                seg.firstRecord = static_cast<uint32_t>(m_records.size());
                uint32_t index  = 0;
                for (const E::Element &re: child.children())
                {
                    if (re.id() != Record)
                        continue;
                    if (m_records.size() >= RSC_MAX_RECORDS)
                        return Fail("record count exceeds sanity cap");

                    ArpRecord r;
                    r.assetId = toId(need(re, RecAssetId).raw());
                    if (r.assetId.IsNull())
                        return Fail("record with null asset id");
                    r.nameHash = need(re, RecNameHash).as_uint();
                    r.type     = need(re, RecType).as_string();
                    if (const E::Element *n = re.find(RecName))
                        r.name = n->as_string();
                    r.offset     = need(re, RecOffset).as_uint();
                    r.storedSize = need(re, RecStoredSize).as_uint();
                    r.rawSize    = need(re, RecRawSize).as_uint();

                    const uint64_t codec  = need(re, RecCompression).as_uint();
                    const uint64_t stride = need(re, RecShuffleStride).as_uint();
                    if (codec > static_cast<uint64_t>(RscCompression::ZSTD) || stride == 0 || stride > 255)
                        return Fail("record has an invalid codec or stride");
                    r.compression     = static_cast<RscCompression>(codec);
                    r.shuffleStride   = static_cast<uint8_t>(stride);
                    r.flags           = static_cast<uint8_t>(need(re, RecFlags).as_uint());
                    r.schemaVersion   = static_cast<uint32_t>(need(re, RecSchema).as_uint());
                    r.importerVersion = static_cast<uint32_t>(need(re, RecImporterVersion).as_uint());

                    const auto &hash = need(re, RecContentHash).raw();
                    if (hash.size() != r.contentHash.size())
                        return Fail("bad content hash length");
                    std::memcpy(r.contentHash.data(), hash.data(), hash.size());

                    if (const E::Element *d = re.find(RecDependencies))
                    {
                        if (d->raw().size() % 16 != 0)
                            return Fail("bad dependency list");
                        for (size_t i = 0; i < d->raw().size(); i += 16)
                        {
                            UUID dep;
                            std::memcpy((void *) dep.Bytes(), d->raw().data() + i, 16);
                            r.dependencies.push_back(dep);
                        }
                    }

                    if (r.storedSize < minStored || r.storedSize > RSC_MAX_ASSET_SIZE + RscCipher::TAG_BYTES ||
                        r.rawSize == 0 || r.rawSize > RSC_MAX_ASSET_SIZE ||
                        !RangeInside(r.offset, r.storedSize, seg.dataSize))
                        return Fail("record range or size out of bounds");

                    r.segmentIndex = static_cast<uint32_t>(m_segments.size());
                    r.recordIndex  = index++;
                    if (!m_index.emplace(r.assetId, static_cast<uint32_t>(m_records.size())).second)
                        return Fail("duplicate asset id in package");
                    m_records.push_back(std::move(r));
                }
                seg.recordCount = index;
                m_segments.push_back(seg);
            }

            if (m_segments.size() != m_header.segmentCount)
                return Fail("segment count does not match header");
            return true;
        } catch (const std::exception &e)
        {
            return Fail(std::string("manifest parse error: ") + e.what());
        }
    }

    void MountedRscFile::Unmount()
    {
        UnmapFile();
        sodium_memzero(&m_header, sizeof(m_header));
        m_segments.clear();
        m_records.clear();
        m_index.clear();
        m_filePath.clear();
        m_mounted = false;
    }

    const ArpRecord *MountedRscFile::FindRecord(const UUID &id) const
    {
        const auto it = m_index.find(id);
        return it == m_index.end() ? nullptr : &m_records[it->second];
    }

    std::vector<uint8_t> MountedRscFile::ReadAsset(const UUID &id) const
    {
        const ArpRecord *r = FindRecord(id);
        return r ? ReadRecord(*r) : std::vector<uint8_t>{};
    }

    std::vector<uint8_t> MountedRscFile::ReadRecord(const ArpRecord &rec) const
    {
        if (!m_mounted || m_mappedData == nullptr || rec.segmentIndex >= m_segments.size())
            return {};

        // Defence in depth: the directory was validated at mount, but ReadRecord() accepts a caller-supplied
        // record, so re-check it against its segment here too.
        const ArpSegment &seg = m_segments[rec.segmentIndex];
        if (!RangeInside(rec.offset, rec.storedSize, seg.dataSize) || rec.storedSize > m_mappedSize)
            return {};

        const bool encrypted = (m_header.flags & RSCF_PayloadEncrypted) != 0;
        std::span<const uint8_t> stored(m_mappedData + seg.dataOffset + rec.offset,
                                        static_cast<size_t>(rec.storedSize));

        std::vector<uint8_t> packed;
        if (encrypted)
        {
            auto masterKey                     = RscKeyDeriver::Derive(m_buildInfo);
            std::array<uint8_t, 32> payloadKey = masterKey;

            if (m_header.flags & RSCF_SegmentKeys)
            {
                const auto kaad = ArpBinding::KeyAad(m_header.packageId, seg.segmentId, seg.keyId);
                const std::span<const uint8_t> keyRecord(m_mappedData + seg.keyOffset,
                                                         static_cast<size_t>(seg.keySize));
                if (!RscKeyWrap::Unwrap(keyRecord, masterKey, kaad, payloadKey))
                {
                    RscKeyDeriver::Wipe(masterKey);
                    return {};
                }
            }

            const auto material = ArpBinding::NonceMaterial(m_header.packageId, seg.segmentId, rec.recordIndex);
            const auto aad = ArpBinding::RecordAad(m_header.packageId, seg.segmentId, rec.recordIndex, rec.assetId);
            packed         = RscCipher::Decrypt(stored, payloadKey, RscNonce::Derive(material), aad);

            RscKeyDeriver::Wipe(masterKey);
            RscKeyDeriver::Wipe(payloadKey);
            if (packed.empty())
                return {}; // Poly1305 tag mismatch: tampered, moved, or wrong key
        } else
        {
            packed.assign(stored.begin(), stored.end());
        }

        std::vector<uint8_t> raw;
        if (!RscCodec::Decompress(std::move(packed), rec.compression, rec.rawSize, raw))
            return {};

        if (rec.shuffleStride > 1)
            raw = RscByteShuffler::Unshuffle(raw, rec.shuffleStride);
        if (raw.size() != rec.rawSize)
            return {};

        if (m_policy.verifyContentHash)
        {
            uint8_t h[32];
            crypto_generichash(h, sizeof(h), raw.data(), raw.size(), nullptr, 0);
            if (sodium_memcmp(h, rec.contentHash.data(), sizeof(h)) != 0)
            {
                sodium_memzero(raw.data(), raw.size());
                return {};
            }
        }
        return raw;
    }

    bool MountedRscFile::MapFile(const std::filesystem::path &path)
    {
        UnmapFile();
#if defined(_WIN32)
        HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE)
            return false;

        LARGE_INTEGER size{};
        if (!GetFileSizeEx(hFile, &size) || size.QuadPart <= 0)
        {
            CloseHandle(hFile);
            return false;
        }
        HANDLE hMapping = CreateFileMappingW(hFile, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (hMapping == nullptr)
        {
            CloseHandle(hFile);
            return false;
        }
        void *view = MapViewOfFile(hMapping, FILE_MAP_READ, 0, 0, 0);
        if (view == nullptr)
        {
            CloseHandle(hMapping);
            CloseHandle(hFile);
            return false;
        }
        m_fileHandle    = hFile;
        m_mappingHandle = hMapping;
        m_mappedData    = static_cast<const uint8_t *>(view);
        m_mappedSize    = static_cast<uint64_t>(size.QuadPart);
        return true;
#else
        int fd = open(path.c_str(), O_RDONLY);
        if (fd < 0)
            return false;
        struct stat st{};
        if (fstat(fd, &st) != 0 || st.st_size <= 0)
        {
            close(fd);
            return false;
        }
        void *view = mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
        if (view == MAP_FAILED)
        {
            close(fd);
            return false;
        }
        m_fileDescriptor = fd;
        m_mappedData     = static_cast<const uint8_t *>(view);
        m_mappedSize     = static_cast<uint64_t>(st.st_size);
        return true;
#endif
    }

    void MountedRscFile::UnmapFile()
    {
#if defined(_WIN32)
        if (m_mappedData != nullptr)
            UnmapViewOfFile(m_mappedData);
        if (m_mappingHandle != nullptr)
            CloseHandle(static_cast<HANDLE>(m_mappingHandle));
        if (m_fileHandle != nullptr)
            CloseHandle(static_cast<HANDLE>(m_fileHandle));
        m_mappingHandle = nullptr;
        m_fileHandle    = nullptr;
#else
        if (m_mappedData != nullptr && m_mappedSize > 0)
            munmap(const_cast<uint8_t *>(m_mappedData), static_cast<size_t>(m_mappedSize));
        if (m_fileDescriptor >= 0)
            close(m_fileDescriptor);
        m_fileDescriptor = -1;
#endif
        m_mappedData = nullptr;
        m_mappedSize = 0;
    }
} // namespace Amaranth
