#pragma once

#include <Core/UUID.hpp>
#include <Engine/Log/Log.hpp>
#include <Engine/Module.hpp>
#include <LowLevel/FileSystem/File.hpp>
#include <LowLevel/Reflection/RTTI/RTTICast.hpp>
#include <LowLevel/XML/XMLModule.hpp>
#include <array>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>


namespace Amaranth
{
    class AssetBase;
    using AssetFactoryFn = std::function<std::shared_ptr<AssetBase>()>;

    // What the editor needs to know about an asset *class* (Unreal-style: the class is the type, there is no
    // AssetType enum). Filled in at registration, looked up through AssetBase::GetAssetClass().
    struct AssetClassDesc
    {
        std::string displayName = "Asset";                      // "Material", "Mesh", ... shown in the browser
        std::array<float, 4> accent{0.60f, 0.60f, 0.60f, 1.0f}; // type color bar on browser cards
        const char *glyph = nullptr;                            // icon-font glyph (UTF-8), null = generic file
    };

    struct AssetClassInfo : AssetClassDesc
    {
        // should probably hold a UUID as the type, like UUID_Asset or UUID_Audio
        std::string typeName; // T::RTTI_TypeName(); also what "ConcreteType" holds in a .meta file
        AssetFactoryFn create;
    };

    // Every concrete asset class, registered once. Replaces the old AssetType enum + the factory map.
    //   - AssetRegistrar<MyAsset>{AssetClassDesc{...}} adds a class.
    //   - Filtering / icons / "what is this asset" go through the class (GetAssetClass(), IsAsset<T>()),
    //     never through a numeric type.
    class AssetClassRegistry
    {
    public:
        static AssetClassRegistry &Get()
        {
            static AssetClassRegistry instance;
            return instance;
        }

        bool Register(AssetClassInfo info)
        {
            if (byName_.contains(info.typeName))
            {
                Log::Error("AssetClassRegistry: '{}' registered more than once; ignoring duplicate.", info.typeName);
                return false;
            }
            classes_.push_back(std::make_unique<AssetClassInfo>(std::move(info)));
            const AssetClassInfo *ptr = classes_.back().get();
            byName_.emplace(ptr->typeName, ptr);
            ordered_.push_back(ptr);
            return true;
        }

        [[nodiscard]] const AssetClassInfo *Find(std::string_view typeName) const
        {
            const auto it = byName_.find(std::string(typeName));
            return it != byName_.end() ? it->second : nullptr;
        }

        template<typename T>
        [[nodiscard]] const AssetClassInfo *Find() const
        {
            return Find(std::string_view(T::RTTI_TypeName()));
        }

        // In registration order.
        [[nodiscard]] const std::vector<const AssetClassInfo *> &All() const { return ordered_; }

    private:
        std::vector<std::unique_ptr<AssetClassInfo>> classes_;
        std::vector<const AssetClassInfo *> ordered_;
        std::unordered_map<std::string, const AssetClassInfo *> byName_;
    };

    // The editor-side half of the Asset-Resource-Protocol (see Assets/AssetAndResourceProtocol).
    // Everything below is written to the "<source file>.meta" sidecar. No keys, no payload copies.
    class AssetBase : public Serializable
    {
        AMARANTH_RTTI(AssetBase, Serializable)
    public:
        static constexpr int kSchemaVersion = 1;

        // The source file this asset was imported from (it sits next to its .meta). Empty for procedural assets.
        std::filesystem::path assetPath;
        std::string name;
        UUID uuid = UUID::Generate(); // stable asset ID: scenes reference assets by this, never by path

        int schemaVersion   = kSchemaVersion;
        int importerVersion = 0;   // bumped when an importer changes what it produces; lets us detect stale imports
        std::string sourceHash;    // BLAKE2b-256 (hex) of the source bytes at import time
        std::string packageId;     // filled in by the RSC build step; empty in the editor
        std::string recordLocator; // ditto
        std::vector<UUID> dependencies; // assets this one needs (e.g. a model's textures)

        // Engine-provided primitive (no source file, stable UUID). Lives in the asset list so AssetRef<T> resolves it,
        // but is never written to disk (.meta / manifest) and can't be deleted.
        bool builtin = false;

        ~AssetBase() override = default;

        virtual void Save()                                = 0;
        virtual bool Load(const InputDataVariant &payload) = 0;
        virtual bool Reload() { return false; };

