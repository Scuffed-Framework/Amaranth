#include "Model.hpp"
#include <Engine/Log/Log.hpp>
#include <Math/Math.hpp>
#include <Math/Transform.hpp>
#include <Rendering/Visuals/Mesh/Mesh.hpp>
#include <Scene/SceneManager.hpp>

#include <assimp/Importer.hpp>
#include <assimp/config.h>
#include <assimp/material.h>
#include <assimp/postprocess.h>

#include <algorithm>
#include <cfloat>
#include <filesystem>
#include <memory>
#include <span>
#include <unordered_set>

#include "Assets/Materials/MaterialAsset.hpp"

namespace Amaranth
{
    namespace
    {
        // assimp matrices are row-major with translation in the 4th column; glm is column-major.
        Mat4 ToGlm(const aiMatrix4x4 &m)
        {
            return {
                    m.a1, m.b1, m.c1, m.d1, // make it pretty
                    m.a2, m.b2, m.c2, m.d2, // make it pretty
                    m.a3, m.b3, m.c3, m.d3, // make it pretty
                    m.a4, m.b4, m.c4, m.d4  // c'est affreux
            };
        }

        Vec3 SafeNormalize(const Vec3 &v, const Vec3 &fallback)
        {
            const float len = glm::length(v);
            return len > 1e-8f ? v / len : fallback;
        }

        // Local matrix -> TRS. A mirrored matrix (negative determinant) is folded into a negative X scale.
        // NOTE: negative scale flips triangle winding, so mirrored nodes need a cull-mode flip in the
        // geometry pass to look right. Rare in practice, not handled yet.
        void DecomposeLocal(const Mat4 &m, float uniformScale, MeshNode &out)
        {
            out.position = Vec3(m[3]) * uniformScale;

            const Vec3 cx(m[0]), cy(m[1]), cz(m[2]);
            Vec3 s(glm::length(cx), glm::length(cy), glm::length(cz));
            if (glm::determinant(glm::mat3(m)) < 0.0f)
                s.x = -s.x;

            const Vec3 ax = std::abs(s.x) > 1e-8f ? cx / s.x : Vec3(1, 0, 0);
            const Vec3 ay = std::abs(s.y) > 1e-8f ? cy / s.y : Vec3(0, 1, 0);
            const Vec3 az = std::abs(s.z) > 1e-8f ? cz / s.z : Vec3(0, 0, 1);

            out.rotation = Rotation(glm::quat_cast(glm::mat3(ax, ay, az)));
            out.scale    = s;
        }
    } // namespace

    std::vector<Vertex> Model::GetVertices(std::size_t offset) const
    {
        if (!vertexBuffer || vertexCount == 0)
            return {};

        // vertexBuffer is device-local (see SetVertices), so it can't be
        // mapped directly; copy it into a host-visible staging buffer first.
        Buffer stagingBuffer(vertexBuffer->GetSize(), RHI::BufferUsageFlags::TransferDst,
                             RHI::MemoryUsage::DeviceLocal);

        RHI::CommandList *commandBuffer = RenderSystem::Get()->GetLogicalDevice()->AcquireCommandList().value();

        RHI::BufferCopy copyRegion{};
        copyRegion.size = vertexBuffer->GetSize();
        commandBuffer->CopyBuffer(vertexBuffer->GetBuffer(), stagingBuffer.GetBuffer(), std::span{&copyRegion, 1});

        void *mapped = nullptr;
        stagingBuffer.MapMemory(&mapped);

        std::vector<Vertex> vertices(vertexCount);
        std::memcpy(vertices.data(), static_cast<const std::byte *>(mapped) + offset, vertexCount * sizeof(Vertex));

        stagingBuffer.UnmapMemory();

        return vertices;
    }

