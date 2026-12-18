#include "BindlessHeap.hpp"

#include <algorithm>

namespace Amaranth::RHI
{
    namespace
    {
        constexpr size_t K(BindlessKind k) { return static_cast<size_t>(k); }

        constexpr DescriptorType TypeOf(BindlessKind k)
        {
            switch (k)
            {
                case BindlessKind::StorageBuffer:
                    return DescriptorType::StorageBuffer;
                case BindlessKind::UniformBuffer:
                    return DescriptorType::UniformBuffer;
                case BindlessKind::SampledImage:
                    return DescriptorType::SampledImage;
                case BindlessKind::StorageImage:
                    return DescriptorType::StorageImage;
                case BindlessKind::Sampler:
                    return DescriptorType::Sampler;
                case BindlessKind::UniformTexelBuffer:
                    return DescriptorType::UniformTexelBuffer;
                case BindlessKind::StorageTexelBuffer:
                    return DescriptorType::StorageTexelBuffer;
                default:
                    return DescriptorType::StorageBuffer;
            }
        }

        uint32_t LimitOf(const DeviceLimits &l, BindlessKind k)
        {
            switch (k)
            {
                case BindlessKind::SampledImage:
                    return l.maxBindlessSampledImages;
                case BindlessKind::StorageImage:
                    return l.maxBindlessStorageImages;
                case BindlessKind::Sampler:
                    return l.maxBindlessSamplers;
                default:
                    return l.maxBindlessBuffers;
            }
        }
    } // namespace

    Expected<std::unique_ptr<BindlessHeap>> BindlessHeap::Create(Device &device, const Config &config)
    {
        const DeviceFeatures &f = device.GetFeatures();
        if (!f.descriptorIndexing)
            return std::unexpected(Result::UnsupportedFeature);

        std::unique_ptr<BindlessHeap> heap(new BindlessHeap(device));

        std::array<BindLayoutEntry, static_cast<size_t>(BindlessKind::Count)> entries{};
        for (size_t i = 0; i < entries.size(); ++i)
        {
            const auto kind      = static_cast<BindlessKind>(i);
            const uint32_t limit = LimitOf(device.GetLimits(), kind);
            if (limit == 0)
                return std::unexpected(Result::UnsupportedFeature);

            // Same policy as the legacy manager: never claim more than half of the device's update-after-bind limit.
            const uint32_t count = std::clamp(config.counts[i], 1u, std::max(1u, limit / 2));
            heap->capacity_[i]   = count;

            entries[i].binding = static_cast<uint32_t>(i);
            entries[i].type    = TypeOf(kind);
            entries[i].count   = count;
            entries[i].stages  = ShaderStage::All;
            entries[i].flags   = BindingFlags::PartiallyBound | BindingFlags::UpdateAfterBind;
        }

        const BindLayoutDesc ld{.entries = entries, .debugName = "BindlessLayout"};

        auto layout = device.CreateBindLayout(ld);
        if (!layout)
            return std::unexpected(layout.error());
        heap->layout_ = *layout;

        BindGroupDesc gd;
        gd.layout    = heap->layout_;
        gd.debugName = "BindlessGroup";
        auto group   = device.CreateBindGroup(gd);
        if (!group)
        {
            device.Destroy(heap->layout_);
            return std::unexpected(group.error());
        }
        heap->group_ = *group;
        return heap;
    }

    BindlessHeap::~BindlessHeap()
    {
        // Device::Destroy is deferred, so shaders still in flight are unaffected.
        if (group_)
            device_.Destroy(group_);
        if (layout_)
            device_.Destroy(layout_);
    }

    Expected<uint32_t> BindlessHeap::Allocate(BindlessKind kind)
    {
        std::lock_guard lock(mutex_);
        const size_t k = K(kind);
        uint32_t index;
        if (!freeList_[k].empty())
        {
            index = freeList_[k].back();
            freeList_[k].pop_back();
        } else if (nextFresh_[k] < capacity_[k])
            index = nextFresh_[k]++;
        else
            return std::unexpected(Result::OutOfDeviceMemory); // table exhausted
        ++inUse_[k];
        return index;
    }

    void BindlessHeap::ReleaseIndex(BindlessKind kind, uint32_t index)
    {
        const size_t k = K(kind);
        freeList_[k].push_back(index);
        if (inUse_[k])
            --inUse_[k];
    }

    Result BindlessHeap::WriteEntry(BindlessKind kind, uint32_t index, const BindGroupEntry &entry) const
    {
        BindGroupEntry e = entry;
        e.binding        = static_cast<uint32_t>(kind);
        e.arrayElement   = index;
        e.type           = TypeOf(kind);
        return device_.UpdateBindGroup(group_, std::span<const BindGroupEntry>(&e, 1));
    }

    // ---------------------------------------------------------------- registration
    Expected<uint32_t> BindlessHeap::RegisterSampledImage(RhiImageView view, ImageLayout layout)
    {
        auto idx = Allocate(BindlessKind::SampledImage);
        if (!idx)
            return idx;
        BindGroupEntry e;
        e.view   = view;
        e.layout = layout;
        if (const Result r = WriteEntry(BindlessKind::SampledImage, *idx, e); Failed(r))
        {
            std::lock_guard lock(mutex_);
            ReleaseIndex(BindlessKind::SampledImage, *idx);
            return std::unexpected(r);
        }
        return idx;
    }