        virtual bool Cook(std::vector<uint8_t> &out) const
        {
            if (assetPath.empty())
                return false; // procedural asset, nothing to package
            std::ifstream f(assetPath, std::ios::binary | std::ios::ate);
            if (!f)
                return false;
            out.resize(f.tellg());
            f.seekg(0);
            f.read(reinterpret_cast<char *>(out.data()), static_cast<std::streamsize>(out.size()));
            return static_cast<bool>(f) && !out.empty();
        }

        // Import settings live in <Asset><ImportSettings>. Override to persist per-type settings.
        virtual void SerializeImportSettings(XMLNode & /*node*/) const {}
        virtual void DeserializeImportSettings(const XMLNode & /*node*/) {}

        // Builds the runtime resource (GPU buffers, OpenAL buffer, ...) from `assetPath`.
        // Idempotent and cheap once loaded. Returns false if the source is missing or unreadable.
        virtual bool EnsureLoaded() { return true; }

        // For assets whose data *is* their file (a .material, say): read that file into the asset. Called by
        // AssetController right after the .meta is parsed. Assets with an external source (models, images,
        // audio) leave this alone and build their runtime data in EnsureLoaded() instead.
        virtual bool LoadSourceData() { return true; }

        // The registered class of this asset (display name, accent color, icon). Never null-ish: an
        // unregistered class gets a generic entry.
        [[nodiscard]] const AssetClassInfo &GetAssetClass() const;

        void Serialize(XMLNode &node) const override
        {
            XMLNode asset = node.AddChild("Asset");
            asset.SetAttribute("Name", name);
            asset.SetAttribute("Path", assetPath);
            asset.SetAttribute(std::string("UUID"), uuid.ToString());
            asset.SetAttribute("ConcreteType", std::string(RTTI_GetTypeName()));
            asset.SetAttribute("Schema", schemaVersion);
            asset.SetAttribute("ImporterVersion", importerVersion);
            asset.SetAttribute("SourceHash", sourceHash);
            if (!packageId.empty())
                asset.SetAttribute("PackageId", packageId);
            if (!recordLocator.empty())
                asset.SetAttribute("RecordLocator", recordLocator);

            if (!dependencies.empty())
            {
                XMLNode deps = asset.AddChild("Dependencies");
                for (const UUID &dep: dependencies)
                {
                    XMLNode d = deps.AddChild("Dependency");
                    d.SetAttribute(std::string("UUID"), dep.ToString());
                }
            }

            XMLNode settings = asset.AddChild("ImportSettings");
            SerializeImportSettings(settings);
        }

        void Deserialize(const XMLNode &node) override
        {
            // (Older .meta files also carry a numeric "Type" attribute. It is ignored: "ConcreteType" is the type.)
            const XMLNode asset = node.GetChild("Asset");
            asset.GetAttribute("Name", name);
            uuid = UUID::FromString(asset.GetAttribute(std::string("UUID")));

            // Everything below is optional so meta files written before the ARP fields existed still load.
            // assetPath: the .meta sits next to its source, so whoever loads it (AssetController::LoadMetaFile) already
            // set it from the meta's own location. The stored "Path" is only a fallback: it used to overwrite that
            // with "" (older metas) or a stale absolute path (moved project), which made the asset look unknown
            // to every disk scan, so it was imported again on each one.
            if (assetPath.empty())
                assetPath = asset.GetAttribute("Path");
            asset.GetAttribute("Schema", schemaVersion);
            asset.GetAttribute("ImporterVersion", importerVersion);
            asset.GetAttribute("SourceHash", sourceHash);
            asset.GetAttribute("PackageId", packageId);
            asset.GetAttribute("RecordLocator", recordLocator);

            dependencies.clear();
            if (const XMLNode deps = asset.GetChild("Dependencies"); deps.IsValid())
            {
                for (const XMLNode &d: deps.GetChildren("Dependency"))
                {
                    std::string raw;
                    if (!d.GetAttribute("UUID", raw))
                        continue;
                    try
                    {
                        dependencies.push_back(UUID::FromString(raw));
                    } catch (const std::exception &)
                    {
                        Log::Warning("AssetBase: '{}' has a malformed dependency id '{}'; ignored.", name, raw);
                    }
                }
            }

            if (const XMLNode settings = asset.GetChild("ImportSettings"); settings.IsValid())
                DeserializeImportSettings(settings);
        }

        void SaveMeta() const
        {
            if (assetPath.empty())
            {
                Log::Error("AssetBase::SaveMeta: '{}' has no assetPath; cannot write .meta", name);
                return;
            }
            XMLModule *writer = XMLModule::Get();
            writer->SetRootNode("AssetMeta");
            XMLNode root = writer->GetRootNode();
            Serialize(root);

            std::filesystem::path metaPath = assetPath;
            metaPath += ".meta";
            if (!writer->SaveToFile(metaPath.string()))
                Log::Error("AssetBase::SaveMeta: failed to write '{}'", metaPath.string());
        }
    };

