#ifdef None
    #undef None
#endif
#include "ModelImport.hpp"

#include <Engine/Log/Log.hpp>
#include <Math/Math.hpp>
#include <Scene/SceneManager.hpp> // Entity, needed by Animation.hpp

#include <assimp/material.h>

#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <initializer_list>
#include <unordered_map>
#include <unordered_set>

#include <Assets/Animation/Animation.hpp>
#include <Assets/Animation/Skeleton/AnimSkeleton.hpp>
#include <Assets/Animation/Skin/VertexWeights.hpp>
#include <Assets/Materials/MaterialAsset.hpp>

namespace Amaranth
{
    namespace
    {
        namespace fs       = std::filesystem;
        using TextureCache = std::unordered_map<std::string, std::shared_ptr<Bitmap>>;

        std::string SafeFileName(std::string s)
        {
            for (char &c: s)
                if (static_cast<unsigned char>(c) < 32 ||
                    std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos)
                    c = '_';
            return s;
        }

        // GLB/FBX can embed textures; write them next to the materials so they become normal files.
        fs::path ExtractEmbedded(const aiTexture &tex, const fs::path &folder, const std::string &stem)
        {
            const bool compressed = tex.mHeight == 0; // mWidth is then the byte count
            const std::string ext = compressed ? std::string(tex.achFormatHint) : std::string("tga");
            const fs::path path   = folder / (stem + "." + ext);

            std::error_code ec;
            if (fs::exists(path, ec))
                return path;

            std::ofstream out(path, std::ios::binary);
            if (compressed)
            {
                out.write(reinterpret_cast<const char *>(tex.pcData), tex.mWidth);
            } else
            {
                // Uncompressed 32-bit TGA, top-left origin. aiTexel is already BGRA.
                unsigned char header[18] = {};
                header[2]                = 2;
                header[12]               = tex.mWidth & 0xFF;
                header[13]               = (tex.mWidth >> 8) & 0xFF;
                header[14]               = tex.mHeight & 0xFF;
                header[15]               = (tex.mHeight >> 8) & 0xFF;
                header[16]               = 32;
                header[17]               = 0x28;
                out.write(reinterpret_cast<const char *>(header), sizeof(header));
                out.write(reinterpret_cast<const char *>(tex.pcData),
                          static_cast<std::streamsize>(tex.mWidth) * tex.mHeight * sizeof(aiTexel));
            }
            return out ? path : fs::path{};
        }

        // The one place that creates a texture asset. Swap the body for your own importer if you have one.
        std::shared_ptr<Bitmap> ImportTexture(const fs::path &path, TextureCache &cache)
        {
            auto &slot = cache[path.lexically_normal().string()];
            if (slot)
                return slot;

            auto *assets = AssetController::Get();
            if (!assets)
                return nullptr;

            slot            = std::make_shared<Bitmap>(Ui32Vec3{0, 0, 0});
            slot->name      = path.stem().string();
            slot->assetPath = path;
            slot->SaveMeta();
            assets->AddAsset(slot);
            return slot;
        }

        void AssignTexture(const aiScene &scene, const aiMaterial &mat, std::initializer_list<aiTextureType> types,
                           const fs::path &modelPath, const fs::path &folder, TextureCache &cache,
                           AssetRef<Bitmap> &slot)
        {
            for (const aiTextureType type: types)
            {
                aiString raw;
                if (mat.GetTexture(type, 0, &raw) != AI_SUCCESS || raw.length == 0)
                    continue;

                fs::path path;
                if (const aiTexture *embedded = scene.GetEmbeddedTexture(raw.C_Str()))
                {
                    std::string key = raw.C_Str(); // "*0" or an original file path
                    ranges::replace(key, '*', '_');
                    const std::string stem = modelPath.stem().string() + "_tex" + SafeFileName(key);
                    path                   = ExtractEmbedded(*embedded, folder, stem);
                } else
                {
                    std::string relative = raw.C_Str();
                    ranges::replace(relative, '\\', '/');
                    path = modelPath.parent_path() / fs::path(relative);

                    std::error_code ec;
                    if (!fs::exists(path, ec)) // exporters often store absolute paths from the artist's machine
                        path = modelPath.parent_path() / fs::path(relative).filename();
                }

                std::error_code ec;
                if (path.empty() || !fs::exists(path, ec))
                {
                    Log::Warning("Model '{}': texture '{}' not found.", modelPath.string(), raw.C_Str());
                    continue;
                }

                if (auto bitmap = ImportTexture(path, cache))
                {
                    slot = bitmap;
                    return;
                }
            }
        }

