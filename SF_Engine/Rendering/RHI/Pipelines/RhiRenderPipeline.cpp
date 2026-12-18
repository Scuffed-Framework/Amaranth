#include "RhiRenderPipeline.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

#include <Engine/Engine.hpp>
#include <Engine/Log/Log.hpp>
#include <Rendering/RHI/Shaders/Parser/Parser.hpp>

namespace SF::Engine
{
    RHI::BlendAttachment RhiRenderPipeline::MakeBlendAttachmentState(Blend preset, RHI::ColorWriteMask writeMask)
    {
        using BF = RHI::BlendFactor;

        RHI::BlendAttachment s;
        s.writeMask = writeMask;
        s.colorOp   = RHI::BlendOp::Add;
        s.alphaOp   = RHI::BlendOp::Add;

        switch (preset)
        {
            case Blend::AlphaBlend: // out = src*srcA + dst*(1-srcA)
                s.enable   = true;
                s.srcColor = BF::SrcAlpha;
                s.dstColor = BF::OneMinusSrcAlpha;
                s.srcAlpha = BF::One;
                s.dstAlpha = BF::OneMinusSrcAlpha;
                break;
            case Blend::PremultipliedAlpha: // out = src + dst*(1-srcA)
                s.enable   = true;
                s.srcColor = BF::One;
                s.dstColor = BF::OneMinusSrcAlpha;
                s.srcAlpha = BF::One;
                s.dstAlpha = BF::OneMinusSrcAlpha;
                break;
            case Blend::Additive: // out = src*srcA + dst
                s.enable   = true;
                s.srcColor = BF::SrcAlpha;
                s.dstColor = BF::One;
                s.srcAlpha = BF::One;
                s.dstAlpha = BF::One;
                break;
            case Blend::Multiply: // out = src*dst
                s.enable   = true;
                s.srcColor = BF::DstColor;
                s.dstColor = BF::Zero;
                s.srcAlpha = BF::DstAlpha;
                s.dstAlpha = BF::Zero;
                break;
            case Blend::Screen: // out = src + dst - src*dst
                s.enable   = true;
                s.srcColor = BF::One;
                s.dstColor = BF::OneMinusSrcColor;
                s.srcAlpha = BF::One;
                s.dstAlpha = BF::OneMinusSrcAlpha;
                break;
            case Blend::Opaque:
            case Blend::Custom: // callers on Custom supply blendStates; this is a safe fallback
            default:
                s.enable   = false;
                s.srcColor = BF::One;
                s.dstColor = BF::Zero;
                s.srcAlpha = BF::One;
                s.dstAlpha = BF::Zero;
                break;
        }
        return s;
    }

    RhiRenderPipeline::RhiRenderPipeline(RenderTargetFormats targets, Desc desc) :
        desc_(std::move(desc)), targets_(std::move(targets))
    {
        std::stable_sort(desc_.vertexInputs.begin(), desc_.vertexInputs.end());

        CreateShaderProgram();
        BuildLayouts(*shader_, desc_.additionalLayouts, /*updateAfterBind=*/true, desc_.shaderPath.filename().string().c_str());
        CreatePipeline();
    }

    void RhiRenderPipeline::CreateShaderProgram()
    {
        Shaders::ShaderParser parser;
        const auto parsedOpt = parser.parse((GetExecutablePath() / desc_.shaderPath).string());
        if (!parsedOpt)
            throw std::runtime_error("Failed to parse shader '" + desc_.shaderPath.string() +
                                     "': " + parser.getLastError());

        auto compiledOpt = parser.compileAll(*parsedOpt, desc_.defines);
        if (!compiledOpt)
            throw std::runtime_error("Failed to compile shader '" + desc_.shaderPath.string() +
                                     "': " + parser.getLastError());

        // Collect every graphics stage the .shader file defines. Which optional stages exist (tessellation,
        // geometry, ...) is derived from the file, not from flags the caller has to keep in sync.
        std::vector<Shader::StageBinary> stageList;
        for (auto &c: *compiledOpt)
        {
            if (c.stage == Shaders::ShaderStage::Compute)
                continue; // compute entries in the same file aren't consumed by a graphics pipeline

            const RHI::ShaderStage stage = Shaders::toRhiStage(c.stage);
            auto existing = std::ranges::find_if(stageList, [stage](const Shader::StageBinary &s)
                                                 { return s.stage == stage; });
            if (existing != stageList.end())
            {
                Log::Warning("Shader '{}' defines more than one {} entry point; using the last one",
                             desc_.shaderPath.string(), Shaders::stageToString(c.stage));
                existing->spirv = std::move(c.spirv);
            } else
            {
                stageList.push_back({.stage = stage, .spirv = std::move(c.spirv)});
            }
        }

        const auto has = [&](RHI::ShaderStage s)
        { return std::ranges::any_of(stageList, [s](const Shader::StageBinary &b) { return b.stage == s; }); };

        if (!has(RHI::ShaderStage::Vertex) || !has(RHI::ShaderStage::Fragment))
            throw std::runtime_error("Graphics pipeline '" + desc_.shaderPath.string() +
                                     "' requires both vertex and fragment shaders");
        if (has(RHI::ShaderStage::TessControl) != has(RHI::ShaderStage::TessEval))
            throw std::runtime_error("Tessellation requires both control and evaluation stages");

        const std::string name = desc_.shaderPath.filename().string();
        shader_                = Shader::CreateFromStages(stageList, name.c_str());
        if (!shader_)
            throw std::runtime_error("Failed to create RHI shader modules for '" + desc_.shaderPath.string() + "'");

        hasTessellation_ = shader_->HasStage(RHI::ShaderStage::TessControl);
        hasGeometry_     = shader_->HasStage(RHI::ShaderStage::Geometry);
    }

