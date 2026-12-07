#pragma once

#include <Engine/Module.hpp>
#include <Platform/Windowing/WindowManager.hpp>
#include "RHI/Adapter/Instance.hpp"
#include "RHI/Adapter/LogicalDevice.hpp"
#include "RHI/Adapter/PhysicalDevice.hpp"
#include "RHI/Bindless/Bindless.hpp"
#include "RHI/Commands/CommandBuffer.hpp"
#include "RHI/Commands/CommandPool.hpp"
#include "RHI/Memory/Buffer.hpp"
#include "RHI/Renderpass/RhiSwapchain.hpp"
#include "RHI/Surface/Surface.hpp"
#include "Renderer.hpp"

#include <Communication/Delegates/MultiCastDelegate.hpp>
#include <Core/ConstructorManagement.hpp>

#include <filesystem>
#include <thread>

namespace SF::Engine
{
    class BindlessManager;
    class SMARTRenderSystemConfig;

    /**
     * @brief Module that manages the Vulkan instance, devices, surfaces, and rendering
     * infrastructure.
     */
    class RenderSystem final : public ModuleRegistrar<RenderSystem>
    {
        friend class ModuleRegistrar<RenderSystem>;
        REGISTER_MODULE_EX(RenderSystem, Module::Stage::Render, ModuleStartupStage::PreEngineInitComplete,
                           Module::Requires<WindowManager>{});

    public:
        RenderSystem();
        ~RenderSystem() override;

        void PostInit();
        void PreShutdown() const;

        // Module interface implementation
        void Update() override;

        Module::Stage GetStage() const override { return Module::Stage::Render; }
        TypeId GetTypeId() const override { return TypeInfo<Module>::GetTypeId<RenderSystem>(); }
        std::string_view GetName() const override { return "RenderSystem"; }

        /**
         * @brief Convert Vulkan result to string (for debugging)
         */
        static std::string StrVkResult(VkResult result);

        /**
         * @brief Check Vulkan result and throw on error
         */
        static void CheckVkResult(VkResult result);

        /**
         * @brief Takes a screenshot of the current swapchain image
         */
        void CaptureScreenshot(const std::filesystem::path &filename, size_t surfaceId = 0) const;

        /**
         * @brief Get or create command pool for current thread
         */
        const std::shared_ptr<CommandPool> &
        GetCommandPool(const std::thread::id &threadId = std::this_thread::get_id());

        /**
         * @brief Pool for the dedicated compute queue family (FrameGraph async compute).
         * Only valid when LogicalDevice::SupportsAsyncCompute(). Render thread only.
         */
        const std::shared_ptr<CommandPool> &GetComputeCommandPool();

        /**
         * @brief Get render stage by index
         */
        const RhiRenderStage *GetRenderStage(uint32_t index) const;

        /**
         * @brief Get attachment descriptor by name
         */
        const Descriptor *GetAttachment(const std::string &name) const;

        /**
         * @brief Incremented every time render-stage attachments are rebuilt. Passes that cache
         * descriptors pointing at attachment images must compare THIS, not attachment pointers:
         * freed Image2d objects' addresses are routinely reused by the next allocation, so a
         * pointer compare can falsely report "unchanged" and leave a descriptor on a destroyed view.
         */
        uint64_t GetAttachmentGeneration() const noexcept { return attachmentGeneration; }

        // Device and resource accessors
        const Instance *GetInstance() const noexcept { return instance.get(); }
        const PhysicalDevice *GetPhysicalDevice() const noexcept { return physicalDevice.get(); }
        const LogicalDevice *GetLogicalDevice() const noexcept { return logicalDevice.get(); }
        VkPipelineCache GetPipelineCache() const noexcept { return pipelineCache; }

        /**
         * @brief Get surface by index
         */
        const Surface *GetSurface(const size_t id) const noexcept
        {
            return id < surfaces.size() ? surfaces[id].get() : nullptr;
        }

        /**
         * @brief Get swapchain by index
         */
        const RhiSwapchain *GetSwapchain(const size_t id) const noexcept
        {
            return id < swapchains.size() ? swapchains[id].get() : nullptr;
        }