        void FillMaterial(const aiScene &scene, const aiMaterial &mat, const fs::path &modelPath,
                          const fs::path &folder, TextureCache &cache, MaterialAsset &out)
        {
            aiColor4D color;
            if (mat.Get(AI_MATKEY_BASE_COLOR, color) == AI_SUCCESS ||
                mat.Get(AI_MATKEY_COLOR_DIFFUSE, color) == AI_SUCCESS)
                out.baseColor = Color(Vec4(color.r, color.g, color.b, color.a));

            float factor = 0.0f;
            if (mat.Get(AI_MATKEY_METALLIC_FACTOR, factor) == AI_SUCCESS)
                out.metallicFactor = factor;
            if (mat.Get(AI_MATKEY_ROUGHNESS_FACTOR, factor) == AI_SUCCESS)
                out.roughnessFactor = factor;

            aiColor3D emissive;
            if (mat.Get(AI_MATKEY_COLOR_EMISSIVE, emissive) == AI_SUCCESS)
                out.emissiveFactor = std::max({emissive.r, emissive.g, emissive.b});

            AssignTexture(scene, mat, {aiTextureType_BASE_COLOR, aiTextureType_DIFFUSE}, modelPath, folder, cache,
                          out.albedo);
            AssignTexture(scene, mat, {aiTextureType_NORMALS, aiTextureType_NORMAL_CAMERA}, modelPath, folder, cache,
                          out.normal);
            if (out.normal.IsNull() && modelPath.extension() == ".obj") // OBJ puts normal maps in the bump slot
                AssignTexture(scene, mat, {aiTextureType_HEIGHT}, modelPath, folder, cache, out.normal);
            AssignTexture(scene, mat, {aiTextureType_EMISSIVE}, modelPath, folder, cache, out.emissive);

            // The pbr slot is r=rough, g=metal, b=ao. glTF packs g=rough, b=metal, and other formats use separate
            // maps, so assigning them directly would shade wrongly. Leave the slot empty and say so.
            const bool hasMetal = mat.GetTextureCount(aiTextureType_METALNESS) > 0;
            const bool hasRough = mat.GetTextureCount(aiTextureType_DIFFUSE_ROUGHNESS) > 0;
            if (hasMetal || hasRough)
            {
                if (hasMetal)
                    out.metallicFactor = 0.0f;
                if (hasRough)
                    out.roughnessFactor = 1.0f;
                Log::Warning("Material '{}': metal/rough texture needs channel repacking; not assigned.", out.name);
            }
        }

        // assimp is row-major, glm column-major. Translation is scaled to match the scaled vertex positions.
        Mat4 ToScaledMat4(const aiMatrix4x4 &m, float uniformScale)
        {
            return {m.a1,
                    m.b1,
                    m.c1,
                    m.d1,
                    m.a2,
                    m.b2,
                    m.c2,
                    m.d2,
                    m.a3,
                    m.b3,
                    m.c3,
                    m.d3,
                    m.a4 * uniformScale,
                    m.b4 * uniformScale,
                    m.c4 * uniformScale,
                    m.d4};
        }

        void AddNode(const aiNode &node, std::uint32_t parent, const std::unordered_set<const aiNode *> &needed,
                     float uniformScale, Skeleton &skeleton)
        {
            if (!needed.contains(&node)) // no bone below it either
                return;

            const auto index =
                    skeleton.AddJoint(node.mName.C_Str(), parent,
                                      Transform::FromMatrix(ToScaledMat4(node.mTransformation, uniformScale)));

            for (unsigned c = 0; c < node.mNumChildren; ++c)
                AddNode(*node.mChildren[c], index, needed, uniformScale, skeleton);
        }

        template<typename Key, typename Value, typename Convert, typename Blend>
        Value Sample(const Key *keys, unsigned count, double time, Value fallback, Convert convert, Blend blend)
        {
            if (count == 0)
                return fallback;

            const Key *end  = keys + count;
            const Key *next = std::upper_bound(keys, end, time, [](double t, const Key &k) { return t < k.mTime; });
            if (next == keys)
                return convert(keys->mValue);
            if (next == end)
                return convert((end - 1)->mValue);

            const Key *prev = next - 1;
            const auto t    = static_cast<float>((time - prev->mTime) / (next->mTime - prev->mTime));
            return blend(convert(prev->mValue), convert(next->mValue), t);
        }

