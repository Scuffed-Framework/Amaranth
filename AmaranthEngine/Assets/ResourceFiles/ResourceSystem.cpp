#include "ResourceSystem.hpp"

#include <sodium.h>

#include <cstring>
#include <fstream>

namespace Amaranth
{
    namespace E = ::Amaranth::EBML;

    namespace MasterManifest
    {
        static constexpr uint8_t kMagic[4] = {'A', 'R', 'S', 'C'};

        std::vector<uint8_t> Seal(std::span<const uint8_t> plain, const RscKeyDeriver::BuildInfo &info)
        {
            auto key = RscKeyDeriver::Derive(info);
            RscNonce nonce{};
            RscRandom::Fill(nonce.bytes, sizeof(nonce.bytes));
            auto sealed = RscCipher::Encrypt(plain, key, nonce, kMagic);
            RscKeyDeriver::Wipe(key);
            if (sealed.empty())
                return {};

            std::vector<uint8_t> out(4 + sizeof(nonce.bytes) + sealed.size());
            std::memcpy(out.data(), kMagic, 4);
            std::memcpy(out.data() + 4, nonce.bytes, sizeof(nonce.bytes));
            std::memcpy(out.data() + 4 + sizeof(nonce.bytes), sealed.data(), sealed.size());

            return out;
        }

        std::vector<uint8_t> Open(std::span<const uint8_t> sealed, const RscKeyDeriver::BuildInfo &info)
        {
            if (sealed.size() < 4 + 12 + RscCipher::TAG_BYTES || std::memcmp(sealed.data(), kMagic, 4) != 0)
                return {};
            RscNonce nonce{};
            std::memcpy(nonce.bytes, sealed.data() + 4, sizeof(nonce.bytes));
            auto key   = RscKeyDeriver::Derive(info);
            auto plain = RscCipher::Decrypt(sealed.subspan(4 + sizeof(nonce.bytes)), key, nonce, kMagic);
            RscKeyDeriver::Wipe(key);
            return plain;
        }
    } // namespace MasterManifest

    bool ArpPostProcessor::SealMasterManifest(std::span<const uint8_t> plain, const RscKeyDeriver::BuildInfo &info,
                                              const std::filesystem::path &outFile)
    {
        if (sodium_init() < 0)
            return false;
        const auto sealed = MasterManifest::Seal(plain, info);
        if (sealed.empty())
            return false;
        std::ofstream f(outFile, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char *>(sealed.data()), static_cast<std::streamsize>(sealed.size()));
        return static_cast<bool>(f);
    }

    bool ResourceSystem::Initialize(std::span<const uint8_t> manifestBytes, bool plaintextManifest,
                                    const std::filesystem::path &packageDirectory,
                                    const RscKeyDeriver::BuildInfo &buildInfo, const MountPolicy &policy)
    {
        Shutdown();
        if (sodium_init() < 0)
        {
            m_error = "libsodium failed to initialise";
            return false;
        }
        if (!plaintextManifest && policy.requireManifestEncryption == false)
        {
            // fine: a sealed manifest is always acceptable
        }
        if (plaintextManifest && policy.requireManifestEncryption)
        {
            m_error = "policy requires a sealed master manifest";
            return false;
        }

        std::vector<uint8_t> plain;
        if (plaintextManifest)
            plain.assign(manifestBytes.begin(), manifestBytes.end());
        else
            plain = MasterManifest::Open(manifestBytes, buildInfo);
        if (plain.empty())
        {
            m_error = "master manifest failed authentication";
            return false;
        }

        try
        {
            using namespace ArpIds;
            static const E::Schema schema = GenerateBuildSchema();
            auto parsed                   = E::parse_element(plain, schema);
            const E::Element &root        = parsed.element;
            if (root.id() != Master || parsed.consumed != plain.size())
                throw std::runtime_error("bad master manifest root");

            auto need = [](const E::Element &p, E::Identifier id) -> const E::Element &
            {
                const E::Element *e = p.find(id);
                if (!e)
                    throw std::runtime_error("master manifest missing element");
                return *e;
            };
            auto toId = [](const std::vector<uint8_t> &raw)
            {
                if (raw.size() != 16)
                    throw std::runtime_error("bad id length");
                constexpr UUID id;
                std::memcpy(const_cast<uint8_t *>(id.Bytes()), raw.data(), 16);
                return id;
            };

            if (need(root, MasterVersion).as_uint() != ARP_MASTER_VERSION)
                throw std::runtime_error("unsupported master manifest version");
            if (need(root, MasterBuildId).as_uint() != RscKeyDeriver::BuildId(buildInfo))
                throw std::runtime_error("master manifest was built for a different BuildInfo");

            for (const E::Element &c: root.children())
            {
                if (c.id() == MasterPackage)
                {
                    MasterPackageInfo p;
                    p.packageId = toId(need(c, MasterPackageId).raw());
                    p.fileName  = need(c, MasterPackageFile).as_string();
                    p.size      = need(c, MasterPackageSize).as_uint();
                    // the manifest names files; it must not be able to point outside the package directory
                    if (p.fileName.empty() || p.fileName.find_first_of("/\\") != std::string::npos ||
                        p.fileName.find("..") != std::string::npos)
                        throw std::runtime_error("unsafe package file name");
                    m_packages.push_back(std::move(p));
                } else if (c.id() == MasterAsset)
                {
                    MasterEntry e;
                    e.id           = toId(need(c, MasterAssetId).raw());
                    e.packageIndex = static_cast<uint32_t>(need(c, MasterAssetPackage).as_uint());
                    e.segmentId    = static_cast<uint32_t>(need(c, MasterAssetSegment).as_uint());
                    e.recordIndex  = static_cast<uint32_t>(need(c, MasterAssetRecord).as_uint());
                    e.nameHash     = need(c, MasterAssetNameHash).as_uint();
                    e.type         = need(c, MasterAssetType).as_string();
                    m_byNameHash.emplace(e.nameHash, e.id);
                    if (!m_entries.emplace(e.id, e).second)
                        throw std::runtime_error("duplicate asset id in master manifest");
                }
            }
            for (const auto &[id, e]: m_entries)
                if (e.packageIndex >= m_packages.size())
                    throw std::runtime_error("asset points at a missing package");
        } catch (const std::exception &e)
        {
            m_error = std::string("master manifest: ") + e.what();
            m_packages.clear();
            m_entries.clear();
            m_byNameHash.clear();
            return false;
        }

        m_dir       = packageDirectory;
        m_buildInfo = buildInfo;
        m_policy    = policy;
        m_mounted.clear();
        m_mounted.resize(m_packages.size());
        m_initialized = true;
        return true;
    }

