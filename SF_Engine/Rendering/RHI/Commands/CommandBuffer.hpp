#pragma once
#include <Core/ConstructorManagement.hpp>

#ifndef VK_NO_PROTOTYPES
    #define VK_NO_PROTOTYPES
#endif

#include "CommandPool.hpp"

#include <memory>
#include <span>
#include <vector>
#include <vulkan/vulkan.h>
#ifdef None
    #undef None
#endif
#ifdef Bool
    #undef Bool
#endif
#ifdef Status
    #undef Status
#endif
#ifdef True
    #undef True
#endif
#ifdef False
    #undef False
#endif
namespace SF::Engine
{
    /// One semaphore wait/signal of a vkQueueSubmit2. `value` is ignored for binary semaphores.
    struct SemaphoreOp
    {
        VkSemaphore semaphore       = VK_NULL_HANDLE;
        uint64_t value              = 0;
        VkPipelineStageFlags2 stage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    };

    /// Selects the async-compute constructor: command buffer from the compute-family pool,
    /// submitted to the dedicated compute queue (see FrameGraph async compute).
    struct AsyncComputeTag
    {
    };

    /**
     * @brief Class that represents a command buffer.
     *
     * A CommandBuffer object can span several VkCommandBuffers ("segments") within one frame:
     * SplitSubmit() ends and submits the current segment and carries on recording into a fresh
     * one, so the object's identity (what every pass holds a reference to) stays stable while
     * the work it records is cut into separate queue submissions. FrameGraph async compute uses
     * this to insert cross-queue semaphore waits/signals mid-frame.
     */
    class CommandBuffer : NoCopy
    {
    public:
        /**
         * Creates a new command buffer.
         * @param begin If recording will start right away, if true {@link CommandBuffer#Begin} is
         * called.
         * @param queueType The queue to run this command buffer on.
         * @param bufferLevel The buffer level.
         */
        CommandBuffer(bool begin = true, VkQueueFlagBits queueType = VK_QUEUE_GRAPHICS_BIT,
                      VkCommandBufferLevel bufferLevel = VK_COMMAND_BUFFER_LEVEL_PRIMARY);

        /// Async compute command buffer (compute-family pool, compute queue).
        explicit CommandBuffer(AsyncComputeTag, bool begin = false);

        ~CommandBuffer() override;

        // Owns VkCommandBuffer handles: copying would free them twice. Moving transfers them.
        CommandBuffer(CommandBuffer &&other) noexcept;
        CommandBuffer &operator=(CommandBuffer &&other) noexcept;

        /**
         * Begins the recording state for this command buffer.
         * @param usage How this command buffer will be used.
         */
        void Begin(VkCommandBufferUsageFlags usage = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);

        /**
         * Ends the recording state for this command buffer.
         */
        void End();

        /**
         * Submits the command buffer to the queue and will hold the current thread idle until it
         * has finished.
         */
        void SubmitIdle();

        /**
         * Submits the command buffer.
         * @param waitSemaphore A optional semaphore that will waited upon before the command buffer
         * is executed.
         * @param signalSemaphore A optional that is signaled once the command buffer has been
         * executed.
         * @param fence A optional fence that is signaled once the command buffer has completed.
         */
        void Submit(const VkSemaphore &waitSemaphore   = VK_NULL_HANDLE,
                    const VkSemaphore &signalSemaphore = VK_NULL_HANDLE, VkFence fence = VK_NULL_HANDLE);

        // ---- Segmented / cross-queue submission (vkQueueSubmit2) -------------------------------

        /// Queues a wait that the NEXT submission of this object (SplitSubmit/SubmitOps) will carry.
        void AddPendingWait(const SemaphoreOp &wait) { pendingWaits.push_back(wait); }

        /// Ends + submits the current segment (with pending waits, plus `signals`), then keeps
        /// recording into a new segment. Must be recording.
        void SplitSubmit(std::span<const SemaphoreOp> signals);

        /// Final (or only) submission of the current segment: pending waits + `waits`, `signals`, fence.
        void SubmitOps(std::span<const SemaphoreOp> waits, std::span<const SemaphoreOp> signals,
                       VkFence fence = VK_NULL_HANDLE);

        operator const VkCommandBuffer &() const { return commandBuffer; }

        [[nodiscard]] const VkCommandBuffer &GetCommandBuffer() const { return commandBuffer; }
        [[nodiscard]] bool IsRunning() const { return running; }
        [[nodiscard]] bool IsAsyncCompute() const { return asyncCompute; }

    private:
        void Free() noexcept;

        [[nodiscard]] VkQueue GetQueue() const;
        [[nodiscard]] VkCommandBuffer AllocateSegment() const;
        void BeginRaw(VkCommandBufferUsageFlags usage);
        void SubmitCurrent(std::span<const SemaphoreOp> waits, std::span<const SemaphoreOp> signals, VkFence fence);

        std::shared_ptr<CommandPool> commandPool;

        VkQueueFlagBits queueType;
        VkCommandBufferLevel level    = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        VkCommandBuffer commandBuffer = VK_NULL_HANDLE; // the active segment
        bool running                  = false;
        bool asyncCompute             = false;

        std::vector<VkCommandBuffer> segments; // [0] is the primary buffer; more appear on SplitSubmit
        size_t segmentIndex                 = 0;
        VkCommandBufferUsageFlags lastUsage = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        std::vector<SemaphoreOp> pendingWaits;
    };
} // namespace SF::Engine
