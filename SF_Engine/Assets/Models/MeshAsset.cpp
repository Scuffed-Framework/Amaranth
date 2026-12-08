#include "MeshAsset.hpp"

#include <Engine/Log/Log.hpp>

#include <assimp/Importer.hpp>
#include <assimp/config.h>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include <algorithm>
#include <cfloat>
#include <filesystem>
#include <unordered_set>

namespace SF::Engine
{
    namespace
    {
        // assimp matrices are row-major with translation in the 4th column; glm is column-major.
        Mat4 ToGlm(const aiMatrix4x4 &m)
        {
            return Mat4(m.a1, m.b1, m.c1, m.d1, //
                        m.a2, m.b2, m.c2, m.d2, //
                        m.a3, m.b3, m.c3, m.d3, //
                        m.a4, m.b4, m.c4, m.d4);
        }

        Vec3 SafeNormalize(const Vec3 &v, const Vec3 &fallback)
        {
            const float len = glm::length(v);
            return len > 1e-8f ? v / len : fallback;
        }

        // Local matrix -> TRS. A mirrored matrix (negative determinant) is folded into a negative X scale.
        // NOTE: negative scale flips triangle winding, so mirrored nodes need a cull-mode flip in the
        // geometry pass to look right. Rare in practice, not handled yet.
        void DecomposeLocal(const Mat4 &m, float uniformScale, MeshAsset::Node &out)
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

    bool MeshAsset::EnsureLoaded()
    {
        if (!nodes.empty())
            return true;

        loadError.clear();
        if (assetPath.empty() || !std::filesystem::exists(assetPath))
        {
            loadError = "source file is missing: " + assetPath.string();
            Log::Error("MeshAsset '{}': {}", name, loadError);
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
            Log::Error("MeshAsset '{}': {}", name, loadError);
            return false;
        }

        uint32_t skinned = 0;
        uint32_t skipped = 0;

        // One material / GPU mesh per assimp material / mesh, shared by every node that references them.
        std::vector<std::shared_ptr<MeshMaterial>> materialCache(scene->mNumMaterials);
        std::vector<std::shared_ptr<Mesh>> meshCache(scene->mNumMeshes);
        std::vector<bool> meshAttempted(scene->mNumMeshes, false);

        const auto getMaterial = [&](unsigned index) -> std::shared_ptr<MeshMaterial>
        {
            if (index >= scene->mNumMaterials)
                return std::make_shared<MeshMaterial>();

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

            // TODO: texture slots (albedo / normal / metal-rough / emissive) once ImageAsset import is wired in.
            return slot;
        };

        const auto getMesh = [&](unsigned index) -> std::shared_ptr<Mesh>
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
                    out.normal = SafeNormalize(Vec3(m->mNormals[v].x, m->mNormals[v].y, m->mNormals[v].z), Vec3(0, 1, 0));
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
                auto mesh          = std::make_shared<Mesh>(verts, indices);
                mesh->defaultMaterial = getMaterial(m->mMaterialIndex);
                meshCache[index]   = mesh;
            } catch (const std::exception &e)
            {
                Log::Error("MeshAsset '{}': GPU upload of '{}' failed: {}", name, m->mName.C_Str(), e.what());
            }
            return meshCache[index];
        };

        std::vector<Node> built;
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
                Node n;
                n.name = frame.node->mName.length > 0 ? std::string(frame.node->mName.C_Str())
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
                built[static_cast<size_t>(index)].mesh = meshCache[meshIndices[0]];
                anyGeometry                            = true;
            } else
            {
                // Several materials on one node: one child per mesh under the (group) node.
                for (const unsigned meshIndex: meshIndices)
                {
                    const aiMesh *m = scene->mMeshes[meshIndex];

                    Node child;
                    child.name   = m->mName.length > 0
                                           ? std::string(m->mName.C_Str())
                                           : built[static_cast<size_t>(index)].name + "_" + std::to_string(built.size());
                    child.parent = index;
                    child.mesh   = meshCache[meshIndex];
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
            Log::Error("MeshAsset '{}': {}", name, loadError);
            return false;
        }

        animationCount   = scene->mNumAnimations;
        skinnedMeshCount = skinned;
        if (animationCount > 0 || skinnedMeshCount > 0)
            Log::Warning("MeshAsset '{}': {} animation(s) / {} skinned mesh(es) ignored (not implemented yet).", name,
                         animationCount, skinnedMeshCount);
        if (skipped > 0)
            Log::Warning("MeshAsset '{}': skipped {} non-triangle or empty mesh(es).", name, skipped);

        nodes     = std::move(built);
        boundsMin = bmin;
        boundsMax = bmax;
        return true;
    }

    uint32_t MeshAsset::GetMeshCount() const
    {
        std::unordered_set<const Mesh *> unique;
        for (const auto &n: nodes)
            if (n.mesh)
                unique.insert(n.mesh.get());
        return static_cast<uint32_t>(unique.size());
    }

    uint32_t MeshAsset::GetVertexCount() const
    {
        std::unordered_set<const Mesh *> unique;
        uint32_t total = 0;
        for (const auto &n: nodes)
            if (n.mesh && unique.insert(n.mesh.get()).second)
                total += n.mesh->GetVertexCount();
        return total;
    }

    uint32_t MeshAsset::GetTriangleCount() const
    {
        std::unordered_set<const Mesh *> unique;
        uint32_t total = 0;
        for (const auto &n: nodes)
            if (n.mesh && unique.insert(n.mesh.get()).second)
                total += n.mesh->GetIndexCount() / 3;
        return total;
    }

    void MeshAsset::SerializeImportSettings(XMLNode &node) const
    {
        node.SetAttribute("scale", settings.scale);
        node.SetAttribute("flipUVs", settings.flipUVs);
        node.SetAttribute("generateNormals", settings.generateNormals);
        node.SetAttribute("generateTangents", settings.generateTangents);
        node.SetAttribute("joinIdenticalVertices", settings.joinIdenticalVertices);
        node.SetAttribute("optimizeCache", settings.optimizeCache);
    }

    void MeshAsset::DeserializeImportSettings(const XMLNode &node)
    {
        node.GetAttribute("scale", settings.scale);
        node.GetAttribute("flipUVs", settings.flipUVs);
        node.GetAttribute("generateNormals", settings.generateNormals);
        node.GetAttribute("generateTangents", settings.generateTangents);
        node.GetAttribute("joinIdenticalVertices", settings.joinIdenticalVertices);
        node.GetAttribute("optimizeCache", settings.optimizeCache);
    }
} // namespace SF::Engine
