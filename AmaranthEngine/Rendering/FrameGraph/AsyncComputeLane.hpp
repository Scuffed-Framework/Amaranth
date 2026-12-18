// REMOVED: the Vulkan-era async compute lane (VkCommandPool + binary semaphores) is gone. Async compute on the RHI
// (compute-queue CommandList, timeline FenceWait/FenceSignal, ImageBarrier queue ownership transfer) is not
// ported yet; PassBuilder::AsyncCompute() currently runs the pass inline. Intentionally empty; can be deleted
// or reused for the new lane.
#pragma once
