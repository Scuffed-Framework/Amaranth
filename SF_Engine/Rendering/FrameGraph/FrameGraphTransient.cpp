#include "FrameGraphTransient.hpp"

#include <algorithm>
#include <map>

#include <Engine/Log/Log.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RenderSystem.hpp>
#include "vk_mem_alloc.h"

namespace SF::Engine
{
    namespace
    {
        constexpr VkDeviceSize AlignUp(const VkDeviceSize value, const VkDeviceSize alignment)
        {
            return alignment ? (value + alignment - 1) / alignment * alignment : value;
        }

        VkImageViewType ViewTypeFor(const TransientImageRequest &r)
        {
            if (r.type == VK_IMAGE_TYPE_3D)
                return VK_IMAGE_VIEW_TYPE_3D;
            return r.arrayLayers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
        }
    } // namespace

    void TransientAllocator::Allocate(const std::span<const TransientImageRequest> requests)
    {
        Release();
        if (requests.empty())
            return;

        auto *rs                     = RenderSystem::Get();
        const VkDevice device        = *rs->GetLogicalDevice();
        const VmaAllocator allocator = *rs->GetAllocator();

        const size_t n = requests.size();
        images_.assign(n, TransientImage{});
        std::vector<VkMemoryRequirements> reqs(n);

        // 1. Create every image unbound, to learn its size/alignment/memory types.
        for (size_t i = 0; i < n; ++i)
        {
            const auto &r = requests[i];

            VkImageCreateInfo ci{};
            ci.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            ci.imageType     = r.type;
            ci.format        = r.format;
            ci.extent        = r.extent;
            ci.mipLevels     = r.mipLevels;
            ci.arrayLayers   = r.arrayLayers;
            ci.samples       = r.samples;
            ci.tiling        = VK_IMAGE_TILING_OPTIMAL;
            ci.usage         = r.usage;
            ci.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
            ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            RenderSystem::CheckVkResult(vkCreateImage(device, &ci, nullptr, &images_[i].image));

            vkGetImageMemoryRequirements(device, images_[i].image, &reqs[i]);

            images_[i].format = r.format;
            images_[i].aspect = Image::HasDepth(r.format) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
            unaliasedBytes_ += AlignUp(reqs[i].size, reqs[i].alignment);
        }

        // 2. Images that can't share a memory type can't share a heap: group by memoryTypeBits.
        std::map<uint32_t, std::vector<uint32_t>> groups;
        for (uint32_t i = 0; i < n; ++i)
            groups[reqs[i].memoryTypeBits].push_back(i);

        struct Placed
        {
            VkDeviceSize offset, size;
            uint32_t first, last;
        };

        for (auto &[typeBits, members]: groups)
        {
            // Earliest-starting first (so long-lived-from-the-start images claim low offsets),
            // biggest first among ties (classic decreasing-size packing heuristic).
            std::ranges::sort(members,
                              [&](const uint32_t a, const uint32_t b)
                              {
                                  if (requests[a].firstSlot != requests[b].firstSlot)
                                      return requests[a].firstSlot < requests[b].firstSlot;
                                  return reqs[a].size > reqs[b].size;
                              });

            std::vector<Placed> placed;
            std::vector<VkDeviceSize> offsets(n, 0);
            VkDeviceSize heapSize  = 0;
            VkDeviceSize heapAlign = 1;

            for (const uint32_t idx: members)
            {
                const auto &mr = reqs[idx];
                const auto &rq = requests[idx];
                heapAlign      = std::max(heapAlign, mr.alignment);

                // Only requests alive at the same time constrain where this one can go.
                std::vector<Placed> conflicts;
                for (const auto &p: placed)
                    if (rq.firstSlot <= p.last && p.first <= rq.lastSlot)
                        conflicts.push_back(p);
                std::ranges::sort(conflicts, {}, &Placed::offset);

                // First gap (by offset) that fits, else after the last conflict.
                VkDeviceSize offset = 0;
                for (const auto &c: conflicts)
                {
                    if (AlignUp(offset, mr.alignment) + mr.size <= c.offset)
                        break;
                    offset = std::max(offset, c.offset + c.size);
                }
                offset = AlignUp(offset, mr.alignment);

                offsets[idx] = offset;
                placed.push_back({offset, mr.size, rq.firstSlot, rq.lastSlot});
                heapSize = std::max(heapSize, offset + mr.size);
            }

            // 3. One dedicated allocation per group. VMA only hands out raw memory here
            //    (vmaAllocateMemory never binds); dedicated => info.offset == 0.
            VkMemoryRequirements heapReq{};
            heapReq.size           = AlignUp(heapSize, heapAlign);
            heapReq.alignment      = heapAlign;
            heapReq.memoryTypeBits = typeBits;

            VmaAllocationCreateInfo ac{};
            ac.flags         = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
            ac.usage         = VMA_MEMORY_USAGE_AUTO;
            ac.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;

            VmaAllocation allocation = VK_NULL_HANDLE;
            VmaAllocationInfo info{};
            RenderSystem::CheckVkResult(vmaAllocateMemory(allocator, &heapReq, &ac, &allocation, &info));
            heaps_.push_back(Heap{allocation});
            aliasedBytes_ += heapReq.size;

            // 4. Bind + view.
            for (const uint32_t idx: members)
            {
                auto &img = images_[idx];
                RenderSystem::CheckVkResult(
                        vkBindImageMemory(device, img.image, info.deviceMemory, info.offset + offsets[idx]));

                VkImageViewCreateInfo vi{};
                vi.sType                           = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
                vi.image                           = img.image;
                vi.viewType                        = ViewTypeFor(requests[idx]);
                vi.format                          = requests[idx].format;
                vi.subresourceRange.aspectMask     = img.aspect;
                vi.subresourceRange.baseMipLevel   = 0;
                vi.subresourceRange.levelCount     = requests[idx].mipLevels;
                vi.subresourceRange.baseArrayLayer = 0;
                vi.subresourceRange.layerCount     = requests[idx].arrayLayers;
                RenderSystem::CheckVkResult(vkCreateImageView(device, &vi, nullptr, &img.view));
            }
        }

        Log::Info("FrameGraph transients: {} images, {:.2f} MiB reserved ({:.2f} MiB without aliasing)", n,
                  static_cast<double>(aliasedBytes_) / (1024.0 * 1024.0),
                  static_cast<double>(unaliasedBytes_) / (1024.0 * 1024.0));
    }

    void TransientAllocator::Release()
    {
        // At shutdown the render system (and device) may already be gone; nothing to free against.
        if (auto *rs = RenderSystem::Get(); rs && (!images_.empty() || !heaps_.empty()))
        {
            const VkDevice device        = *rs->GetLogicalDevice();
            const VmaAllocator allocator = *rs->GetAllocator();

            for (auto &img: images_)
            {
                if (img.view != VK_NULL_HANDLE)
                    vkDestroyImageView(device, img.view, nullptr);
                if (img.image != VK_NULL_HANDLE)
                    vkDestroyImage(device, img.image, nullptr);
            }
            for (auto &heap: heaps_)
                vmaFreeMemory(allocator, static_cast<VmaAllocation>(heap.allocation));
        }

        images_.clear();
        heaps_.clear();
        aliasedBytes_   = 0;
        unaliasedBytes_ = 0;
    }
} // namespace SF::Engine