        void SetFramebufferResized(size_t id) const
        {
            if (id < perSurfaceBuffers.size() && perSurfaceBuffers[id])
                perSurfaceBuffers[id]->framebufferResized = true;
        }

        /**
         * @brief Get number of surfaces
         */
        size_t GetSurfaceCount() const noexcept { return surfaces.size(); }

        void SetRenderer(std::unique_ptr<Renderer> &&r) { renderer = std::move(r); }

        Renderer *GetRenderer() const noexcept { return renderer.get(); }

        BindlessManager *GetBindlessManager() const { return bindlessMgr.get(); }

        /**
         * @brief Rebuild render stages, swapchain, and framebuffers.
         * Safe to call from Stage::Normal (outside the render loop).
         */
        void ResetRenderStages();

        static uint32_t GetVkAPIVersion();

    private:
        /**
         * @brief Per-surface synchronization and command buffers
         */
        struct PerSurfaceBuffers
        {
            std::vector<VkSemaphore> presentCompletes;
            std::vector<VkSemaphore> renderCompletes;
            std::vector<VkFence> flightFences;
            std::vector<std::unique_ptr<CommandBuffer>> commandBuffers;

            size_t currentFrame     = 0;
            bool framebufferResized = false;
        };

        // Helper to enumerate with index
        template<typename Container>
        static auto Enumerate(Container &container)
        {
            struct Iterator
            {
                size_t index;
                Container::iterator iter;

                auto operator*() { return make_pair(index, ref(*iter)); }
                Iterator &operator++()
                {
                    ++index;
                    ++iter;
                    return *this;
                }
                bool operator!=(const Iterator &other) const { return iter != other.iter; }
            };

            struct EnumerateWrapper
            {
                Container &cont;
                auto begin() { return Iterator{.index = 0, .iter = cont.begin()}; }
                auto end() { return Iterator{.index = 0, .iter = cont.end()}; }
            };

            return EnumerateWrapper{container};
        }

        // Initialization helpers
        void CreatePipelineCache();

        // Render loop helpers
        void RecreateSwapchain();
        void RecreateCommandBuffers(size_t surfaceId) const;
        void RecreatePass();
        void RecreateAttachmentsMap();

        bool StartRenderpass(size_t surfaceId, const RhiRenderStage &renderStage) const;
        void EndRenderpass(size_t surfaceId, const RhiRenderStage &renderStage) const;

        // Core Vulkan objects
        std::unique_ptr<Instance> instance;
        std::unique_ptr<PhysicalDevice> physicalDevice;
        std::unique_ptr<LogicalDevice> logicalDevice;
        VkPipelineCache pipelineCache = VK_NULL_HANDLE;

        // Surfaces and swapchains
        std::vector<std::unique_ptr<Surface>> surfaces;
        std::vector<std::unique_ptr<RhiSwapchain>> swapchains;
        std::vector<std::unique_ptr<PerSurfaceBuffers>> perSurfaceBuffers;

        // Rendering
        std::unique_ptr<Renderer> renderer;
        std::unordered_map<std::string, const Descriptor *> attachments;
        uint64_t attachmentGeneration = 1;

        // Command pool management
        std::unordered_map<std::thread::id, std::shared_ptr<CommandPool>> commandPools;
        std::shared_ptr<CommandPool> computeCommandPool;

        // Timing for command pool purging
        ElapsedTime elapsedPurge;

        VmaAllocator alloc = VK_NULL_HANDLE;

        std::unique_ptr<BindlessManager> bindlessMgr;
        std::unique_ptr<SMARTRenderSystemConfig> config;

    public:
        VmaAllocator *GetAllocator() { return &alloc; }

        MulticastDelegate<CommandBuffer &, size_t> &OnRecordViewports() { return onRecordViewports; }

    private:
        MulticastDelegate<CommandBuffer &, size_t> onRecordViewports;
    };

    /**
     * @brief Concepts for Vulkan handles
     */
    template<typename T>
    concept VulkanHandle = requires(T t) {
        { t } -> std::convertible_to<uint64_t>;
    } || std::is_pointer_v<T>;

