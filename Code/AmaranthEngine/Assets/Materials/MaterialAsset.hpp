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
#include <string>

namespace Amaranth
{
    enum class PbrDisplacementMode
    {
        Vertex,
        Pixel,
        Tesselation
    };
    /**
     * @brief A material as its own asset (Unity's Material / Unreal's Material Instance).
     *
     * The data lives in a "<name>.material" XML file next to its .meta. Meshes point at it through
     * Mesh::materialAsset (an AssetRef<MaterialAsset>); every mesh using it shares the one runtime MeshMaterial,
     * so editing the asset changes all of them. Texture slots are AssetRefs to ImageAsset<Image2d>.
     */
    class MaterialAsset : public AssetBase
    {
        AMARANTH_RTTI(MaterialAsset, AssetBase)
    public:
        static constexpr const char *kExtension = ".material";

        MaterialAsset() = default;

        // Same parameters as MeshMaterial.
        Color baseColor       = {1, 1, 1, 1};
        float roughnessFactor = 1.0f;
        float metallicFactor  = 0.0f;
        float aoFactor        = 1.0f;
        float emissiveFactor  = 0.0f;

        AssetRef<Bitmap> albedo;
        AssetRef<Bitmap> normal;
        AssetRef<Bitmap> pbr; // r = rough, g = metal, b = ao
        AssetRef<Bitmap> emissive;

        // TODO:
        float displacementFactor             = 0.00f;
        float tessellationFactor             = 16.0f;
        float tessMinDistance                = 5.0f;
        float tessMaxDistance                = 50.0f;
        PbrDisplacementMode displacementMode = PbrDisplacementMode::Tesselation;

        // Call after changing any field so the runtime material is rebuilt on its next use.
        void MarkDirty() { dirty_ = true; }

        // The material the renderer draws with. Built from the fields above on first use / after MarkDirty().
        // Stays valid until the next MarkDirty() + GetRuntime() call.
        [[nodiscard]] const MeshMaterial *GetRuntime();

        // Copies this material into `dst` (e.g. to turn it into an entity's per-instance override).
        void ApplyTo(MeshMaterial &dst) const;

        bool EnsureLoaded() override { return GetRuntime() != nullptr; }
        void Save() override;
        bool Load(const InputDataVariant & /*payload*/) override { return LoadSourceData(); }
        bool LoadSourceData() override;

        // Creates "<baseName>.material" (made unique) in `folder`, writes it and its .meta and adds it to the
        // AssetController. Null if the file couldn't be written.
        static std::shared_ptr<MaterialAsset> Create(const std::filesystem::path &folder, const std::string &baseName);

    private:
        void WriteData(XMLNode &root) const;
        void ReadData(const XMLNode &root);

        std::unique_ptr<MeshMaterial> runtime_;
        bool dirty_ = true;

    public:
        void Serialize(XMLNode &node) const override
        {
            // Only serialize if the texture exists
            if (albedo.Get())
            {
                XMLNode n = node.AddChild("albedo");
                albedo.Get()->Serialize(n);
            }
            if (normal.Get())
            {
                XMLNode n = node.AddChild("normal");
                normal.Get()->Serialize(n);
            }
            if (pbr.Get())
            {
                XMLNode n = node.AddChild("pbr");
                pbr.Get()->Serialize(n);
            }
            if (emissive.Get())
            {
                XMLNode n = node.AddChild("emissive");
                emissive.Get()->Serialize(n);
            }

            node.SetAttribute("roughnessFactor", roughnessFactor);
            node.SetAttribute("metallicFactor", metallicFactor);
            node.SetAttribute("aoFactor", aoFactor);
            node.SetAttribute("emissiveFactor", emissiveFactor);

            XMLNode colorNode = node.AddChild("baseColor");
            colorNode.SetAttribute("r", baseColor.r);
            colorNode.SetAttribute("g", baseColor.g);
            colorNode.SetAttribute("b", baseColor.b);
            colorNode.SetAttribute("a", baseColor.a);
        }

        void Deserialize(const XMLNode &node) override
        {
            // Only deserialize if the child node exists
            if (XMLNode n = node.GetChild("albedo"); n.IsValid())
            {
                // Extent is set by Bitmap::Deserialize()
                albedo = std::make_shared<Bitmap>(Ui32Vec3{0, 0, 0});
                albedo.Get()->Deserialize(n);
            }
            if (XMLNode n = node.GetChild("normal"); n.IsValid())
            {
                normal = std::make_shared<Bitmap>(Ui32Vec3{0, 0, 0});
                normal.Get()->Deserialize(n);
            }
            if (XMLNode n = node.GetChild("pbr"); n.IsValid())
            {
                pbr = std::make_shared<Bitmap>(Ui32Vec3{0, 0, 0});
                pbr.Get()->Deserialize(n);
            }
            if (XMLNode n = node.GetChild("emissive"); n.IsValid())
            {
                emissive = std::make_shared<Bitmap>(Ui32Vec3{0, 0, 0});
                emissive.Get()->Deserialize(n);
            }

            node.GetAttribute("roughnessFactor", roughnessFactor);
            node.GetAttribute("metallicFactor", metallicFactor);
            node.GetAttribute("aoFactor", aoFactor);
            node.GetAttribute("emissiveFactor", emissiveFactor);

            XMLNode colorNode = node.GetChild("baseColor");
            if (colorNode.IsValid())
            {
                colorNode.GetAttribute("r", baseColor.r);
                colorNode.GetAttribute("g", baseColor.g);
                colorNode.GetAttribute("b", baseColor.b);
                colorNode.GetAttribute("a", baseColor.a);
            }
        }
    };
} // namespace Amaranth
