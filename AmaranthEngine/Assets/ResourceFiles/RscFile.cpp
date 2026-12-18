#include "RscFile.hpp"
#include "RscCodec.hpp"

#include <LowLevel/FileSystem/File.hpp>
#include <sodium.h>

#include <algorithm>
#include <cstring>
#include <numeric>


namespace Amaranth
{
    namespace E = ::Amaranth::EBML;

    uint64_t ArpBuilder::BuildIdFor(const RscKeyDeriver::BuildInfo &info) { return RscKeyDeriver::BuildId(info); }

    std::string ArpBuilder::PackageFileName(size_t packageIndex)
    {
        static constexpr const char *kRanges[4] = {"AF", "GL", "MR", "SZ"};
        std::string name                        = kRanges[packageIndex % 4];
        if (packageIndex >= 4)
            name += std::to_string(packageIndex / 4 + 1);
        return name + ".rsc";
    }

    ArpBuilder::ArpBuilder(Options options) : m_opt(std::move(options))
    {
        if (sodium_init() < 0)
            throw std::runtime_error("libsodium failed to initialise");
        m_masterKey = RscKeyDeriver::Derive(m_opt.buildInfo);
        if (m_opt.config.targetSegmentSize == 0)
            m_opt.config.targetSegmentSize = RSC_DEFAULT_SEGMENT_SIZE;
        if (m_opt.config.targetPackageSize == 0)
            m_opt.config.targetPackageSize = RSC_DEFAULT_PACKAGE_SIZE;
    }

    ArpBuilder::~ArpBuilder()
    {
        RscKeyDeriver::Wipe(m_masterKey);
        sodium_memzero(m_cur.key.data(), m_cur.key.size());
        for (auto &s: m_segments)
            sodium_memzero(s.key.data(), s.key.size());
    }

    bool ArpBuilder::Fail(std::string msg)
    {
        m_error = std::move(msg);
        return false;
    }

    void ArpBuilder::BeginPackageIfNeeded()
    {
        if (m_packageOpen)
            return;
        RscRandom::Fill((void *) m_packageId.Bytes(), 16);
        m_segments.clear();
        m_usedSegmentIds.clear();
        m_packageBytes = 0;
        m_packageOpen  = true;
    }

    void ArpBuilder::BeginSegment()
    {
        BeginPackageIfNeeded();
        m_cur = PendingSegment{};

        // Segment ids are random (not 0,1,2...) so they reveal nothing about layout or order.
        uint32_t id;
        do
        {
            RscRandom::Fill(&id, sizeof(id));
        } while (id == 0 || !m_usedSegmentIds.insert(id).second);
        m_cur.id = id;
        RscRandom::Fill(&m_cur.keyId, sizeof(m_cur.keyId));

        if (m_opt.config.payloadEncryption && m_opt.config.segmentKeys)
            RscRandom::Fill(m_cur.key.data(), m_cur.key.size());
        else
            m_cur.key = m_masterKey; // no per-segment key: payloads use the master key directly

        m_segmentOpen = true;
    }

