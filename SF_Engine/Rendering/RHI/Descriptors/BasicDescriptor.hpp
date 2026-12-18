#pragma once

#include <cstdint>

#include <Core/ConstructorManagement.hpp>
#include <Rendering/RHI/Descs.hpp>

namespace SF::Engine
{
    class OffsetSize
    {
    public:
        OffsetSize(uint32_t offset, uint32_t size) : offset(offset), size(size) {}

        [[nodiscard]] uint32_t GetOffset() const noexcept { return offset; }
        [[nodiscard]] uint32_t GetSize() const noexcept { return size; }

        bool operator==(const OffsetSize &rhs) const = default;

    private:
        uint32_t offset;
        uint32_t size;
    };

    /**
     * @brief Anything that can be written into a bind group slot (images today; render-stage attachments are looked
     * up by name as Descriptors).
     *
     * GetBindEntry() returns the RHI::BindGroupEntry for `binding` as a descriptor of `type`, ready for
     * BindGroup::Update / BindGroupWriteBuilder::Entry. Buffers do not derive from this: use
     * UniformBuffer/StorageBuffer::GetBindEntry().
     */
    class Descriptor : NoCopy
    {
    public:
        Descriptor()           = default;
        ~Descriptor() override = default;

        [[nodiscard]] virtual RHI::BindGroupEntry GetBindEntry(uint32_t binding, RHI::DescriptorType type) const
        {
            RHI::BindGroupEntry e;
            e.binding = binding;
            e.type    = type;
            return e; // no resource: the write is rejected by the device (InvalidHandle)
        }
    };
} // namespace SF::Engine
