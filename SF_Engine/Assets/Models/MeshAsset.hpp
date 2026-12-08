#pragma once

#include <Assets/AssetPipeline.hpp>
#include <Math/BasicMath.hpp>
#include <Math/Transform.hpp>
#include <Rendering/Visuals/Material/Material.hpp>
#include <Rendering/Visuals/Mesh/Mesh.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace SF::Engine
{
    struct ModelImportSettings
    {
        float scale                = 1.0f; // uniform, applied to positions at load (FBX is often in cm)
        bool flipUVs               = true; // assimp UVs are bottom-left origin; Vulkan samples from top-left
        bool generateNormals       = true; // smooth normals when the file has none
        bool generateTangents      = true;
        bool joinIdenticalVertices = true;
        bool optimizeCache         = true;
    };

    // A model file imported through assimp. Static geometry only: skins and animations are ignored.
    //
    // The file's node hierarchy is kept as-is (local TRS per node, nothing baked into the vertices), so a
    // model is a tree of nodes that each optionally carry a Mesh. A node whose assimp mesh list has several
    // entries (several materials) gets one child node per mesh. Meshes referenced by several nodes (assimp
    // instancing) are uploaded once and shared.
    //
    // Every Mesh carries its imported MeshMaterial in `Mesh::defaultMaterial`.
    class MeshAsset : public AssetBase
    {
        SF_RTTI(MeshAsset, AssetBase)
    public:
        struct Node
        {
            std::string name;
            int32_t parent = -1; // index into `nodes`, -1 = root. Parents always come before their children.

            // Local transform relative to the parent node (settings.scale already applied to the translation).
            Vec3 position{0.0f};
            Rotation rotation;
            Vec3 scale{1.0f};

            std::shared_ptr<Mesh> mesh; // null for pure group nodes
        };

        MeshAsset() = default;

        ModelImportSettings settings;

        // Valid after EnsureLoaded(). nodes[0] is the root.
        std::vector<Node> nodes;
        Vec3 boundsMin{0.0f}; // model space (root node transform included)
        Vec3 boundsMax{0.0f};
        uint32_t animationCount   = 0; // present in the file, ignored
        uint32_t skinnedMeshCount = 0; // present in the file, ignored
        std::string loadError;

        [[nodiscard]] bool IsLoaded() const { return !nodes.empty(); }
        void Unload() { nodes.clear(); }

        [[nodiscard]] const Node *GetNode(int32_t index) const
        {
            return index >= 0 && static_cast<size_t>(index) < nodes.size() ? &nodes[static_cast<size_t>(index)]
                                                                           : nullptr;
        }

        // Counted per unique Mesh, so instanced meshes aren't counted once per node.
        [[nodiscard]] uint32_t GetMeshCount() const;
        [[nodiscard]] uint32_t GetVertexCount() const;
        [[nodiscard]] uint32_t GetTriangleCount() const;

        bool EnsureLoaded() override;
        void Save() override { SaveMeta(); }
        bool Load(std::span<const uint8_t> /*payload*/) override { return EnsureLoaded(); }

        void SerializeImportSettings(XMLNode &node) const override;
        void DeserializeImportSettings(const XMLNode &node) override;
    };
} // namespace SF::Engine
