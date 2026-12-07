#pragma once

#include <concepts>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

#include "EngineRenderpassManager.hpp"
#include "FrameGraph.hpp"
#include "FrameGraphDraw.hpp"
#include <Rendering/RHI/Pipelines/RenderTargetFormats.hpp>

namespace SF::Engine
{
    /**
     * @brief Execute-phase view of the graph handed to a pass's execute lambda / hook.
     *
     * Resources are resolved through the graph (so a pass never touches
     * RenderSystem::GetAttachment() by name), and draws go through Submit() so the draw path
     * (direct / indexed / indirect / count / multi) is a per-call choice.
     */
    class PassContext
    {
    public:
        PassContext(const FrameGraph &graph, const CommandBuffer &cmd) : graph_(graph), cmd_(cmd) {}

        [[nodiscard]] const CommandBuffer &Cmd() const { return cmd_; }
        [[nodiscard]] VkCommandBuffer Vk() const { return cmd_; }

        [[nodiscard]] Texture Get(ResourceHandle resource, uint64_t *outGeneration = nullptr) const
        {
            return graph_.Resolve(resource, outGeneration);
        }

        void Submit(const DrawCall &call) const { RecordDraw(cmd_, call); }
        void Dispatch(uint32_t x, uint32_t y, uint32_t z) const { vkCmdDispatch(cmd_, x, y, z); }

    private:
        const FrameGraph &graph_;
        const CommandBuffer &cmd_;
    };

    using PassExecuteFn = std::function<void(PassContext &)>;

    /**
     * @brief Declare-phase API. Wraps one graph node so a pass states what it creates / reads /
     * writes right where the pass is defined (inside its own Declare(), or in the lambda given
     * to Renderer::AddGraphPass).
     *
     * Resources are referenced by the name they were registered under in FrameGraph::ImportResource().
     */
    class PassBuilder
    {
    public:
        /// Which EngineRenderpass hook the execute lambda runs in. Compute work must run outside
        /// a render pass (PreRender); draws run inside it (Render).
        enum class Phase
        {
            Render,
            PreRender
        };

        PassBuilder(FrameGraph &graph, FrameGraphRenderpassNode &node) : graph_(graph), node_(node) {}

        [[nodiscard]] ResourceHandle Get(std::string_view name) const { return graph_.RequireResource(name); }

        ResourceHandle Create(std::string_view name, ResourceUsage usage) { return Create(Get(name), usage); }
        ResourceHandle Read(std::string_view name, ResourceUsage usage) { return Read(Get(name), usage); }
        ResourceHandle Write(std::string_view name, ResourceUsage usage) { return Write(Get(name), usage); }

        ResourceHandle Create(ResourceHandle h, ResourceUsage usage)
        {
            graph_.Create(node_, h, usage);
            return h;
        }
        ResourceHandle Read(ResourceHandle h, ResourceUsage usage)
        {
            graph_.Read(node_, h, usage);
            return h;
        }
        ResourceHandle Write(ResourceHandle h, ResourceUsage usage)
        {
            graph_.Write(node_, h, usage);
            return h;
        }

        /**
         * Creates a graph-owned transient texture and declares this pass as its first writer.
         * The graph allocates it (aliased with other transients that don't overlap in render
         * stages) and plans its layouts/barriers; fetch it in the execute lambda with
         * PassContext::Get(handle). Later passes use Read()/Write() on the returned handle.
         */
        ResourceHandle CreateTransient(std::string_view name, const TransientTextureDesc &desc, ResourceUsage firstUse)
        {
            const ResourceHandle h = graph_.CreateTransientTexture(std::string(name), desc);
            graph_.Create(node_, h, firstUse);
            return h;
        }

        /// Never cull this pass (present/composite, readback, debug overlay).
        void SideEffect() { graph_.MarkSideEffect(node_); }

        /// Run the execute lambda in PreRender() (outside the render pass) instead of Render().
        void Compute() { phase_ = Phase::PreRender; }

        /**
         * Run this (compute-only) pass on the dedicated async compute queue. Implies Compute().
         * The graph plans a fork/join around it (see FrameGraph async compute notes). Rules:
         *  - it may not depend on a graphics-queue pass of the SAME render stage;
         *  - while it runs, no graphics pass may touch the images it touches (queue ownership);
         *  - imported images it touches need a restLayout (FrameGraph::ImportResource);
         *  - buffers are not tracked: it may only use buffers no concurrent graphics work touches.
         * Ignored (runs inline) when the device has no dedicated compute family.
         */
        void AsyncCompute()
        {
            graph_.SetQueue(node_, FrameGraphRenderpassNode::QueueKind::AsyncCompute);
            phase_ = Phase::PreRender;
        }

        // ---- Render targets (what pipelines are built from) --------------------------------------

        /// Declares `h` as colour output `slot` of this pass. Declare the matching Write()/Create()
        /// access separately. Pipelines then come from Targets().
        ResourceHandle ColorAttachment(ResourceHandle h, uint32_t slot)
        {
            graph_.SetColorTarget(node_, slot, h);
            return h;
        }

        ResourceHandle DepthAttachment(ResourceHandle h)
        {
            graph_.SetDepthTarget(node_, h);
            return h;
        }

        /// Formats of the attachments declared so far, for RenderPipelineBuilder::Create(Targets()).
        [[nodiscard]] RenderTargetFormats Targets() const
        {
            RenderTargetFormats t;
            for (const ResourceHandle h: node_.ColorTargets())
                t.color.push_back(h == ~0u ? VK_FORMAT_UNDEFINED : graph_.FormatOf(h));
            if (const auto d = node_.DepthTarget())
                t.depth = graph_.FormatOf(*d);
            return t;
        }

        [[nodiscard]] Phase GetPhase() const { return phase_; }

    private:
        FrameGraph &graph_;
        FrameGraphRenderpassNode &node_;
        Phase phase_ = Phase::Render;
    };

    /// A pass class that wants to declare its own graph resources defines:
    ///     void Declare(PassBuilder &b);
    template<typename T>
    concept DeclaresGraphResources = requires(T &t, PassBuilder &b) { t.Declare(b); };

    /**
     * @brief EngineRenderpass whose body is a lambda. Lets any number of lambda passes live in
     * EngineRenderpassManager (via AddAnonymous) without needing a class per pass.
     */
    class LambdaRenderpass final : public EngineRenderpass
    {
    public:
        LambdaRenderpass(Pipeline::Stage stage, FrameGraph &graph, std::string name) :
            EngineRenderpass(std::move(stage)), graph_(graph), name_(std::move(name))
        {
        }

        void SetExecute(PassExecuteFn fn, PassBuilder::Phase phase)
        {
            execute_ = std::move(fn);
            phase_   = phase;
        }

        void PreRender(const CommandBuffer &commandBuffer) override;
        void Render(const CommandBuffer &commandBuffer) override;

    private:
        void Run(const CommandBuffer &commandBuffer);

        FrameGraph &graph_;
        std::string name_;
        PassExecuteFn execute_;
        PassBuilder::Phase phase_ = PassBuilder::Phase::Render;
    };
} // namespace SF::Engine
