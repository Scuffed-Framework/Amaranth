#pragma once
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "Handle.hpp"

namespace Amaranth::RHI
{
    /**
     * Generational slot pool backing every RHI handle type.
     *
     *  - Get() is lock-free: chunk storage never moves, so a pointer stays valid until the slot is released.
     *  - Acquire()/Release() take a mutex (creation/destruction are not the hot path; lookups are).
     *  - Release() bumps the generation immediately, so stale handles fail Get() right away even though the
     *    native object may live on in the deferred-destruction queue.
     *  - Index 0 is reserved as null. Generation 0 is never issued.
     *
     * Contract: a pointer from Get() must not be used after the handle is released. The device guarantees this
     * for in-flight GPU use by deferring native destruction; CPU-side races on a handle being destroyed while
     * another thread records with it are the caller's bug (validation builds assert on stale handles).
     */
    template<typename T, typename Tag, uint32_t ChunkBits = 10, uint32_t MaxChunks = 1024>
    class HandlePool
    {
    public:
        using HandleType = Handle<Tag>;

        static constexpr uint32_t kChunkSize = 1u << ChunkBits;
        static constexpr uint32_t kChunkMask = kChunkSize - 1;
        static constexpr uint32_t kCapacity  = kChunkSize * MaxChunks;

        HandlePool()                              = default;
        HandlePool(const HandlePool &)            = delete;
        HandlePool &operator=(const HandlePool &) = delete;

        /// Returns a null handle if the pool is exhausted.
        [[nodiscard]] HandleType Acquire(T &&value)
        {
            std::lock_guard lock(mutex_);

            uint32_t index;
            if (!free_.empty())
            {
                index = free_.back();
                free_.pop_back();
            } else
            {
                if (next_ >= kCapacity)
                    return {};
                index = next_++;
                EnsureChunk(index >> ChunkBits);
            }

            Slot &slot = SlotAt(index);
            slot.value = std::move(value);
            slot.alive.store(true, std::memory_order_release);
            ++live_;
            return HandleType{index, slot.generation.load(std::memory_order_relaxed)};
        }

        /// nullptr for null, stale, or never-issued handles.
        [[nodiscard]] T *Get(HandleType h) noexcept
        {
            if (h.index == 0 || h.index >= next_.load(std::memory_order_acquire))
                return nullptr;
            Slot &slot = SlotAt(h.index);
            if (!slot.alive.load(std::memory_order_acquire) ||
                slot.generation.load(std::memory_order_relaxed) != h.generation)
                return nullptr;
            return &slot.value;
        }

        [[nodiscard]] const T *Get(HandleType h) const noexcept { return const_cast<HandlePool *>(this)->Get(h); }

        /// Invalidates the handle and moves the value out so the caller can retire it. nullopt if stale.
        [[nodiscard]] std::optional<T> Release(HandleType h)
        {
            std::lock_guard lock(mutex_);
            if (h.index == 0 || h.index >= next_)
                return std::nullopt;
            Slot &slot = SlotAt(h.index);
            if (!slot.alive.load(std::memory_order_relaxed) ||
                slot.generation.load(std::memory_order_relaxed) != h.generation)
                return std::nullopt;

            std::optional<T> out(std::move(slot.value));
            slot.value = T{};
            slot.alive.store(false, std::memory_order_release);

            uint32_t gen = slot.generation.load(std::memory_order_relaxed) + 1;
            if (gen == 0)
                gen = 1;
            slot.generation.store(gen, std::memory_order_relaxed);

            free_.push_back(h.index);
            --live_;
            return out;
        }

        [[nodiscard]] uint32_t LiveCount() const noexcept { return live_; }

        /// Visit every live value (device shutdown / leak reporting). Not thread-safe against Acquire/Release.
        template<typename F>
        void ForEachLive(F &&fn)
        {
            const uint32_t end = next_.load();
            for (uint32_t i = 1; i < end; ++i)
            {
                Slot &slot = SlotAt(i);
                if (slot.alive.load(std::memory_order_relaxed))
                    fn(HandleType{i, slot.generation.load(std::memory_order_relaxed)}, slot.value);
            }
        }

    private:
        struct Slot
        {
            T value{};
            std::atomic<uint32_t> generation{1};
            std::atomic<bool> alive{false};
        };

        Slot &SlotAt(uint32_t index) noexcept { return chunks_[index >> ChunkBits][index & kChunkMask]; }

        void EnsureChunk(uint32_t chunk)
        {
            if (!chunks_[chunk])
                chunks_[chunk] = std::make_unique<Slot[]>(kChunkSize);
        }

        std::array<std::unique_ptr<Slot[]>, MaxChunks> chunks_{};
        std::mutex mutex_;
        std::vector<uint32_t> free_;
        std::atomic<uint32_t> next_{1};
        uint32_t live_ = 0;
    };

} // namespace Amaranth::RHI
