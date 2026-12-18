// Immediate (blocking) command execution and sampler interop for VulkanDevice.
#include "VulkanDevice.hpp"

#include <limits>
#include <type_traits>

#include <Engine/Log/Log.hpp>

#include "VulkanConvert.hpp"

namespace Amaranth::RHI::Vulkan
{
    namespace
    {
        constexpr size_t QI(QueueType q) { return static_cast<size_t>(q); }
    } // namespace

    Result VulkanDevice::ExecuteImmediate(QueueType queue, const std::function<void(CommandList &)> &record)
    {
        QueueState &q = queues_[QI(queue)];

        VkCommandPool pool = VK_NULL_HANDLE;
        VkFence fence      = VK_NULL_HANDLE;
        auto cleanup       = [&]
        {
            if (fence)
                vkDestroyFence(device_, fence, nullptr);
            if (pool)
                vkDestroyCommandPool(device_, pool, nullptr); // also frees the command buffer
        };

        VkCommandPoolCreateInfo pi = {};
        pi.sType                   = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pi.flags                   = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pi.queueFamilyIndex        = q.family;
        if (const VkResult vr = vkCreateCommandPool(device_, &pi, nullptr, &pool); vr != VK_SUCCESS)
            return FromVkResult(vr);

        VkCommandBufferAllocateInfo ai = {};
        ai.sType                       = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        ai.commandPool                 = pool;
        ai.level                       = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount          = 1;
        VkCommandBuffer cmd            = VK_NULL_HANDLE;
        if (const VkResult vr = vkAllocateCommandBuffers(device_, &ai, &cmd); vr != VK_SUCCESS)
        {
            cleanup();
            return FromVkResult(vr);
        }

        // The same VulkanCommandList the per-frame path uses, so recorded code is identical in both worlds.
        VulkanCommandList list(*this, cmd, queue);
        if (const Result r = list.Begin(); Failed(r))
        {
            cleanup();
            return r;
        }
        record(list);
        if (const Result r = list.End(); Failed(r))
        {
            cleanup();
            return r;
        }

        VkFenceCreateInfo fi = {};
        fi.sType             = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        if (const VkResult vr = vkCreateFence(device_, &fi, nullptr, &fence); vr != VK_SUCCESS)
        {
            cleanup();
            return FromVkResult(vr);
        }

        VkCommandBufferSubmitInfo cbi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO, nullptr, cmd, 0};
        VkSubmitInfo2 si              = {};
        si.sType                      = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        si.commandBufferInfoCount     = 1;
        si.pCommandBufferInfos        = &cbi;

        VkResult vr;
        {
            std::lock_guard lock(*q.mutex);
            vr = vkQueueSubmit2(q.queue, 1, &si, fence);
        }
        if (vr == VK_SUCCESS)
            vr = vkWaitForFences(device_, 1, &fence, VK_TRUE, std::numeric_limits<uint64_t>::max());

        cleanup();
        return FromVkResult(vr);
    }

    uint64_t VulkanDevice::GetNativeSampler(RhiSampler sampler) const
    {
        auto *s = samplers_.Get(sampler);
        if (!s)
            return 0;

        return reinterpret_cast<uint64_t>(s->sampler);
    }
} // namespace Amaranth::RHI::Vulkan
