#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <volk.h>

#include <Core/ConstructorManagement.hpp>

namespace SF::Engine
{
    /**
     * @brief One transient image the graph wants backed by memory for part of the frame.
     *
     * Lifetimes are expressed in abstract "slots" (FrameGraph uses the render-stage index,
     * which is the finest granularity at which the engine's execution order is guaranteed:
     * every PreRender of stage s runs before its render scope, which runs before any PreRender
     * of stage s+1). Two requests may share memory iff their [firstSlot, lastSlot] ranges do not
     * overlap. If the graph ever owns pass execution, slots become per-pass indices and nothing
     * in here changes.
     */
    struct TransientImageRequest
    {
        VkFormat format               = VK_FORMAT_UNDEFINED;
        VkExtent3D extent             = {1, 1, 1};
        uint32_t mipLevels            = 1;
        uint32_t arrayLayers          = 1;
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        VkImageUsageFlags usage       = 0;
        VkImageType type              = VK_IMAGE_TYPE_2D;
        uint32_t firstSlot            = 0;
        uint32_t lastSlot             = 0;
        std::string debugName;
    };

    struct TransientImage
    {
        VkImage image             = VK_NULL_HANDLE;
        VkImageView view          = VK_NULL_HANDLE;
        VkFormat format           = VK_FORMAT_UNDEFINED;
        VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    };

    /**
     * @brief Creates images for a set of TransientImageRequests and places them in shared memory
     * heaps so requests with disjoint lifetimes alias.
     *
     * Placement is greedy first-fit by offset against every already-placed request whose
     * lifetime overlaps (sorted by first use, then size descending). Requests are grouped by
     * VkMemoryRequirements::memoryTypeBits, one VMA dedicated allocation per group (VMA's
     * vmaAllocateMemory + vkBindImageMemory at an offset: works on any VMA version, unlike
     * vmaCreateAliasingImage2 which needs 3.1).
     *
     * Aliased images are UNDEFINED at the start of their lifetime: the graph's barrier plan always
     * transitions a transient from UNDEFINED at first use each frame.
     */
    class TransientAllocator : NoCopy
    {
    public:
        TransientAllocator() = default;
        ~TransientAllocator() { Release(); }

        /// Releases whatever was allocated before (caller must have waited for the GPU).
        void Allocate(std::span<const TransientImageRequest> requests);
        void Release();

        [[nodiscard]] const TransientImage &Get(size_t requestIndex) const { return images_[requestIndex]; }
        [[nodiscard]] size_t Count() const { return images_.size(); }

        /// Bytes actually reserved, and what the same images would cost without aliasing.
        [[nodiscard]] VkDeviceSize AliasedBytes() const { return aliasedBytes_; }
        [[nodiscard]] VkDeviceSize UnaliasedBytes() const { return unaliasedBytes_; }

    private:
        // VmaAllocation is an opaque pointer; stored type-erased so this header doesn't pull in VMA.
        struct Heap
        {
            void *allocation = nullptr;
        };

        std::vector<TransientImage> images_;
        std::vector<Heap> heaps_;
        VkDeviceSize aliasedBytes_   = 0;
        VkDeviceSize unaliasedBytes_ = 0;
    };
} // namespace SF::Engine
