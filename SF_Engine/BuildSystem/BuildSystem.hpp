#pragma once

#include <Engine/Module.hpp>

#include <Engine/InitGame/AppInfo.hpp>

#include <Assets/ResourceFiles/ResourceFileHeader.hpp>
#include <Assets/ResourceFiles/ResourceSystem.hpp>
#include <Assets/ResourceFiles/RscCrypto.hpp>
#include <Assets/ResourceFiles/RscFile.hpp>
#include <LowLevel/FileSystem/File.hpp>

namespace SF::Engine
{
    class ResourceSystem;
    class AssetController;
    struct TbfAsset;
    class AssetBase;
    constexpr void GenerateLinuxDesktopFile(const AppInfo &appInfo, File &location, const File &Executable)
    {
        location << "[Desktop Entry]\n";
        location << "Type=Application\n";
        location << "Version" << appInfo.version.ToString().data() << "\n";
        location << "Name=" << appInfo.name << "\n";
        location << "Exec=" << Executable.GetFullPath() << "\n";
        location << "Icon=" << (appInfo.name + ".png") << "\n";
        location << "Terminal=false\n";
        location << "Categories=Game\n";
    }


    class BuildSystem : public ModuleRegistrar<BuildSystem>
    {
        REGISTER_MODULE(BuildSystem, ModuleStage::Never);

        void ProcessAndCompileEngineSources(); // Copy engine sources, remove unnecessary stuff

    public:
        ~BuildSystem() override = default;
        void Update() override {}
        bool Initialize() override;

        struct Settings
        {
            RscBuildConfig config;
            RscKeyDeriver::BuildInfo buildInfo{};
            std::filesystem::path outputDir; // .rsc packages + master.manifest (plaintext) land here
            std::filesystem::path tbfDir;    // temporary build files
            bool keepTbf = false;            // build caching
            RscSigner::SecretKey signingKey{};
            bool hasSigningKey = false;

            // Per-asset tuning of codec / stride / streaming. Default: LZ4, auto stride, streamable.
            std::function<void(const AssetBase &, TbfAsset &)> tune;
        };

        struct Report
        {
            size_t packedAssets  = 0;
            size_t skippedAssets = 0; // procedural assets / assets that failed to cook
            size_t cachedTbfs    = 0;
            ArpBuilder::Result result;
            std::string error;
        };

        static bool Build(const Settings &settings, Report &report);
    };

    //  Runtime glue: an asset out of the packaged build, as a live AssetBase. This is ARP steps 2-8 for one
    //  asset: UUID -> master manifest -> package -> record -> decrypt/decompress -> AssetBase::Load(payload).
    //  The asset class comes from the manifest's type name through AssetClassRegistry (same registry the
    //  editor's .meta loading uses).
    [[nodiscard]] std::shared_ptr<AssetBase> ArpLoadAsset(const UUID &id);

    // Eagerly loads everything in the manifest. Intended body for AssetController::LoadResourceFiles() on
    // small games; large ones should call ArpLoadAsset() on demand (the runtime decrypts one record at a time).
    [[nodiscard]] std::vector<std::shared_ptr<AssetBase>> ArpLoadAllAssets();
} // namespace SF::Engine
