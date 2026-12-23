#pragma once

#include <functional>
#include <unordered_map>

#include <Assets/AssetPipeline.hpp>
#include <Rendering/RHI/Memory/Buffer.hpp>
#include <Rendering/Visuals/Mesh/Vertex.hpp>

#include <Assets/AssetRef.hpp>
#include <Math/Transform.hpp>

#include <assimp/scene.h>

#include <Assets/Animation/Skeleton/AnimSkeleton.hpp>
#include <Assets/Animation/Skin/AnimSkin.hpp>
#include <span>
#include <stdexcept>

// Cool feature idea:
// import whole .blend files and set up meshes, cameras, and lights.
// to add: usdz and other model types.
// This is achievable with assimp,
// Remove /FBX, /Gltf, /Obj and just use assimp because it handles like 40 3d model formats
// Removed. TODO: better assimp feature handling here

namespace Amaranth
{
    static constexpr UUID Builtin_Cube   = UUID::ConstevalGenerate(HashString("__cube__"));
    static constexpr UUID Builtin_Sphere = UUID::ConstevalGenerate(HashString("__sphere__"));
    static constexpr UUID Builtin_Quad   = UUID::ConstevalGenerate(HashString("__quad__"));

    class MaterialAsset;
    class Animation;

    // Links a material in the source file to the .material asset generated for it (saved in the model's .meta).
    struct MaterialRecord
    {
        std::string key;  // material name in the source file, made unique
        std::string file; // file name inside "<model>_Materials/"
        UUID id;
    };

    struct ModelImportSettings
    {
        float scale                = 1.0f; // uniform, applied to positions at load (FBX is often in cm)
        bool flipUVs               = true; // assimp UVs are bottom-left origin; Vulkan samples from top-left
        bool generateNormals       = true; // smooth normals when the file has none
        bool generateTangents      = true;
        bool joinIdenticalVertices = true;
        bool optimizeCache         = true;
    };

    // Second vertex stream (binding 1) of a skinned mesh.
    struct GpuSkinWeights
    {
        glm::uvec4 joints; // indices into the owning model's skeleton
        glm::vec4 weights; // sum to 1
    };

    class Model;
    struct MeshNode
    {
        std::string name;
        int32_t parent = -1; // index into `nodes`, -1 = root. Parents always come before their children.

        // Local transform relative to the parent node (settings.scale already applied to the translation).
        Vec3 position{0.0f};
        Rotation rotation;
        Vec3 scale{1.0f};

        std::shared_ptr<Model> model;     // null for pure group nodes
        AssetRef<MaterialAsset> material; // null when there is no model
    };

    /**
     * @brief Resource that represents a model vertex and index buffer.
     */
    class Model : public AssetBase
    {
        AMARANTH_RTTI(Model, AssetBase)
    public:
        /**
         * Creates a new empty model.
         */
        Model() = default;

        /**
         * Creates a new model.
         * @param vertices The model vertices.
         * @param indices The model indices.
         */
        explicit Model(const std::vector<Vertex> &vertices, const std::vector<uint32_t> &indices = {})
        {
            std::vector vertexData(vertices.begin(), vertices.end());
            std::vector indexData(indices);
            Initialize(vertexData, indexData);
        }

        [[nodiscard]] std::vector<Vertex> GetVertices(size_t offset = 0) const;
        void SetVertices(std::vector<Vertex> &vertices);

        [[nodiscard]] std::vector<uint32_t> GetIndices(size_t offset = 0) const;
        void SetIndices(std::vector<uint32_t> &indices);

        [[nodiscard]] std::vector<float> GetPointCloud() const;

        [[nodiscard]] const Vec3 &GetMinExtents() const { return minExtents; }
        [[nodiscard]] const Vec3 &GetMaxExtents() const { return maxExtents; }

        [[nodiscard]] float GetWidth() const { return maxExtents.x - minExtents.x; }
        [[nodiscard]] float GetHeight() const { return maxExtents.y - minExtents.y; }
        [[nodiscard]] float GetDepth() const { return maxExtents.z - minExtents.z; }

        [[nodiscard]] float GetRadius() const { return radius; }
        [[nodiscard]] const Buffer *GetVertexBuffer() const { return vertexBuffer.get(); }
        [[nodiscard]] const Buffer *GetIndexBuffer() const { return indexBuffer.get(); }

        [[nodiscard]] uint32_t GetVertexCount() const;
        [[nodiscard]] uint32_t GetIndexCount() const;

        // Maybe here?
        // static VkIndexType GetIndexType() { return VK_INDEX_TYPE_UINT32; }

        // A mesh with nodes should be turned into an entity with a bunch of sub entities

    protected:
        void Initialize(std::vector<Vertex> &vertices, std::vector<std::uint32_t> &indices);

