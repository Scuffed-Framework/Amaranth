#pragma once
#include <array>
#include <memory>
#include <mutex>
#include <vector>

#include "Device.hpp"

namespace Amaranth::RHI
{
    /// Slot order matches the engine's historical bindless layout (EBindingType) so existing Slang shaders
    /// that declare these bindings keep working unchanged.
    enum class BindlessKind : uint8_t
    {
        StorageBuffer = 0,
        UniformBuffer,
        SampledImage,
        StorageImage,
        Sampler,
        UniformTexelBuffer,
        StorageTexelBuffer,
        Count
    };

    /**
     * Backend-neutral bindless table: one bind group with a large partially-bound, update-after-bind array per
     * resource kind, plus index allocation with frame-deferred reuse. Built purely on RHI calls, so the same class
     * serves Vulkan descriptor indexing and (later) D3D12 descriptor heaps.
     *
     * Lifetime rule: indices freed with Free*() are not handed out again until `framesInFlight` frames have passed
     * (Tick() / device frame index), so shaders still running with the old index never see a different resource.
     * The Free*() overloads that take a fallback resource also overwrite the slot immediately, so a stale index
     * read by an in-flight shader samples a valid (placeholder) resource instead of a destroyed one.
     */
    class BindlessHeap
    {
    public:
        struct Config
        {
            // Requested sizes; each is clamped to [1, device limit / 2] (half the limit leaves room for other sets).
            std::array<uint32_t, static_cast<size_t>(BindlessKind::Count)> counts = {500000, 500000, 500000, 500000,
                                                                                     100000, 100000, 100000};
        };

        static Expected<std::unique_ptr<BindlessHeap>>
        Create(Device &device, const Config &config = {500000, 500000, 500000, 500000, 100000, 100000, 100000});
        ~BindlessHeap();

        BindlessHeap(const BindlessHeap &)            = delete;
        BindlessHeap &operator=(const BindlessHeap &) = delete;

        // ---- registration: returns the index shaders use to address the resource
        [[nodiscard]] Expected<uint32_t> RegisterSampledImage(RhiImageView view,
                                                              ImageLayout layout = ImageLayout::ShaderReadOnly);
        [[nodiscard]] Expected<uint32_t> RegisterStorageImage(RhiImageView view);
        [[nodiscard]] Expected<uint32_t> RegisterSampler(RhiSampler sampler);
        [[nodiscard]] Expected<uint32_t> RegisterStorageBuffer(RhiBuffer buffer, uint64_t offset = 0,
                                                               uint64_t range = ~0ull);
        [[nodiscard]] Expected<uint32_t> RegisterUniformBuffer(RhiBuffer buffer, uint64_t offset = 0,
                                                               uint64_t range = ~0ull);

        // ---- release (index reuse is deferred; see class comment)
        void Free(BindlessKind kind, uint32_t index);
        void FreeSampledImage(uint32_t index, RhiImageView fallback, ImageLayout layout = ImageLayout::ShaderReadOnly);
        void FreeStorageImage(uint32_t index, RhiImageView fallback);
        void FreeStorageBuffer(uint32_t index, RhiBuffer fallback);
        void FreeUniformBuffer(uint32_t index, RhiBuffer fallback);

        /// Call once per frame (after Device::BeginFrame): returns indices freed >= framesInFlight frames ago.
        void Tick();
        /// Immediately returns every pending index. Only valid when the GPU is idle (shutdown, device reset).
        void FlushAllPendingFrees();

        [[nodiscard]] RhiBindLayout Layout() const { return layout_; }
        [[nodiscard]] RhiBindGroup Group() const { return group_; }
        [[nodiscard]] uint32_t Capacity(BindlessKind kind) const { return capacity_[static_cast<size_t>(kind)]; }
        [[nodiscard]] uint32_t InUse(BindlessKind kind) const;

    private:
        explicit BindlessHeap(Device &device) : device_(device) {}

        Expected<uint32_t> Allocate(BindlessKind kind);
        void ReleaseIndex(BindlessKind kind, uint32_t index);
        Result WriteEntry(BindlessKind kind, uint32_t index, const BindGroupEntry &entry) const;

        struct Pending
        {
            BindlessKind kind;
            uint32_t index;
            uint64_t freedOnFrame;
        };

        Device &device_;
        RhiBindLayout layout_{};
        RhiBindGroup group_{};
        std::array<uint32_t, static_cast<size_t>(BindlessKind::Count)> capacity_{};

        mutable std::mutex mutex_;
        std::array<std::vector<uint32_t>, static_cast<size_t>(BindlessKind::Count)> freeList_;
        std::array<uint32_t, static_cast<size_t>(BindlessKind::Count)> nextFresh_{};
        std::array<uint32_t, static_cast<size_t>(BindlessKind::Count)> inUse_{};
        std::vector<Pending> pending_;
    };

} // namespace Amaranth::RHI
