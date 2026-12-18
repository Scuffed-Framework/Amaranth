#include "ComputePipeline.hpp"

#include <stdexcept>

#include <Engine/Engine.hpp>
#include <Engine/Log/Log.hpp>
#include <Rendering/RHI/Shaders/Parser/Parser.hpp>

namespace SF::Engine
{
    ComputePipeline::ComputePipeline(const File &shaderStage, std::vector<Shader::Define> defines,
                                     std::vector<RHI::RhiBindLayout> additionalLayouts, const Ui8Vec3 localSize,
                                     std::string entry) :
        shaderStage_(std::move(shaderStage)), defines_(std::move(defines)),
        additionalLayouts_(std::move(additionalLayouts)), localSize_(localSize), entry_(std::move(entry))
    {
        if (localSize_.x == 0 || localSize_.y == 0 || localSize_.z == 0)
            throw std::runtime_error("ComputePipeline: localSize components must be non-zero");

        CreateShaderProgram();
        // Compute sets are plain (not update-after-bind), as before.
        BuildLayouts(*shader_, additionalLayouts_, /*updateAfterBind=*/false, shaderStage_.GetName().c_str());

        auto created = MakePipeline();
        if (!created)
            throw std::runtime_error("CreateComputePipeline failed for '" + shaderStage_.GetName() +
                                     "': " + RHI::ToString(created.error()));
        pipeline_ = *created;
    }

    void ComputePipeline::CreateShaderProgram()
    {
        Shaders::ShaderParser parser;
        Log::Info("Loading compute shader: {}", shaderStage_.GetName());

        const auto parsedOpt = parser.parse(File::OpenAsset(shaderStage_.GetName()).ReadAllText());
        if (!parsedOpt)
            throw std::runtime_error("Failed to parse compute shader '" + shaderStage_.GetName() +
                                     "': " + parser.getLastError());

        const auto compiledOpt = parser.compile(*parsedOpt, Shaders::ShaderStage::Compute, defines_, entry_);
        if (!compiledOpt)
            throw std::runtime_error("Failed to compile compute shader '" + shaderStage_.GetName() +
                                     "': " + parser.getLastError());

        const std::string name = shaderStage_.GetName();
        shader_                = Shader::CreateComputeFromSPIRV(compiledOpt->spirv, name.c_str());
        if (!shader_)
            throw std::runtime_error("Failed to create RHI compute shader for '" + shaderStage_.GetName() + "'");
    }

    RHI::Expected<RHI::RhiPipeline> ComputePipeline::MakePipeline() const
    {
        const std::string name = shaderStage_.GetName();

        RHI::ComputePipelineDesc desc;
        desc.shader    = shader_->GetHandle(RHI::ShaderStage::Compute);
        desc.layout    = layoutDesc_;
        desc.debugName = name.c_str();
        return RHI::MainDevice().CreateComputePipeline(desc);
    }

    void ComputePipeline::Dispatch(RHI::CommandList &cmd, const Ui8Vec3 &extent, const Ui8Vec3 &localSize) const
    {
        Ui8Vec3 local = localSize;
        if (local.x == 0 || local.y == 0 || local.z == 0)
        {
            const auto &reflected = shader_->GetLocalSize();
            local = reflected[0] && reflected[1] && reflected[2] ? Ui8Vec3{reflected[0], reflected[1], reflected[2]}
                                                                 : localSize_;
        }

        cmd.Dispatch(Mathematics::CeilDiv(extent.x, local.x), Mathematics::CeilDiv(extent.y, local.y),
                     Mathematics::CeilDiv(extent.z, local.z));
    }

    bool ComputePipeline::ReloadShader(std::span<const uint32_t> newSpirv)
    {
        if (!shader_->Reload(newSpirv, RHI::ShaderStage::Compute))
            return false;

        auto created = MakePipeline();
        if (!created)
        {
            Log::Error("ComputePipeline reload failed for '{}': {} (keeping the previous pipeline)",
                       shaderStage_.GetName(), RHI::ToString(created.error()));
            return false;
        }

        DestroyPipeline(); // deferred: safe while frames using the old pipeline are in flight
        pipeline_ = *created;
        return true;
    }
} // namespace SF::Engine
