#include "BindGroup.hpp"

#include <stdexcept>
#include <string>

#include <Engine/Log/Log.hpp>

namespace SF::Engine
{
    BindGroup::BindGroup(const Pipeline &pipeline, uint32_t set) : layout_(pipeline.GetBindLayout(set)), set_(set)
    {
        Create("BindGroup");
    }

    BindGroup::BindGroup(RHI::RhiBindLayout layout, uint32_t set, const char *debugName) :
        layout_(layout), set_(set)
    {
        Create(debugName);
    }

    void BindGroup::Create(const char *debugName)
    {
        if (!layout_)
            throw std::runtime_error("BindGroup: null bind layout (set index out of range for the pipeline?)");

        RHI::BindGroupDesc desc;
        desc.layout    = layout_;
        desc.debugName = debugName;

        auto created = RHI::MainDevice().CreateBindGroup(desc);
        if (!created)
            throw std::runtime_error(std::string("BindGroup creation failed: ") + RHI::ToString(created.error()));
        group_ = *created;
    }

    BindGroup::~BindGroup() { Release(); }

    void BindGroup::Release()
    {
        // Deferred destruction in the device keeps in-flight frames safe. The device may already be gone during
        // shutdown; the renderer clears the main device pointer first.
        if (group_ && RHI::HasMainDevice())
            RHI::MainDevice().Destroy(group_);
        group_ = {};
    }

    BindGroup::BindGroup(BindGroup &&other) noexcept :
        layout_(other.layout_), group_(other.group_), set_(other.set_)
    {
        other.group_ = {};
    }

    BindGroup &BindGroup::operator=(BindGroup &&other) noexcept
    {
        if (this != &other)
        {
            Release();
            layout_      = other.layout_;
            group_       = other.group_;
            set_         = other.set_;
            other.group_ = {};
        }
        return *this;
    }

    RHI::Result BindGroup::Update(std::span<const RHI::BindGroupEntry> entries) const
    {
        if (entries.empty())
            return RHI::Result::Ok;

        const RHI::Result r = RHI::MainDevice().UpdateBindGroup(group_, entries);
        if (RHI::Failed(r))
            Log::Error("BindGroup::Update failed: {}", RHI::ToString(r));
        return r;
    }

    void BindGroup::Bind(RHI::CommandList &cmd, std::span<const uint32_t> dynamicOffsets) const
    {
        cmd.BindGroup(set_, group_, dynamicOffsets);
    }
} // namespace SF::Engine
