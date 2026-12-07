#include "CommandBuffer.hpp"

#include <Rendering/RenderSystem.hpp>

#include <Rendering/RHI/Adapter/LogicalDevice.hpp>

namespace SF::Engine
{
    CommandBuffer::CommandBuffer(bool begin, VkQueueFlagBits queueType, VkCommandBufferLevel bufferLevel) :
        commandPool(RenderSystem::Get()->GetCommandPool()), queueType(queueType), level(bufferLevel)
    {
        commandBuffer = AllocateSegment();
        segments.push_back(commandBuffer);

        if (begin)
            Begin();
    }

    CommandBuffer::CommandBuffer(AsyncComputeTag, bool begin) :
        commandPool(RenderSystem::Get()->GetComputeCommandPool()), queueType(VK_QUEUE_COMPUTE_BIT), asyncCompute(true)
    {
        commandBuffer = AllocateSegment();
        segments.push_back(commandBuffer);

        if (begin)
            Begin();
    }

    VkCommandBuffer CommandBuffer::AllocateSegment() const
    {
        auto logicalDevice = RenderSystem::Get()->GetLogicalDevice()->GetLogicalDevice();

        VkCommandBufferAllocateInfo commandBufferAllocateInfo = {};
        commandBufferAllocateInfo.sType                       = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        commandBufferAllocateInfo.commandPool                 = *commandPool;
        commandBufferAllocateInfo.level                       = level;
        commandBufferAllocateInfo.commandBufferCount          = 1;

        VkCommandBuffer buffer = VK_NULL_HANDLE;
        RenderSystem::CheckVkResult(vkAllocateCommandBuffers(logicalDevice, &commandBufferAllocateInfo, &buffer));
        return buffer;
    }

    CommandBuffer::~CommandBuffer() { Free(); }

    void CommandBuffer::Free() noexcept
    {
        if (segments.empty() || !commandPool)
            return;

        auto *rs = RenderSystem::Get();
        if (!rs)
            return;

        vkFreeCommandBuffers(*rs->GetLogicalDevice(), commandPool->GetCommandPool(),
                             static_cast<uint32_t>(segments.size()), segments.data());
        segments.clear();
        commandBuffer = VK_NULL_HANDLE;
    }

    CommandBuffer::CommandBuffer(CommandBuffer &&other) noexcept :
        commandPool(std::move(other.commandPool)), queueType(other.queueType), level(other.level),
        commandBuffer(other.commandBuffer), running(other.running), asyncCompute(other.asyncCompute),
        segments(std::move(other.segments)), segmentIndex(other.segmentIndex), lastUsage(other.lastUsage),
        pendingWaits(std::move(other.pendingWaits))
    {
        other.segments.clear();
        other.commandBuffer = VK_NULL_HANDLE;
        other.running       = false;
    }

    CommandBuffer &CommandBuffer::operator=(CommandBuffer &&other) noexcept
    {
        if (this == &other)
            return *this;

        Free();
        commandPool   = std::move(other.commandPool);
        queueType     = other.queueType;
        level         = other.level;
        commandBuffer = other.commandBuffer;
        running       = other.running;
        asyncCompute  = other.asyncCompute;
        segments      = std::move(other.segments);
        segmentIndex  = other.segmentIndex;
        lastUsage     = other.lastUsage;
        pendingWaits  = std::move(other.pendingWaits);

        other.segments.clear();
        other.commandBuffer = VK_NULL_HANDLE;
        other.running       = false;
        return *this;
    }

    void CommandBuffer::BeginRaw(const VkCommandBufferUsageFlags usage)
    {
        VkCommandBufferBeginInfo beginInfo = {};
        beginInfo.sType                    = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags                    = usage;
        RenderSystem::CheckVkResult(vkBeginCommandBuffer(commandBuffer, &beginInfo));
        running = true;
    }

    void CommandBuffer::Begin(VkCommandBufferUsageFlags usage)
    {
        if (running)
            return;

        // A new recording always starts on the first segment; later segments only exist
        // mid-frame (SplitSubmit) and are recycled by the next Begin().
        segmentIndex  = 0;
        commandBuffer = segments[0];
        lastUsage     = usage;
        pendingWaits.clear();
        BeginRaw(usage);
    }

    void CommandBuffer::End()
    {
        if (!running)
            return;

        RenderSystem::CheckVkResult(vkEndCommandBuffer(commandBuffer));
        running = false;
    }

    void CommandBuffer::SubmitIdle()
    {
        auto logicalDevice = RenderSystem::Get()->GetLogicalDevice();
        auto queueSelected = GetQueue();

        if (running)
            End();

        VkSubmitInfo submitInfo       = {};
        submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers    = &commandBuffer;

        VkFenceCreateInfo fenceCreateInfo = {};
        fenceCreateInfo.sType             = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;

        VkFence fence;
        RenderSystem::CheckVkResult(vkCreateFence(*logicalDevice, &fenceCreateInfo, nullptr, &fence));

        RenderSystem::CheckVkResult(vkResetFences(*logicalDevice, 1, &fence));

        RenderSystem::CheckVkResult(vkQueueSubmit(queueSelected, 1, &submitInfo, fence));

        RenderSystem::CheckVkResult(
                vkWaitForFences(*logicalDevice, 1, &fence, VK_TRUE, std::numeric_limits<uint64_t>::max()));

        vkDestroyFence(*logicalDevice, fence, nullptr);
    }