    bool ArpBuilder::AddAsset(const TbfAsset &a)
    {
        if (a.id.IsNull())
            return Fail("asset '" + a.name + "' has a null asset id");
        if (a.payload.empty())
            return Fail("asset '" + a.name + "' has an empty payload");
        if (a.payload.size() > RSC_MAX_ASSET_SIZE)
            return Fail("asset '" + a.name + "' exceeds RSC_MAX_ASSET_SIZE");
        if (!m_seen.insert(a.id).second)
            return Fail("duplicate asset id " + a.id.ToString() + " ('" + a.name + "')");

        if (!m_segmentOpen)
            BeginSegment();

        // 1. shuffle  2. compress (falls back to None if it doesn't help)  3. encrypt
        uint8_t stride                = 1;
        std::vector<uint8_t> shuffled = RscByteShuffler::Shuffle(a.payload, a.shuffleStride, stride);
        RscCodec::Compressed packed   = RscCodec::Compress(shuffled, a.compression);

        const auto recordIndex = static_cast<uint32_t>(m_cur.records.size());

        std::vector<uint8_t> stored;
        if (m_opt.config.payloadEncryption)
        {
            const auto material = ArpBinding::NonceMaterial(m_packageId.Bytes(), m_cur.id, recordIndex);
            const auto aad      = ArpBinding::RecordAad(m_packageId.Bytes(), m_cur.id, recordIndex, a.id);
            stored              = RscCipher::Encrypt(packed.data, m_cur.key, RscNonce::Derive(material), aad);
            if (stored.empty())
                return Fail("encryption failed for '" + a.name + "'");
        } else
        {
            stored = std::move(packed.data);
        }

        ArpRecord rec;
        rec.assetId         = a.id;
        rec.nameHash        = HashAssetName(a.name);
        rec.type            = a.type;
        rec.name            = m_opt.config.obfuscation ? std::string{} : a.name;
        rec.offset          = m_cur.data.size();
        rec.storedSize      = stored.size();
        rec.rawSize         = a.payload.size();
        rec.compression     = packed.codec;
        rec.shuffleStride   = stride;
        rec.schemaVersion   = a.schemaVersion;
        rec.importerVersion = a.importerVersion;
        rec.dependencies    = a.dependencies;
        crypto_generichash(rec.contentHash.data(), rec.contentHash.size(), a.payload.data(), a.payload.size(), nullptr,
                           0);

        m_cur.data.insert(m_cur.data.end(), stored.begin(), stored.end());
        m_cur.records.push_back(std::move(rec));

        MasterRow row;
        row.id       = a.id;
        row.loc      = {m_packageIndex, m_cur.id, recordIndex};
        row.nameHash = HashAssetName(a.name);
        row.type     = a.type;
        row.deps     = a.dependencies;
        m_rows.push_back(std::move(row));

        if (m_cur.data.size() >= m_opt.config.targetSegmentSize)
        {
            if (!CloseSegment())
                return false;
            if (m_packageBytes >= m_opt.config.targetPackageSize && !FlushPackage())
                return false;
        }
        return true;
    }

    bool ArpBuilder::AddTbf(const std::filesystem::path &tbfPath)
    {
        TbfAsset asset;
        std::string err;
        if (!Tbf::Load(tbfPath, asset, &err))
            return Fail("cannot read " + tbfPath.string() + ": " + err);
        return AddAsset(asset);
    }

    bool ArpBuilder::CloseSegment()
    {
        if (!m_segmentOpen)
            return true;
        m_segmentOpen = false;

        if (m_cur.records.empty())
        {
            m_usedSegmentIds.erase(m_cur.id);
            return true;
        }

        if (m_opt.config.payloadEncryption && m_opt.config.segmentKeys)
        {
            const auto aad  = ArpBinding::KeyAad(m_packageId.Bytes(), m_cur.id, m_cur.keyId);
            m_cur.keyRecord = RscKeyWrap::Wrap(m_cur.key, m_masterKey, aad);
            if (m_cur.keyRecord.empty())
                return Fail("segment key wrap failed");
        }
        sodium_memzero(m_cur.key.data(), m_cur.key.size());

        m_packageBytes += m_cur.keyRecord.size() + m_cur.data.size();
        m_segments.push_back(std::move(m_cur));
        m_cur = PendingSegment{};
        return true;
    }

