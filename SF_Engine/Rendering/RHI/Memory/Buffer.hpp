#pragma once
#include <Core/ConstructorManagement.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>

#include <Rendering/RHI/Device.hpp>

namespace SF::Engine
{
    template<typename T>
    concept TriviallyCopiable = std::is_trivially_copyable_v<T>;

    template<typename T>
    concept StandardLayout = std::is_standard_layout_v<T>;

    /**
     * @brief A GPU buffer, expressed in RHI terms. Owns an RHI handle (destroyed via the device's deferred-destruction
     * queue).
     *
     * Memory kinds (RHI::MemoryUsage):
     *   DeviceLocal  GPU only. Upload with Upload() / the initial `data` argument (staged).
     *   Upload       host-visible, write-combined, persistently mapped (staging, per-frame uploads).
     *   Dynamic      host-visible and GPU-fast where the platform allows it (uniform/storage/instance data
     *                rewritten from the CPU every frame). Persistently mapped.
     *   Readback     host-visible, cached; for GPU -> CPU reads. Persistently mapped.
     * Host-visible buffers stay mapped for their whole life: MapMemory() just returns the pointer and UnmapMemory()
     * is a no-op.
     */
    class Buffer
    {
    public:
        enum class Status
        {
            Reset,
            Changed,
            Normal,
            OverFlow
        };

        /**
         * @param size Size in bytes.
         * @param usage Usage flags (TransferDst is added automatically for DeviceLocal buffers).
         * @param memory Memory kind, see the class comment.
         * @param data Optional initial contents (at most `size` bytes).
         * @throws std::runtime_error if the device cannot create the buffer.
         */
        Buffer(uint64_t size, RHI::BufferUsageFlags usage, RHI::MemoryUsage memory = RHI::MemoryUsage::DeviceLocal,
               std::span<const std::byte> data = {});

        virtual ~Buffer();

        Disable_Copy_Constructors(Buffer);

        Buffer(Buffer &&) noexcept;
        Buffer &operator=(Buffer &&) noexcept;

        /// Sets *data to the persistent mapping; nullptr for DeviceLocal buffers (use Upload()).
        void MapMemory(void **data) const;
        /// No-op: host-visible buffers stay mapped.
        void UnmapMemory() {}
        void FlushMemory(uint64_t offset = 0, uint64_t size = ~0ull) const;
        void InvalidateMemory(uint64_t offset = 0, uint64_t size = ~0ull) const;

        /// Copies into the buffer at `offset`: memcpy + flush if host-visible, staged GPU copy (blocking) otherwise.
        void Upload(std::span<const std::byte> data, uint64_t offset = 0);

        [[nodiscard]] uint64_t GetSize() const noexcept { return size_; }
        [[nodiscard]] RHI::RhiBuffer GetBuffer() const noexcept { return buffer_; }
        [[nodiscard]] uint64_t GetDeviceAddress() const;
        [[nodiscard]] bool IsMapped() const noexcept { return mapped_ != nullptr; }
        [[nodiscard]] std::byte *GetMappedPointer() const noexcept { return mapped_; }
        [[nodiscard]] RHI::MemoryUsage GetMemoryUsage() const noexcept { return memory_; }

        /// Records a buffer barrier into an RHI command list.
        static void Barrier(RHI::CommandList &cmd, const Buffer &buffer, RHI::ResourceState before,
                            RHI::ResourceState after, uint64_t offset = 0, uint64_t size = ~0ull);

    protected:
        uint64_t size_ = 0;
        RHI::RhiBuffer buffer_{};
        std::byte *mapped_       = nullptr;
        RHI::MemoryUsage memory_ = RHI::MemoryUsage::DeviceLocal;

    private:
        void Release();
    };
} // namespace SF::Engine
