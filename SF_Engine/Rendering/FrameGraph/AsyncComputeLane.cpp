#include "AsyncComputeLane.hpp"

#include <algorithm>

#include <Rendering/RenderSystem.hpp>

namespace SF::Engine
{
    AsyncComputeLane::AsyncComputeLane()
    {
        VkSemaphoreTypeCreateInfo typeInfo{};
        typeInfo.sType         = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
        typeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        typeInfo.initialValue  = 0;

        VkSemaphoreCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        ci.pNext = &typeInfo;

        RenderSystem::CheckVkResult(
                vkCreateSemaphore(*RenderSystem::Get()->GetLogicalDevice(), &ci, nullptr, &timeline_));
    }

    AsyncComputeLane::~AsyncComputeLane()
    {
        ring_.clear(); // CommandBuffers free themselves (they need the device alive)
        if (auto *rs = RenderSystem::Get(); rs && timeline_ != VK_NULL_HANDLE)
            vkDestroySemaphore(*rs->GetLogicalDevice(), timeline_, nullptr);
    }

    void AsyncComputeLane::BeginFrame(const size_t slot, const size_t slotCount)
    {
        if (ring_.size() != slotCount)
            ring_.resize(slotCount); // swapchain recreation already idled the device
        slot_          = slot % std::max<size_t>(1, slotCount);
        usedThisFrame_ = 0;
        current_       = nullptr;
        active_        = false;
    }

    CommandBuffer &AsyncComputeLane::Fork(CommandBuffer &gfx)
    {
        forkValue_ = next_++;
        const SemaphoreOp signal{timeline_, forkValue_, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
        gfx.SplitSubmit({&signal, 1});

        auto &set = ring_[slot_];
        if (usedThisFrame_ >= set.size())
            set.push_back(std::make_unique<CommandBuffer>(AsyncComputeTag{}, false));

        current_ = set[usedThisFrame_++].get();
        current_->Begin(VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
        active_ = true;
        return *current_;
    }

    void AsyncComputeLane::Join(CommandBuffer &gfx)
    {
        const uint64_t done = next_++;
        const SemaphoreOp wait{timeline_, forkValue_, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
        const SemaphoreOp signal{timeline_, done, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT};
        current_->SubmitOps({&wait, 1}, {&signal, 1});

        // Close gfx's segment (it ran concurrently with the compute work) and gate the next one.
        gfx.SplitSubmit({});
        gfx.AddPendingWait(signal);

        active_  = false;
        current_ = nullptr;
    }
} // namespace SF::Engine
