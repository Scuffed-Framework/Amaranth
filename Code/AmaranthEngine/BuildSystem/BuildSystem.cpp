#include "BuildSystem.hpp"

#include <Engine/Engine.hpp>

#include <sodium.h>

#include <fstream>

#include "Assets/AssetPipeline.hpp"
#include "Assets/ResourceFiles/ResourceSystem.hpp"

namespace Amaranth
{
    struct MasterEntry;
    namespace fs = std::filesystem;

    namespace
    {
        bool ParseHex32(const std::string &hex, std::array<uint8_t, 32> &out)
        {
            if (hex.size() != 64)
                return false;
            return sodium_hex2bin(out.data(), out.size(), hex.c_str(), hex.size(), nullptr, nullptr, nullptr) == 0;
        }
    } // namespace

    bool BuildSystem::Initialize()
    {
        File::SetResourceSystem(Engine::Get()->GetResourceSystem());
        return ModuleRegistrar<BuildSystem>::Initialize();
    }
    bool BuildSystem::Build(const Settings &s, Report &report)
    {
        auto controller = AssetController::Get();
        report          = {};
        if (sodium_init() < 0)
        {
            report.error = "libsodium failed to initialise";
            return false;
        }

        std::error_code ec;
        fs::create_directories(s.tbfDir, ec);
        fs::create_directories(s.outputDir, ec);

        // ---- PREPROCESSOR: strip metadata, cook, write one .tbf per asset ----
        std::vector<fs::path> tbfFiles;
        for (const std::shared_ptr<AssetBase> &asset: controller->assets_)
        {
            if (!asset)
                continue;

            TbfAsset tbf;
            tbf.id              = UUID::FromString(asset->uuid.ToString());
            tbf.type            = std::string(asset->RTTI_GetTypeName());
            tbf.name            = asset->name;
            tbf.schemaVersion   = static_cast<uint32_t>(asset->schemaVersion);
            tbf.importerVersion = static_cast<uint32_t>(asset->importerVersion);
            for (const UUID &dep: asset->dependencies)
                tbf.dependencies.push_back(UUID::FromString(dep.ToString()));
            tbf.streamable = s.config.streaming;
            if (s.tune)
                s.tune(*asset, tbf);

            const fs::path tbfPath = s.tbfDir / (tbf.id.ToString() + ".tbf");
            const bool haveHash    = ParseHex32(asset->sourceHash, tbf.sourceHash);

            // build cache: same source hash + importer version => the cooked payload is still valid
            if (s.keepTbf && haveHash && fs::exists(tbfPath, ec))
            {
                TbfAsset cached;
                if (Tbf::Load(tbfPath, cached) && cached.sourceHash == tbf.sourceHash &&
                    cached.importerVersion == tbf.importerVersion && cached.type == tbf.type)
                {
                    tbfFiles.push_back(tbfPath);
                    ++report.cachedTbfs;
                    continue;
                }
            }

            if (!asset->Cook(tbf.payload) || tbf.payload.empty())
            {
                Log::Warning("BuildSystem: '{}' produced no payload; not packaged.", asset->name);
                ++report.skippedAssets;
                continue;
            }
            if (!haveHash)
                crypto_generichash(tbf.sourceHash.data(), tbf.sourceHash.size(), tbf.payload.data(), tbf.payload.size(),
                                   nullptr, 0);

            if (!Tbf::Save(tbfPath, tbf))
            {
                report.error = "cannot write " + tbfPath.string();
                return false;
            }
            tbfFiles.push_back(tbfPath);
        }

        if (tbfFiles.empty())
        {
            report.error = "no assets to package";
            return false;
        }

        // ---- COMPILER: .tbf -> .rsc + master manifest ----
        ArpBuilder::Options opt;
        opt.config        = s.config;
        opt.buildInfo     = s.buildInfo;
        opt.outputDir     = s.outputDir;
        opt.signingKey    = s.signingKey;
        opt.hasSigningKey = s.hasSigningKey;

        ArpBuilder builder(opt);
        for (const fs::path &p: tbfFiles)
        {
            if (!builder.AddTbf(p))
            {
                report.error = builder.LastError();
                return false;
            }
            ++report.packedAssets;
        }
        if (!builder.Finish(report.result))
        {
            report.error = builder.LastError();
            return false;
        }
        for (const std::string &w: report.result.warnings)
            Log::Warning("BuildSystem: {}", w);

        // plaintext master manifest; the POSTPROCESSOR seals it (ArpPostProcessor::SealMasterManifest)
        {
            std::ofstream f(s.outputDir / "master.manifest", std::ios::binary | std::ios::trunc);
            f.write(reinterpret_cast<const char *>(report.result.masterManifest.data()),
                    static_cast<std::streamsize>(report.result.masterManifest.size()));
            if (!f)
            {
                report.error = "cannot write master.manifest";
                return false;
            }
        }

        if (!s.keepTbf)
            for (const fs::path &p: tbfFiles)
                fs::remove(p, ec);

        Log::Info("BuildSystem: packed {} assets into {} package(s).", report.packedAssets,
                  report.result.packages.size());
        return true;
    }

    std::shared_ptr<AssetBase> ArpLoadAsset(const UUID &id)
    {
        auto resources = Engine::Get()->GetResourceSystem();
        if (!resources || !resources->IsInitialized())
            return nullptr; // dev run: no packed archive mounted
        const MasterEntry *entry = resources->Find(id);
        if (!entry)
            return nullptr;

        const AssetClassInfo *cls = AssetClassRegistry::Get().Find(entry->type);
        if (!cls || !cls->create)
        {
            Log::Error("ARP: no asset class '{}' registered (asset {}).", entry->type, id.ToString());
            return nullptr;
        }

        const std::vector<uint8_t> payload = resources->ReadAsset(id);
        if (payload.empty())
        {
            Log::Error("ARP: asset {} could not be read: {}", id.ToString(), resources->LastError());
            return nullptr;
        }

        std::shared_ptr<AssetBase> asset = cls->create();
        asset->uuid                      = UUID::FromString(id.ToString());
        if (const ArpRecord *rec = resources->Describe(id))
        {
            asset->schemaVersion   = static_cast<int>(rec->schemaVersion);
            asset->importerVersion = static_cast<int>(rec->importerVersion);
            asset->name            = rec->name;
            for (const UUID &d: rec->dependencies)
                asset->dependencies.push_back(UUID::FromString(d.ToString()));
        }

        if (!asset->Load(payload))
        {
            Log::Error("ARP: asset {} failed to deserialize.", id.ToString());
            return nullptr;
        }
        return asset;
    }

    std::vector<std::shared_ptr<AssetBase>> ArpLoadAllAssets()
    {
        std::vector<std::shared_ptr<AssetBase>> out;

        // Dev runs have no packed archive (the Engine only owns a ResourceSystem once one is mounted); assets then
        // come from loose .meta files instead, so there is nothing to load here.
        const ResourceSystem *resources = Engine::Get()->GetResourceSystem();
        if (!resources || !resources->IsInitialized())
            return out;

        for (const MasterEntry *e: resources->Entries())
            if (auto a = ArpLoadAsset(e->id))
                out.push_back(std::move(a));
        return out;
    }
} // namespace Amaranth