    std::vector<uint8_t> ArpBuilder::BuildManifest(const std::vector<size_t> &manifestOrder) const
    {
        using namespace ArpIds;
        EBML::Element root = EBML::Element::make_master(Manifest);
        root.add(EBML::Element::make_uint(ManifestVersion, ARP_MANIFEST_VERSION));
        root.add(EBML::Element::make_binary(PackageId, {m_packageId.ToString().begin(), m_packageId.ToString().end()}));
        root.add(EBML::Element::make_uint(BuildId, BuildIdFor(m_opt.buildInfo)));
        root.add(EBML::Element::make_uint(BuildTimestamp, m_opt.buildInfo.buildTimestamp));

        for (size_t si: manifestOrder)
        {
            const PendingSegment &seg = m_segments[si];
            EBML::Element e           = EBML::Element::make_master(Segment);
            e.add(EBML::Element::make_uint(SegmentId, seg.id));
            e.add(EBML::Element::make_uint(SegKeyOffset, seg.keyOffset));
            e.add(EBML::Element::make_uint(SegKeySize, seg.keyRecord.size()));
            e.add(EBML::Element::make_uint(SegKeyId, seg.keyId));
            e.add(EBML::Element::make_uint(SegDataOffset, seg.dataOffset));
            e.add(EBML::Element::make_uint(SegDataSize, seg.data.size()));

            // Records stay in recordIndex order: the index is part of each record's nonce and AAD.
            for (const ArpRecord &r: seg.records)
            {
                EBML::Element rec = EBML::Element::make_master(Record);
                rec.add(EBML::Element::make_binary(RecAssetId,
                                                   {r.assetId.ToString().begin(), r.assetId.ToString().end()}));
                rec.add(EBML::Element::make_uint(RecNameHash, r.nameHash));
                rec.add(EBML::Element::make_utf8(RecType, r.type));
                if (!r.name.empty())
                    rec.add(EBML::Element::make_utf8(RecName, r.name));
                rec.add(EBML::Element::make_uint(RecOffset, r.offset));
                rec.add(EBML::Element::make_uint(RecStoredSize, r.storedSize));
                rec.add(EBML::Element::make_uint(RecRawSize, r.rawSize));
                rec.add(EBML::Element::make_uint(RecCompression, static_cast<uint64_t>(r.compression)));
                rec.add(EBML::Element::make_uint(RecShuffleStride, r.shuffleStride));
                rec.add(EBML::Element::make_uint(RecFlags, r.flags));
                rec.add(EBML::Element::make_uint(RecSchema, r.schemaVersion));
                rec.add(EBML::Element::make_uint(RecImporterVersion, r.importerVersion));
                rec.add(EBML::Element::make_binary(RecContentHash, {r.contentHash.begin(), r.contentHash.end()}));
                if (!r.dependencies.empty())
                {
                    std::vector<uint8_t> deps;
                    for (const UUID &d: r.dependencies)
                        deps.insert(deps.end(), d.ToString().begin(), d.ToString().end());
                    rec.add(EBML::Element::make_binary(RecDependencies, std::move(deps)));
                }
                e.add(std::move(rec));
            }
            root.add(std::move(e));
        }
        return EBML::serialize(root);
    }

    bool ArpBuilder::FlushPackage()
    {
        if (!CloseSegment())
            return false;
        if (!m_packageOpen || m_segments.empty())
        {
            m_packageOpen = false;
            return true;
        }

        const RscBuildConfig &cfg = m_opt.config;
        if (cfg.signatures && !m_opt.hasSigningKey)
            return Fail("AMARANTH_RSC_SIGNATURES is on but no signing key was provided");

        // Physical segment order and manifest listing order are shuffled independently when obfuscating.
        auto shuffled = [&](size_t n)
        {
            std::vector<size_t> order(n);
            std::iota(order.begin(), order.end(), size_t{0});
            if (cfg.obfuscation)
                for (size_t i = n; i > 1; --i)
                    std::swap(order[i - 1], order[RscRandom::Uniform(static_cast<uint32_t>(i))]);
            return order;
        };
        const std::vector<size_t> physical = shuffled(m_segments.size());
        const std::vector<size_t> listing  = shuffled(m_segments.size());

        uint64_t cursor = sizeof(ResourceFileHeader);
        for (size_t si: physical)
        {
            PendingSegment &seg = m_segments[si];
            seg.keyOffset       = cursor;
            cursor += seg.keyRecord.size();
            seg.dataOffset = cursor;
            cursor += seg.data.size();
        }

        std::vector<uint8_t> manifest = BuildManifest(listing);

        ResourceFileHeader header{};
        std::memcpy(header.magic, RSC_MAGIC, 4);
        header.version      = RSC_VERSION;
        header.flags        = cfg.HeaderFlags();
        header.segmentCount = static_cast<uint32_t>(m_segments.size());
        std::memcpy(header.packageId, m_packageId.Bytes(), 16);
        header.buildId        = BuildIdFor(m_opt.buildInfo);
        header.manifestOffset = cursor;

        const bool sealManifest = (header.flags & RSCF_ManifestEncrypted) != 0;
        header.manifestSize     = manifest.size() + (sealManifest ? RscCipher::TAG_BYTES : 0);
        header.totalSize        = cursor + header.manifestSize;
        if (sealManifest)
            RscRandom::Fill(header.manifestNonce, sizeof(header.manifestNonce));

        if (sealManifest)
        {
            RscNonce nonce{};
            std::memcpy(nonce.bytes, header.manifestNonce, sizeof(nonce.bytes));
            const std::span<const uint8_t> aad(reinterpret_cast<const uint8_t *>(&header), RSC_SIGNED_HEADER_BYTES);
            manifest = RscCipher::Encrypt(manifest, m_masterKey, nonce, aad);
            if (manifest.empty() || manifest.size() != header.manifestSize)
                return Fail("manifest encryption failed");
        }

        if (header.flags & RSCF_Signed)
        {
            std::vector<uint8_t> msg(RSC_SIGNED_HEADER_BYTES + manifest.size());
            std::memcpy(msg.data(), &header, RSC_SIGNED_HEADER_BYTES);
            std::memcpy(msg.data() + RSC_SIGNED_HEADER_BYTES, manifest.data(), manifest.size());
            const auto sig = RscSigner::Sign(msg, m_opt.signingKey);
            std::memcpy(header.signature, sig.data(), sig.size());
        }

        std::error_code ec;
        std::filesystem::create_directories(m_opt.outputDir, ec);

        PackageResult pr;
        pr.packageId    = m_packageId;
        pr.fileName     = PackageFileName(m_packageIndex);
        pr.size         = header.totalSize;
        pr.segmentCount = header.segmentCount;

        // Write to a temp name and rename, so a failed build never leaves a half-written package behind.
        const std::filesystem::path finalPath = m_opt.outputDir / pr.fileName;
        const std::filesystem::path tmpPath   = finalPath.string() + ".tmp";
        {
            File out(tmpPath.string());
            if (!out.Open(FileMode::Write))
                return Fail("cannot create " + tmpPath.string());

            bool ok = out.Write(&header, sizeof(header)) == sizeof(header);
            for (size_t si: physical)
            {
                const PendingSegment &seg = m_segments[si];
                if (!seg.keyRecord.empty())
                    ok = ok && out.Write(seg.keyRecord.data(), seg.keyRecord.size()) == seg.keyRecord.size();
                ok = ok && out.Write(seg.data.data(), seg.data.size()) == seg.data.size();
            }
            ok = ok && out.Write(manifest.data(), manifest.size()) == manifest.size();
            out.Close();
            if (!ok)
                return Fail("write failed for " + tmpPath.string());
        }
        std::filesystem::rename(tmpPath, finalPath, ec);
        if (ec)
            return Fail("cannot move " + tmpPath.string() + " into place: " + ec.message());

        m_packages.push_back(std::move(pr));
        m_segments.clear();
        m_packageOpen = false;
        ++m_packageIndex;
        return true;
    }

