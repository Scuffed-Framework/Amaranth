#pragma once

#include <algorithm>
#include <concepts>
#include <memory>
#include <string_view>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Engine/Log/Log.hpp>

#include "FrameGraph/EngineRenderpassInitRegistry.hpp"
#include "FrameGraph/FrameGraph.hpp"
#include "FrameGraph/FrameGraphPass.hpp"
#include "FrameGraph/GraphBindGroup.hpp"

namespace SF::Engine
{
    /**
     * @brief Owns the frame graph and the class-based passes registered in it. Subclass it (SceneRenderer) and, in
     * Start(), declare the images and add the passes that make up a frame. The RenderSystem then drives the graph
     * once per frame per window: nothing here knows about render stages, subpasses or Pipeline::Stage anymore.
     */
    class Renderer
    {
        friend class RenderSystem;

    public:
        Renderer()          = default;
        virtual ~Renderer() = default;

        /// Declare images and passes. Runs once, after the swapchain exists (so Backbuffer() has a format).
        virtual void Start() = 0;

        /// Per-frame CPU update, before the graph records.
        virtual void Update() = 0;

        // ---------------------------------------------------------------- class passes (one instance per type)

        template<typename T>
        [[nodiscard]] bool HasPass() const
        {
            return passes_.contains(std::type_index(typeid(T)));
        }

        template<typename T>
        [[nodiscard]] T *GetPass() const
        {
            const auto it = passes_.find(std::type_index(typeid(T)));
            return it == passes_.end() ? nullptr : static_cast<T *>(it->second.get());
        }

        /**
         * Constructs a pass of type T, registers it in the graph under `name` and runs its Declare(). One
         * instance per type; use AddPassInstance when several of a type may coexist (one per planet, say).
         */
        template<typename T, typename... Args>
            requires std::derived_from<T, RenderPass>
        T *AddPass(const std::string_view name, Args &&...args)
        {
            const auto key = std::type_index(typeid(T));
            if (const auto it = passes_.find(key); it != passes_.end())
            {
                Log::Error("Renderer::AddPass: a {} is already registered; returning the existing one", name);
                return static_cast<T *>(it->second.get());
            }

            auto owned = std::make_unique<T>(std::forward<Args>(args)...);
            T *pass    = owned.get();
            passes_.emplace(key, std::move(owned));
            Register(*pass, name);
            return pass;
        }

        template<typename T>
            requires std::derived_from<T, RenderPass>
        void RemovePass()
        {
            const auto it = passes_.find(std::type_index(typeid(T)));
            if (it == passes_.end())
                return;
            frameGraph_.RemovePass(it->second->handle_);
            passes_.erase(it);
        }

        // ---------------------------------------------------------------- class passes (any number per type)

        /// Like AddPass, but not keyed by type: any number of instances may coexist. Resource names a pass
        /// creates must still be unique in the graph, so instances should derive them from their own name.
        template<typename T, typename... Args>
            requires std::derived_from<T, RenderPass>
        T *AddPassInstance(const std::string_view name, Args &&...args)
        {
            auto owned = std::make_unique<T>(std::forward<Args>(args)...);
            T *pass    = owned.get();
            instances_.push_back(std::move(owned));
            Register(*pass, name);
            return pass;
        }

        /// Removes an instance added with AddPassInstance (and its graph node). Its graph images stay registered
        /// but are never allocated again once nothing uses them.
        void RemovePassInstance(RenderPass *pass)
        {
            if (!pass)
                return;
            const auto it = std::ranges::find_if(instances_, [pass](const auto &p) { return p.get() == pass; });
            if (it == instances_.end())
                return;
            frameGraph_.RemovePass(pass->handle_);
            instances_.erase(it);
        }

        /// Removes every class pass (and its graph node). Lambda passes are removed with RemoveGraphPass().
        void ClearPasses()
        {
            for (auto &[key, pass]: passes_)
                frameGraph_.RemovePass(pass->handle_);
            passes_.clear();
            for (auto &pass: instances_)
                frameGraph_.RemovePass(pass->handle_);
            instances_.clear();
        }

        // ---------------------------------------------------------------- lambda passes

        /**
         * Adds a lambda pass. The lambda runs once, immediately (declare phase), with a PassBuilder and returns the
         * function executed every frame:
         *
         *   AddGraphPass("Blit", [this](PassBuilder &b) {
         *       b.Read("hdr", ResourceUsage::SampledTexture);
         *       b.WriteColor(b.Backbuffer(), 0);
         *       return [this](PassContext &c) { c.Submit(DrawCmd::Direct{3}); };
         *   });
         */
        template<typename DeclareFn>
            requires std::invocable<DeclareFn, PassBuilder &>
        PassHandle AddGraphPass(const std::string_view name, DeclareFn &&declare)
        {
            return frameGraph_.AddPass(name, PassDeclareFn(std::forward<DeclareFn>(declare)));
        }

        void RemoveGraphPass(const PassHandle handle) { frameGraph_.RemovePass(handle); }

        // ---------------------------------------------------------------- misc

        /// Runs the registered PreInit/Init hooks of all pass types (see SFERenderpassAutoInit).
        void RunInitCallbacks() { EngineRenderpassInitRegistry::Get().RunAll(*this); }

        [[nodiscard]] bool IsStarted() const { return started_; }
        void SetStarted(const bool started) { started_ = started; }

        [[nodiscard]] FrameGraph &GetFrameGraph() { return frameGraph_; }
        [[nodiscard]] const FrameGraph &GetFrameGraph() const { return frameGraph_; }

    private:
        void Register(RenderPass &pass, const std::string_view name)
        {
            RenderPass *p = &pass;
            p->graph_     = &frameGraph_;
            p->handle_    = frameGraph_.AddPass(name,
                                                [p](PassBuilder &b) -> PassExecuteFn
                                                {
                                                    p->Declare(b);
                                                    return [p](PassContext &c) { p->Execute(c); };
                                                });
        }

        bool started_ = false;
        FrameGraph frameGraph_; // declared before the passes: they are destroyed first
        std::unordered_map<std::type_index, std::unique_ptr<RenderPass>> passes_;
        std::vector<std::unique_ptr<RenderPass>> instances_;
    };
} // namespace SF::Engine