    void Model::SetVertices(std::vector<Vertex> &vertices)
    {
        vertexBuffer = nullptr;
        vertexCount  = static_cast<uint32_t>(vertices.size());

        if (vertices.empty())
            return;

        std::span data(reinterpret_cast<const std::byte *>(vertices.data()), vertices.size() * sizeof(Vertex));

        vertexBuffer = std::make_unique<Buffer>(sizeof(Vertex) * vertices.size(),
                                                RHI::BufferUsageFlags::Vertex | RHI::BufferUsageFlags::TransferSrc |
                                                        RHI::BufferUsageFlags::TransferDst,
                                                RHI::MemoryUsage::Dynamic, data);
    }

    std::vector<uint32_t> Model::GetIndices(std::size_t offset) const
    {
        if (!indexBuffer || indexCount == 0)
            return {};

        Buffer stagingBuffer(indexBuffer->GetSize(), RHI::BufferUsageFlags::TransferDst, RHI::MemoryUsage::Dynamic);

        RHI::CommandList *commandBuffer = RenderSystem::Get()->GetLogicalDevice()->AcquireCommandList().value();

        RHI::BufferCopy copyRegion{};
        copyRegion.size = indexBuffer->GetSize();
        commandBuffer->CopyBuffer(indexBuffer->GetBuffer(), stagingBuffer.GetBuffer(), std::span{&copyRegion, 1});

        void *mapped = nullptr;
        stagingBuffer.MapMemory(&mapped);

        std::vector<uint32_t> indices(indexCount);
        std::memcpy(indices.data(), static_cast<const std::byte *>(mapped) + offset, indexCount * sizeof(uint32_t));

        stagingBuffer.UnmapMemory();

        return indices;
    }

    std::vector<AssetRef<MaterialAsset>> Model::GenerateMaterialAssets(const aiScene *scene)
    {
        /*
        auto &slot = materialCache[index];
        if (slot)
            return slot;

        slot                  = std::make_shared<MeshMaterial>();
        const aiMaterial *mat = scene->mMaterials[index];

        aiColor4D color;
        if (mat->Get(AI_MATKEY_BASE_COLOR, color) == AI_SUCCESS ||
            mat->Get(AI_MATKEY_COLOR_DIFFUSE, color) == AI_SUCCESS)
            slot->baseColor = Color(Vec4(color.r, color.g, color.b, color.a));

        float factor = 0.0f;
        if (mat->Get(AI_MATKEY_METALLIC_FACTOR, factor) == AI_SUCCESS)
            slot->metallicFactor = factor;
        if (mat->Get(AI_MATKEY_ROUGHNESS_FACTOR, factor) == AI_SUCCESS)
            slot->roughnessFactor = factor;

        aiColor3D emissive;
        if (mat->Get(AI_MATKEY_COLOR_EMISSIVE, emissive) == AI_SUCCESS)
            slot->emissiveFactor = std::max({emissive.r, emissive.g, emissive.b});
            */

        // TODO: texture slots (albedo / normal / metal-rough / emissive) once ImageAsset import is wired in.
        return {};
    }

    void Model::SetIndices(std::vector<uint32_t> &indices)
    {
        indexBuffer = nullptr;
        indexCount  = static_cast<uint32_t>(indices.size());

        if (indices.empty())
            return;

        std::span data(reinterpret_cast<const std::byte *>(indices.data()), indices.size() * sizeof(uint32_t));

        indexBuffer = std::make_unique<Buffer>(sizeof(uint32_t) * indices.size(),
                                               RHI::BufferUsageFlags::Index | RHI::BufferUsageFlags::TransferSrc |
                                                       RHI::BufferUsageFlags::TransferDst,
                                               RHI::MemoryUsage::Dynamic, data);
    }

    void Model::Initialize(std::vector<Vertex> &vertices, std::vector<uint32_t> &indices)
    {
        SetVertices(vertices);
        SetIndices(indices);

        // tmp?
        minExtents = Vec3(10000, 10000, 10000);
        maxExtents = -Vec3(10000, 10000, 10000);

        for (const auto &vertex: vertices)
        {
            Vec3 position(vertex.position);
            minExtents = min(minExtents, position);
            maxExtents = max(maxExtents, position);
        }

        radius = static_cast<float>(std::max(glm::length(minExtents), glm::length(maxExtents)));
    }