    private:
        ModelImportSettings settings;
        std::vector<MaterialRecord> materialRecords;

    public: // Public data
        std::unique_ptr<Buffer> vertexBuffer;
        std::unique_ptr<Buffer> indexBuffer;
        std::uint32_t vertexCount = 0;
        std::uint32_t indexCount  = 0;

        uint32_t animationCount   = 0;
        uint32_t skinnedMeshCount = 0;

        // Root model: bones plus their ancestors, named like the animation channels.
        Skeleton skeleton;

        // Skinned sub-meshes only.
        Skin skin;                          // joint ids index into the root model's skeleton
        std::vector<Mat4> inverseBinds;     // one per skeleton joint, from this mesh's bind pose
        std::unique_ptr<Buffer> skinBuffer; // GpuSkinWeights per vertex
        std::string loadError;

        std::vector<MeshNode> nodes;

        std::vector<Model> children;
        Model *parent = nullptr; // root if null

        std::vector<AssetRef<MaterialAsset>> materialAssets;
        std::vector<std::shared_ptr<Animation>> animations; // rebuilt from the source file on each load
        Vec3 minExtents = {};
        Vec3 maxExtents = {};
        float radius    = 0.0f;

    public: // Functions
        [[nodiscard]] bool IsLoaded() const { return !nodes.empty(); }
        void Unload()
        {
            nodes.clear();
            materialAssets.clear();
            animations.clear();
            skeleton.Clear();
        }

        [[nodiscard]] const MeshNode *GetNode(int32_t index) const
        {
            return index >= 0 && static_cast<size_t>(index) < nodes.size() ? &nodes[static_cast<size_t>(index)]
                                                                           : nullptr;
        }

        [[nodiscard]] bool IsSkinned() const { return skinBuffer != nullptr; }

        // Call on a skinned sub-mesh: out[i] = globals[i] * inverseBinds[i]. `globals` comes from the root
        // skeleton's CalculateGlobalTransforms. The result is in model-root space, so draw the mesh with the
        // model's root transform, not its MeshNode's.
        void CalculateSkinningMatrices(std::span<const Mat4> globals, std::span<Mat4> out) const
        {
            if (globals.size() != inverseBinds.size() || out.size() != inverseBinds.size())
                throw std::invalid_argument("Model::CalculateSkinningMatrices: invalid buffer size");
            for (size_t i = 0; i < inverseBinds.size(); ++i)
                out[i] = globals[i] * inverseBinds[i];
        }

        bool EnsureLoaded() override;
        void Save() override { SaveMeta(); }
        bool Load(const InputDataVariant &) override { return EnsureLoaded(); }

        void SerializeImportSettings(XMLNode &node) const override;
        void DeserializeImportSettings(const XMLNode &node) override;

        [[nodiscard]] uint32_t GetSubMeshCount() const;
        [[nodiscard]] uint32_t GetTriangleCount() const;

        [[nodiscard]] bool IsIndexed() const { return GetIndexCount() > 0; }
        void Draw(RHI::CommandList &commandBuffer, uint32_t instanceCount = 1) const;
    };

    /**
     * @brief Engine-provided primitives (__cube__, __sphere__, __quad__).
     *
     * Each one IS a Model asset: AssetController owns it under a stable UUID (Builtin_*), so an AssetRef<Model> to
     * it resolves like any other asset and survives serialization. The registry only maps name -> that same object
     * (weakly: AssetController::Shutdown frees the GPU buffers while the device is still alive).
     * Populated by MeshFactory::RegisterBuiltins(), which needs the GPU device and the AssetController.
     */
    class BuiltinModelRegistry
    {
    public:
        using TRegistryMapBuiltins = std::unordered_map<std::string, std::weak_ptr<Model>>;

        // Idempotent: registering a name twice returns the first one.
        static std::shared_ptr<Model> Register(const std::string &name, Model model, const UUID &id)
        {
            if (auto existing = Find(name))
                return existing;

            auto *assets = AssetController::Get();
            if (!assets)
                return nullptr;

            auto asset     = std::make_shared<Model>(std::move(model));
            asset->name    = name;
            asset->uuid    = id;
            asset->builtin = true; // no source file: never saved, never in a manifest
            assets->AddAsset(asset);
            RegistryBuiltins()[name] = asset;
            return asset;
        }

        [[nodiscard]] static std::shared_ptr<Model> Find(const std::string &name)
        {
            const auto it = RegistryBuiltins().find(name);
            return it != RegistryBuiltins().end() ? it->second.lock() : nullptr;
        }

        static TRegistryMapBuiltins &RegistryBuiltins()
        {
            static TRegistryMapBuiltins impl;
            return impl;
        }
    };
} // namespace Amaranth
