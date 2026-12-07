#pragma once

#include <optional>
#include <thread>
#ifndef VK_NO_PROTOTYPES
    #define VK_NO_PROTOTYPES
#endif

#include <Core/Export.hpp>
#include <volk.h>

namespace SF::Engine
{
    /**
     * @brief Class that represents a command pool.
     */
    class CommandPool
    {
    public:
        /// @param queueFamily Family the pool allocates for; defaults to the graphics family.
        explicit CommandPool(const std::thread::id &threadId     = std::this_thread::get_id(),
                             std::optional<uint32_t> queueFamily = std::nullopt);

        ~CommandPool();

        operator const VkCommandPool &() const { return commandPool; }

        const VkCommandPool &GetCommandPool() const { return commandPool; }
        const std::thread::id &GetThreadId() const { return threadId; }
        [[nodiscard]] uint32_t GetQueueFamily() const { return queueFamily; }

    private:
        VkCommandPool commandPool = VK_NULL_HANDLE;
        std::thread::id threadId;
        uint32_t queueFamily = 0;
    };
} // namespace SF::Engine