    Expected<uint32_t> BindlessHeap::RegisterStorageImage(RhiImageView view)
    {
        auto idx = Allocate(BindlessKind::StorageImage);
        if (!idx)
            return idx;
        BindGroupEntry e;
        e.view = view;
        if (const Result r = WriteEntry(BindlessKind::StorageImage, *idx, e); Failed(r))
        {
            std::lock_guard lock(mutex_);
            ReleaseIndex(BindlessKind::StorageImage, *idx);
            return std::unexpected(r);
        }
        return idx;
    }

    Expected<uint32_t> BindlessHeap::RegisterSampler(RhiSampler sampler)
    {
        auto idx = Allocate(BindlessKind::Sampler);
        if (!idx)
            return idx;
        BindGroupEntry e;
        e.sampler = sampler;
        if (const Result r = WriteEntry(BindlessKind::Sampler, *idx, e); Failed(r))
        {
            std::lock_guard lock(mutex_);
            ReleaseIndex(BindlessKind::Sampler, *idx);
            return std::unexpected(r);
        }
        return idx;
    }

    Expected<uint32_t> BindlessHeap::RegisterStorageBuffer(RhiBuffer buffer, uint64_t offset, uint64_t range)
    {
        auto idx = Allocate(BindlessKind::StorageBuffer);
        if (!idx)
            return idx;
        BindGroupEntry e;
        e.buffer = buffer;
        e.offset = offset;
        e.range  = range;
        if (const Result r = WriteEntry(BindlessKind::StorageBuffer, *idx, e); Failed(r))
        {
            std::lock_guard lock(mutex_);
            ReleaseIndex(BindlessKind::StorageBuffer, *idx);
            return std::unexpected(r);
        }
        return idx;
    }

    Expected<uint32_t> BindlessHeap::RegisterUniformBuffer(RhiBuffer buffer, uint64_t offset, uint64_t range)
    {
        auto idx = Allocate(BindlessKind::UniformBuffer);
        if (!idx)
            return idx;
        BindGroupEntry e;
        e.buffer = buffer;
        e.offset = offset;
        e.range  = range;
        if (const Result r = WriteEntry(BindlessKind::UniformBuffer, *idx, e); Failed(r))
        {
            std::lock_guard lock(mutex_);
            ReleaseIndex(BindlessKind::UniformBuffer, *idx);
            return std::unexpected(r);
        }
        return idx;
    }

    // ---------------------------------------------------------------- release
    void BindlessHeap::Free(BindlessKind kind, uint32_t index)
    {
        std::lock_guard lock(mutex_);
        pending_.push_back({kind, index, device_.GetFrameIndex()});
    }

    void BindlessHeap::FreeSampledImage(uint32_t index, RhiImageView fallback, ImageLayout layout)
    {
        if (fallback)
        {
            BindGroupEntry e;
            e.view   = fallback;
            e.layout = layout;
            (void) WriteEntry(BindlessKind::SampledImage, index, e);
        }
        Free(BindlessKind::SampledImage, index);
    }

    void BindlessHeap::FreeStorageImage(uint32_t index, RhiImageView fallback)
    {
        if (fallback)
        {
            BindGroupEntry e;
            e.view = fallback;
            (void) WriteEntry(BindlessKind::StorageImage, index, e);
        }
        Free(BindlessKind::StorageImage, index);
    }

    void BindlessHeap::FreeStorageBuffer(uint32_t index, RhiBuffer fallback)
    {
        if (fallback)
        {
            BindGroupEntry e;
            e.buffer = fallback;
            (void) WriteEntry(BindlessKind::StorageBuffer, index, e);
        }
        Free(BindlessKind::StorageBuffer, index);
    }

    void BindlessHeap::FreeUniformBuffer(uint32_t index, RhiBuffer fallback)
    {
        if (fallback)
        {
            BindGroupEntry e;
            e.buffer = fallback;
            (void) WriteEntry(BindlessKind::UniformBuffer, index, e);
        }
        Free(BindlessKind::UniformBuffer, index);
    }

    void BindlessHeap::Tick()
    {
        const uint64_t frame  = device_.GetFrameIndex();
        const uint32_t window = device_.GetFramesInFlight();

        std::lock_guard lock(mutex_);
        std::erase_if(pending_,
                      [&](const Pending &p)
                      {
                          if (frame < p.freedOnFrame + window)
                              return false;
                          ReleaseIndex(p.kind, p.index);
                          return true;
                      });
    }

    void BindlessHeap::FlushAllPendingFrees()
    {
        std::lock_guard lock(mutex_);
        for (const Pending &p: pending_)
            ReleaseIndex(p.kind, p.index);
        pending_.clear();
    }

    uint32_t BindlessHeap::InUse(BindlessKind kind) const
    {
        std::lock_guard lock(mutex_);
        return inUse_[K(kind)];
    }

} // namespace Amaranth::RHI
