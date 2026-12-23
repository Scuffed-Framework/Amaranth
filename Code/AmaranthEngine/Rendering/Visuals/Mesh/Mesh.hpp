#pragma once

#ifdef None
    #undef None
#endif

#include <Assets/AssetRef.hpp>
#include <Assets/Models/Model.hpp>
#include <Core/UUID.hpp>

#include <EntityComponentSystem/Component.hpp>

#include <LowLevel/Reflection/RTTI/SerializeContext.hpp>
#include <LowLevel/XML/XMLModule.hpp>

#include <Rendering/Visuals/Mesh/Vertex.hpp>

namespace Amaranth
{
    class MeshMaterial;  // Material.hpp includes this header
    class MaterialAsset; // Assets/Materials/MaterialAsset.hpp

    /**
     * @brief GPU mesh : owns vertex and index buffers, knows how to bind and draw itself.
     *
     * Also, the component an Entity carries to say "draw this mesh". On an entity it is a handle:
     * `ID` + `assetNode` (or `sourcePath` for builtins) are what gets serialized, `gpu` is the
     * shared GPU mesh they resolve to (Scene::ResolveMesh). Entities placed from one MeshAsset
     * all point at the same `gpu`.
     */
    class Mesh : public Component::Registrar<Mesh>, public DragAndDropObjectTag, NoCopy
    {
    private: // Reflection
        static bool Reflect()
        {
            Reflection::SerializeContext::Instance()
                    .Class<Mesh>()
                    ->Version(1)
                    ->Field("ID", &Mesh::ID)
                    ->Field("Material", &Mesh::materialAssets);
            return true;
        }
        inline static const bool Registered = (Register("Mesh"), Reflect());

        AMARANTH_RTTI(Mesh, Component)
    public:
        /**
         * Upload mesh data to the GPU.
         */
        Mesh(Model *model = nullptr);
        ~Mesh() override = default;

        /**
         * Bind vertex (and optionally index) buffers and issue the draw call.
         * Call this inside an active render pass.
         */
        void Draw(RHI::CommandList &commandBuffer, uint32_t instanceCount = 1) const;

        [[nodiscard]] Model *GetModel() const { return model.Get().get(); }

    public: // Data
        // TODO: UUIDs can store builtin meshes!
        UUID ID;                               // the model (asset) this mesh comes from (also used for dnd)
        int nodeIndex = -1;                    // imported meshes: index into that Model's `nodes` (its GPU model)
        std::optional<std::string> sourcePath; // builtins only. EX: __cube__, __icosphere__

        AssetRef<Model> model;
        std::vector<AssetRef<MaterialAsset>> materialAssets;

    public: // Component serialization
        // TODO: only need the model and the material asset
        void Serialize(XMLNode &node) const override
        {
            Component::Serialize(node);
            XMLNode mesh = node.AddChild("Mesh");
            mesh.SetAttribute(std::string("UUID"), ID.ToString());
            mesh.SetAttribute("assetNode", nodeIndex);
            for (const auto &materialAsset: materialAssets)
            {
                if (!materialAsset.IsNull())
                    mesh.SetAttribute(std::string("MaterialUUID"), materialAsset.id.ToString());
            }
            if (sourcePath) // was inside the material loop: builtins without materials never saved their source
                mesh.SetAttribute("Source Path", sourcePath.value());
            mesh.SetAttribute("Model", model.id.ToString());
        }

        void Deserialize(const XMLNode &node) override
        {
            Component::Deserialize(node);
            const XMLNode mesh = node.GetChild("Mesh");
            if (!mesh.IsValid())
                return;

            ID = UUID::FromString(mesh.GetAttribute(std::string("UUID")));

            nodeIndex = -1;
            mesh.GetAttribute("assetNode", nodeIndex);

            for (const auto &[key, val]: mesh.GetAttributes({"MaterialUUID"}))
            {
                materialAssets.emplace_back(UUID::FromString(val));
            }

            if (std::string path; mesh.GetAttribute("Source Path", path) && !path.empty())
                sourcePath = path;
            else
                sourcePath.reset();
            model.Set(UUID::FromString(mesh.GetAttribute("Model")));
        }
    };
} // namespace Amaranth
