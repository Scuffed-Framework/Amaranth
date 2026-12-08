#pragma once

#include "FrameGraph/EngineRenderpassManager.hpp"
#include "FrameGraph/FrameGraph.hpp"
#include "FrameGraph/FrameGraphPass.hpp"
#include "FrameGraph/Stage.hpp"
#include "PipelineRenderer.hpp"

namespace SF::Engine
{
    class Renderer
    {
        friend class RenderSystem;

    public:
        /**
         * Creates a new renderer, fill {@link renderStages} in your subclass of this.\endlink
         */
        Renderer()
        {
            // Runs right before each pass's PreRender: performs a due async-compute join, picks the
            // command buffer (compute queue for async passes) and records inter-pass transient barriers.
            PassManager.SetPrePassHook(
                    [this](const EngineRenderpass &pass, const CommandBuffer &gfx) -> const CommandBuffer &
                    {
                        const CommandBuffer &cmd = frameGraph.BeginPass(pass, gfx);
                        frameGraph.EmitPassBarriers(pass, cmd);
                        return cmd;
                    });
        }
        virtual ~Renderer() = default;

        virtual void Start() = 0;

        /**
         * Run when updating the renderer manager.
         */
        virtual void Update() = 0;

        /**
         * Checks whether a SFERenderpass exists or not.
         * @tparam T The SFERenderpass type.
         * @return If the SFERenderpass has the System.
         */
        template<typename T>
        bool HasSFERenderpass() const
        {
            return PassManager.Has<T>();
        }

        /**
         * Gets a SFERenderpass.
         * @tparam T The SFERenderpass type.
         * @return The SFERenderpass.
         */
        template<typename T>
        T *GetSFERenderpass() const
        {
            return PassManager.Get<T>();
        }

        /**
         * Adds a SFERenderpass.
         * @tparam T The SFERenderpass type.
         * @tparam Args The constructor arg types.
         * @param pipelineStage The SFERenderpass pipeline stage.
         * @param args The constructor arguments.
         */
        template<typename T, typename... Args>
        T *AddSFERenderpass(const Pipeline::Stage &pipelineStage, Args &&...args)
        {
            return PassManager.Add<T>(pipelineStage, std::make_unique<T>(pipelineStage, std::forward<Args>(args)...));
        }

        /**
         * Adds a lambda pass. The lambda runs once at registration (declare phase) with a
         * PassBuilder and returns the execute function that runs every frame:
         *
         *   AddGraphPass("SSR", {1, 1}, [this](PassBuilder &b) {
         *       b.Write("hdr", ResourceUsage::ColorAttachment);
         *       return [this](PassContext &c) { c.Submit(DrawCmd::Direct{3}); };
         *   });
         */
        template<typename DeclareFn>
            requires std::invocable<DeclareFn, PassBuilder &>
        LambdaRenderpass *AddGraphPass(std::string_view name, const Pipeline::Stage &stage, DeclareFn &&declare)
        {
            auto owned = std::make_unique<LambdaRenderpass>(stage, frameGraph, std::string(name));
            auto *pass = owned.get();
            PassManager.AddAnonymous(stage, std::move(owned));

            auto &node = frameGraph.AddPass(name, *pass);
            PassBuilder builder(frameGraph, node);
            pass->SetExecute(std::forward<DeclareFn>(declare)(builder), builder.GetPhase());
            return pass;
        }

        /**
         * AddSFERenderpass<T> + frame graph registration in one call. If T defines
         * `void Declare(PassBuilder &)`, it is invoked so the pass declares its own resources
         * next to its Render()/PreRender() bodies.
         */
        template<typename T, typename... Args>
        T *AddGraphRenderpass(std::string_view name, const Pipeline::Stage &stage, Args &&...args)
        {
            T *pass    = AddSFERenderpass<T>(stage, std::forward<Args>(args)...);
            auto &node = frameGraph.AddPass(name, *pass);
            if constexpr (DeclaresGraphResources<T>)
            {
                PassBuilder builder(frameGraph, node);
                pass->Declare(builder);
            }
            return pass;
        }

        /**
         * Removes a SFERenderpass.
         * @tparam T The SFERenderpass type.
         */
        template<typename T>
        void RemoveSFERenderpass()
        {
            PassManager.Remove<T>();
        }

        /**
         * Clears all SFERenderpasses.
         */
        void ClearSFERenderpasss() { PassManager.Clear(); }

        bool IsStarted() const { return started; }
        void SetStarted(bool s) { started = s; }

        RhiRenderStage *GetRenderStage(uint32_t index) const
        {
            if (renderStages.empty() || renderStages.size() < index)
                return nullptr;

            return renderStages.at(index).get();
        }

        void AddRenderStage(std::unique_ptr<RhiRenderStage> &&renderStage)
        {
            renderStages.emplace_back(std::move(renderStage));
        }

        EngineRenderpassManager *GetSFERenderpassManager() { return &PassManager; }
        /*
                 The frame graph is opt-in per pass: only passes registered via GetFrameGraph().AddPass()
                 are touched by Compile()'s culling/ordering/barriers. A pass never handed to the graph
                 keeps running exactly as EngineRenderpassManager always ran it (enabled, order 0).
                 See SceneRenderer::Start() for which passes are actually wired up and why (buffer-only
                 passes like ClusterCullSFERenderpass are deliberately left out; the graph only models
                 image resources today).
        */
        FrameGraph &GetFrameGraph() { return frameGraph; }

    private:
        bool started = false;
        std::vector<std::unique_ptr<RhiRenderStage>> renderStages;
        EngineRenderpassManager PassManager;
        FrameGraph frameGraph;
    };
} // namespace SF::Engine
