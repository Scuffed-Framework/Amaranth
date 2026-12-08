#pragma once

#include <memory>
#include <vector>

#include <Core/ConstructorManagement.hpp>
#include <Rendering/RHI/Descriptors/DescriptorSet.hpp>
#include "FrameGraph.hpp"

namespace SF::Engine
{
    /**
     * @brief A DescriptorSet whose image bindings track graph resources.
     *
     * Replaces the per-pass lastAlbedo_/lastGeneration_ bookkeeping: declare bindings once, call
     * Bind() (or Refresh()) every frame, and only bindings whose resource changed (resize,
     * recreated image) are rewritten. Bindings whose resource has no view yet are retried next
     * frame instead of writing a null descriptor.
     *
     *   set_ = std::make_unique<GraphDescriptorSet>(*pipeline_, graph);
     *   set_->Sampled(4, albedo).Sampled(5, normal).Buffer(0, ubo, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
     *   ...
     *   set_->Bind(cmd);
     */
    class GraphDescriptorSet : NoCopy
    {
    public:
        GraphDescriptorSet(const Pipeline &pipeline, const FrameGraph &graph);

        // sampler != null -> COMBINED_IMAGE_SAMPLER, otherwise a SAMPLED_IMAGE.
        GraphDescriptorSet &Sampled(uint32_t binding, ResourceHandle resource, VkSampler sampler = VK_NULL_HANDLE,
                                    VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

        GraphDescriptorSet &Storage(uint32_t binding, ResourceHandle resource);

        // Non-graph binding, written on the next Refresh(); call again to rebind.
        GraphDescriptorSet &Buffer(uint32_t binding, VkBuffer buffer, VkDescriptorType type, VkDeviceSize offset = 0,
                                   VkDeviceSize range = VK_WHOLE_SIZE);

        void Refresh();

        void Bind(const CommandBuffer &commandBuffer)
        {
            Refresh();
            set_->BindDescriptor(commandBuffer);
        }

        [[nodiscard]] DescriptorSet &Set() { return *set_; }

    private:
        enum class Kind
        {
            Image,
            Buffer
        };

        struct Binding
        {
            Kind kind;
            uint32_t binding;

            // Image
            ResourceHandle resource    = 0;
            VkDescriptorType type      = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            VkImageLayout layout       = VK_IMAGE_LAYOUT_UNDEFINED;
            VkSampler sampler          = VK_NULL_HANDLE;
            uint64_t writtenGeneration = 0; // 0 = never written (FrameGraph generations start at 1)

            // Buffer
            VkBuffer buffer     = VK_NULL_HANDLE;
            VkDeviceSize offset = 0;
            VkDeviceSize range  = VK_WHOLE_SIZE;
            bool dirty          = true;
        };

        Binding &Slot(uint32_t binding, Kind kind);

        const Pipeline &pipeline_;
        const FrameGraph &graph_;
        std::unique_ptr<DescriptorSet> set_;
        std::vector<Binding> bindings_;
    };
} // namespace SF::Engine
