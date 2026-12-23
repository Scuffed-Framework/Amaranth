#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <utility>

#include <Core/ConstructorManagement.hpp>
#include <Rendering/RHI/Pipelines/RenderTargetFormats.hpp>

#include "FrameGraph.hpp"
#include "FrameGraphDraw.hpp"

namespace Amaranth
{
    /**
     * @brief Execute-phase view of the frame handed to a pass's execute function.
     *
     * Resources are resolved through the graph (a pass never looks images up by name), and draws go through
     * Submit() so the draw path (direct / indexed / indirect / count / multi) is a per-call choice. For a pass that
     * declared attachments the rendering scope, viewport and scissor are already set up.
     */
    class PassContext
    {
    public:
        PassContext(FrameGraph &graph, RHI::CommandList &cmd, const UVec2 &renderExtent) :
            graph_(graph), cmd_(cmd), renderExtent_(renderExtent)
        {
        }

        [[nodiscard]] RHI::CommandList &Cmd() const { return cmd_; }
        [[nodiscard]] const FrameGraph &Graph() const { return graph_; }

        /// Size of the pass's attachments (the viewport/scissor area); {0,0} for passes without attachments.
        [[nodiscard]] const UVec2 &RenderExtent() const { return renderExtent_; }

        [[nodiscard]] GraphImage Get(ResourceHandle resource, uint64_t *outGeneration = nullptr) const
        {
            return graph_.Resolve(resource, outGeneration);
        }

        /// View of a mip/layer sub-range (e.g. one mip of a pyramid as a storage image).
        [[nodiscard]] RHI::RhiImageView GetView(ResourceHandle resource, uint32_t baseMip, uint32_t mipCount,
                                                uint32_t baseLayer = 0, uint32_t layerCount = 1) const
        {
            return graph_.GetSubresourceView(resource, baseMip, mipCount, baseLayer, layerCount);
        }

        void Submit(const DrawCall &call) const { RecordDraw(cmd_, call); }
        void Dispatch(uint32_t x, uint32_t y, uint32_t z) const { cmd_.Dispatch(x, y, z); }

        /// Execution + memory dependency between two dependent dispatches of the same storage resource
        /// inside one pass (e.g. successive mip downsamples). Cross-pass dependencies are the graph's job.
        ///
        /// The next dispatch may read what the previous one wrote either as a storage image or through a sampled
        /// binding (SSR, clouds and the probe bind their own intermediate images with Sampled(..., General)), so the
        /// destination access has to include shader sampled reads. UnorderedAccess alone only made the writes
        /// visible to storage reads, leaving every sampled read in the chain stale.
        void StorageBarrier() const
        {
            const RHI::MemoryBarrier mb{RHI::ResourceState::UnorderedAccess,
                                        RHI::ResourceState::UnorderedAccess | RHI::ResourceState::ShaderResource};
            cmd_.Barrier({}, {}, std::span(&mb, 1));
        }

    private:
        FrameGraph &graph_;
        RHI::CommandList &cmd_;
        UVec2 renderExtent_;
    };

    /**
     * @brief Declare-phase API: wraps one graph node so a pass states what it creates / reads / writes, and which
     * images are its attachments, right where the pass is defined.
     *
     * Create(): this pass fully (re)initialises the image and doesn't care what was there (attachments clear).
     * Write():  read-modify-write of something an earlier pass produced (attachments load).
     * Read():   consumes it.
     */
    class PassBuilder
    {
    public:
        PassBuilder(FrameGraph &graph, FrameGraph::PassNode &node) : graph_(graph), node_(node) {}

        [[nodiscard]] ResourceHandle Get(std::string_view name) const { return graph_.RequireResource(name); }
        [[nodiscard]] ResourceHandle Backbuffer() const { return graph_.Backbuffer(); }

        /// Read-only graph access for objects that track graph resources (GraphBindGroup).
        [[nodiscard]] const FrameGraph &Graph() const { return graph_; }

        ResourceHandle Create(ResourceHandle h, ResourceUsage usage);
        ResourceHandle Read(ResourceHandle h, ResourceUsage usage);
        ResourceHandle Write(ResourceHandle h, ResourceUsage usage);

