#pragma once
#include <Assets/Bitmaps/Bitmap.hpp>
#include <EntityComponentSystem/Component.hpp>
#include <LowLevel/XML/XMLModule.hpp>
#include <Math/Math.hpp>
#include <Rendering/Visuals/Mesh/Mesh.hpp>
#include <memory>

#include "Color/Color.hpp"

namespace SF::Engine
{
    class MeshMaterial : public Component::Registrar<MeshMaterial>, public DragAndDropObjectTag
    {
        // TODO: DND Images in Editor and Reflected Types
        static bool Reflect()
        {
            Reflection::SerializeContext::Instance()
                    .Class<MeshMaterial>()
                    ->Version(1)
                    ->Field("Albedo", &MeshMaterial::albedo)
                    ->Field("Normal Map", &MeshMaterial::normal)
                    ->Field("PBR", &MeshMaterial::pbr)
                    ->Field("Emission Mask", &MeshMaterial::emissive)
                    ->Field("Base Color", &MeshMaterial::baseColor)
                    ->Field("Roughness Factor", &MeshMaterial::roughnessFactor)
                    ->Field("Ambient Occlusion Factor", &MeshMaterial::aoFactor)
                    ->Field("Emissive Factor", &MeshMaterial::emissiveFactor)
                    ->Field("Displacement Factor", &MeshMaterial::displacementFactor)
                    ->Field("Tessellation Factor", &MeshMaterial::tessellationFactor)
                    ->Field("Tessellation Min Distance", &MeshMaterial::tessMinDistance)
                    ->Field("Tessellation Max Distance", &MeshMaterial::tessMaxDistance)
                    ->Field("Displacement Mode", &MeshMaterial::displacementMode);

            return true;
        }
        inline static const bool Registered = (Register("Material"), Reflect());

    public:
        std::shared_ptr</*Image2d*/ Bitmap> albedo;   // bind=4  (white if null)
        std::shared_ptr</*Image2d*/ Bitmap> normal;   // bind=5  (flat if null)
        std::shared_ptr</*Image2d*/ Bitmap> pbr;      // bind=6  (r=rough g=metal b=ao, white if null)
        std::shared_ptr</*Image2d*/ Bitmap> emissive; // bind=7  (black if null)
        // TODO:
        // std::shared_ptr<Bitmap> roughness;
        // std::shared_ptr<Bitmap> ao;
        // std::shared_ptr<Bitmap> displacement;

        enum class DisplacementMode
        {
            Vertex,
            Pixel,
            Tesselation
        };

        Color baseColor       = {1, 1, 1, 1};
        float roughnessFactor = 1.0f;
        float metallicFactor  = 0.0f;
        float aoFactor        = 1.0f;
        float emissiveFactor  = 0.0f;
        // TODO:
        float displacementFactor          = 0.00f;
        float tessellationFactor          = 16.0f;
        float tessMinDistance             = 5.0f;
        float tessMaxDistance             = 50.0f;
        DisplacementMode displacementMode = DisplacementMode::Tesselation;

        void Reset() override
        {
            baseColor       = {1, 1, 1, 1};
            roughnessFactor = 1.0f;
            metallicFactor  = 0.0f;
            aoFactor        = 1.0f;
            emissiveFactor  = 0.0f;
        }

        [[nodiscard]] std::unique_ptr<Component> Clone() const override
        {
            return std::make_unique<MeshMaterial>(*this);
        }

        void Serialize(XMLNode &node) const override
        {
            // Only serialize if the texture exists
            if (albedo)
            {
                XMLNode n = node.AddChild("albedo");
                albedo->Serialize(n);
            }
            if (normal)
            {
                XMLNode n = node.AddChild("normal");
                normal->Serialize(n);
            }
            if (pbr)
            {
                XMLNode n = node.AddChild("pbr");
                pbr->Serialize(n);
            }
            if (emissive)
            {
                XMLNode n = node.AddChild("emissive");
                emissive->Serialize(n);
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
                albedo->Deserialize(n);
            }
            if (XMLNode n = node.GetChild("normal"); n.IsValid())
            {
                normal = std::make_shared<Bitmap>(Ui32Vec3{0, 0, 0});
                normal->Deserialize(n);
            }
            if (XMLNode n = node.GetChild("pbr"); n.IsValid())
            {
                pbr = std::make_shared<Bitmap>(Ui32Vec3{0, 0, 0});
                pbr->Deserialize(n);
            }
            if (XMLNode n = node.GetChild("emissive"); n.IsValid())
            {
                emissive = std::make_shared<Bitmap>(Ui32Vec3{0, 0, 0});
                emissive->Deserialize(n);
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

    static MeshMaterial DefaultMaterial{};
} // namespace SF::Engine
