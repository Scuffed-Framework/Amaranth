#pragma once

#ifdef None
    #undef None
#endif
#include <Assets/AssetRef.hpp>
#include <Core/UUID.hpp>
#include <EntityComponentSystem/Component.hpp>
#include <LowLevel/Reflection/RTTI/SerializeContext.hpp>
#include <LowLevel/XML/XMLModule.hpp>
#include <Rendering/RHI/Commands/CommandBuffer.hpp>
#include <Rendering/RHI/Memory/Buffer.hpp>
#include <Rendering/Visuals/Mesh/Vertex.hpp>
#include <Scene/SceneSerialization.hpp>
#include <span>

namespace SF::Engine
{
    struct MeshMaterial; // Material.hpp includes this header
    class MaterialAsset; // Assets/Materials/MaterialAsset.hpp

    /**
     * @brief GPU mesh : owns vertex and index buffers, knows how to bind and draw itself.
     *
     * Also the component an Entity carries to say "draw this mesh". On an entity it is a handle:
     * `ID` + `assetNode` (or `sourcePath` for builtins) are what gets serialized, `gpu` is the
     * shared GPU mesh they resolve to (Scene::ResolveMesh). Entities placed from one MeshAsset
     * all point at the same `gpu`.
     */
    class Mesh : public Component::Registrar<Mesh>, public DragAndDropObjectTag
    {

        static bool Reflect()
        {
            Reflection::SerializeContext::Instance()
                    .Class<Mesh>()
                    ->Version(1)
                    ->Field("ID", &Mesh::ID)
                    ->Field("Material", &Mesh::materialAsset);
            return true;
        }
        inline static const bool Registered = (Register("Mesh"), Reflect());

        SF_RTTI(Mesh, Component)
    public:
        /**
         * Upload mesh data to the GPU.
         * @param vertices  Vertex data.
         * @param indices   Index data (uint32). Empty = non-indexed draw.
         */
        Mesh(std::span<const Vertex> vertices = {}, std::span<const uint32_t> indices = {});

        ~Mesh() = default;

        Mesh(const Mesh &)            = delete;
        Mesh &operator=(const Mesh &) = delete;
        Mesh(Mesh &&)                 = default;
        Mesh &operator=(Mesh &&)      = default;

        /**
         * Bind vertex (and optionally index) buffers and issue the draw call.
         * Call this inside an active render pass.
         */
        void Draw(const CommandBuffer &commandBuffer, uint32_t instanceCount = 1) const;

        [[nodiscard]] uint32_t GetVertexCount() const { return vertexCount_; }
        [[nodiscard]] uint32_t GetIndexCount() const { return indexCount_; }
        [[nodiscard]] bool IsIndexed() const { return indexCount_ > 0; }

        std::unique_ptr<Buffer> vertexBuffer_;
        std::unique_ptr<Buffer> indexBuffer_;
        uint32_t vertexCount_ = 0;
        uint32_t indexCount_  = 0;
        UUID ID;                               // MeshAsset this mesh comes from (also used for dnd)
        int32_t assetNode = -1;                // index into MeshAsset::nodes, -1 = not from an asset
        std::optional<std::string> sourcePath; // builtins only. EX: __cube__, __icosphere__

        // Entity handle -> resolved GPU mesh. Runtime only, filled by Scene::ResolveMesh.
        std::shared_ptr<Mesh> gpu;

        // Default material baked into the mesh (Unity's mesh-embedded material). Set by the importer on asset
        // meshes; used when neither `materialAsset` nor the entity's own MeshMaterial says otherwise.
        std::shared_ptr<MeshMaterial> defaultMaterial;

        // The material asset to draw with. Takes priority over everything else when set, so assigning a
        // MaterialAsset (drag it onto this field in the inspector) replaces the mesh's material.
        // Serialized by id.
        AssetRef<MaterialAsset> materialAsset;

        void Serialize(XMLNode &node) const override
        {
            Component::Serialize(node);
            XMLNode mesh = node.AddChild("Mesh");
            mesh.SetAttribute(std::string("UUID"), ID.ToString());
            mesh.SetAttribute("assetNode", static_cast<int>(assetNode));
            if (!materialAsset.IsNull())
                mesh.SetAttribute(std::string("MaterialUUID"), materialAsset.id.ToString());
            if (sourcePath)
                mesh.SetAttribute("Source Path", sourcePath.value());
        }

        void Deserialize(const XMLNode &node) override
        {
            Component::Deserialize(node);
            XMLNode mesh = node.GetChild("Mesh");
            if (!mesh.IsValid())
                return;

            ID = UUID::FromString(mesh.GetAttribute(std::string("UUID")));

            int nodeIndex = -1;
            mesh.GetAttribute("assetNode", nodeIndex);
            assetNode = nodeIndex;

            materialAsset.Clear();
            if (std::string rawMaterial; mesh.GetAttribute("MaterialUUID", rawMaterial) && !rawMaterial.empty())
                materialAsset.Set(UUID::FromString(rawMaterial));

            std::string path;
            if (mesh.GetAttribute("Source Path", path) && !path.empty())
                sourcePath = path;
            else
                sourcePath.reset();
        }
    };
} // namespace SF::Engine
