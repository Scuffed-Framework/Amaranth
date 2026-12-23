#include "Pipeline.hpp"

#include <stdexcept>
#include <string>

#include <Rendering/SharedSamplers.hpp>

namespace Amaranth
{
    Pipeline::~Pipeline()
    {
        // The device may already be gone during shutdown; the renderer clears the main device first.
        if (!RHI::HasMainDevice())
            return;

        DestroyPipeline();
        if (ownLayout_)
            RHI::MainDevice().Destroy(ownLayout_);
        ownLayout_ = {};
    }

    void Pipeline::DestroyPipeline()
    {
        if (pipeline_ && RHI::HasMainDevice())
            RHI::MainDevice().Destroy(pipeline_);
        pipeline_ = {};
    }

    RHI::RhiBindLayout Pipeline::GetBindLayout(uint32_t set) const
    {
        return set < layoutDesc_.setCount ? layoutDesc_.sets[set] : RHI::RhiBindLayout{};
    }

    void Pipeline::Bind(RHI::CommandList &cmd) const
    {
        if (IsCompute())
            cmd.BindComputePipeline(pipeline_);
        else
            cmd.BindGraphicsPipeline(pipeline_);
    }

    void Pipeline::BuildLayouts(const Shader &shader, std::span<const RHI::RhiBindLayout> additionalLayouts,
                                bool updateAfterBind, const char *debugName)
    {
        RHI::Device &dev = RHI::MainDevice();

        const RHI::RhiBindLayout shared = SharedSamplers::GetSharedSamplerSetLayout();
        if (!shared)
            throw std::runtime_error(
                    "Pipeline: SharedSamplers::CreateSamplers() must run before any pipeline is built");

        if (2 + additionalLayouts.size() > RHI::kMaxBindLayouts)
            throw std::runtime_error("Pipeline: too many additional bind layouts (max " +
                                     std::to_string(RHI::kMaxBindLayouts - 2) + ")");

        // ---- set 0: merged from reflection
        auto entries = RHI::MergeReflectedBindings(dev, shader.GetHandles(), 0,
                                                   updateAfterBind ? RHI::BindingFlags::UpdateAfterBind
                                                                   : RHI::BindingFlags::None);
        if (!entries)
            throw std::runtime_error(std::string("Pipeline: conflicting set-0 bindings across shader stages: ") +
                                     RHI::ToString(entries.error()));

        layoutBindings_.clear();
        for (const RHI::BindLayoutEntry &e: *entries)
            layoutBindings_.insert(e.binding);

        RHI::BindLayoutDesc layoutDesc;
        layoutDesc.entries   = *entries;
        layoutDesc.debugName = debugName;
        auto own             = dev.CreateBindLayout(layoutDesc);
        if (!own)
            throw std::runtime_error(std::string("Pipeline: bind layout creation failed: ") +
                                     RHI::ToString(own.error()));
        ownLayout_ = *own;

        // ---- full pipeline layout
        layoutDesc_          = {};
        layoutDesc_.sets[0]  = ownLayout_;
        layoutDesc_.sets[1]  = shared;
        layoutDesc_.setCount = 2;
        for (const RHI::RhiBindLayout extra: additionalLayouts)
            layoutDesc_.sets[layoutDesc_.setCount++] = extra;
        layoutDesc_.pushConstants = shader.GetPushConstantRange();
    }
} // namespace Amaranth