    void ResourceSystem::Shutdown()
    {
        std::lock_guard lock(m_mountMutex);
        m_mounted.clear();
        m_packages.clear();
        m_entries.clear();
        m_byNameHash.clear();
        m_initialized = false;
    }

    const MasterEntry *ResourceSystem::Find(const UUID &id) const
    {
        const auto it = m_entries.find(id);
        return it == m_entries.end() ? nullptr : &it->second;
    }

    std::optional<UUID> ResourceSystem::ResolveName(std::string_view name) const
    {
        auto it = m_byNameHash.find(HashAssetName(name));
        if (it == m_byNameHash.end())
            return std::nullopt;
        return it->second;
    }

    std::vector<const MasterEntry *> ResourceSystem::Entries() const
    {
        std::vector<const MasterEntry *> out;
        out.reserve(m_entries.size());
        for (const auto &[id, e]: m_entries)
            out.push_back(&e);
        return out;
    }

    MountedRscFile *ResourceSystem::GetPackage(uint32_t index)
    {
        std::lock_guard lock(m_mountMutex);
        if (index >= m_mounted.size())
            return nullptr;
        if (!m_mounted[index])
        {
            auto pkg = std::make_unique<MountedRscFile>();
            if (!pkg->Mount(m_dir / m_packages[index].fileName, m_buildInfo, m_policy))
            {
                m_error = "package '" + m_packages[index].fileName + "': " + pkg->LastError();
                return nullptr;
            }
            // the file on disk must be the package the manifest was built against
            if (pkg->GetPackageId() != m_packages[index].packageId)
            {
                m_error = "package '" + m_packages[index].fileName + "' has an unexpected package id";
                return nullptr;
            }
            m_mounted[index] = std::move(pkg);
        }
        return m_mounted[index].get();
    }

    const ArpRecord *ResourceSystem::Describe(const UUID &id)
    {
        const MasterEntry *e = Find(id);
        if (!e)
            return nullptr;
        const MountedRscFile *pkg = GetPackage(e->packageIndex);
        const ArpRecord *r        = pkg ? pkg->FindRecord(id) : nullptr;
        if (!r)
            return nullptr;
        // the registry and the package's authenticated directory must agree on where the asset lives
        const ArpSegment &seg = pkg->GetSegments()[r->segmentIndex];
        if (seg.segmentId != e->segmentId || r->recordIndex != e->recordIndex)
            return nullptr;
        return r;
    }

    std::vector<uint8_t> ResourceSystem::ReadAsset(const UUID &id)
    {
        const MasterEntry *e = Find(id);
        if (!e)
            return {};
        MountedRscFile *pkg = GetPackage(e->packageIndex);
        if (!pkg)
            return {};
        const ArpRecord *r = Describe(id);
        return r ? pkg->ReadRecord(*r) : std::vector<uint8_t>{};
    }
} // namespace Amaranth
