#include "Buffer.hpp"
#include <memory>
#include <stdexcept>
#include <string>

#include <Engine/Log/Log.hpp>

namespace SF::Engine
{
    Buffer::Buffer(uint64_t size, RHI::BufferUsageFlags usage, RHI::MemoryUsage memory,
                   std::span<const std::byte> data) : size_(size), memory_(memory)
    {
        RHI::BufferDesc desc;
        desc.size               = size;
        desc.usage              = usage;
        desc.memory             = memory;
        desc.persistentlyMapped = true;

        auto created = RHI::MainDevice().CreateBuffer(desc, data);
        if (!created)
            throw std::runtime_error(std::string("Buffer creation failed: ") + RHI::ToString(created.error()));

        buffer_ = *created;
        mapped_ = RHI::MainDevice().GetMappedPointer(buffer_);
    }

    Buffer::~Buffer() { Release(); }

    void Buffer::Release()
    {
        // The device may already be gone during static destruction at shutdown; the renderer clears the main
        // device pointer before it destroys the device, so this is safe in that case.
        if (buffer_ && RHI::HasMainDevice())
            RHI::MainDevice().Destroy(buffer_);
        buffer_ = {};
        mapped_ = nullptr;
        size_   = 0;
    }

    Buffer::Buffer(Buffer &&other) noexcept :
        size_(other.size_), buffer_(other.buffer_), mapped_(other.mapped_), memory_(other.memory_)
    {
        other.size_   = 0;
        other.buffer_ = {};
        other.mapped_ = nullptr;
    }

    Buffer &Buffer::operator=(Buffer &&other) noexcept
    {
        if (this != &other)
        {
            Release();
            size_   = other.size_;
            buffer_ = other.buffer_;
            mapped_ = other.mapped_;
            memory_ = other.memory_;

            other.size_   = 0;
            other.buffer_ = {};
            other.mapped_ = nullptr;
        }
        return *this;
    }

    void Buffer::MapMemory(void **data) const
    {
        if (!mapped_)
            Log::Error("Buffer::MapMemory: this buffer is device-local; use Buffer::Upload()");
        *data = mapped_;
    }

    void Buffer::FlushMemory(uint64_t offset, uint64_t size) const
    {
        if (mapped_)
            RHI::MainDevice().FlushMappedRange(buffer_, offset, size);
    }

    void Buffer::InvalidateMemory(uint64_t offset, uint64_t size) const
    {
        if (mapped_)
            RHI::MainDevice().InvalidateMappedRange(buffer_, offset, size);
    }

    void Buffer::Upload(std::span<const std::byte> data, uint64_t offset)
    {
        if (data.empty())
            return;
        if (offset + data.size() > size_)
        {
            Log::Error("Buffer::Upload: {} bytes at offset {} exceed buffer size {}", data.size(), offset, size_);
            return;
        }
        if (const RHI::Result r = RHI::MainDevice().UploadBuffer(buffer_, offset, data); RHI::Failed(r))
            Log::Error("Buffer::Upload failed: {}", RHI::ToString(r));
    }

    uint64_t Buffer::GetDeviceAddress() const { return RHI::MainDevice().GetBufferDeviceAddress(buffer_); }

    void Buffer::Barrier(RHI::CommandList &cmd, const Buffer &buffer, RHI::ResourceState before,
                         RHI::ResourceState after, uint64_t offset, uint64_t size)
    {
        RHI::BufferBarrier b;
        b.buffer = buffer.buffer_;
        b.before = before;
        b.after  = after;
        b.offset = offset;
        b.size   = size;
        cmd.Barrier({}, std::span<const RHI::BufferBarrier>(&b, 1));
    }
} // namespace SF::Engine