    std::vector<float> Model::GetPointCloud() const
    {
        if (!vertexBuffer)
            return {};

        const auto indices  = GetIndices();
        const auto vertices = GetVertices();

        std::vector<float> pointCloud;
        pointCloud.reserve(indices.size() * 3);

        for (const auto &index: indices)
        {
            const auto &vertex = vertices[index];
            pointCloud.emplace_back(vertex.position.x);
            pointCloud.emplace_back(vertex.position.y);
            pointCloud.emplace_back(vertex.position.z);
        }

        return pointCloud;
    }

    bool Model::EnsureLoaded()
    {
        if (builtin) // generated geometry, there is no source file to import
            return vertexBuffer != nullptr;

        if (!nodes.empty())
            return true;

        loadError.clear();
        if (assetPath.empty() || !std::filesystem::exists(assetPath))
        {
            loadError = "source file is missing: " + assetPath.string();
            Log::Error("Model '{}': {}", name, loadError);
            return false;
        }

        Assimp::Importer importer;
        importer.SetPropertyInteger(AI_CONFIG_PP_SBP_REMOVE, aiPrimitiveType_POINT | aiPrimitiveType_LINE);

        // aiProcess_PreTransformVertices is deliberately NOT used: the node hierarchy is kept.
        unsigned flags =
                aiProcess_Triangulate | aiProcess_SortByPType | aiProcess_GenUVCoords | aiProcess_ValidateDataStructure;
        if (settings.joinIdenticalVertices)
            flags |= aiProcess_JoinIdenticalVertices;
        if (settings.generateNormals)
            flags |= aiProcess_GenSmoothNormals;
        if (settings.generateTangents)
            flags |= aiProcess_CalcTangentSpace;
        if (settings.optimizeCache)
            flags |= aiProcess_ImproveCacheLocality;
        if (settings.flipUVs)
            flags |= aiProcess_FlipUVs;

        // NOTE: ReadFile takes a narrow path; non-ASCII paths on Windows may fail inside assimp.
        const aiScene *scene = importer.ReadFile(assetPath.string().c_str(), flags);
        if (!scene || (scene->mFlags & AI_SCENE_FLAGS_INCOMPLETE) || !scene->mRootNode)
        {
            loadError = importer.GetErrorString();
            if (loadError.empty())
                loadError = "assimp produced an incomplete scene";
            Log::Error("Model '{}': {}", name, loadError);
            return false;
        }

        uint32_t skinned = 0;
        uint32_t skipped = 0;

        // One material / GPU mesh per assimp material / mesh, shared by every node that references them.
        std::vector<std::shared_ptr<MaterialAsset>> materialCache(scene->mNumMaterials);
        std::vector<std::shared_ptr<Model>> meshCache(scene->mNumMeshes);
        std::vector<bool> meshAttempted(scene->mNumMeshes, false);

        const auto getMesh = [&](unsigned index) -> std::shared_ptr<Model>
        {
            if (meshAttempted[index])
                return meshCache[index];
            meshAttempted[index] = true;

            const aiMesh *m = scene->mMeshes[index];
            if (m->mPrimitiveTypes != aiPrimitiveType_TRIANGLE || m->mNumVertices == 0 || m->mNumFaces == 0)
            {
                ++skipped;
                return nullptr;
            }
            if (m->HasBones())
                ++skinned;

            std::vector<Vertex> verts(m->mNumVertices);
            for (unsigned v = 0; v < m->mNumVertices; ++v)
            {
                const aiVector3D &p = m->mVertices[v];
                Vertex &out         = verts[v];

                out.position = Vec3(p.x, p.y, p.z) * settings.scale;

                if (m->HasNormals())
                    out.normal =
                            SafeNormalize(Vec3(m->mNormals[v].x, m->mNormals[v].y, m->mNormals[v].z), Vec3(0, 1, 0));
                else
                    out.normal = Vec3(0, 1, 0);

                if (m->HasTextureCoords(0))
                    out.texCoord =
                            Vec3(m->mTextureCoords[0][v].x, m->mTextureCoords[0][v].y, m->mTextureCoords[0][v].z);

                if (m->HasTangentsAndBitangents())
                    out.tangent =
                            SafeNormalize(Vec3(m->mTangents[v].x, m->mTangents[v].y, m->mTangents[v].z), Vec3(1, 0, 0));
                else
                    out.tangent = Vec3(1, 0, 0);
            }

            std::vector<uint32_t> indices;
            indices.reserve(static_cast<size_t>(m->mNumFaces) * 3);
            for (unsigned f = 0; f < m->mNumFaces; ++f)
            {
                const aiFace &face = m->mFaces[f];
                if (face.mNumIndices != 3)
                    continue;
                indices.push_back(face.mIndices[0]);
                indices.push_back(face.mIndices[1]);
                indices.push_back(face.mIndices[2]);
            }
            if (indices.empty())
            {
                ++skipped;
                return nullptr;
            }

            try
            {
                // A plain GPU model (not an asset). The parent Model keeps it alive through its nodes.
                meshCache[index] = std::make_shared<Model>(verts, indices);
                // TODO: per-mesh materials: GenerateMaterialAssets(scene) once it returns something.
            } catch (const std::exception &e)
            {
                Log::Error("Model '{}': GPU upload of '{}' failed: {}", name, m->mName.C_Str(), e.what());
            }
            return meshCache[index];
        };

        std::vector<MeshNode> built;
        Vec3 bmin(FLT_MAX);
        Vec3 bmax(-FLT_MAX);
        bool anyGeometry = false;

        struct Frame
        {
            const aiNode *node;
            int32_t parent;
            Mat4 parentWorld;
        };
        std::vector<Frame> stack;
        stack.push_back({scene->mRootNode, -1, Mat4(1.0f)});

        while (!stack.empty())
        {
            const Frame frame = stack.back();
            stack.pop_back();

            const Mat4 local = ToGlm(frame.node->mTransformation);
            const Mat4 world = frame.parentWorld * local;

            const auto index = static_cast<int32_t>(built.size());
            {
                MeshNode n;
                n.name   = frame.node->mName.length > 0 ? std::string(frame.node->mName.C_Str())
                                                        : name + "_" + std::to_string(index);
                n.parent = frame.parent;
                DecomposeLocal(local, settings.scale, n);
                built.push_back(std::move(n));
            }

            // Collect this node's usable meshes.
            std::vector<unsigned> meshIndices;
            for (unsigned mi = 0; mi < frame.node->mNumMeshes; ++mi)
            {
                const unsigned meshIndex = frame.node->mMeshes[mi];
                if (!getMesh(meshIndex))
                    continue;
                meshIndices.push_back(meshIndex);

                const aiMesh *m = scene->mMeshes[meshIndex];
                for (unsigned v = 0; v < m->mNumVertices; ++v)
                {
                    const aiVector3D &p = m->mVertices[v];
                    const Vec3 wp       = Vec3(world * Vec4(p.x, p.y, p.z, 1.0f)) * settings.scale;
                    bmin                = glm::min(bmin, wp);
                    bmax                = glm::max(bmax, wp);
                }
            }

            if (meshIndices.size() == 1)
            {
                built[static_cast<size_t>(index)].model = meshCache[meshIndices[0]];
                anyGeometry                             = true;
            } else
            {
                // Several materials on one node: one child per mesh under the (group) node.
                for (const unsigned meshIndex: meshIndices)
                {
                    const aiMesh *m = scene->mMeshes[meshIndex];

                    MeshNode child;
                    child.name = m->mName.length > 0
                                         ? std::string(m->mName.C_Str())
                                         : built[static_cast<size_t>(index)].name + "_" + std::to_string(built.size());
                    child.parent = index;
                    child.model  = meshCache[meshIndex];
                    built.push_back(std::move(child));
                    anyGeometry = true;
                }
            }

            for (unsigned c = frame.node->mNumChildren; c-- > 0;)
                stack.push_back({frame.node->mChildren[c], index, world});
        }

        if (!anyGeometry)
        {
            loadError = "the file contains no triangle geometry";
            Log::Error("Model '{}': {}", name, loadError);
            return false;
        }

        animationCount   = scene->mNumAnimations;
        skinnedMeshCount = skinned;
        if (animationCount > 0 || skinnedMeshCount > 0)
            Log::Warning("Model '{}': {} animation(s) / {} skinned mesh(es) ignored (not implemented yet).", name,
                         animationCount, skinnedMeshCount);
        if (skipped > 0)
            Log::Warning("Model '{}': skipped {} non-triangle or empty mesh(es).", name, skipped);

        nodes      = std::move(built);
        minExtents = bmin;
        maxExtents = bmax;
        return true;
    }

