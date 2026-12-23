#include "Shader.hpp"

#include <algorithm>
#include <fstream>

#include <Engine/Log/Log.hpp>
#include <Rendering/RHI/Shaders/Parser/Parser.hpp>

namespace Amaranth
{
    namespace
    {
        // Canonical graphics stage order. Vulkan doesn't care, but a stable order keeps reflection merging
        // (and therefore bind layouts) deterministic.
        constexpr RHI::ShaderStage kGraphicsOrder[] = {RHI::ShaderStage::Vertex, RHI::ShaderStage::TessControl,
                                                       RHI::ShaderStage::TessEval, RHI::ShaderStage::Geometry,
                                                       RHI::ShaderStage::Fragment};

        uint32_t VertexFormatBytes(RHI::VertexFormat f)
        {
            using F = RHI::VertexFormat;
            switch (f)
            {
                case F::Float:
                case F::UInt:
                case F::SInt:
                case F::UByte4Norm:
                case F::UByte4:
                case F::Half2:
                    return 4;
                case F::Float2:
                case F::UInt2:
                case F::SInt2:
                case F::Half4:
                    return 8;
                case F::Float3:
                case F::UInt3:
                case F::SInt3:
                    return 12;
                case F::Float4:
                case F::UInt4:
                case F::SInt4:
                    return 16;
            }
            return 0;
        }

        std::vector<uint32_t> ReadSpirvFile(const std::filesystem::path &path)
        {
            std::ifstream file(path, std::ios::ate | std::ios::binary);
            if (!file.is_open())
            {
                Log::Error("Failed to open shader file: {}", path.string());
                return {};
            }
            const auto fileSize = static_cast<size_t>(file.tellg());
            std::vector<uint32_t> buffer(fileSize / sizeof(uint32_t));
            file.seekg(0);
            file.read(reinterpret_cast<char *>(buffer.data()),
                      static_cast<std::streamsize>(buffer.size() * sizeof(uint32_t)));
            return buffer;
        }
    } // namespace

    Shader::Shader(const char *debugName) : debugName_(debugName ? debugName : "") {}

    namespace
    {
        std::shared_ptr<Shader> FailLoad(std::string message, std::string *error)
        {
            Log::Error("{}", message);
            if (error)
                *error = std::move(message);
            return nullptr;
        }
    } // namespace

    std::shared_ptr<Shader> Shader::CreateGraphicsFromAsset(std::string_view assetPath,
                                                            const std::vector<Define> &defines, std::string *error)
    {
        const std::string path(assetPath);

        Shaders::ShaderParser parser;
        const auto parsed = parser.ParseAsset(path);
        if (!parsed)
            return FailLoad("Failed to load shader '" + path + "': " + parser.GetLastError(), error);

        auto compiled = parser.CompileAll(*parsed, defines);
        if (!compiled)
            return FailLoad("Failed to compile shader '" + path + "': " + parser.GetLastError(), error);

        // Which optional stages exist (tessellation, geometry, ...) is derived from the file, not from flags the
        // caller has to keep in sync.
        std::vector<StageBinary> stageList;
        for (auto &c: *compiled)
        {
            if (c.stage == Shaders::ShaderStage::Compute)
                continue; // compute entries in the same file aren't consumed by a graphics pipeline

            const RHI::ShaderStage stage = Shaders::toRhiStage(c.stage);
            auto existing = std::ranges::find_if(stageList, [stage](const StageBinary &s) { return s.stage == stage; });
            if (existing != stageList.end())
            {
                Log::Warning("Shader '{}' defines more than one {} entry point; using the last one", path,
                             Shaders::stageToString(c.stage));
                existing->spirv = std::move(c.spirv);
            } else
            {
                stageList.push_back({.stage = stage, .spirv = std::move(c.spirv)});
            }
        }

        const auto has = [&](RHI::ShaderStage s)
        { return std::ranges::any_of(stageList, [s](const StageBinary &b) { return b.stage == s; }); };

        if (!has(RHI::ShaderStage::Vertex) || !has(RHI::ShaderStage::Fragment))
            return FailLoad("Graphics shader '" + path + "' requires both vertex and fragment entry points", error);
        if (has(RHI::ShaderStage::TessControl) != has(RHI::ShaderStage::TessEval))
            return FailLoad("Shader '" + path + "': tessellation requires both control and evaluation stages", error);

        const std::string name = std::filesystem::path(path).filename().string();
        auto shader            = CreateFromStages(stageList, name.c_str());
        if (!shader)
            return FailLoad("Failed to create RHI shader modules for '" + path + "'", error);
        return shader;
    }