    /**
     * @brief RAII wrapper for Vulkan handles with custom deleters
     */
    template<VulkanHandle T, auto Deleter>
    class VulkanResource
    {
    public:
        VulkanResource() = default;

        explicit VulkanResource(T handle) noexcept : m_handle(handle) {}

        ~VulkanResource()
        {
            if (m_handle)
                Deleter(m_handle);
        }

        // Delete copy
        VulkanResource(const VulkanResource &)            = delete;
        VulkanResource &operator=(const VulkanResource &) = delete;

        // Allow move
        VulkanResource(VulkanResource &&other) noexcept : m_handle(exchange(other.m_handle, T{})) {}

        VulkanResource &operator=(VulkanResource &&other) noexcept
        {
            if (this != &other)
            {
                if (m_handle)
                    Deleter(m_handle);
                m_handle = exchange(other.m_handle, T{});
            }
            return *this;
        }

        [[nodiscard]] T get() const noexcept { return m_handle; }
        [[nodiscard]] T *ptr() noexcept { return &m_handle; }
        [[nodiscard]] operator T() const noexcept { return m_handle; }
        [[nodiscard]] explicit operator bool() const noexcept { return m_handle != T{}; }

        T release() noexcept { return exchange(m_handle, T{}); }

        void reset(T newHandle = T{}) noexcept
        {
            if (m_handle)
                Deleter(m_handle);
            m_handle = newHandle;
        }

    private:
        T m_handle{};
    };

    /**
     * @brief Vulkan version helpers
     */
    namespace VulkanVersion
    {
        constexpr uint32_t Make(const uint32_t major, const uint32_t minor, const uint32_t patch = 0) noexcept
        {
            return VK_MAKE_API_VERSION(0, major, minor, patch);
        }

        constexpr uint32_t GetMajor(const uint32_t version) noexcept { return VK_API_VERSION_MAJOR(version); }

        constexpr uint32_t GetMinor(const uint32_t version) noexcept { return VK_API_VERSION_MINOR(version); }

        constexpr uint32_t GetPatch(const uint32_t version) noexcept { return VK_API_VERSION_PATCH(version); }

        constexpr auto Vulkan_1_0 = VK_API_VERSION_1_0;
        constexpr auto Vulkan_1_1 = VK_API_VERSION_1_1;
        constexpr auto Vulkan_1_2 = VK_API_VERSION_1_2;
        constexpr auto Vulkan_1_3 = VK_API_VERSION_1_3;
    } // namespace VulkanVersion

    /**
     * @brief Extension and feature queries using C++20 ranges
     */
    namespace VulkanFeatures
    {
        /**
         * @brief Check whether all specified extensions are supported.
         * @param required Braced list of extension names.
         * @return True if every required extension is supported.
         */
        inline bool AreExtensionsSupported(std::initializer_list<std::string_view> required)
        {
            return std::ranges::all_of(required,
                                       [&](const std::string_view req)
                                       {
                                           return std::ranges::any_of(
                                                   RenderSystem::Get()->GetPhysicalDevice()->GetExtensions(),
                                                   [&](const VkExtensionProperties &ext)
                                                   { return req == ext.extensionName; });
                                       });
        }

        /**
         * @brief Get missing extensions.
         * @param required Braced list of extension names.
         * @return Names of extensions not supported by the physical device.
         */
        inline std::vector<std::string_view>
        GetMissingExtensions(const std::initializer_list<std::string_view> required)
        {
            std::vector<std::string_view> missing;

            for (std::string_view req: required)
            {
                if (!std::ranges::any_of(RenderSystem::Get()->GetPhysicalDevice()->GetExtensions(),
                                         [&](const VkExtensionProperties &ext) { return req == ext.extensionName; }))
                {
                    missing.emplace_back(req);
                }
            }

            return missing;
        }

        /**
         * @brief Check whether a single extension is supported.
         */
        inline bool IsExtensionSupported(const std::string_view name)
        {
            return RenderSystem::Get()->GetPhysicalDevice()->IsExtensionSupported(name);
        }

    } // namespace VulkanFeatures

