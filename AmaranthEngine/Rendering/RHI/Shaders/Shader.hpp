#pragma once

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <Math/Math.hpp>
#include <Rendering/RHI/Device.hpp>
#include <Rendering/RHI/ShaderReflection.hpp>

#ifdef None
    #undef None
#endif

namespace Amaranth
{
    struct UniformInfo
    {
        uint32_t binding         = 0;
        uint32_t offset          = 0;
        uint32_t size            = 0;
        RHI::DescriptorType type = RHI::DescriptorType::UniformBuffer;
        RHI::ShaderStage stages  = RHI::ShaderStage::None;
        bool readOnly            = false; // not provided by RHI reflection yet
        bool writeOnly           = false; // not provided by RHI reflection yet

        bool operator==(const UniformInfo &other) const = default;
    };

    /**
     * @brief A set of RHI shader modules (one per stage) plus their merged reflection.
     *
     * Graphics shaders hold any of Vertex/TessControl/TessEval/Geometry/Fragment; compute shaders hold one Compute
     * module. Everything the old Vulkan-typed Shader exposed (uniform blocks, uniforms, attributes, descriptor
     * lookups) is answered from backend-neutral RHI reflection. The RHI handles are destroyed through the device's
     * deferred-destruction queue.
     */
    class Shader
    {
    public:
        /// A vertex buffer binding plus its attributes. Locations are local to the input; the pipeline shifts
        /// the locations of later inputs past the earlier ones.
        class VertexInput
        {
        public:
            VertexInput(std::vector<RHI::VertexBinding> bindings     = {},
                        std::vector<RHI::VertexAttribute> attributes = {}) :
                bindingDescriptions(std::move(bindings)), attributeDescriptions(std::move(attributes))
            {
            }

            virtual ~VertexInput() = default;

            [[nodiscard]] const std::vector<RHI::VertexBinding> &GetBindingDescriptions() const
            {
                return bindingDescriptions;
            }

            [[nodiscard]] const std::vector<RHI::VertexAttribute> &GetAttributeDescriptions() const
            {
                return attributeDescriptions;
            }

            bool operator<(const VertexInput &other) const
            {
                if (bindingDescriptions.empty() || other.bindingDescriptions.empty())
                    return false;
                return bindingDescriptions.front().binding < other.bindingDescriptions.front().binding;
            }

        protected:
            std::vector<RHI::VertexBinding> bindingDescriptions;
            std::vector<RHI::VertexAttribute> attributeDescriptions;
        };

        /// A preprocessor define for shaders.
        struct Define
        {
            std::string name;
            std::string value;

            Define(std::string n = "", std::string v = "") : name(std::move(n)), value(std::move(v)) {}

            bool operator<(const Define &other) const { return name < other.name; }
            bool operator==(const Define &other) const { return name == other.name && value == other.value; }
        };

        /// A uniform / storage / push-constant block and the layout of its members.
        class UniformBlock
        {
        public:
            enum class Type
            {
                None,
                Uniform,
                Storage,
                Push
            };

            explicit UniformBlock(int32_t binding = -1, int32_t size = -1,
                                  RHI::ShaderStage stages = RHI::ShaderStage::None, Type type = Type::Uniform) :
                binding(binding), size(size), stages(stages), type(type)
            {
            }

            [[nodiscard]] int32_t GetBinding() const { return binding; }
            [[nodiscard]] int32_t GetSize() const { return size; }
            [[nodiscard]] RHI::ShaderStage GetStages() const { return stages; }
            [[nodiscard]] RHI::ShaderStage GetStageFlags() const { return stages; } // old name
            [[nodiscard]] Type GetType() const { return type; }
            [[nodiscard]] const std::map<std::string, UniformInfo> &GetUniforms() const { return uniforms; }

            [[nodiscard]] std::optional<UniformInfo> GetUniform(const std::string &name) const
            {
                auto it = uniforms.find(name);
                if (it == uniforms.end())
                    return std::nullopt;
                return it->second;
            }

