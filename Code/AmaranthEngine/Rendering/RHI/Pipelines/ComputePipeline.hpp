#pragma once

#include <LowLevel/FileSystem/File.hpp>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <Math/Math.hpp>
#include <Rendering/RHI/Shaders/Shader.hpp>

#include "Pipeline.hpp"

namespace Amaranth
{
    /**
     * @brief A compute pipeline built on the RHI. Bind set 0 comes from shader reflection, set 1 is the shared
     * sampler set, further sets from `additionalLayouts`. Construction throws std::runtime_error on failure.
     */
    class ComputePipeline : public Pipeline
    {
    public:
        /**
         * @param shaderStage The .shader file to load.
         * @param defines Preprocessor defines.
         * @param additionalLayouts Extra bind layouts appended after set 0 (own) and set 1 (shared samplers),
         *        e.g. a bindless or per-dispatch set.
         * @param localSize Fallback workgroup size used by Dispatch() when the shader reflection doesn't report one.
         *        Must be non-zero in every component.
         * @param entry Entry point name; empty = the file's first compute entry point.
         */
        explicit ComputePipeline(const File &shaderStage, std::vector<Shader::Define> defines = {},
                                 std::vector<RHI::RhiBindLayout> additionalLayouts = {},
                                 Ui8Vec3 localSize = {16, 16, 1}, std::string entry = {});

        ~ComputePipeline() override = default; // Pipeline destroys the RHI objects

        /// Dispatches ceil(extent / localSize) groups in all 3 dimensions. A zero component of `localSize` (the
        /// default) uses the shader's reflected local size, falling back to the constructor's.
        /// `extent` is in invocations (pixels/texels), so it needs 32 bits: it used to be a Ui8Vec3, which silently
        /// wrapped every size modulo 256 (1920x1017 -> 128x249) and left the passes confined to a corner.
        void Dispatch(RHI::CommandList &cmd, const UVec3 &extent, const Ui8Vec3 &localSize = {}) const;

        /// Dispatches an explicit group count.
        void DispatchGroups(RHI::CommandList &cmd, uint32_t x, uint32_t y = 1, uint32_t z = 1) const
        {
            cmd.Dispatch(x, y, z);
        }

        /// Hot reload: swaps in new SPIR-V and rebuilds the pipeline object. The bind layouts are kept, so the new
        /// shader must declare the same set-0 bindings. On failure the old pipeline stays in use.
        bool ReloadShader(std::span<const uint32_t> newSpirv);

        [[nodiscard]] const Shader *GetShader() const override { return shader_.get(); }
        [[nodiscard]] bool IsCompute() const override { return true; }

        [[nodiscard]] const File &GetShaderStage() const { return shaderStage_; }
        [[nodiscard]] const std::string &GetEntry() const { return entry_; }
        [[nodiscard]] const std::vector<Shader::Define> &GetDefines() const { return defines_; }
        [[nodiscard]] const Ui8Vec3 &GetLocalSize() const { return localSize_; }

    private:
        void CreateShaderProgram();
        [[nodiscard]] RHI::Expected<RHI::RhiPipeline> MakePipeline() const;

        File shaderStage_; // by value: only its path is used; a reference member would dangle for `"x"_asset` temporaries
        std::vector<Shader::Define> defines_;
        std::vector<RHI::RhiBindLayout> additionalLayouts_;
        Ui8Vec3 localSize_;
        std::string entry_;

        std::shared_ptr<Shader> shader_;
    };
} // namespace Amaranth
