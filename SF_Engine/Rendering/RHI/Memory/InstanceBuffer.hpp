#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "Buffer.hpp"

namespace SF::Engine
{
    class InstanceBuffer : public Buffer
    {
    public:
        explicit InstanceBuffer(uint64_t size);

        template<TriviallyCopiable T>
        void Update(std::span<const T> newData)
        {
            Update(std::as_bytes(newData));
        }

        /// memcpy + flush of the written range. `offset + newData.size()` must fit in the buffer.
        void Update(std::span<const std::byte> newData, uint64_t offset = 0);
    };
} // namespace SF::Engine