            bool operator==(const UniformBlock &rhs) const
            {
                return binding == rhs.binding && size == rhs.size && stages == rhs.stages && type == rhs.type &&
                       uniforms == rhs.uniforms;
            }
            bool operator!=(const UniformBlock &rhs) const { return !operator==(rhs); }

        private:
            friend class Shader;
            int32_t binding;
            int32_t size;
            RHI::ShaderStage stages;
            Type type;
            std::map<std::string, UniformInfo> uniforms;
        };

        /// A vertex shader input.
        class Attribute
        {
        public:
            explicit Attribute(int32_t set = -1, int32_t location = -1, int32_t size = -1,
                               RHI::VertexFormat format = RHI::VertexFormat::Float4) :
                set(set), location(location), size(size), format(format)
            {
            }

            [[nodiscard]] int32_t GetSet() const { return set; }
            [[nodiscard]] int32_t GetLocation() const { return location; }
            [[nodiscard]] int32_t GetSize() const { return size; }
            [[nodiscard]] RHI::VertexFormat GetFormat() const { return format; }

            bool operator==(const Attribute &rhs) const = default;

        private:
            int32_t set;
            int32_t location;
            int32_t size;
            RHI::VertexFormat format;
        };

        /// One compiled stage.
        struct StageBinary
        {
            RHI::ShaderStage stage = RHI::ShaderStage::None;
            std::vector<uint32_t> spirv;
        };

        // ---- factories (all return nullptr and log on failure)

        /// Builds a graphics Shader from any of Vertex/TessControl/TessEval/Geometry/Fragment. Stages are stored in
        /// pipeline order regardless of input order. Fails on a duplicate stage, an empty blob, or an unsupported
        /// stage.
        static std::shared_ptr<Shader> CreateFromStages(std::span<const StageBinary> stages,
                                                        const char *debugName = nullptr);

        /// Convenience wrapper over CreateFromStages (empty tess/geometry blobs are skipped).
        static std::shared_ptr<Shader> CreateFromSPIRV(const std::vector<uint32_t> &vertSpirv,
                                                       const std::vector<uint32_t> &fragSpirv,
                                                       const std::vector<uint32_t> &tessCtrlSpirv = {},
                                                       const std::vector<uint32_t> &tessEvalSpirv = {},
                                                       const std::vector<uint32_t> &geomSpirv     = {},
                                                       const char *debugName                      = nullptr);

        static std::shared_ptr<Shader> CreateComputeFromSPIRV(const std::vector<uint32_t> &computeSpirv,
                                                              const char *debugName = nullptr);

        static std::shared_ptr<Shader> CreateFromFile(const std::filesystem::path &vertPath,
                                                      const std::filesystem::path &fragPath);

        // ---- ARP-backed factories: the standard way to load an engine .shader
        // Both read `assetPath` through File::OpenAsset (packed RSC in production, loose file in dev), compile it
        // with Slang and build the RHI modules. On failure they log, set *error (if given) and return nullptr.

        /// Graphics: compiles every graphics entry point in the file (which stages exist is derived from the file).
        /// Requires vertex + fragment; tessellation control/eval must come as a pair. Compute entries are ignored.
        static std::shared_ptr<Shader> CreateGraphicsFromAsset(std::string_view assetPath,
                                                               const std::vector<Define> &defines = {},
                                                               std::string *error                 = nullptr);

        /// Compute: `entry` empty = the file's first compute entry point.
        static std::shared_ptr<Shader> CreateComputeFromAsset(std::string_view assetPath,
                                                              const std::vector<Define> &defines = {},
                                                              const std::string &entry           = {},
                                                              std::string *error                 = nullptr);

        ~Shader();
        Shader(const Shader &)            = delete;
        Shader &operator=(const Shader &) = delete;

        // ---- RHI access
        /// Module handles in pipeline order (what GraphicsPipelineDesc / bind layout merging take).
        [[nodiscard]] std::span<const RHI::RhiShader> GetHandles() const { return handles_; }
        [[nodiscard]] RHI::RhiShader GetHandle(RHI::ShaderStage stage) const;
        [[nodiscard]] bool HasStage(RHI::ShaderStage stage) const;
        [[nodiscard]] bool IsCompute() const { return HasStage(RHI::ShaderStage::Compute); }

