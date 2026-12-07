#pragma once
#ifdef None
    #undef None
#endif

#include <Assets/AssetPipeline.hpp>
#include <Assets/AssetRef.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/Visuals/Material/Color/Color.hpp>
#include <Rendering/Visuals/Material/Material.hpp>
#include <filesystem>
#include <memory>
#include <span>
#include <string>

namespace SF::Engine
{
    /**
     * @brief A material as its own asset (Unity's Material / Unreal's Material Instance).
     *
     * The data lives in a "<name>.material" XML file next to its .meta. Meshes point at it through
     * Mesh::materialAsset (an AssetRef<MaterialAsset>); every mesh using it shares the one runtime MeshMaterial,
     * so editing the asset changes all of them. Texture slots are AssetRefs to ImageAsset<Image2d>.
     */
    class MaterialAsset : public AssetBase
    {
        SF_RTTI(MaterialAsset, AssetBase)
    public:
        static constexpr const char *kExtension = ".material";

        MaterialAsset() = default;

        // Same parameters as MeshMaterial.
        Color baseColor       = {1, 1, 1, 1};
        float roughnessFactor = 1.0f;
        float metallicFactor  = 0.0f;
        float aoFactor        = 1.0f;
        float emissiveFactor  = 0.0f;

        AssetRef<ImageAsset<Image2d>> albedo;
        AssetRef<ImageAsset<Image2d>> normal;
        AssetRef<ImageAsset<Image2d>> pbr; // r = rough, g = metal, b = ao
        AssetRef<ImageAsset<Image2d>> emissive;

        // Call after changing any field so the runtime material is rebuilt on its next use.
        void MarkDirty() { dirty_ = true; }

        // The material the renderer draws with. Built from the fields above on first use / after MarkDirty().
        // Stays valid until the next MarkDirty() + GetRuntime() call.
        [[nodiscard]] const MeshMaterial *GetRuntime();

        // Copies this material into `dst` (e.g. to turn it into an entity's per-instance override).
        void ApplyTo(MeshMaterial &dst);

        bool EnsureLoaded() override { return GetRuntime() != nullptr; }
        void Save() override;
        bool Load(std::span<const uint8_t> /*payload*/) override { return LoadSourceData(); }
        bool LoadSourceData() override;

        // Creates "<baseName>.material" (made unique) in `folder`, writes it and its .meta and adds it to the
        // AssetController. Null if the file couldn't be written.
        static std::shared_ptr<MaterialAsset> Create(const std::filesystem::path &folder, const std::string &baseName);

    private:
        void WriteData(XMLNode &root) const;
        void ReadData(const XMLNode &root);

        std::unique_ptr<MeshMaterial> runtime_;
        bool dirty_ = true;
    };
} // namespace SF::Engine