    std::shared_ptr<Shader> Shader::CreateComputeFromAsset(std::string_view assetPath,
                                                           const std::vector<Define> &defines, const std::string &entry,
                                                           std::string *error)
    {
        const std::string path(assetPath);

        Shaders::ShaderParser parser;
        const auto parsed = parser.ParseAsset(path);
        if (!parsed)
            return FailLoad("Failed to load compute shader '" + path + "': " + parser.GetLastError(), error);

        const auto compiled = parser.Compile(*parsed, Shaders::ShaderStage::Compute, defines, entry);
        if (!compiled)
            return FailLoad("Failed to compile compute shader '" + path + "': " + parser.GetLastError(), error);

        const std::string name = std::filesystem::path(path).filename().string();
        auto shader            = CreateComputeFromSPIRV(compiled->spirv, name.c_str());
        if (!shader)
            return FailLoad("Failed to create RHI compute shader for '" + path + "'", error);
        return shader;
    }

    Shader::~Shader() { Cleanup(); }

    void Shader::Cleanup()
    {
        if (RHI::HasMainDevice())
            for (const Module &m: modules_)
                if (m.handle)
                    RHI::MainDevice().Destroy(m.handle);
        modules_.clear();
        handles_.clear();
    }

    bool Shader::AddModule(std::span<const uint32_t> spirv, RHI::ShaderStage stage)
    {
        if (spirv.empty())
        {
            Log::Error("Shader '{}': empty SPIR-V for a stage", debugName_);
            return false;
        }

        RHI::ShaderDesc desc;
        desc.stage      = stage;
        desc.bytecode   = std::as_bytes(spirv);
        desc.entryPoint = "main";
        desc.debugName  = debugName_.empty() ? nullptr : debugName_.c_str();

        auto created = RHI::MainDevice().CreateShader(desc);
        if (!created)
        {
            Log::Error("Shader '{}': module creation failed: {}", debugName_, RHI::ToString(created.error()));
            return false;
        }

        modules_.push_back({stage, *created});
        handles_.push_back(*created);
        return true;
    }

    std::shared_ptr<Shader> Shader::CreateFromStages(std::span<const StageBinary> stages, const char *debugName)
    {
        auto shader = std::shared_ptr<Shader>(new Shader(debugName));

        size_t consumed = 0;
        for (const RHI::ShaderStage stage: kGraphicsOrder)
        {
            const StageBinary *found = nullptr;
            for (const StageBinary &s: stages)
            {
                if (s.stage != stage)
                    continue;
                if (found)
                {
                    Log::Error("Shader::CreateFromStages: duplicate stage {}", static_cast<int>(stage));
                    return nullptr;
                }
                found = &s;
            }
            if (!found)
                continue;
            if (!shader->AddModule(found->spirv, stage))
                return nullptr;
            ++consumed;
        }

        if (consumed != stages.size())
        {
            Log::Error("Shader::CreateFromStages: unsupported stage in graphics shader");
            return nullptr;
        }

        shader->RebuildReflection();
        return shader;
    }

    // std::optional params?
    std::shared_ptr<Shader> Shader::CreateFromSPIRV(const std::vector<uint32_t> &vertSpirv,
                                                    const std::vector<uint32_t> &fragSpirv,
                                                    const std::vector<uint32_t> &tessCtrlSpirv,
                                                    const std::vector<uint32_t> &tessEvalSpirv,
                                                    const std::vector<uint32_t> &geomSpirv, const char *debugName)
    {
        std::vector<StageBinary> stages;
        stages.push_back({RHI::ShaderStage::Vertex, vertSpirv});
        if (!tessCtrlSpirv.empty())
            stages.push_back({RHI::ShaderStage::TessControl, tessCtrlSpirv});
        if (!tessEvalSpirv.empty())
            stages.push_back({RHI::ShaderStage::TessEval, tessEvalSpirv});
        if (!geomSpirv.empty())
            stages.push_back({RHI::ShaderStage::Geometry, geomSpirv});
        stages.push_back({RHI::ShaderStage::Fragment, fragSpirv});
        return CreateFromStages(stages, debugName);
    }

