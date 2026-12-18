#pragma once

#include <filesystem>
#include <memory>
#include <vector>

#include <Math/Math.hpp>
#include <Rendering/RHI/Shaders/Shader.hpp>

#include "Pipeline.hpp"
#include "RenderTargetFormats.hpp"

// some linux include defines None
#ifdef None
    #undef None
#endif

namespace SF::Engine
{
    /**
     * @brief A graphics pipeline built on the RHI. Renders into the attachment formats of a RenderTargetFormats
     * (dynamic rendering), with viewport / scissor / depth bias dynamic.
     *
     * Shader modules are compiled from a .shader file; bind set 0 is derived from reflection (update-after-bind),
     * set 1 is the shared sampler set, further sets come from Desc::additionalLayouts. Construction throws
     * std::runtime_error with a readable message on any failure.
     */
    class RhiRenderPipeline : public Pipeline
    {
    public:
        enum class Depth
        {
            None      = 0,
            Read      = 1,
            Write     = 2,
            ReadWrite = Read | Write
        };

        /**
         * @brief Common blend presets. Use Custom + `Desc::blendStates` for anything these don't cover, or when
         * different attachments of an MRT pipeline need different blend equations.
         */
        enum class Blend
        {
            Opaque,             ///< blending off, straight overwrite.
            AlphaBlend,         ///< non-premultiplied alpha: src*srcA + dst*(1-srcA)
            PremultipliedAlpha, ///< src*1 + dst*(1-srcA). Use when the shader outputs premultiplied colour.
            Additive,           ///< src*srcA + dst*1
            Multiply,           ///< src*dst
            Screen,             ///< src + dst - src*dst
            Custom              ///< use `Desc::blendStates` as-is (exactly one per colour attachment)
        };

        /// Everything about a graphics pipeline except where it renders to.
        struct Desc
        {
            std::filesystem::path shaderPath;
            std::vector<Shader::VertexInput> vertexInputs;
            std::vector<Shader::Define> defines;
            Depth depth                     = Depth::ReadWrite;
            RHI::PrimitiveTopology topology = RHI::PrimitiveTopology::TriangleList;
            RHI::PolygonMode polygonMode    = RHI::PolygonMode::Fill;
            RHI::CullMode cullMode          = RHI::CullMode::Back;
            RHI::FrontFace frontFace        = RHI::FrontFace::CounterClockwise;
            /// Extra bind layouts appended after set 0 (own) and set 1 (shared samplers), in order.
            std::vector<RHI::RhiBindLayout> additionalLayouts;
            Blend blend = Blend::PremultipliedAlpha;
            /// Only consulted when blend == Custom: exactly one entry per colour attachment.
            std::vector<RHI::BlendAttachment> blendStates;
            /// Control points per patch; only used when the shader has tessellation stages (topology is then forced
            /// to PatchList). 0 = 3.
            uint32_t patchControlPoints = 0;
        };

        /// One blend attachment for a preset; start from this when building a Custom vector.
        [[nodiscard]] static RHI::BlendAttachment
        MakeBlendAttachmentState(Blend preset, RHI::ColorWriteMask writeMask = RHI::ColorWriteMask::All);

        RhiRenderPipeline(RenderTargetFormats targets, Desc desc);
        ~RhiRenderPipeline() override = default; // Pipeline destroys the RHI objects

        [[nodiscard]] const Shader *GetShader() const override { return shader_.get(); }
        [[nodiscard]] bool IsCompute() const override { return false; }

        [[nodiscard]] const RenderTargetFormats &GetTargets() const { return targets_; }
        [[nodiscard]] const Desc &GetDesc() const { return desc_; }
        [[nodiscard]] const std::filesystem::path &GetShaderPath() const { return desc_.shaderPath; }
        [[nodiscard]] const std::vector<Shader::VertexInput> &GetVertexInputs() const { return desc_.vertexInputs; }
        [[nodiscard]] const std::vector<Shader::Define> &GetDefines() const { return desc_.defines; }
        [[nodiscard]] Depth GetDepth() const { return desc_.depth; }
        [[nodiscard]] Blend GetBlend() const { return desc_.blend; }
        [[nodiscard]] RHI::PrimitiveTopology GetTopology() const { return desc_.topology; }
        [[nodiscard]] RHI::PolygonMode GetPolygonMode() const { return desc_.polygonMode; }
        [[nodiscard]] RHI::CullMode GetCullMode() const { return desc_.cullMode; }
        [[nodiscard]] RHI::FrontFace GetFrontFace() const { return desc_.frontFace; }
        [[nodiscard]] bool HasTessellation() const { return hasTessellation_; }
        [[nodiscard]] bool HasGeometry() const { return hasGeometry_; }
        [[nodiscard]] uint32_t GetPatchControlPoints() const { return desc_.patchControlPoints; }

    private:
        void CreateShaderProgram();
        void CreatePipeline();

        Desc desc_;
        RenderTargetFormats targets_;
        std::shared_ptr<Shader> shader_;
        bool hasTessellation_ = false;
        bool hasGeometry_     = false;
    };
} // namespace SF::Engine