        Mat4 SampleChannel(const aiNodeAnim &c, double time, float uniformScale)
        {
            const auto toVec  = [](const aiVector3D &v) { return Vec3(v.x, v.y, v.z); };
            const auto toQuat = [](const aiQuaternion &q) { return Quaternion(q.w, q.x, q.y, q.z); };
            const auto lerp   = [](const Vec3 &a, const Vec3 &b, float t) { return glm::mix(a, b, t); };
            const auto slerp  = [](const Quaternion &a, const Quaternion &b, float t) { return glm::slerp(a, b, t); };

            const Vec3 p = Sample(c.mPositionKeys, c.mNumPositionKeys, time, Vec3(0.0f), toVec, lerp);
            const auto r = Sample(c.mRotationKeys, c.mNumRotationKeys, time, Quaternion(1, 0, 0, 0), toQuat, slerp);
            const Vec3 s = Sample(c.mScalingKeys, c.mNumScalingKeys, time, Vec3(1.0f), toVec, lerp);

            return glm::translate(Mat4(1.0f), p * uniformScale) * glm::mat4_cast(glm::normalize(r)) *
                   glm::scale(Mat4(1.0f), s);
        }
    } // namespace

    std::vector<AssetRef<MaterialAsset>> ImportMaterials(const aiScene &scene, const fs::path &modelPath,
                                                         std::vector<MaterialRecord> &records, bool &changed)
    {
        std::vector<AssetRef<MaterialAsset>> result(scene.mNumMaterials);
        const fs::path folder = modelPath.parent_path() / (modelPath.stem().string() + "_Materials");
        std::error_code ec;
        fs::create_directories(folder, ec);

        TextureCache textures;
        std::unordered_set<std::string> used;

        for (unsigned i = 0; i < scene.mNumMaterials; ++i)
        {
            const aiMaterial &mat = *scene.mMaterials[i];

            const std::string base =
                    mat.GetName().length > 0 ? std::string(mat.GetName().C_Str()) : "Material_" + std::to_string(i);
            std::string key = base;
            for (int n = 1; !used.insert(key).second; ++n)
                key = base + "_" + std::to_string(n);

            auto record = std::ranges::find(records, key, &MaterialRecord::key);
            if (record != records.end() && fs::exists(folder / record->file, ec))
            {
                result[i].Set(record->id); // already generated; keep the user's edits
                continue;
            }

            auto asset = MaterialAsset::Create(folder, SafeFileName(key));
            if (!asset)
                continue;

            FillMaterial(scene, mat, modelPath, folder, textures, *asset);
            asset->MarkDirty();
            asset->Save();

            const MaterialRecord fresh{key, asset->assetPath.filename().string(), asset->uuid};
            if (record != records.end())
                *record = fresh;
            else
                records.push_back(fresh);

            result[i] = asset;
            changed   = true;
        }
        return result;
    }

    Skeleton ImportSkeleton(const aiScene &scene, float uniformScale)
    {
        std::unordered_set<const aiNode *> needed;
        for (unsigned m = 0; m < scene.mNumMeshes; ++m)
        {
            const aiMesh &mesh = *scene.mMeshes[m];
            for (unsigned b = 0; b < mesh.mNumBones; ++b)
                for (const aiNode *node = scene.mRootNode->FindNode(mesh.mBones[b]->mName); node; node = node->mParent)
                    needed.insert(node);
        }

        Skeleton skeleton;
        AddNode(*scene.mRootNode, Skeleton::NoParent, needed, uniformScale, skeleton);
        if (!skeleton.Empty())
            skeleton.RebuildInverseBind();
        return skeleton;
    }