    void CommandBuffer::Submit(const VkSemaphore &waitSemaphore, const VkSemaphore &signalSemaphore, VkFence fence)
    {
        auto logicalDevice = RenderSystem::Get()->GetLogicalDevice();
        auto queueSelected = GetQueue();

        if (running)
            End();

        VkSubmitInfo submitInfo       = {};
        submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers    = &commandBuffer;

        if (waitSemaphore != VK_NULL_HANDLE)
        {
            // Pipeline stages used to wait at for graphics queue submissions.
            static VkPipelineStageFlags submitPipelineStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

            submitInfo.pWaitDstStageMask  = &submitPipelineStages;
            submitInfo.waitSemaphoreCount = 1;
            submitInfo.pWaitSemaphores    = &waitSemaphore;
        }

        if (signalSemaphore != VK_NULL_HANDLE)
        {
            submitInfo.signalSemaphoreCount = 1;
            submitInfo.pSignalSemaphores    = &signalSemaphore;
        }

        if (fence != VK_NULL_HANDLE)
            RenderSystem::CheckVkResult(vkResetFences(*logicalDevice, 1, &fence));

        RenderSystem::CheckVkResult(vkQueueSubmit(queueSelected, 1, &submitInfo, fence));
    }

    void CommandBuffer::SubmitCurrent(const std::span<const SemaphoreOp> waits,
                                      const std::span<const SemaphoreOp> signals, VkFence fence)
    {
        auto logicalDevice = RenderSystem::Get()->GetLogicalDevice();

        if (running)
            End();

        const auto toInfo = [](const SemaphoreOp &op)
        {
            VkSemaphoreSubmitInfo i{};
            i.sType       = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
            i.semaphore   = op.semaphore;
            i.value       = op.value;
            i.stageMask   = op.stage;
            i.deviceIndex = 0;
            return i;
        };

        std::vector<VkSemaphoreSubmitInfo> waitInfos;
        waitInfos.reserve(pendingWaits.size() + waits.size());
        for (const auto &w: pendingWaits)
            waitInfos.push_back(toInfo(w));
        for (const auto &w: waits)
            waitInfos.push_back(toInfo(w));
        pendingWaits.clear();

        std::vector<VkSemaphoreSubmitInfo> signalInfos;
        signalInfos.reserve(signals.size());
        for (const auto &s: signals)
            signalInfos.push_back(toInfo(s));

        VkCommandBufferSubmitInfo cbInfo{};
        cbInfo.sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        cbInfo.commandBuffer = commandBuffer;

        VkSubmitInfo2 submit{};
        submit.sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
        submit.waitSemaphoreInfoCount   = static_cast<uint32_t>(waitInfos.size());
        submit.pWaitSemaphoreInfos      = waitInfos.data();
        submit.commandBufferInfoCount   = 1;
        submit.pCommandBufferInfos      = &cbInfo;
        submit.signalSemaphoreInfoCount = static_cast<uint32_t>(signalInfos.size());
        submit.pSignalSemaphoreInfos    = signalInfos.data();

        if (fence != VK_NULL_HANDLE)
            RenderSystem::CheckVkResult(vkResetFences(*logicalDevice, 1, &fence));

        RenderSystem::CheckVkResult(vkQueueSubmit2(GetQueue(), 1, &submit, fence));
    }

    void CommandBuffer::SplitSubmit(const std::span<const SemaphoreOp> signals)
    {
        if (!running)
            return;

        SubmitCurrent({}, signals, VK_NULL_HANDLE);

        // Carry on recording into the next segment (allocated once, recycled every frame).
        ++segmentIndex;
        if (segmentIndex >= segments.size())
            segments.push_back(AllocateSegment());
        commandBuffer = segments[segmentIndex];
        BeginRaw(lastUsage);
    }

    void CommandBuffer::SubmitOps(const std::span<const SemaphoreOp> waits, const std::span<const SemaphoreOp> signals,
                                  VkFence fence)
    {
        SubmitCurrent(waits, signals, fence);
    }

    VkQueue CommandBuffer::GetQueue() const
    {
        auto logicalDevice = RenderSystem::Get()->GetLogicalDevice();

        if (asyncCompute)
            return logicalDevice->GetComputeQueue();

        switch (queueType)
        {
            case VK_QUEUE_GRAPHICS_BIT:
                return logicalDevice->GetGraphicsQueue();
            case VK_QUEUE_COMPUTE_BIT:
                // Plain (non-async) compute command buffers come from the graphics-family pool;
                // submitting those to the dedicated compute queue (a different family) causes
                // VUID-vkQueueSubmit-pCommandBuffers-00074, so they run on the graphics queue.
                // Use CommandBuffer(AsyncComputeTag) for real async compute.
                return logicalDevice->GetGraphicsQueue();
            default:
                return nullptr;
        }
    }
} // namespace SF::Engine
