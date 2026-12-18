#include "InstanceBuffer.hpp"

#include <cstring>

#include <Engine/Log/Log.hpp>

namespace SF::Engine
{
    InstanceBuffer::InstanceBuffer(uint64_t size) :
        Buffer(size, RHI::BufferUsageFlags::Vertex, RHI::MemoryUsage::Dynamic)
    {
    }

    void InstanceBuffer::Update(std::span<const std::byte> newData, uint64_t offset)
    {
        if (newData.empty())
            return;

        if (!mapped_) // not host-visible on this device: staged copy
        {
            Upload(newData, offset);
            return;
        }

        if (offset + newData.size() > size_)
        {
            Log::Error("InstanceBuffer::Update: {} bytes at offset {} exceed buffer size {}", newData.size(), offset,
                       size_);
            return;
        }

        std::memcpy(mapped_ + offset, newData.data(), newData.size());
        FlushMemory(offset, newData.size());
    }
} // namespace SF::Engine