    std::shared_ptr<Shader> Shader::CreateComputeFromSPIRV(const std::vector<uint32_t> &computeSpirv,
                                                           const char *debugName)
    {
        auto shader = std::shared_ptr<Shader>(new Shader(debugName));
        if (!shader->AddModule(computeSpirv, RHI::ShaderStage::Compute))
            return nullptr;
        shader->RebuildReflection();
        return shader;
    }

    std::shared_ptr<Shader> Shader::CreateFromFile(const std::filesystem::path &vertPath,
                                                   const std::filesystem::path &fragPath)
    {
        const auto vertSpirv = ReadSpirvFile(vertPath);
        const auto fragSpirv = ReadSpirvFile(fragPath);
        if (vertSpirv.empty() || fragSpirv.empty())
            return nullptr;
        return CreateFromSPIRV(vertSpirv, fragSpirv, {}, {}, {}, vertPath.string().c_str());
    }

    void Shader::RebuildReflection()
    {
        uniforms_.clear();
        uniformBlocks_.clear();
        attributes_.clear();
        descriptorLocations_.clear();
        descriptorSizes_.clear();
        descriptorTypes_.clear();
        bindingKeys_.clear();
        pushRange_             = {};
        localSize_             = {0, 0, 0};
        lastDescriptorBinding_ = 0;

        RHI::Device &dev = RHI::MainDevice();

        for (const Module &m: modules_)
        {
            const RHI::ShaderReflection *r = dev.GetShaderReflection(m.handle);
            if (!r || !r->valid)
            {
                Log::Warning("Shader '{}': reflection unavailable for a stage; pipeline validation is skipped",
                             debugName_);
                continue;
            }

            // ---- bindings -> uniforms
            for (const RHI::ReflectedBinding &b: r->bindings)
            {
                uint32_t blockSize = 0;
                for (const RHI::ReflectedBlock &blk: r->blocks)
                    if (blk.set == b.set && blk.binding == b.binding)
                        blockSize = blk.size;

                UniformInfo info{
                        .binding = b.binding, .offset = 0, .size = blockSize, .type = b.type, .stages = b.stages};

                auto [it, inserted] = uniforms_.try_emplace(b.name, info);
                if (inserted)
                {
                    descriptorLocations_[b.name] = b.binding;
                    descriptorSizes_[b.name]     = blockSize;
                } else
                {
                    it->second.stages |= b.stages;
                }
                descriptorTypes_[b.binding] = b.type;
                lastDescriptorBinding_      = std::max(lastDescriptorBinding_, b.binding);
                bindingKeys_.insert((static_cast<uint64_t>(b.set) << 32) | b.binding);
            }

            // ---- uniform / storage blocks
            for (const RHI::ReflectedBlock &blk: r->blocks)
            {
                const auto type = blk.type == RHI::DescriptorType::StorageBuffer ||
                                                  blk.type == RHI::DescriptorType::StorageBufferDynamic
                                          ? UniformBlock::Type::Storage
                                          : UniformBlock::Type::Uniform;

                auto [it, inserted] = uniformBlocks_.try_emplace(
                        blk.name, UniformBlock(static_cast<int32_t>(blk.binding), static_cast<int32_t>(blk.size),
                                               blk.stages, type));
                if (!inserted)
                {
                    it->second.stages |= blk.stages;
                    continue;
                }
                for (const RHI::ReflectedMember &mem: blk.members)
                    it->second.uniforms[mem.name] = UniformInfo{.binding = 0,
                                                                .offset  = mem.offset,
                                                                .size    = mem.size,
                                                                .type    = RHI::DescriptorType::UniformBuffer,
                                                                .stages  = blk.stages};
            }

            // ---- push constants (merged range + a Push-type block so PushHandler can look members up)
            if (r->pushConstants.size > 0)
            {
                if (pushRange_.size == 0)
                {
                    pushRange_ = r->pushConstants;
                } else
                {
                    const uint32_t lo = std::min(pushRange_.offset, r->pushConstants.offset);
                    const uint32_t hi = std::max(pushRange_.offset + pushRange_.size,
                                                 r->pushConstants.offset + r->pushConstants.size);
                    pushRange_.stages |= r->pushConstants.stages;
                    pushRange_.offset = lo;
                    pushRange_.size   = hi - lo;
                }

                const std::string name = r->pushConstantName.empty() ? "push_constants" : r->pushConstantName;
                auto [it, inserted]    = uniformBlocks_.try_emplace(
                        name, UniformBlock(-1, static_cast<int32_t>(pushRange_.offset + pushRange_.size),
                                           r->pushConstants.stages, UniformBlock::Type::Push));
                if (inserted)
                {
                    for (const RHI::ReflectedMember &mem: r->pushConstantMembers)
                        it->second.uniforms[mem.name] = UniformInfo{.binding = 0,
                                                                    .offset  = mem.offset,
                                                                    .size    = mem.size,
                                                                    .type    = RHI::DescriptorType::UniformBuffer,
                                                                    .stages  = r->pushConstants.stages};
                } else
                {
                    it->second.stages |= r->pushConstants.stages;
                    it->second.size = static_cast<int32_t>(pushRange_.offset + pushRange_.size);
                }
            }

            // ---- vertex inputs
            for (const RHI::ReflectedVertexInput &in: r->vertexInputs)
                attributes_[in.name] = Attribute(0, static_cast<int32_t>(in.location),
                                                 static_cast<int32_t>(VertexFormatBytes(in.format)), in.format);

            // ---- compute local size
            if (m.stage == RHI::ShaderStage::Compute)
                localSize_ = {r->localSize[0], r->localSize[1], r->localSize[2]};
        }
    }