    // Scalable Multi-threaded Adaptive Rendering Technology
    class SMARTRenderSystemConfig
    {
    public:
        bool VulkanValidationLayersAllowed = false;
        struct EnabledExtensions
        {
            // Descriptor management
            bool descriptor_heap     = VulkanFeatures::IsExtensionSupported("VK_EXT_descriptor_heap");
            bool descriptor_buffer   = VulkanFeatures::IsExtensionSupported(VK_EXT_DESCRIPTOR_BUFFER_EXTENSION_NAME);
            bool descriptor_indexing = VulkanFeatures::IsExtensionSupported(VK_EXT_DESCRIPTOR_INDEXING_EXTENSION_NAME);

            // Shader and pipeline functionality
            bool shader_object = VulkanFeatures::IsExtensionSupported(VK_EXT_SHADER_OBJECT_EXTENSION_NAME);
            bool extended_dynamic_state =
                    VulkanFeatures::IsExtensionSupported(VK_EXT_EXTENDED_DYNAMIC_STATE_EXTENSION_NAME);
            bool extended_dynamic_state2 =
                    VulkanFeatures::IsExtensionSupported(VK_EXT_EXTENDED_DYNAMIC_STATE_2_EXTENSION_NAME);
            bool extended_dynamic_state3 =
                    VulkanFeatures::IsExtensionSupported(VK_EXT_EXTENDED_DYNAMIC_STATE_3_EXTENSION_NAME);

            // Rendering
            bool dynamic_rendering = VulkanFeatures::IsExtensionSupported("VK_KHR_dynamic_rendering");
            bool synchronization2  = VulkanFeatures::IsExtensionSupported("VK_KHR_synchronization2");
            bool maintenance4      = VulkanFeatures::IsExtensionSupported("VK_KHR_maintenance4");
            bool maintenance5      = VulkanFeatures::IsExtensionSupported("VK_KHR_maintenance5");
            bool maintenance6      = VulkanFeatures::IsExtensionSupported("VK_KHR_maintenance6");

            // GPU-driven rendering
            bool mesh_shader = VulkanFeatures::IsExtensionSupported("VK_EXT_mesh_shader");
            bool device_generated_commands =
                    VulkanFeatures::IsExtensionSupported(VK_EXT_DEVICE_GENERATED_COMMANDS_EXTENSION_NAME);