    // True if `asset` is a T (or derives from it). The class is the type: this replaces `asset->type == X`.
    template<typename T>
    [[nodiscard]] bool IsAsset(const std::shared_ptr<AssetBase> &asset)
    {
        return asset && Reflection::rtti_pointer_cast<T>(asset) != nullptr;
    }

    // Typed leaf that only adds the actual payload
    template<typename T>
    class Asset : public AssetBase
    {
        AMARANTH_RTTI(Asset<T>, AssetBase)
    public:
        T assetData;

        void Save() override
        {
            // write XML data changes
            // and implement in e.g. Model : Asset<Mesh>
        }
    };

    class AssetController : public ModuleRegistrar<AssetController>
    {
        friend class ModuleRegistrar<AssetController>;
        REGISTER_MODULE(AssetController, Module::Stage::Normal);

        AMARANTH_RTTI(AssetController, Module)

        [[nodiscard]] std::vector<std::shared_ptr<AssetBase>> LoadResourceFiles();

    public:
        void Update() override {}
        bool Initialize() override;
        void ProjectLoaded();
        void Shutdown() override { assets_.clear(); }

        // Kept for callers that only have a factory: registers a class with a default description.
        // Prefer AssetRegistrar<T>{AssetClassDesc{...}}.
        static void RegisterFactory(const std::string &rttiTypeName, AssetFactoryFn factory);

        // Registers Model / MaterialAsset / AudioAsset explicitly. Static-registrar objects in
        // otherwise-unreferenced .cpp files get dropped when AMARANTH_Engine is linked as a static library,
        // so the importable types are not left to static initialization.
        static void RegisterBuiltinFactories();

        void SaveAll() const;
        void SaveManifest() const;

        [[nodiscard]] std::shared_ptr<AssetBase> FindByUUID(const UUID &guid) const;
        [[nodiscard]] std::shared_ptr<AssetBase> FindByName(std::string_view name) const;
        // Matches on the source file (assetPath), tolerant of different spellings of the same path.
        [[nodiscard]] std::shared_ptr<AssetBase> FindByPath(const std::filesystem::path &path) const;

        // FindByUUID that also checks the class: null if the asset is missing or isn't a T.
        template<typename T>
        [[nodiscard]] std::shared_ptr<T> Find(const UUID &guid) const
        {
            return Reflection::rtti_pointer_cast<T>(FindByUUID(guid));
        }

        // Adds an already-constructed asset (e.g. freshly imported) to the live asset list.
        void AddAsset(std::shared_ptr<AssetBase> asset);

        // Removes the file as well since we aren't going to use it
        bool RemoveAsset(const UUID &guid);
        // Removes every disk-backed asset whose source lives at or below the folder. Returns how many.
        size_t RemoveAssetsUnder(const std::filesystem::path &folder);

        // Returns true if the list changed.
        bool SyncWithDisk(bool scanForNew);

        template<typename T>
        std::shared_ptr<Asset<T>> GetAsset(const UUID &guid) const
        {
            return Reflection::rtti_pointer_cast<Asset<T>>(FindByUUID(guid));
        }

        std::vector<std::shared_ptr<AssetBase>> assets_;

        template<typename T, typename... Args>
        std::shared_ptr<T> RegisterAsset(std::string assetName, Args &&...args)
        {
            static_assert(std::is_base_of_v<AssetBase, T>, "RegisterAsset<T> requires T to derive from AssetBase");

            auto asset  = std::make_shared<T>(std::forward<Args>(args)...);
            asset->name = std::move(assetName);
            assets_.push_back(asset);
            return asset;
        }

    private:
        bool LoadMetaFile(const std::filesystem::path &metaPath);
        static std::unordered_map<std::string, AssetFactoryFn> &Factories();
    };

    template<typename T>
    struct AssetRegistrar
    {
        static_assert(std::is_base_of_v<AssetBase, T>, "AssetRegistrar<T> requires T to derive from AssetBase ");

        explicit AssetRegistrar(AssetClassDesc desc = {})
        {
            AssetClassInfo info;
            static_cast<AssetClassDesc &>(info) = std::move(desc);
            info.typeName                       = std::string(T::RTTI_TypeName());
            info.create                         = [] { return std::make_shared<T>(); };
            AssetClassRegistry::Get().Register(std::move(info));
        }
    };
} // namespace Amaranth
