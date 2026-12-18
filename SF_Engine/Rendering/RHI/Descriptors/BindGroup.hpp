#pragma once

#include <span>

#include <Rendering/RHI/Device.hpp>
#include <Rendering/RHI/Pipelines/Pipeline.hpp>

namespace SF::Engine
{
    /**
     * @brief An RHI bind group (descriptor set) created from a bind layout. Replaces the old DescriptorSet.
     *
     * Create it from a pipeline's own set (`BindGroup(pipeline)`) or any layout, fill it with Update() or
     * BindGroupWriteBuilder, and bind it after the pipeline: `pipeline.Bind(cmd); group.Bind(cmd);`.
     *
     * The group is destroyed through the device's deferred-destruction queue, so destroying it while a frame that
     * uses it is still in flight is safe.
     */
    class BindGroup
    {
    public:
        /// Empty group for set `set` of `pipeline` (0 = the pipeline's own bindings).
        explicit BindGroup(const Pipeline &pipeline, uint32_t set = 0);

        /// Empty group for an arbitrary layout, bound at `set` by Bind().
        explicit BindGroup(RHI::RhiBindLayout layout, uint32_t set = 0, const char *debugName = nullptr);

        ~BindGroup();

        BindGroup(const BindGroup &)            = delete;
        BindGroup &operator=(const BindGroup &) = delete;
        BindGroup(BindGroup &&other) noexcept;
        BindGroup &operator=(BindGroup &&other) noexcept;

        /// Writes entries into the group. Entry types are taken from the layout. Returns the device result.
        RHI::Result Update(std::span<const RHI::BindGroupEntry> entries) const;
        RHI::Result Update(const RHI::BindGroupEntry &entry) const { return Update(std::span(&entry, 1)); }

        /// Binds the group at its set index. Bind the pipeline first.
        void Bind(RHI::CommandList &cmd, std::span<const uint32_t> dynamicOffsets = {}) const;

        [[nodiscard]] RHI::RhiBindGroup GetHandle() const noexcept { return group_; }
        [[nodiscard]] RHI::RhiBindLayout GetLayout() const noexcept { return layout_; }
        [[nodiscard]] uint32_t GetSet() const noexcept { return set_; }

    private:
        void Create(const char *debugName);
        void Release();

        RHI::RhiBindLayout layout_{};
        RHI::RhiBindGroup group_{};
        uint32_t set_ = 0;
    };
} // namespace SF::Engine