        ResourceHandle Create(std::string_view name, ResourceUsage usage) { return Create(Get(name), usage); }
        ResourceHandle Read(std::string_view name, ResourceUsage usage) { return Read(Get(name), usage); }
        ResourceHandle Write(std::string_view name, ResourceUsage usage) { return Write(Get(name), usage); }

        /// Creates a graph-owned image and declares this pass as its first writer.
        ResourceHandle CreateImage(std::string_view name, const GraphImageDesc &desc, ResourceUsage firstUse);

        /// Registers a graph-owned image without declaring any access to it. Follow with CreateColor / CreateDepth /
        /// Create(...) to say how this pass first uses it.
        ResourceHandle NewImage(std::string_view name, const GraphImageDesc &desc)
        {
            return graph_.CreateImage(std::string(name), desc);
        }

        // ---- attachments ---------------------------------------------------------------------------------
        // Attachments are what makes a pass a rendering pass: the graph opens a dynamic-rendering scope over the
        // declared targets (load op follows Create/Write), sets viewport + scissor to their size, then runs the
        // execute function. A pass with none is a compute / copy pass and runs outside any rendering scope.

        /// Create + colour attachment `slot`, cleared to `clear` at the start of the pass.
        ResourceHandle CreateColor(ResourceHandle h, uint32_t slot, RHI::ClearColor clear = {});
        /// Write + colour attachment `slot`, existing contents loaded.
        ResourceHandle WriteColor(ResourceHandle h, uint32_t slot);
        /// Create + depth attachment, cleared. The engine uses reverse-Z (GreaterEqual), so the default clear is 0.
        ResourceHandle CreateDepth(ResourceHandle h, RHI::ClearDepthStencil clear = {0.0f, 0});
        /// Write + depth attachment, existing contents loaded.
        ResourceHandle WriteDepth(ResourceHandle h);
        /// Read-only depth attachment (depth test without write); the image can be sampled in the same pass.
        ResourceHandle ReadDepth(ResourceHandle h);

        /// Pass flags
        void SideEffect() { node_.sideEffect = true; } ///< never cull (present, readback, debug overlay)
        /// Request the async compute queue. Currently runs inline on the graphics queue (async compute is not
        /// ported to the RHI yet); declaring it now keeps passes ready for it.
        void AsyncCompute() { node_.async = true; }

        /// Formats of the attachments declared so far: what RenderPipelineBuilder::Create(Targets()) needs.
        [[nodiscard]] RenderTargetFormats Targets() const;

    private:
        void SetColorTarget(uint32_t slot, const FrameGraph::ColorTarget &target);

        FrameGraph &graph_;
        FrameGraph::PassNode &node_;
    };

    /**
     * @brief A pass whose declaration and execution live in one class.
     *
     *   class SSRPass : public RenderPass
     *   {
     *       void Declare(PassBuilder &b) override { ... pipeline_ = builder.Create(b.Targets()); }
     *       void Execute(PassContext &c) override { ... c.Submit(DrawCmd::Direct{3}); }
     *   };
     *   renderer.AddPass<SSRPass>("SSR", args...);
     */
    class RenderPass : NoCopy
    {
        friend class Renderer;

    public:
        RenderPass() = default;

        /// Declare phase: runs once when the pass is added.
        virtual void Declare(PassBuilder &b) = 0;

        /// Execute phase: runs every frame the pass survives culling.
        virtual void Execute(PassContext &ctx) = 0;

        [[nodiscard]] bool IsEnabled() const { return enabled_; }
        void SetEnabled(bool enabled)
        {
            enabled_ = enabled;
            if (graph_ && handle_ != kInvalidPass)
                graph_->SetPassEnabled(handle_, enabled);
        }

        [[nodiscard]] PassHandle GetPassHandle() const { return handle_; }

    private:
        FrameGraph *graph_ = nullptr;
        PassHandle handle_ = kInvalidPass;
        bool enabled_      = true;
    };
} // namespace Amaranth
