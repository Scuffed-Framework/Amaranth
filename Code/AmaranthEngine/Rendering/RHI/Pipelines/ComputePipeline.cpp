#include "ComputePipeline.hpp"

#include <stdexcept>

#include <Engine/Log/Log.hpp>

namespace Amaranth
{
    ComputePipeline::ComputePipeline(const File &shaderStage, std::vector<Shader::Define> defines,
                                     std::vector<RHI::RhiBindLayout> additionalLayouts, const Ui8Vec3 localSize,
                                     std::string entry) :
        shaderStage_(shaderStage), defines_(std::move(defines)),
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
        // The File carries the ARP asset path it was opened with; the shader is (re)loaded through the ARP from it.
        const std::string assetPath = shaderStage_.GetPath().generic_string();
        Log::Info("Loading compute shader: {}", assetPath);

        std::string error;
        shader_ = Shader::CreateComputeFromAsset(assetPath, defines_, entry_, &error);
        if (!shader_)
            throw std::runtime_error(error);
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

    void ComputePipeline::Dispatch(RHI::CommandList &cmd, const UVec3 &extent, const Ui8Vec3 &localSize) const
    {
        Ui8Vec3 local = localSize;
        if (local.x == 0 || local.y == 0 || local.z == 0)
        {
            const auto &reflected = shader_->GetLocalSize();
            local = reflected[0] && reflected[1] && reflected[2] ? Ui8Vec3{reflected[0], reflected[1], reflected[2]}
                                                                 : localSize_;
        }

        cmd.Dispatch(Mathematics::CeilDiv(extent.x, static_cast<uint32_t>(local.x)),
                     Mathematics::CeilDiv(extent.y, static_cast<uint32_t>(local.y)),
                     Mathematics::CeilDiv(extent.z, static_cast<uint32_t>(local.z)));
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
} // namespace Amaranth