    bool ArpBuilder::Finish(Result &out)
    {
        if (m_rows.empty())
            return Fail("nothing to build: no assets were added");
        if (!FlushPackage())
            return false;

        using namespace ArpIds;
        EBML::Element root = EBML::Element::make_master(Master);
        root.add(EBML::Element::make_uint(MasterVersion, ARP_MASTER_VERSION));
        root.add(EBML::Element::make_uint(MasterBuildId, BuildIdFor(m_opt.buildInfo)));

        for (const PackageResult &p: m_packages)
        {
            EBML::Element e = EBML::Element::make_master(MasterPackage);
            e.add(EBML::Element::make_binary(MasterPackageId,
                                             {p.packageId.ToString().begin(), p.packageId.ToString().end()}));
            e.add(EBML::Element::make_utf8(MasterPackageFile, p.fileName));
            e.add(EBML::Element::make_uint(MasterPackageSize, p.size));
            root.add(std::move(e));
        }

        out.locations.clear();
        out.warnings.clear();
        for (const MasterRow &r: m_rows)
        {
            EBML::Element e = EBML::Element::make_master(MasterAsset);
            e.add(EBML::Element::make_binary(MasterAssetId, {r.id.ToString().begin(), r.id.ToString().end()}));
            e.add(EBML::Element::make_uint(MasterAssetPackage, r.loc.packageIndex));
            e.add(EBML::Element::make_uint(MasterAssetSegment, r.loc.segmentId));
            e.add(EBML::Element::make_uint(MasterAssetRecord, r.loc.recordIndex));
            e.add(EBML::Element::make_uint(MasterAssetNameHash, r.nameHash));
            e.add(EBML::Element::make_utf8(MasterAssetType, r.type));
            root.add(std::move(e));

            out.locations.emplace(r.id, r.loc);
            for (const UUID &d: r.deps)
                if (!m_seen.contains(d))
                    out.warnings.push_back("asset " + r.id.ToString() + " depends on " + d.ToString() +
                                           " which is not part of this build");
        }

        out.packages       = m_packages;
        out.masterManifest = EBML::serialize(root);
        return true;
    }
} // namespace Amaranth
