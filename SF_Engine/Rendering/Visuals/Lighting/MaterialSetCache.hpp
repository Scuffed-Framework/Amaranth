#pragma once

#include <array>
#include <cstddef>
#include <deque>
#include <functional>
#include <unordered_map>
#include <vector>

#include <Rendering/RHI/Descriptors/BindGroup.hpp>
#include <Rendering/RHI/Images/Image.hpp>

namespace SF::Engine
{
    /// The (up to four) GPU textures that make a material, in shader binding order. Null entries are the caller's
    /// problem: resolve fallbacks before building the key.
    struct MaterialKey
    {
        std::array<const Image *, 4> textures{};

        bool operator==(const MaterialKey &) const = default;
    };

    struct MaterialKeyHash
    {
        size_t operator()(const MaterialKey &k) const noexcept
        {
            size_t h = 1469598103934665603ull;
            for (const Image *t: k.textures)
                h = (h ^ reinterpret_cast<size_t>(t)) * 1099511628211ull;
            return h;
        }
    };

    /**
     * @brief One bind group per distinct material per frame slot.
     *
     * Rewriting a single bind group between draws does not work with update-after-bind sets: every draw in the
     * command buffer would execute with whatever the set holds at submit time (the last material). Instead each
     * distinct material gets its own group, assigned from a per-frame-slot pool that grows on demand and is only
     * rewritten when a pool entry changes owner. Entries of the current frame slot are never in use by the GPU
     * (the device waits on the slot's fence in BeginFrame), so rewriting them is safe.
     */
    class MaterialSetCache
    {
    public:
        /// Appends the entries (bindings) a group needs for `key`. Called whenever a pool group is (re)assigned.
        using FillFn = std::function<void(const MaterialKey &key, std::vector<RHI::BindGroupEntry> &out)>;

        MaterialSetCache(const Pipeline &pipeline, FillFn fill) : pipeline_(pipeline), fill_(std::move(fill))
        {
            slots_.resize(std::max(1u, RHI::MainDevice().GetFramesInFlight()));
        }

        /// Call once per frame before the first Get().
        void BeginFrame()
        {
            Slot &s = CurrentSlot();
            s.lookup.clear();
            s.used = 0;
        }

        /// The bind group holding `key`'s textures for this frame.
        BindGroup &Get(const MaterialKey &key)
        {
            Slot &s = CurrentSlot();

            if (const auto it = s.lookup.find(key); it != s.lookup.end())
                return s.entries[it->second].group;

            if (s.used == s.entries.size())
                s.entries.emplace_back(pipeline_);

            const size_t index = s.used++;
            Entry &e           = s.entries[index];
            if (!e.valid || !(e.key == key))
            {
                std::vector<RHI::BindGroupEntry> writes;
                fill_(key, writes);
                e.group.Update(writes);
                e.key   = key;
                e.valid = true;
            }

            s.lookup.emplace(key, index);
            return e.group;
        }

    private:
        struct Entry
        {
            explicit Entry(const Pipeline &p) : group(p) {}
            BindGroup group;
            MaterialKey key{};
            bool valid = false;
        };

        struct Slot
        {
            std::deque<Entry> entries; // stable addresses: handed out by reference
            std::unordered_map<MaterialKey, size_t, MaterialKeyHash> lookup;
            size_t used = 0;
        };

        Slot &CurrentSlot() { return slots_[RHI::MainDevice().GetFrameSlot() % slots_.size()]; }

        const Pipeline &pipeline_;
        FillFn fill_;
        std::deque<Slot> slots_;
    };
} // namespace SF::Engine
