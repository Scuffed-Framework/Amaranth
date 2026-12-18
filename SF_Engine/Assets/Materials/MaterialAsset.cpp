#ifdef None
    #undef None
#endif
#include "MaterialAsset.hpp"

#include <Engine/Log/Log.hpp>
#include <LowLevel/XML/XMLModule.hpp>

#include <system_error>

namespace SF::Engine
{
    namespace
    {
        using ImageRef = AssetRef<Bitmap>;

        void WriteRef(XMLNode &root, const char *nodeName, const ImageRef &ref)
        {
            if (ref.IsNull())
                return;
            XMLNode n = root.AddChild(nodeName);
            n.SetAttribute(std::string("UUID"), ref.id.ToString());
        }

        void ReadRef(const XMLNode &root, const char *nodeName, ImageRef &ref)
        {
            ref.Clear();
            const XMLNode n = root.GetChild(nodeName);
            if (!n.IsValid())
                return;

            std::string raw;
            if (!n.GetAttribute("UUID", raw))
                return;
            try
            {
                ref.Set(UUID::FromString(raw));
            } catch (const std::exception &)
            {
                Log::Warning("MaterialAsset: malformed texture id '{}' in <{}>; ignored.", raw, nodeName);
            }
        }

        std::shared_ptr<Bitmap> ResolveTexture(const ImageRef &ref)
        {
            const auto image = ref.Get();
            if (!image || !image->EnsureLoaded())
                return nullptr;

            return std::static_pointer_cast<Bitmap>(image);
        }
    } // namespace

    const MeshMaterial *MaterialAsset::GetRuntime()
    {
        if (!runtime_)
            runtime_ = std::make_unique<MeshMaterial>();
        if (!dirty_)
            return runtime_.get();

        dirty_ = false;
        ApplyTo(*runtime_);
        return runtime_.get();
    }

    void MaterialAsset::ApplyTo(MeshMaterial &dst) const
    {
        dst.baseColor       = baseColor;
        dst.roughnessFactor = roughnessFactor;
        dst.metallicFactor  = metallicFactor;
        dst.aoFactor        = aoFactor;
        dst.emissiveFactor  = emissiveFactor;

        dst.albedo   = ResolveTexture(albedo);
        dst.normal   = ResolveTexture(normal);
        dst.pbr      = ResolveTexture(pbr);
        dst.emissive = ResolveTexture(emissive);
    }

    void MaterialAsset::WriteData(XMLNode &root) const
    {
        root.SetAttribute("roughnessFactor", roughnessFactor);
        root.SetAttribute("metallicFactor", metallicFactor);
        root.SetAttribute("aoFactor", aoFactor);
        root.SetAttribute("emissiveFactor", emissiveFactor);

        XMLNode color = root.AddChild("baseColor");
        color.SetAttribute("r", baseColor.r);
        color.SetAttribute("g", baseColor.g);
        color.SetAttribute("b", baseColor.b);
        color.SetAttribute("a", baseColor.a);

        WriteRef(root, "albedo", albedo);
        WriteRef(root, "normal", normal);
        WriteRef(root, "pbr", pbr);
        WriteRef(root, "emissive", emissive);
    }

    void MaterialAsset::ReadData(const XMLNode &root)
    {
        root.GetAttribute("roughnessFactor", roughnessFactor);
        root.GetAttribute("metallicFactor", metallicFactor);
        root.GetAttribute("aoFactor", aoFactor);
        root.GetAttribute("emissiveFactor", emissiveFactor);

        if (const XMLNode color = root.GetChild("baseColor"); color.IsValid())
        {
            color.GetAttribute("r", baseColor.r);
            color.GetAttribute("g", baseColor.g);
            color.GetAttribute("b", baseColor.b);
            color.GetAttribute("a", baseColor.a);
        }

        ReadRef(root, "albedo", albedo);
        ReadRef(root, "normal", normal);
        ReadRef(root, "pbr", pbr);
        ReadRef(root, "emissive", emissive);
    }

    void MaterialAsset::Save()
    {
        if (assetPath.empty())
        {
            Log::Error("MaterialAsset '{}': no assetPath; cannot save.", name);
            return;
        }

        // The textures this material needs, for the ARP dependency list.
        dependencies.clear();
        for (const ImageRef *ref: {&albedo, &normal, &pbr, &emissive})
            if (!ref->IsNull())
                dependencies.push_back(ref->id);

        XMLModule *xml = XMLModule::Get();
        xml->SetRootNode("Material");
        XMLNode root = xml->GetRootNode();
        WriteData(root);
        if (!xml->SaveToFile(assetPath.string()))
        {
            Log::Error("MaterialAsset '{}': failed to write '{}'", name, assetPath.string());
            return;
        }

        SaveMeta();
    }

    // Runs inside AssetController::LoadMetaFile, after the .meta has been parsed; XMLModule is a shared
    // document, so this must not be called while some other XMLNode is still in use.
    bool MaterialAsset::LoadSourceData()
    {
        std::error_code ec;
        if (assetPath.empty() || !std::filesystem::exists(assetPath, ec))
        {
            Log::Error("MaterialAsset '{}': source file is missing: {}", name, assetPath.string());
            return false;
        }

        XMLModule *xml = XMLModule::Get();
        if (!xml->LoadFromFile(assetPath.string()))
        {
            Log::Error("MaterialAsset '{}': failed to parse '{}': {}", name, assetPath.string(), xml->GetLastError());
            return false;
        }

        ReadData(xml->GetRootNode());
        dirty_ = true;
        return true;
    }

    std::shared_ptr<MaterialAsset> MaterialAsset::Create(const std::filesystem::path &folder,
                                                         const std::string &baseName)
    {
        namespace fs = std::filesystem;

        auto *assets = AssetController::Get();
        if (!assets)
            return nullptr;

        std::error_code ec;
        fs::create_directories(folder, ec);

        const auto taken = [&](const fs::path &p)
        {
            fs::path meta = p;
            meta += ".meta";
            return fs::exists(p, ec) || fs::exists(meta, ec);
        };

        std::string stem = baseName;
        fs::path path    = folder / (stem + kExtension);
        for (int i = 1; taken(path) && i < 10000; ++i)
        {
            stem = baseName + " (" + std::to_string(i) + ")";
            path = folder / (stem + kExtension);
        }

        auto asset       = std::make_shared<MaterialAsset>();
        asset->name      = stem;
        asset->assetPath = path;
        asset->Save();

        fs::path meta = path;
        meta += ".meta";
        if (!fs::exists(path, ec) || !fs::exists(meta, ec))
        {
            Log::Error("MaterialAsset: could not create '{}'.", path.string());
            return nullptr;
        }

        assets->AddAsset(asset);
        return asset;
    }
} // namespace SF::Engine