    uint32_t Model::GetSubMeshCount() const
    {
        std::unordered_set<const Model *> unique;
        for (const auto &n: nodes)
            if (n.model)
                unique.insert(n.model.get());
        return static_cast<uint32_t>(unique.size());
    }

    uint32_t Model::GetVertexCount() const
    {
        std::unordered_set<const Model *> unique;
        uint32_t total = vertexCount; // current
        for (const auto &n: nodes)
            if (n.model && unique.insert(n.model.get()).second)
                total += n.model->GetVertexCount();
        return total;
    }

    uint32_t Model::GetIndexCount() const
    {
        std::unordered_set<const Model *> unique;
        uint32_t total = indexCount; // current
        for (const auto &n: nodes)
            if (n.model && unique.insert(n.model.get()).second)
                total += n.model->GetIndexCount();
        return total;
    }

    uint32_t Model::GetTriangleCount() const
    {
        std::unordered_set<const Model *> unique;
        uint32_t total = 0;
        for (const auto &n: nodes)
            if (n.model && unique.insert(n.model.get()).second)
                total += n.model->GetIndexCount() / 3;
        return total;
    }

    void Model::Draw(RHI::CommandList &commandBuffer, uint32_t instanceCount) const
    {
        if (!GetVertexBuffer()) // handle without geometry
            return;

        const RHI::RhiBuffer vb   = GetVertexBuffer()->GetBuffer();
        constexpr uint64_t offset = 0;
        commandBuffer.BindVertexBuffers(0, std::span{&vb, 1}, std::span{&offset, 1});

        if (IsIndexed())
        {
            commandBuffer.BindIndexBuffer(GetIndexBuffer()->GetBuffer(), 0, RHI::IndexType::U32);
            commandBuffer.DrawIndexed(GetIndexCount(), instanceCount, 0, 0, 0);
        } else
        {
            commandBuffer.Draw(GetVertexCount(), instanceCount, 0, 0);
        }
    }

    void Model::SerializeImportSettings(XMLNode &node) const
    {
        node.SetAttribute("scale", settings.scale);
        node.SetAttribute("flipUVs", settings.flipUVs);
        node.SetAttribute("generateNormals", settings.generateNormals);
        node.SetAttribute("generateTangents", settings.generateTangents);
        node.SetAttribute("joinIdenticalVertices", settings.joinIdenticalVertices);
        node.SetAttribute("optimizeCache", settings.optimizeCache);
    }

    void Model::DeserializeImportSettings(const XMLNode &node)
    {
        node.GetAttribute("scale", settings.scale);
        node.GetAttribute("flipUVs", settings.flipUVs);
        node.GetAttribute("generateNormals", settings.generateNormals);
        node.GetAttribute("generateTangents", settings.generateTangents);
        node.GetAttribute("joinIdenticalVertices", settings.joinIdenticalVertices);
        node.GetAttribute("optimizeCache", settings.optimizeCache);
    }
} // namespace Amaranth