        /// Merged push-constant range across all stages (size == 0: none).
        [[nodiscard]] const RHI::PushConstantRange &GetPushConstantRange() const { return pushRange_; }
        /// Compute local size from reflection ({0,0,0} when unavailable / not compute).
        [[nodiscard]] const std::array<uint32_t, 3> &GetLocalSize() const { return localSize_; }

        // ---- reflection accessors
        [[nodiscard]] const std::unordered_map<std::string, UniformInfo> &GetUniforms() const { return uniforms_; }
        [[nodiscard]] const std::map<std::string, UniformBlock> &GetUniformBlocks() const { return uniformBlocks_; }
        [[nodiscard]] const std::map<std::string, Attribute> &GetAttributes() const { return attributes_; }

        [[nodiscard]] std::optional<uint32_t> GetDescriptorLocation(const std::string &name) const;
        [[nodiscard]] std::optional<uint32_t> GetDescriptorSize(const std::string &name) const;
        [[nodiscard]] std::optional<UniformInfo> GetUniform(const std::string &name) const;
        [[nodiscard]] std::optional<UniformBlock> GetUniformBlock(const std::string &name) const;
        [[nodiscard]] std::optional<Attribute> GetAttribute(const std::string &name) const;
        [[nodiscard]] std::optional<RHI::DescriptorType> GetDescriptorType(uint32_t binding) const;
        /// True if any stage declares (set, binding).
        [[nodiscard]] bool HasBinding(uint32_t set, uint32_t binding) const;
        [[nodiscard]] uint32_t GetLastDescriptorBinding() const { return lastDescriptorBinding_; }

        /// Hot reload: replaces one stage's module and rebuilds reflection. Pipelines built from this shader must be
        /// rebuilt by the caller (RHI pipelines are immutable).
        bool Reload(std::span<const uint32_t> newSpirv, RHI::ShaderStage stage);

        static RHI::ShaderStage GetShaderStageFromExtension(const std::string &filepath);

    private:
        explicit Shader(const char *debugName);

        bool AddModule(std::span<const uint32_t> spirv, RHI::ShaderStage stage);
        void RebuildReflection();
        void Cleanup();

        struct Module
        {
            RHI::ShaderStage stage = RHI::ShaderStage::None;
            RHI::RhiShader handle{};
        };

        std::string debugName_;
        std::vector<Module> modules_;
        std::vector<RHI::RhiShader> handles_; // mirrors modules_ (for span access)

        std::unordered_map<std::string, UniformInfo> uniforms_;
        std::map<std::string, UniformBlock> uniformBlocks_;
        std::map<std::string, Attribute> attributes_;
        std::map<std::string, uint32_t> descriptorLocations_;
        std::map<std::string, uint32_t> descriptorSizes_;
        std::map<uint32_t, RHI::DescriptorType> descriptorTypes_;
        std::unordered_set<uint64_t> bindingKeys_; // (set << 32) | binding
        RHI::PushConstantRange pushRange_{};
        std::array<uint32_t, 3> localSize_{0, 0, 0};
        uint32_t lastDescriptorBinding_ = 0;
    };

    inline RHI::ShaderStage Shader::GetShaderStageFromExtension(const std::string &filepath)
    {
        using S = RHI::ShaderStage;
        if (filepath.ends_with(".vert") || filepath.ends_with(".vs"))
            return S::Vertex;
        if (filepath.ends_with(".frag") || filepath.ends_with(".fs") || filepath.ends_with(".ps"))
            return S::Fragment;
        if (filepath.ends_with(".comp") || filepath.ends_with(".cs"))
            return S::Compute;
        if (filepath.ends_with(".geom") || filepath.ends_with(".gs"))
            return S::Geometry;
        if (filepath.ends_with(".tesc") || filepath.ends_with(".hs"))
            return S::TessControl;
        if (filepath.ends_with(".tese") || filepath.ends_with(".ds"))
            return S::TessEval;
        return S::All;
    }
} // namespace Amaranth