    RHI::RhiShader Shader::GetHandle(RHI::ShaderStage stage) const
    {
        for (const Module &m: modules_)
            if (m.stage == stage)
                return m.handle;
        return {};
    }

    bool Shader::HasStage(RHI::ShaderStage stage) const
    {
        return std::ranges::any_of(modules_, [stage](const Module &m) { return m.stage == stage; });
    }

    std::optional<uint32_t> Shader::GetDescriptorLocation(const std::string &name) const
    {
        auto it = descriptorLocations_.find(name);
        return it != descriptorLocations_.end() ? std::optional(it->second) : std::nullopt;
    }

    std::optional<uint32_t> Shader::GetDescriptorSize(const std::string &name) const
    {
        auto it = descriptorSizes_.find(name);
        return it != descriptorSizes_.end() ? std::optional(it->second) : std::nullopt;
    }

    std::optional<UniformInfo> Shader::GetUniform(const std::string &name) const
    {
        auto it = uniforms_.find(name);
        return it != uniforms_.end() ? std::optional(it->second) : std::nullopt;
    }

    std::optional<Shader::UniformBlock> Shader::GetUniformBlock(const std::string &name) const
    {
        auto it = uniformBlocks_.find(name);
        return it != uniformBlocks_.end() ? std::optional(it->second) : std::nullopt;
    }

    std::optional<Shader::Attribute> Shader::GetAttribute(const std::string &name) const
    {
        auto it = attributes_.find(name);
        return it != attributes_.end() ? std::optional(it->second) : std::nullopt;
    }

    std::optional<RHI::DescriptorType> Shader::GetDescriptorType(uint32_t binding) const
    {
        auto it = descriptorTypes_.find(binding);
        return it != descriptorTypes_.end() ? std::optional(it->second) : std::nullopt;
    }

    bool Shader::HasBinding(uint32_t set, uint32_t binding) const
    {
        return bindingKeys_.contains((static_cast<uint64_t>(set) << 32) | binding);
    }

    bool Shader::Reload(std::span<const uint32_t> newSpirv, RHI::ShaderStage stage)
    {
        auto it = std::ranges::find_if(modules_, [stage](const Module &m) { return m.stage == stage; });
        if (it == modules_.end())
        {
            Log::Error("Shader '{}': reload of a stage this shader doesn't have", debugName_);
            return false;
        }

        RHI::ShaderDesc desc;
        desc.stage      = stage;
        desc.bytecode   = std::as_bytes(newSpirv);
        desc.entryPoint = "main";
        desc.debugName  = debugName_.empty() ? nullptr : debugName_.c_str();

        auto created = RHI::MainDevice().CreateShader(desc);
        if (!created)
        {
            Log::Error("Shader '{}': reload failed: {}", debugName_, RHI::ToString(created.error()));
            return false;
        }

        RHI::MainDevice().Destroy(it->handle); // deferred: safe while frames are in flight
        it->handle = *created;

        handles_.clear();
        for (const Module &m: modules_)
            handles_.push_back(m.handle);

        RebuildReflection();
        return true;
    }
} // namespace Amaranth
