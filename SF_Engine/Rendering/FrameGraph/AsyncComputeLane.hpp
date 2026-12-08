#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include <volk.h>

#include <Core/ConstructorManagement.hpp>
#include <Rendering/RHI/Commands/CommandBuffer.hpp>

namespace SF::Engine
{
    /**
     * @brief The mechanics of one async-compute fork/join: a timeline semaphore, a ring of
     * compute-queue command buffers (one set per frame in flight), and the submission glue.
     * FrameGraph decides WHEN to fork/join and records the ownership-transfer barriers around
     * these calls; this class only does the queue plumbing.
     *
     *   Fork(gfx)   gfx: [..prior work..][release barriers]  --submit, signal F-->
     *               compute: begin, [acquire barriers] ... async passes record here ...
     *   Join(gfx)   compute: [release barriers] --submit, wait F, signal D-->
     *               gfx: new segment, first submission waits D; [acquire barriers] ...
     *
     * Everything between Fork and Join on the graphics queue runs concurrently with the compute
     * queue. Each frame must end with no fork open (FrameGraph::AsyncFinish guarantees it), so
     * frame N+1's first fork (which waits on F, signalled after ALL earlier graphics-queue work)
     * can never overlap frame N's compute: there is no cross-frame hazard to track.
     */
    class AsyncComputeLane : NoCopy
    {
    public:
        AsyncComputeLane();
        ~AsyncComputeLane();

        /// Selects this frame's command-buffer set. slotCount = frames in flight (swapchain images).
        void BeginFrame(size_t slot, size_t slotCount);

        /// Ends+submits gfx's current segment (signalling the fork value) and begins a compute
        /// command buffer, returned. Release barriers must already be recorded into gfx.
        CommandBuffer &Fork(CommandBuffer &gfx);

        /// Submits the compute buffer (waits the fork value, signals a done value) and gives gfx a
        /// new segment whose submission waits for it. Compute-side release barriers must already
        /// be recorded; gfx-side acquire barriers are recorded by the caller afterwards.
        void Join(CommandBuffer &gfx);

        [[nodiscard]] bool Active() const { return active_; }
        [[nodiscard]] CommandBuffer &Compute() const { return *current_; }

    private:
        VkSemaphore timeline_ = VK_NULL_HANDLE;
        uint64_t next_        = 1;
        uint64_t forkValue_   = 0;

        std::vector<std::vector<std::unique_ptr<CommandBuffer>>> ring_;
        size_t slot_            = 0;
        size_t usedThisFrame_   = 0;
        CommandBuffer *current_ = nullptr;
        bool active_            = false;
    };
} // namespace SF::Engine