    void ImportSkin(const aiMesh &source, const Skeleton &skeleton, float uniformScale, Model &mesh)
    {
        std::vector<std::string> boneNames;
        std::vector<VertexWeights> weights(source.mNumVertices);
        mesh.inverseBinds.assign(skeleton.Count(), Mat4(1.0f));

        for (unsigned b = 0; b < source.mNumBones; ++b)
        {
            const aiBone &bone = *source.mBones[b];
            boneNames.emplace_back(bone.mName.C_Str());

            if (const auto joint = skeleton.Find(boneNames.back()))
                mesh.inverseBinds[*joint] = ToScaledMat4(bone.mOffsetMatrix, uniformScale);

            for (unsigned w = 0; w < bone.mNumWeights; ++w)
            {
                const aiVertexWeight &vw = bone.mWeights[w];
                if (vw.mVertexId < weights.size() && vw.mWeight > 0.0f)
                    weights[vw.mVertexId].AddJointEffect(b, vw.mWeight);
            }
        }

        unsigned unweighted = 0;
        for (auto &vertex: weights)
        {
            if (vertex.GetWeights().empty()) // all-zero weights would collapse the vertex to the origin
            {
                vertex.AddJointEffect(0, 1.0f);
                ++unweighted;
            }
            vertex.LimitJointNumber(4); // keeps the 4 strongest, or pads to 4
        }
        if (unweighted > 0)
            Log::Warning("Mesh '{}': {} unweighted vertices bound to the first bone.", source.mName.C_Str(),
                         unweighted);

        mesh.skin = Skin(std::move(boneNames), std::move(weights));
        mesh.skin.BindToSkeleton(skeleton); // bone ids -> skeleton ids

        std::vector<GpuSkinWeights> gpu;
        gpu.reserve(source.mNumVertices);
        for (const auto &vertex: mesh.skin.GetVertexWeights())
        {
            const auto &ids = vertex.GetJointIds();
            const auto &w   = vertex.GetWeights();

            GpuSkinWeights out{{ids[0], ids[1], ids[2], ids[3]}, {w[0], w[1], w[2], w[3]}};
            out.weights /= out.weights.x + out.weights.y + out.weights.z + out.weights.w;
            gpu.push_back(out);
        }

        const std::span data(reinterpret_cast<const std::byte *>(gpu.data()), gpu.size() * sizeof(GpuSkinWeights));
        mesh.skinBuffer = std::make_unique<Buffer>(data.size(),
                                                   RHI::BufferUsageFlags::Vertex | RHI::BufferUsageFlags::TransferDst,
                                                   RHI::MemoryUsage::Dynamic, data);
    }

    std::vector<std::shared_ptr<Animation>> ImportAnimations(const aiScene &scene, float uniformScale)
    {
        using Milliseconds = std::chrono::duration<double, std::milli>;
        std::vector<std::shared_ptr<Animation>> result;

        for (unsigned a = 0; a < scene.mNumAnimations; ++a)
        {
            const aiAnimation &anim = *scene.mAnimations[a];
            const double rate       = anim.mTicksPerSecond > 0.0 ? anim.mTicksPerSecond : 25.0;

            // Keyframe stores a whole pose, so sample every channel at the union of all key times.
            std::vector<double> times;
            for (unsigned c = 0; c < anim.mNumChannels; ++c)
            {
                const aiNodeAnim &ch = *anim.mChannels[c];
                for (unsigned k = 0; k < ch.mNumPositionKeys; ++k)
                    times.push_back(ch.mPositionKeys[k].mTime);
                for (unsigned k = 0; k < ch.mNumRotationKeys; ++k)
                    times.push_back(ch.mRotationKeys[k].mTime);
                for (unsigned k = 0; k < ch.mNumScalingKeys; ++k)
                    times.push_back(ch.mScalingKeys[k].mTime);
            }
            if (times.empty())
                continue; // morph-only animation

            std::ranges::sort(times);
            const auto duplicates = std::ranges::unique(times);
            times.erase(duplicates.begin(), duplicates.end());

            std::vector<Keyframe> keyframes;
            keyframes.reserve(times.size());
            for (const double time: times)
            {
                const Milliseconds ms(time / rate * 1000.0);
                Keyframe frame(TimePoint{std::chrono::duration_cast<TimePoint::duration>(ms)}, {});
                for (unsigned c = 0; c < anim.mNumChannels; ++c)
                {
                    const aiNodeAnim &ch = *anim.mChannels[c];
                    frame.AddJointTransform(ch.mNodeName.C_Str(), SampleChannel(ch, time, uniformScale));
                }
                keyframes.push_back(std::move(frame));
            }

            const Milliseconds length(anim.mDuration / rate * 1000.0);
            auto animation = std::make_shared<Animation>(std::chrono::duration_cast<DurationAsMilliseconds>(length),
                                                         std::move(keyframes));
            animation->SetName(anim.mName.length > 0 ? std::string(anim.mName.C_Str())
                                                     : "Animation_" + std::to_string(a));
            result.push_back(std::move(animation));
        }
        return result;
    }
} // namespace Amaranth
