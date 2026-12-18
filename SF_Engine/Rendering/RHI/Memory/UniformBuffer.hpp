#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "Buffer.hpp"

namespace SF::Engine
{
    /**
     * @brief CPU-rewritable uniform buffer (RHI::MemoryUsage::Dynamic, persistently mapped).
     *
     * Binds through RHI bind groups: GetBindEntry() produces the RHI::BindGroupEntry for a binding slot, which the
     * caller feeds to Device::CreateBindGroup / UpdateBindGroup. No Vulkan types.
     */
    class UniformBuffer : public Buffer
    {
    public:
        explicit UniformBuffer(uint64_t size, std::span<const std::byte> data = {});

        template<TriviallyCopiable T>
        void Update(const T &object)
        {
            Update(std::as_bytes(std::span{&object, 1}));
        }

        template<TriviallyCopiable T>
        void Update(std::span<const T> newData)
        {
            Update(std::as_bytes(newData));
        }

        /// memcpy + flush of the written range. `offset + newData.size()` must fit in the buffer.
        void Update(std::span<const std::byte> newData, uint64_t offset = 0);

        /// Bind group entry for this buffer. `range` of ~0 binds from `offset` to the end of the buffer.
        /// Pass UniformBufferDynamic for dynamic-offset bindings.
        [[nodiscard]] RHI::BindGroupEntry
        GetBindEntry(uint32_t binding, uint64_t offset = 0, uint64_t range = ~0ull,
                     RHI::DescriptorType type = RHI::DescriptorType::UniformBuffer) const;
    };
} // namespace SF::Engine
