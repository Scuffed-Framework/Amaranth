#include "FrameGraphPass.hpp"

#include <Engine/Log/Log.hpp>

namespace SF::Engine
{
    ResourceHandle PassBuilder::Create(const ResourceHandle h, const ResourceUsage usage)
    {
        node_.creates.push_back({h, usage});
        return h;
    }

    ResourceHandle PassBuilder::Read(const ResourceHandle h, const ResourceUsage usage)
    {
        node_.reads.push_back({h, usage});
        return h;
    }

    ResourceHandle PassBuilder::Write(const ResourceHandle h, const ResourceUsage usage)
    {
        node_.writes.push_back({h, usage});
        return h;
    }

    ResourceHandle PassBuilder::CreateImage(const std::string_view name, const GraphImageDesc &desc,
                                            const ResourceUsage firstUse)
    {
        return Create(graph_.CreateImage(std::string(name), desc), firstUse);
    }

    void PassBuilder::SetColorTarget(const uint32_t slot, const FrameGraph::ColorTarget &target)
    {
        if (slot >= RHI::kMaxColorAttachments)
        {
            Log::Error("PassBuilder: colour attachment slot {} exceeds the maximum of {}", slot,
                       RHI::kMaxColorAttachments);
            return;
        }
        if (node_.colorTargets.size() <= slot)
            node_.colorTargets.resize(slot + 1);
        node_.colorTargets[slot] = target;
    }

    ResourceHandle PassBuilder::CreateColor(const ResourceHandle h, const uint32_t slot, const RHI::ClearColor clear)
    {
        Create(h, ResourceUsage::ColorAttachment);
        SetColorTarget(slot, {h, clear});
        return h;
    }

    ResourceHandle PassBuilder::WriteColor(const ResourceHandle h, const uint32_t slot)
    {
        Write(h, ResourceUsage::ColorAttachment);
        SetColorTarget(slot, {h, {}});
        return h;
    }

    ResourceHandle PassBuilder::CreateDepth(const ResourceHandle h, const RHI::ClearDepthStencil clear)
    {
        Create(h, ResourceUsage::DepthStencilAttachment);
        node_.depthTarget = FrameGraph::DepthTarget{h, false, clear};
        return h;
    }

    ResourceHandle PassBuilder::WriteDepth(const ResourceHandle h)
    {
        Write(h, ResourceUsage::DepthStencilAttachment);
        node_.depthTarget = FrameGraph::DepthTarget{h, false, {}};
        return h;
    }

    ResourceHandle PassBuilder::ReadDepth(const ResourceHandle h)
    {
        Read(h, ResourceUsage::DepthStencilRead);
        node_.depthTarget = FrameGraph::DepthTarget{h, true, {}};
        return h;
    }

    RenderTargetFormats PassBuilder::Targets() const
    {
        RenderTargetFormats t;
        t.color.reserve(node_.colorTargets.size());
        for (const auto &ct: node_.colorTargets)
            t.color.push_back(ct.resource == kInvalidResource ? RHI::ImageFormat::Undefined
                                                              : graph_.FormatOf(ct.resource));
        if (node_.depthTarget)
            t.depth = graph_.FormatOf(node_.depthTarget->resource);
        t.samples = 1;
        return t;
    }
} // namespace SF::Engine
