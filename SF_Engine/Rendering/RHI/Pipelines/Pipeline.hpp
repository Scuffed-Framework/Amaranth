#pragma once

#include <cstdint>
#include <span>
#include <unordered_set>

#include <Rendering/RHI/Device.hpp>
#include <Rendering/RHI/Shaders/Shader.hpp>

namespace SF::Engine
{
    /**
     * @brief Base of the engine's pipeline wrappers (RhiRenderPipeline, ComputePipeline): owns an RHI pipeline and
     * the bind layout of its own descriptor set.
     *
     * Set layout of every pipeline:
     *   set 0     this pipeline's own bindings, merged from shader reflection (owned here)
     *   set 1     the shared sampler set (SharedSamplers; not owned)
     *   set 2..   `additionalLayouts` in the order given (not owned)
     *
     * Bind order when recording: Pipeline::Bind(cmd), then BindGroup::Bind(cmd) for set 0,
     * SharedSamplers::Bind(cmd) for set 1, then any additional groups.
     */
    class Pipeline
    {
    public:
        virtual ~Pipeline();
        Pipeline(const Pipeline &)            = delete;
        Pipeline &operator=(const Pipeline &) = delete;

        [[nodiscard]] virtual const Shader *GetShader() const = 0;
        [[nodiscard]] virtual bool IsCompute() const          = 0;

        [[nodiscard]] RHI::RhiPipeline GetPipeline() const { return pipeline_; }

        /// Bind layout of `set` (0 = this pipeline's own, 1 = shared samplers, 2+ = additional layouts).
        [[nodiscard]] RHI::RhiBindLayout GetBindLayout(uint32_t set = 0) const;
        [[nodiscard]] uint32_t GetSetCount() const { return layoutDesc_.setCount; }
        [[nodiscard]] const RHI::PipelineLayoutDesc &GetLayoutDesc() const { return layoutDesc_; }

        /// Binds the pipeline (graphics or compute) on `cmd`.
        void Bind(RHI::CommandList &cmd) const;

        /// True if set 0 declares `binding` (or if the shader exposed no reflection, so nothing can be ruled out).
        [[nodiscard]] bool HasBinding(uint32_t binding) const
        {
            return layoutBindings_.empty() || layoutBindings_.contains(binding);
        }

    protected:
        Pipeline() = default;

        /// Builds set 0 from `shader`'s reflection and assembles layoutDesc_ (set 0, shared samplers, extras, push
        /// constants). Throws std::runtime_error on failure.
        void BuildLayouts(const Shader &shader, std::span<const RHI::RhiBindLayout> additionalLayouts,
                          bool updateAfterBind, const char *debugName);

        /// Destroys pipeline_ (deferred). Safe to call repeatedly.
        void DestroyPipeline();

        RHI::RhiPipeline pipeline_{};
        RHI::RhiBindLayout ownLayout_{};
        RHI::PipelineLayoutDesc layoutDesc_{};
        std::unordered_set<uint32_t> layoutBindings_;
    };
} // namespace SF::Engine