    void RhiRenderPipeline::CreatePipeline()
    {
        RHI::Device &dev = RHI::MainDevice();

        // ---- topology / tessellation (resolved before anything reads the topology)
        if (hasTessellation_)
        {
            if (desc_.topology != RHI::PrimitiveTopology::PatchList)
            {
                Log::Warning("Tessellation shader present; overriding topology to PatchList");
                desc_.topology = RHI::PrimitiveTopology::PatchList;
            }
            if (desc_.patchControlPoints == 0)
                desc_.patchControlPoints = 3; // triangle domain default; pass 4 for quads, etc.
        } else if (desc_.topology == RHI::PrimitiveTopology::PatchList)
        {
            throw std::runtime_error("PatchList topology requires tessellation control + evaluation stages");
        }

        // ---- vertex inputs: later inputs' attribute locations are shifted past the earlier ones
        std::vector<RHI::VertexBinding> bindings;
        std::vector<RHI::VertexAttribute> attributes;
        uint32_t lastAttribute = 0;
        for (const auto &input: desc_.vertexInputs)
        {
            for (const auto &b: input.GetBindingDescriptions())
                bindings.push_back(b);

            for (const auto &a: input.GetAttributeDescriptions())
            {
                auto &out = attributes.emplace_back(a);
                out.location += lastAttribute;
            }
            if (!input.GetAttributeDescriptions().empty())
                lastAttribute = attributes.back().location + 1;
        }

        RHI::GraphicsPipelineDesc gd;

        // ---- shaders
        const auto handles = shader_->GetHandles();
        for (const RHI::RhiShader h: handles)
            gd.shaders[gd.shaderCount++] = h;

        gd.layout           = layoutDesc_;
        gd.vertexBindings   = bindings;
        gd.vertexAttributes = attributes;
        gd.topology         = desc_.topology;
        gd.patchControlPoints = desc_.patchControlPoints;

        // ---- raster
        gd.raster.polygonMode = desc_.polygonMode;
        gd.raster.cullMode    = desc_.cullMode;
        gd.raster.frontFace   = desc_.frontFace;

        // ---- depth (reverse-Z: GreaterEqual). Depth::Write writes without testing, as it always has here.
        gd.depthStencil.depthCompare = RHI::CompareOp::GreaterEqual;
        const int depthBits          = static_cast<int>(desc_.depth);
        gd.depthStencil.depthTest    = (depthBits & static_cast<int>(Depth::Read)) != 0;
        gd.depthStencil.depthWrite   = (depthBits & static_cast<int>(Depth::Write)) != 0;

        // ---- formats
        const size_t colorCount = targets_.color.size();
        if (colorCount > RHI::kMaxColorAttachments)
            throw std::runtime_error("Too many colour attachments for pipeline '" + desc_.shaderPath.string() + "'");
        for (size_t i = 0; i < colorCount; ++i)
            gd.formats.color[i] = targets_.color[i];
        gd.formats.colorCount   = static_cast<uint32_t>(colorCount);
        gd.formats.depthStencil = targets_.depth;
        gd.formats.samples      = targets_.samples;

        // ---- blend: one state per colour attachment
        if (desc_.blend == Blend::Custom)
        {
            if (desc_.blendStates.size() != colorCount)
                throw std::runtime_error("RenderPipeline: Blend::Custom requires exactly " +
                                         std::to_string(colorCount) + " entries in blendStates (got " +
                                         std::to_string(desc_.blendStates.size()) + ")");
            for (size_t i = 0; i < colorCount; ++i)
                gd.blend[i] = desc_.blendStates[i];
        } else
        {
            const RHI::BlendAttachment preset = MakeBlendAttachmentState(desc_.blend);
            for (size_t i = 0; i < colorCount; ++i)
                gd.blend[i] = preset;
        }

        const std::string name = desc_.shaderPath.filename().string();
        gd.debugName           = name.c_str();

        auto created = dev.CreateGraphicsPipeline(gd);
        if (!created)
            throw std::runtime_error("CreateGraphicsPipeline failed for '" + desc_.shaderPath.string() +
                                     "': " + RHI::ToString(created.error()));
        pipeline_ = *created;
    }
} // namespace SF::Engine
