#pragma once

#include <assimp/scene.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "Model.hpp"

namespace Amaranth
{
    class Skeleton;
    class Animation;

    // Creates (or re-links) one .material asset per aiMaterial under "<model>_Materials/".
    // `records` is what the model keeps in its .meta, so a re-import reuses existing materials.
    // The result is indexed like scene->mMaterials. `changed` is set when `records` was modified.
    std::vector<AssetRef<MaterialAsset>> ImportMaterials(const aiScene &scene, const std::filesystem::path &modelPath,
                                                         std::vector<MaterialRecord> &records, bool &changed);

    // Every node that is a bone or an ancestor of one, parents first. Empty if nothing is skinned.
    Skeleton ImportSkeleton(const aiScene &scene, float uniformScale);

    // Fills mesh.skin, mesh.inverseBinds and mesh.skinBuffer from the aiMesh's bones.
    void ImportSkin(const aiMesh &source, const Skeleton &skeleton, float uniformScale, Model &mesh);

    // One Animation per aiAnimation. Poses are node-local transforms keyed by assimp node name.
    std::vector<std::shared_ptr<Animation>> ImportAnimations(const aiScene &scene, float uniformScale);
} // namespace Amaranth
