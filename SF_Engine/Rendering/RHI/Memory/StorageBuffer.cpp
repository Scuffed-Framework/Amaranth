#include "StorageBuffer.hpp"

#include <cstring>

#include <Engine/Log/Log.hpp>

namespace SF::Engine
{
    StorageBuffer::StorageBuffer(uint64_t size, std::span<const std::byte> data) :
        Buffer(size, RHI::BufferUsageFlags::Storage | RHI::BufferUsageFlags::TransferDst, RHI::MemoryUsage::Dynamic,
               data)
    {
    }

    void StorageBuffer::Update(std::span<const std::byte> newData, uint64_t offset)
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
            Log::Error("StorageBuffer::Update: {} bytes at offset {} exceed buffer size {}", newData.size(), offset,
                       size_);
            return;
        }

        std::memcpy(mapped_ + offset, newData.data(), newData.size());
        FlushMemory(offset, newData.size());
    }

    RHI::BindGroupEntry StorageBuffer::GetBindEntry(uint32_t binding, uint64_t offset, uint64_t range,
                                                    RHI::DescriptorType type) const
    {
        RHI::BindGroupEntry e;
        e.binding = binding;
        e.type    = type;
        e.buffer  = buffer_;
        e.offset  = offset;
        e.range   = range;
        return e;
    }
} // namespace SF::Engine