            // Ray tracing
            bool acceleration_structure =
                    VulkanFeatures::IsExtensionSupported(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
            bool ray_tracing_pipeline =
                    VulkanFeatures::IsExtensionSupported(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
            bool ray_query = VulkanFeatures::IsExtensionSupported(VK_KHR_RAY_QUERY_EXTENSION_NAME);
            bool deferred_host_operations =
                    VulkanFeatures::IsExtensionSupported(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME);

            // Memory and synchronization
            bool buffer_device_address =
                    VulkanFeatures::IsExtensionSupported(VK_EXT_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME);
            bool memory_budget      = VulkanFeatures::IsExtensionSupported(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
            bool memory_priority    = VulkanFeatures::IsExtensionSupported(VK_EXT_MEMORY_PRIORITY_EXTENSION_NAME);
            bool timeline_semaphore = VulkanFeatures::IsExtensionSupported(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);

            // Diagnostics
            bool debug_utils = VulkanFeatures::IsExtensionSupported(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        };

        struct EnabledFeatures
        {
            // Descriptor management
            bool DescriptorHeap                                = true;
            bool DescriptorHeapCaptureReplay                   = false;
            bool RuntimeDescriptorArray                        = true;
            bool DescriptorBindingPartiallyBound               = true;
            bool DescriptorBindingVariableDescriptorCount      = true;
            bool DescriptorBindingSampledImageUpdateAfterBind  = true;
            bool DescriptorBindingStorageBufferUpdateAfterBind = true;

            // Shader capabilities
            bool ShaderInt64              = true;
            bool ShaderFloat64            = false;
            bool ShaderInt16              = true;
            bool ShaderFloat16            = true;
            bool ShaderBufferInt64Atomics = false;
            bool ShaderSharedInt64Atomics = false;

            // Rendering
            bool DynamicRendering  = true;
            bool Synchronization2  = true;
            bool FillModeNonSolid  = true;
            bool WideLines         = false;
            bool SamplerAnisotropy = true;
            bool SampleRateShading = true;

            // GPU-driven rendering
            bool MultiDrawIndirect         = true;
            bool DrawIndirectFirstInstance = true;
            bool ShaderDrawParameters      = true;
            bool MeshShader                = true;
            bool TaskShader                = true;

            // Ray tracing
            bool AccelerationStructure = true;
            bool RayTracingPipeline    = true;
            bool RayQuery              = true;
            bool BufferDeviceAddress   = true;

            // Performance
            bool TimelineSemaphore       = true;
            bool Synchronization2Enabled = true;
            bool MemoryPriority          = true;
        };
    };

    /**
     * @brief Modern command buffer recording with RAII
     */
    class ScopedCommandBuffer : NoTransfer
    {
    public:
        explicit ScopedCommandBuffer(CommandBuffer &cmd, const VkCommandBufferUsageFlags flags = 0) : m_cmd(cmd)
        {
            VkCommandBufferBeginInfo beginInfo = {};
            beginInfo.sType                    = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            beginInfo.flags                    = flags;
            vkBeginCommandBuffer(m_cmd, &beginInfo);
        }

        ~ScopedCommandBuffer() override { vkEndCommandBuffer(m_cmd); }

        [[nodiscard]] operator VkCommandBuffer() const noexcept { return m_cmd; }
        [[nodiscard]] VkCommandBuffer get() const noexcept { return m_cmd; }

    private:
        CommandBuffer &m_cmd;
    };

    /**
     * @brief Helper function to create an indirect draw command structure
     */
    [[nodiscard]] inline VkDrawIndexedIndirectCommand
    MakeIndexedIndirectCommand(const uint32_t indexCount, const uint32_t instanceCount, const uint32_t firstIndex,
                               const int32_t vertexOffset, const uint32_t firstInstance) noexcept
    {
        return VkDrawIndexedIndirectCommand{.indexCount    = indexCount,
                                            .instanceCount = instanceCount,
                                            .firstIndex    = firstIndex,
                                            .vertexOffset  = vertexOffset,
                                            .firstInstance = firstInstance};
    }

    /**
     * @brief Concept to check if a type supports indirect rendering
     */
    template<typename T>
    concept IndirectRenderingCommand = requires(T t, CommandBuffer cmd) {
        { t.record(cmd) } -> std::same_as<void>;
    };

    /**
     * @brief Batch multiple indirect rendering commands
     */
    class IndirectBatch
    {
    public:
        explicit IndirectBatch(const CommandBuffer *cmd) : m_cmd(cmd) {}

        template<IndirectRenderingCommand... Commands>
        void Record(Commands &&...cmds)
        {
            (cmds.record()(m_cmd), ...);
        }

        /**
         * @brief Record a single indirect indexed draw
         */
        void DrawIndexedIndirect(const Buffer &buffer, const uint64_t offset, const uint32_t drawCount = 1,
                                 const uint32_t stride = sizeof(VkDrawIndexedIndirectCommand)) const
        {
            vkCmdDrawIndexedIndirect(m_cmd, buffer.GetBuffer(), offset, drawCount, stride);
        }

        /**
         * @brief Record indirect indexed draws with count buffer
         */
        void DrawIndexedIndirectCount(const Buffer &buffer, const uint64_t offset, const Buffer &countBuffer,
                                      const uint64_t countBufferOffset, const uint32_t maxDrawCount,
                                      const uint32_t stride = sizeof(VkDrawIndexedIndirectCommand)) const
        {
            vkCmdDrawIndexedIndirectCount(m_cmd, buffer.GetBuffer(), offset, countBuffer.GetBuffer(), countBufferOffset,
                                          maxDrawCount, stride);
        }

    private:
        CommandBuffer m_cmd;
    };
} // namespace SF::Engine
