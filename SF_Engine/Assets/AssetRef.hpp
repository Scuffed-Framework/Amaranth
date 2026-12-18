#pragma once

#include <Assets/AssetPipeline.hpp>
#include <Core/UUID.hpp>
#include <memory>
#include <type_traits>

namespace SF::Engine
{
    /**
     * @brief A serializable reference to an asset of class T, by UUID (Unreal's soft object pointer).
     *
     * This is what components store when they point at an asset: only the id is serialized, the live asset is
     * looked up (and cached) on demand. Having its own C++ type is also what lets the inspector pick a field
     * drawer for it (see Gui/DnD.hpp: an AssetRef<T> field is a drop target for assets of class T).
     *
     * T may be incomplete where the AssetRef is declared; it must be complete where Get() is called.
     */
    template<typename T>
    struct AssetRef
    {
        UUID id;

        AssetRef() = default;
        explicit AssetRef(const UUID &assetId) : id(assetId) {}

        [[nodiscard]] bool IsNull() const { return id.IsNull(); }
        void Set(const UUID &assetId) { id = assetId; }
        void Clear()
        {
            id = UUID{};
            cache_.reset();
        }

        explicit AssetRef(const std::shared_ptr<T> &asset) { *this = asset; }

        AssetRef &operator=(const std::shared_ptr<T> &asset)
        {
            if (!asset)
            {
                Clear();
                return *this;
            }

            id     = asset->uuid;
            cache_ = asset;
            return *this;
        }

        AssetRef &operator=(const T &asset)
        {
            id = asset.uuid;
            cache_.reset();
            return *this;
        }

        bool operator==(const AssetRef &other) const { return id == other.id; }

        // The referenced asset, or null if the id is null, missing from the project, or not a T.
        // The result is cached; a reference to a missing asset is looked up again on every call.
        [[nodiscard]] std::shared_ptr<T> Get() const
        {
            static_assert(std::is_base_of_v<AssetBase, T>, "AssetRef<T> requires T to derive from AssetBase");

            if (id.IsNull())
                return nullptr;

            if (auto cached = cache_.lock(); cached && cached->uuid == id)
                return cached;

            const auto *assets = AssetController::Get();
            if (!assets)
                return nullptr;

            auto found = assets->Find<T>(id);
            cache_     = found;
            return found;
        }

    private:
        mutable std::weak_ptr<T> cache_;
    };
} // namespace SF::Engine
