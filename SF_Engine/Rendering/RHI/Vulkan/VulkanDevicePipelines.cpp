// Descriptors, pipelines, shader reflection access and the pipeline cache for VulkanDevice.
#include "VulkanDevice.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <type_traits>

#include <Engine/Log/Log.hpp>

#include "VulkanConvert.hpp"
#include "VulkanPipelineConvert.hpp"

namespace SF::RHI::Vulkan
{
    namespace
    {
        template<typename T>
        uint64_t ToU64(T handle)
        {
            if constexpr (std::is_pointer_v<T>)
                return reinterpret_cast<uint64_t>(handle);
            else
                return static_cast<uint64_t>(handle);
        }

        uint64_t PackHandle(uint32_t index, uint32_t generation)
        {
            return (static_cast<uint64_t>(index) << 32) | generation;
        }

        constexpr uint32_t kSetsPerPool       = 1024;
        constexpr uint32_t kBindlessThreshold = 256; // layouts with a binding this large get a dedicated pool

        /// Reflection sees "uniform buffer"; the layout may choose the dynamic flavour. Treat those as compatible.
        bool TypesCompatible(DescriptorType shader, DescriptorType layout)
        {
            if (shader == layout)
                return true;
            auto base = [](DescriptorType t)
            {
                if (t == DescriptorType::UniformBufferDynamic)
                    return DescriptorType::UniformBuffer;
                if (t == DescriptorType::StorageBufferDynamic)
                    return DescriptorType::StorageBuffer;
                return t;
            };
            return base(shader) == base(layout);
        }

        constexpr bool IsGraphicsStage(ShaderStage s)
        {
            return s == ShaderStage::Vertex || s == ShaderStage::TessControl || s == ShaderStage::TessEval ||
                   s == ShaderStage::Geometry || s == ShaderStage::Fragment || s == ShaderStage::Task ||
                   s == ShaderStage::Mesh;
        }

        const char *NameOrDefault(const char *n) { return n ? n : "<unnamed>"; }
    } // namespace

    // ================================================================ shader reflection access
    const ShaderReflection *VulkanDevice::GetShaderReflection(RhiShader shader) const
    {
        const auto *s = shaders_.Get(shader);
        return s ? &s->reflection : nullptr;
    }

    // ================================================================ bind layouts
    Expected<RhiBindLayout> VulkanDevice::CreateBindLayout(const BindLayoutDesc &desc)
    {
        BindLayoutSlot slot;
        slot.entries.assign(desc.entries.begin(), desc.entries.end());
        const char *name = NameOrDefault(desc.debugName);

        std::set<uint32_t> seen;
        uint32_t highestBinding = 0;
        for (const BindLayoutEntry &e: slot.entries)
        {
            if (!seen.insert(e.binding).second)
            {
                Engine::Log::Error("[RHI/Vulkan] BindLayout '{}': binding {} declared twice", name, e.binding);
                return std::unexpected(Result::InvalidDescription);
            }
            highestBinding = std::max(highestBinding, e.binding);
        }

        std::vector<VkDescriptorSetLayoutBinding> bindings;
        std::vector<VkDescriptorBindingFlags> flags;
        bindings.reserve(slot.entries.size());
        flags.reserve(slot.entries.size());

        for (const BindLayoutEntry &e: slot.entries)
        {
            const bool partial  = HasFlag(e.flags, BindingFlags::PartiallyBound);
            const bool uab      = HasFlag(e.flags, BindingFlags::UpdateAfterBind);
            const bool variable = HasFlag(e.flags, BindingFlags::VariableCount);

            if ((partial || uab || variable) && !features_.descriptorIndexing)
            {
                Engine::Log::Error("[RHI/Vulkan] BindLayout '{}': descriptor indexing is not enabled on this device",
                                   name);
                return std::unexpected(Result::UnsupportedFeature);
            }
            if (e.count == 0)
            {
                Engine::Log::Error("[RHI/Vulkan] BindLayout '{}': binding {} has count 0", name, e.binding);
                return std::unexpected(Result::InvalidDescription);
            }
            if (uab && IsDynamic(e.type))
            {
                Engine::Log::Error("[RHI/Vulkan] BindLayout '{}': dynamic buffers cannot be update-after-bind", name);
                return std::unexpected(Result::InvalidDescription);
            }
            if (variable)
            {
                if (e.binding != highestBinding)
                {
                    Engine::Log::Error("[RHI/Vulkan] BindLayout '{}': VariableCount must be on the highest binding",
                                       name);
                    return std::unexpected(Result::InvalidDescription);
                }
                slot.variableCount = true;
            }
            if (uab)
            {
                slot.updateAfterBind = true;
                const uint32_t limit =
                        (e.type == DescriptorType::SampledImage || e.type == DescriptorType::CombinedImageSampler)
                                ? limits_.maxBindlessSampledImages
                        : e.type == DescriptorType::StorageImage ? limits_.maxBindlessStorageImages
                        : e.type == DescriptorType::Sampler      ? limits_.maxBindlessSamplers
                                                                 : limits_.maxBindlessBuffers;
                if (limit && e.count > limit)
                {
                    Engine::Log::Error("[RHI/Vulkan] BindLayout '{}': binding {} count {} exceeds the device's "
                                       "update-after-bind limit {}",
                                       name, e.binding, e.count, limit);
                    return std::unexpected(Result::InvalidDescription);
                }
            }

            VkDescriptorSetLayoutBinding b = {};
            b.binding                      = e.binding;
            b.descriptorType               = ToVk(e.type);
            b.descriptorCount              = e.count;
            b.stageFlags                   = e.stages == ShaderStage::None ? VK_SHADER_STAGE_ALL : ToVk(e.stages);
            bindings.push_back(b);

            VkDescriptorBindingFlags f = 0;
            if (partial)
                f |= VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
            if (uab)
                f |= VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT;
            if (variable)
                f |= VK_DESCRIPTOR_BINDING_VARIABLE_DESCRIPTOR_COUNT_BIT;
            flags.push_back(f);
        }

        VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo = {};
        flagsInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
        flagsInfo.bindingCount  = static_cast<uint32_t>(flags.size());
        flagsInfo.pBindingFlags = flags.data();

        VkDescriptorSetLayoutCreateInfo ci = {};
        ci.sType                           = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        ci.pNext                           = &flagsInfo;
        ci.flags        = slot.updateAfterBind ? VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT : 0;
        ci.bindingCount = static_cast<uint32_t>(bindings.size());
        ci.pBindings    = bindings.data();

        if (const VkResult vr = vkCreateDescriptorSetLayout(device_, &ci, nullptr, &slot.layout); vr != VK_SUCCESS)
            return std::unexpected(FromVkResult(vr));

        const VkDescriptorSetLayout native = slot.layout;
        RhiBindLayout h                    = bindLayouts_.Acquire(std::move(slot));
        if (!h)
        {
            vkDestroyDescriptorSetLayout(device_, native, nullptr);
            return std::unexpected(Result::OutOfHostMemory);
        }
        SetObjectName(VK_OBJECT_TYPE_DESCRIPTOR_SET_LAYOUT, ToU64(native), desc.debugName);
        return h;
    }

    void VulkanDevice::Destroy(RhiBindLayout h)
    {
        if (auto s = bindLayouts_.Release(h))
            Retire({Retired::Kind::DescriptorSetLayout, 0, ToU64(s->layout), nullptr, 0});
    }

    // ================================================================ descriptor pools / bind groups
    Result VulkanDevice::AllocateDescriptorSet(const BindLayoutSlot &layout, VkDescriptorSet &outSet, uint32_t &outPool)
    {
        const bool dedicated = layout.variableCount ||
                               std::any_of(layout.entries.begin(), layout.entries.end(),
                                           [](const BindLayoutEntry &e) { return e.count > kBindlessThreshold; });

        VkDescriptorSetVariableDescriptorCountAllocateInfo varInfo = {};
        uint32_t variableCount                                     = 0;
        if (layout.variableCount)
        {
            variableCount = layout.entries.back().count;
            for (const auto &e: layout.entries)
                if (HasFlag(e.flags, BindingFlags::VariableCount))
                    variableCount = e.count;
            varInfo.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_VARIABLE_DESCRIPTOR_COUNT_ALLOCATE_INFO;
            varInfo.descriptorSetCount = 1;
            varInfo.pDescriptorCounts  = &variableCount;
        }

        auto tryAllocate = [&](uint32_t poolIndex) -> VkResult
        {
            VkDescriptorSetAllocateInfo ai = {};
            ai.sType                       = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            ai.pNext                       = layout.variableCount ? &varInfo : nullptr;
            ai.descriptorPool              = descPools_[poolIndex].pool;
            ai.descriptorSetCount          = 1;
            ai.pSetLayouts                 = &layout.layout;
            return vkAllocateDescriptorSets(device_, &ai, &outSet);
        };

        auto makePool = [&](bool isDedicated) -> Expected<uint32_t>
        {
            std::map<VkDescriptorType, uint32_t> sizes;
            if (isDedicated)
            {
                for (const auto &e: layout.entries)
                    sizes[ToVk(e.type)] += e.count;
            } else
            {
                for (const VkDescriptorType t:
                     {VK_DESCRIPTOR_TYPE_SAMPLER, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                      VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                      VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,
                      VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                      VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC,
                      VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT})
                    sizes[t] = kSetsPerPool * 8;
            }
            std::vector<VkDescriptorPoolSize> poolSizes;
            for (const auto &[type, count]: sizes)
                if (count)
                    poolSizes.push_back({type, count});
            if (poolSizes.empty())
                poolSizes.push_back({VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1}); // empty layout still needs a valid pool

            VkDescriptorPoolCreateInfo pi = {};
            pi.sType                      = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            pi.flags         = layout.updateAfterBind ? VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT : 0;
            pi.maxSets       = isDedicated ? 1 : kSetsPerPool;
            pi.poolSizeCount = static_cast<uint32_t>(poolSizes.size());
            pi.pPoolSizes    = poolSizes.data();

            DescPool dp;
            dp.capacity        = pi.maxSets;
            dp.updateAfterBind = layout.updateAfterBind;
            dp.dedicated       = isDedicated;
            if (const VkResult vr = vkCreateDescriptorPool(device_, &pi, nullptr, &dp.pool); vr != VK_SUCCESS)
                return std::unexpected(FromVkResult(vr));
            descPools_.push_back(dp);
            return static_cast<uint32_t>(descPools_.size() - 1);
        };

        std::lock_guard lock(descMutex_);

        if (!dedicated)
        {
            for (auto i = static_cast<uint32_t>(descPools_.size()); i-- > 0;)
            {
                DescPool &p = descPools_[i];
                if (!p.pool || p.dedicated || p.updateAfterBind != layout.updateAfterBind || p.live >= p.capacity)
                    continue;
                const VkResult vr = tryAllocate(i);
                if (vr == VK_SUCCESS)
                {
                    ++p.live;
                    outPool = i;
                    return Result::Ok;
                }
                if (vr != VK_ERROR_OUT_OF_POOL_MEMORY && vr != VK_ERROR_FRAGMENTED_POOL)
                    return FromVkResult(vr);
            }
        }

        auto created = makePool(dedicated);
        if (!created)
            return created.error();
        const VkResult vr = tryAllocate(*created);
        if (vr != VK_SUCCESS)
            return FromVkResult(vr);
        ++descPools_[*created].live;
        outPool = *created;
        return Result::Ok;
    }

    void VulkanDevice::ReleaseDescriptorSet(uint32_t poolIndex) const
    {
        std::lock_guard lock(descMutex_);
        if (poolIndex >= descPools_.size())
            return;
        DescPool &p = descPools_[poolIndex];
        if (!p.pool || p.live == 0)
            return;
        if (--p.live != 0)
            return;
        if (p.dedicated)
        {
            vkDestroyDescriptorPool(device_, p.pool, nullptr);
            p.pool = VK_NULL_HANDLE;
        } else
        {
            // Every set from this pool has retired: recycle the whole pool in one call.
            vkResetDescriptorPool(device_, p.pool, 0);
        }
    }

    Result VulkanDevice::WriteDescriptors(VkDescriptorSet set, const BindLayoutSlot &layout,
                                          std::span<const BindGroupEntry> entries)
    {
        constexpr size_t kChunk = 64;
        std::array<VkWriteDescriptorSet, kChunk> writes{};
        std::array<VkDescriptorImageInfo, kChunk> images{};
        std::array<VkDescriptorBufferInfo, kChunk> buffers{};
        size_t n = 0;

        auto flush = [&]
        {
            if (n)
                vkUpdateDescriptorSets(device_, static_cast<uint32_t>(n), writes.data(), 0, nullptr);
            n = 0;
        };

        for (const BindGroupEntry &e: entries)
        {
            const BindLayoutEntry *le = nullptr;
            for (const auto &cand: layout.entries)
                if (cand.binding == e.binding)
                {
                    le = &cand;
                    break;
                }
            if (!le)
            {
                Engine::Log::Error("[RHI/Vulkan] BindGroup write: binding {} is not in the layout", e.binding);
                return Result::InvalidDescription;
            }
            if (e.arrayElement >= le->count)
            {
                Engine::Log::Error("[RHI/Vulkan] BindGroup write: binding {} array element {} out of range ({})",
                                   e.binding, e.arrayElement, le->count);
                return Result::InvalidDescription;
            }

            VkWriteDescriptorSet &w = writes[n];
            w                       = {};
            w.sType                 = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w.dstSet                = set;
            w.dstBinding            = e.binding;
            w.dstArrayElement       = e.arrayElement;
            w.descriptorCount       = 1;
            w.descriptorType        = ToVk(le->type); // the layout is authoritative; BindGroupEntry::type is ignored

            switch (le->type)
            {
                case DescriptorType::Sampler:
                {
                    const auto *s = samplers_.Get(e.sampler);
                    if (!s)
                        return Result::InvalidHandle;
                    images[n]    = {s->sampler, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
                    w.pImageInfo = &images[n];
                    break;
                }
                case DescriptorType::CombinedImageSampler:
                {
                    const auto *s = samplers_.Get(e.sampler);
                    const auto *v = views_.Get(e.view);
                    if (!s || !v)
                        return Result::InvalidHandle;
                    images[n]    = {s->sampler, v->view, ToVk(e.layout)};
                    w.pImageInfo = &images[n];
                    break;
                }
                case DescriptorType::SampledImage:
                case DescriptorType::InputAttachment:
                {
                    const auto *v = views_.Get(e.view);
                    if (!v)
                        return Result::InvalidHandle;
                    images[n]    = {VK_NULL_HANDLE, v->view, ToVk(e.layout)};
                    w.pImageInfo = &images[n];
                    break;
                }
                case DescriptorType::StorageImage:
                {
                    const auto *v = views_.Get(e.view);
                    if (!v)
                        return Result::InvalidHandle;
                    images[n]    = {VK_NULL_HANDLE, v->view, VK_IMAGE_LAYOUT_GENERAL};
                    w.pImageInfo = &images[n];
                    break;
                }
                case DescriptorType::UniformBuffer:
                case DescriptorType::StorageBuffer:
                case DescriptorType::UniformBufferDynamic:
                case DescriptorType::StorageBufferDynamic:
                {
                    const auto *b = buffers_.Get(e.buffer);
                    if (!b)
                        return Result::InvalidHandle;
                    buffers[n]    = {b->buffer, e.offset, e.range == ~0ull ? VK_WHOLE_SIZE : e.range};
                    w.pBufferInfo = &buffers[n];
                    break;
                }
                default:
                    Engine::Log::Error("[RHI/Vulkan] BindGroup write: descriptor type not supported yet "
                                       "(texel buffers / acceleration structures need views in the RHI)");
                    return Result::UnsupportedFeature;
            }

            if (++n == kChunk)
                flush();
        }
        flush();
        return Result::Ok;
    }

    Expected<RhiBindGroup> VulkanDevice::CreateBindGroup(const BindGroupDesc &desc)
    {
        const auto *layout = bindLayouts_.Get(desc.layout);
        if (!layout)
            return std::unexpected(Result::InvalidHandle);

        BindGroupSlot slot;
        slot.layout = desc.layout;
        if (const Result r = AllocateDescriptorSet(*layout, slot.set, slot.poolIndex); Failed(r))
            return std::unexpected(r);

        if (!desc.entries.empty())
            if (const Result r = WriteDescriptors(slot.set, *layout, desc.entries); Failed(r))
            {
                ReleaseDescriptorSet(slot.poolIndex);
                return std::unexpected(r);
            }

        VkDescriptorSet native   = slot.set;
        const uint32_t poolIndex = slot.poolIndex;
        const RhiBindGroup h     = bindGroups_.Acquire(std::move(slot));
        if (!h)
        {
            ReleaseDescriptorSet(poolIndex);
            return std::unexpected(Result::OutOfHostMemory);
        }
        SetObjectName(VK_OBJECT_TYPE_DESCRIPTOR_SET, ToU64(native), desc.debugName);
        return h;
    }

    void VulkanDevice::Destroy(RhiBindGroup h)
    {
        if (auto s = bindGroups_.Release(h))
            Retire({Retired::Kind::DescriptorSet, 0, ToU64(s->set), nullptr, s->poolIndex});
    }

    Result VulkanDevice::UpdateBindGroup(RhiBindGroup group, std::span<const BindGroupEntry> entries)
    {
        const auto *g = bindGroups_.Get(group);
        if (!g)
            return Result::InvalidHandle;
        const auto *layout = bindLayouts_.Get(g->layout);
        if (!layout)
            return Result::InvalidHandle; // layout destroyed while the group is alive: caller bug
        // Writing a set that pending GPU work uses is only legal for update-after-bind bindings; the layout
        // flags must say so. (Validation layers catch violations.)
        return WriteDescriptors(g->set, *layout, entries);
    }

    // ================================================================ pipeline layouts
    Expected<VkPipelineLayout> VulkanDevice::GetOrCreatePipelineLayout(const PipelineLayoutDesc &desc)
    {
        if (desc.setCount > kMaxBindLayouts || desc.setCount > limits_.maxBindGroups)
            return std::unexpected(Result::InvalidDescription);

        std::vector<uint64_t> key;
        key.reserve(desc.setCount + 3);
        std::vector<VkDescriptorSetLayout> sets;
        sets.reserve(desc.setCount);
        for (uint32_t i = 0; i < desc.setCount; ++i)
        {
            const RhiBindLayout h = desc.sets[i];
            const auto *l         = bindLayouts_.Get(h);
            if (!l)
            {
                Engine::Log::Error("[RHI/Vulkan] PipelineLayout: stale or null bind layout in set {}", i);
                return std::unexpected(Result::InvalidHandle);
            }
            key.push_back(PackHandle(h.index, h.generation));
            sets.push_back(l->layout);
        }
        const PushConstantRange &pc = desc.pushConstants;
        key.push_back(static_cast<uint64_t>(pc.stages));
        key.push_back(pc.offset);
        key.push_back(pc.size);

        std::lock_guard lock(layoutCacheMutex_);
        if (auto it = layoutCache_.find(key); it != layoutCache_.end())
            return it->second;

        VkPushConstantRange range     = {};
        VkPipelineLayoutCreateInfo ci = {};
        ci.sType                      = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        ci.setLayoutCount             = static_cast<uint32_t>(sets.size());
        ci.pSetLayouts                = sets.data();
        if (pc.size > 0)
        {
            if (pc.size % 4 != 0 || pc.offset % 4 != 0 || pc.offset + pc.size > limits_.maxPushConstantSize)
            {
                Engine::Log::Error(
                        "[RHI/Vulkan] PipelineLayout: push constants {}+{} invalid (limit {}, 4-byte aligned)",
                        pc.offset, pc.size, limits_.maxPushConstantSize);
                return std::unexpected(Result::InvalidDescription);
            }
            range.stageFlags          = pc.stages == ShaderStage::None ? VK_SHADER_STAGE_ALL : ToVk(pc.stages);
            range.offset              = pc.offset;
            range.size                = pc.size;
            ci.pushConstantRangeCount = 1;
            ci.pPushConstantRanges    = &range;
        }

        VkPipelineLayout layout = VK_NULL_HANDLE;
        if (const VkResult vr = vkCreatePipelineLayout(device_, &ci, nullptr, &layout); vr != VK_SUCCESS)
            return std::unexpected(FromVkResult(vr));
        layoutCache_.emplace(std::move(key), layout);
        return layout;
    }

    Result VulkanDevice::ValidateShaderAgainstLayout(const ShaderSlot &shader, const PipelineLayoutDesc &layout,
                                                     const char *pipelineName) const
    {
        const ShaderReflection &r = shader.reflection;
        if (!r.valid)
            return Result::Ok;

        for (const ReflectedBinding &b: r.bindings)
        {
            if (b.set >= layout.setCount)
            {
                Engine::Log::Error(
                        "[RHI/Vulkan] Pipeline '{}': shader uses set {} (binding {} '{}') but the layout has "
                        "only {} set(s)",
                        pipelineName, b.set, b.binding, b.name, layout.setCount);
                return Result::PipelineIncompatible;
            }
            const auto *l = bindLayouts_.Get(layout.sets[b.set]);
            if (!l)
                return Result::InvalidHandle;

            const BindLayoutEntry *le = nullptr;
            for (const auto &cand: l->entries)
                if (cand.binding == b.binding)
                {
                    le = &cand;
                    break;
                }
            if (!le)
            {
                Engine::Log::Error(
                        "[RHI/Vulkan] Pipeline '{}': shader binding set {} / binding {} '{}' is missing from "
                        "the bind layout",
                        pipelineName, b.set, b.binding, b.name);
                return Result::PipelineIncompatible;
            }
            if (!TypesCompatible(b.type, le->type))
            {
                Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': set {} / binding {} '{}' type mismatch between shader "
                                   "and bind layout",
                                   pipelineName, b.set, b.binding, b.name);
                return Result::PipelineIncompatible;
            }
            if (le->stages != ShaderStage::None && !HasFlag(le->stages, b.stages))
            {
                Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': set {} / binding {} '{}' is not visible to the shader "
                                   "stage that uses it",
                                   pipelineName, b.set, b.binding, b.name);
                return Result::PipelineIncompatible;
            }
            if (!b.unbounded && le->count < b.count)
            {
                Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': set {} / binding {} '{}' array size {} exceeds layout "
                                   "count {}",
                                   pipelineName, b.set, b.binding, b.name, b.count, le->count);
                return Result::PipelineIncompatible;
            }
        }

        if (r.pushConstants.size > 0)
        {
            const PushConstantRange &have = layout.pushConstants;
            const bool covered = have.size > 0 && r.pushConstants.offset >= have.offset &&
                                 r.pushConstants.offset + r.pushConstants.size <= have.offset + have.size &&
                                 (have.stages == ShaderStage::None || HasFlag(have.stages, r.pushConstants.stages));
            if (!covered)
            {
                Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': shader push constants [{}, +{}) are not covered by the "
                                   "layout's push constant range",
                                   pipelineName, r.pushConstants.offset, r.pushConstants.size);
                return Result::PipelineIncompatible;
            }
        }
        return Result::Ok;
    }

    // ================================================================ graphics pipelines
    Expected<RhiPipeline> VulkanDevice::CreateGraphicsPipeline(const GraphicsPipelineDesc &desc)
    {
        const char *name = NameOrDefault(desc.debugName);

        // ---- gather and classify stages
        std::array<const ShaderSlot *, 6> slots{};
        const ShaderSlot *vs = nullptr, *tcs = nullptr, *tes = nullptr, *gs = nullptr, *fs = nullptr, *ts = nullptr,
                         *ms = nullptr;
        if (desc.shaderCount == 0 || desc.shaderCount > slots.size())
            return std::unexpected(Result::InvalidDescription);

        for (uint32_t i = 0; i < desc.shaderCount; ++i)
        {
            const auto *s = shaders_.Get(desc.shaders[i]);
            if (!s)
                return std::unexpected(Result::InvalidHandle);
            if (!IsGraphicsStage(s->stage))
            {
                Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': shader {} is not a graphics stage", name, i);
                return std::unexpected(Result::InvalidDescription);
            }
            const ShaderSlot **dst = s->stage == ShaderStage::Vertex        ? &vs
                                     : s->stage == ShaderStage::TessControl ? &tcs
                                     : s->stage == ShaderStage::TessEval    ? &tes
                                     : s->stage == ShaderStage::Geometry    ? &gs
                                     : s->stage == ShaderStage::Fragment    ? &fs
                                     : s->stage == ShaderStage::Task        ? &ts
                                                                            : &ms;
            if (*dst)
            {
                Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': duplicate shader stage", name);
                return std::unexpected(Result::InvalidDescription);
            }
            *dst     = s;
            slots[i] = s;
        }

        const bool meshPipeline = ms != nullptr;
        if (meshPipeline)
        {
            if (!features_.meshShader)
                return std::unexpected(Result::UnsupportedFeature);
            if (vs || tcs || tes || gs)
            {
                Engine::Log::Error(
                        "[RHI/Vulkan] Pipeline '{}': mesh pipelines cannot include vertex/tess/geometry stages", name);
                return std::unexpected(Result::InvalidDescription);
            }
        } else
        {
            if (!vs || ts)
            {
                Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': a vertex shader is required (task needs a mesh stage)",
                                   name);
                return std::unexpected(Result::InvalidDescription);
            }
        }

        const bool tess = tcs || tes;
        if (tess)
        {
            if (!tcs || !tes)
            {
                Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': tessellation needs both control and evaluation stages",
                                   name);
                return std::unexpected(Result::InvalidDescription);
            }
            if (!features_.tessellation)
                return std::unexpected(Result::UnsupportedFeature);
            if (desc.topology != PrimitiveTopology::PatchList)
            {
                Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': tessellation requires PatchList topology", name);
                return std::unexpected(Result::InvalidDescription);
            }
            if (desc.patchControlPoints == 0 || desc.patchControlPoints > limits_.maxTessellationPatchSize)
            {
                Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': patchControlPoints {} outside [1, {}]", name,
                                   desc.patchControlPoints, limits_.maxTessellationPatchSize);
                return std::unexpected(Result::InvalidDescription);
            }
        } else if (!meshPipeline && desc.topology == PrimitiveTopology::PatchList)
        {
            Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': PatchList topology requires tessellation stages", name);
            return std::unexpected(Result::InvalidDescription);
        }
        if (gs && !features_.geometryShader)
            return std::unexpected(Result::UnsupportedFeature);

        // ---- fixed-function feature checks
        if (desc.raster.conservative)
            return std::unexpected(Result::UnsupportedFeature);
        if (desc.raster.depthClamp && !features_.depthClamp)
            return std::unexpected(Result::UnsupportedFeature);
        if (desc.raster.polygonMode != PolygonMode::Fill && !features_.fillModeNonSolid)
            return std::unexpected(Result::UnsupportedFeature);
        if (desc.raster.lineWidth != 1.f && !features_.wideLines)
            return std::unexpected(Result::UnsupportedFeature);

        const RenderingFormats &fmts = desc.formats;
        if (fmts.colorCount > kMaxColorAttachments || fmts.colorCount > limits_.maxColorAttachments)
            return std::unexpected(Result::InvalidDescription);
        if (fmts.samples == 0 || (fmts.samples & (fmts.samples - 1)) != 0 || (limits_.sampleCounts & fmts.samples) == 0)
        {
            Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': unsupported sample count {}", name, fmts.samples);
            return std::unexpected(Result::InvalidDescription);
        }
        for (uint32_t i = 0; i < fmts.colorCount; ++i)
            if (ToVk(fmts.color[i]) == VK_FORMAT_UNDEFINED)
            {
                Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': colour attachment {} has an invalid format", name, i);
                return std::unexpected(Result::UnsupportedFormat);
            }

        if (fmts.colorCount > 1 && !features_.independentBlend)
            for (uint32_t i = 1; i < fmts.colorCount; ++i)
            {
                const BlendAttachment &a = desc.blend[0], &b = desc.blend[i];
                if (a.enable != b.enable || a.srcColor != b.srcColor || a.dstColor != b.dstColor ||
                    a.colorOp != b.colorOp || a.srcAlpha != b.srcAlpha || a.dstAlpha != b.dstAlpha ||
                    a.alphaOp != b.alphaOp || a.writeMask != b.writeMask)
                    return std::unexpected(Result::UnsupportedFeature);
            }

        // ---- layout and shader/layout/vertex-input validation
        auto layout = GetOrCreatePipelineLayout(desc.layout);
        if (!layout)
            return std::unexpected(layout.error());

        for (const ShaderSlot *s: slots)
            if (s)
                if (const Result r = ValidateShaderAgainstLayout(*s, desc.layout, name); Failed(r))
                    return std::unexpected(r);

        if (vs && vs->reflection.valid)
        {
            for (const ReflectedVertexInput &in: vs->reflection.vertexInputs)
            {
                const VertexAttribute *match = nullptr;
                for (const VertexAttribute &a: desc.vertexAttributes)
                    if (a.location == in.location)
                    {
                        match = &a;
                        break;
                    }
                if (!match)
                {
                    Engine::Log::Error(
                            "[RHI/Vulkan] Pipeline '{}': vertex shader input location {} '{}' has no matching "
                            "vertex attribute",
                            name, in.location, in.name);
                    return std::unexpected(Result::PipelineIncompatible);
                }
                if (!VertexFormatsCompatible(in.format, match->format))
                {
                    Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': vertex input location {} '{}' float/int kind does "
                                       "not match the supplied attribute format",
                                       name, in.location, in.name);
                    return std::unexpected(Result::PipelineIncompatible);
                }
            }
        }
        for (const VertexAttribute &a: desc.vertexAttributes)
        {
            const bool bound = std::ranges::any_of(desc.vertexBindings,
                                                   [&](const VertexBinding &b) { return b.binding == a.binding; });
            if (!bound)
            {
                Engine::Log::Error(
                        "[RHI/Vulkan] Pipeline '{}': attribute location {} uses undeclared vertex binding {}", name,
                        a.location, a.binding);
                return std::unexpected(Result::InvalidDescription);
            }
        }

        // ---- build the Vulkan state
        std::vector<VkPipelineShaderStageCreateInfo> stages;
        for (const ShaderSlot *s: slots)
        {
            if (!s)
                continue;
            VkPipelineShaderStageCreateInfo si = {};
            si.sType                           = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            si.stage                           = static_cast<VkShaderStageFlagBits>(ToVk(s->stage));
            si.module                          = s->module;
            si.pName                           = s->entry.c_str();
            stages.push_back(si);
        }

        std::vector<VkVertexInputBindingDescription> vbind;
        for (const VertexBinding &b: desc.vertexBindings)
            vbind.push_back({b.binding, b.stride,
                             b.rate == VertexInputRate::PerVertex ? VK_VERTEX_INPUT_RATE_VERTEX
                                                                  : VK_VERTEX_INPUT_RATE_INSTANCE});
        std::vector<VkVertexInputAttributeDescription> vattr;
        for (const VertexAttribute &a: desc.vertexAttributes)
            vattr.push_back({a.location, a.binding, ToVk(a.format), a.offset});

        VkPipelineVertexInputStateCreateInfo vi = {};
        vi.sType                                = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vi.vertexBindingDescriptionCount        = static_cast<uint32_t>(vbind.size());
        vi.pVertexBindingDescriptions           = vbind.data();
        vi.vertexAttributeDescriptionCount      = static_cast<uint32_t>(vattr.size());
        vi.pVertexAttributeDescriptions         = vattr.data();

        VkPipelineInputAssemblyStateCreateInfo ia = {};
        ia.sType                                  = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        ia.topology                               = ToVk(desc.topology);

        VkPipelineTessellationStateCreateInfo ts_ = {};
        ts_.sType                                 = VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO;
        ts_.patchControlPoints                    = desc.patchControlPoints;

        VkPipelineViewportStateCreateInfo vp = {};
        vp.sType                             = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        vp.viewportCount                     = 1;
        vp.scissorCount                      = 1;

        const RasterState &rs                       = desc.raster;
        VkPipelineRasterizationStateCreateInfo rast = {};
        rast.sType                                  = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rast.depthClampEnable                       = rs.depthClamp ? VK_TRUE : VK_FALSE;
        rast.polygonMode                            = ToVk(rs.polygonMode);
        rast.cullMode                               = ToVk(rs.cullMode);
        rast.frontFace                              = ToVk(rs.frontFace);
        rast.depthBiasEnable                        = rs.depthBias ? VK_TRUE : VK_FALSE;
        rast.depthBiasConstantFactor                = rs.depthBiasConstant;
        rast.depthBiasSlopeFactor                   = rs.depthBiasSlope;
        rast.depthBiasClamp                         = features_.depthBiasClamp ? rs.depthBiasClamp : 0.f;
        rast.lineWidth                              = rs.lineWidth;

        VkPipelineMultisampleStateCreateInfo ms_ = {};
        ms_.sType                                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        ms_.rasterizationSamples                 = ToVkSamples(fmts.samples);

        const DepthStencilState &ds = desc.depthStencil;
        auto face                   = [](const StencilFace &f, const DepthStencilState &d)
        {
            VkStencilOpState s = {};
            s.failOp           = ToVk(f.fail);
            s.passOp           = ToVk(f.pass);
            s.depthFailOp      = ToVk(f.depthFail);
            s.compareOp        = ToVk(f.compare);
            s.compareMask      = d.stencilReadMask;
            s.writeMask        = d.stencilWriteMask;
            s.reference        = 0;
            return s;
        };
        VkPipelineDepthStencilStateCreateInfo dss = {};
        dss.sType                                 = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        dss.depthTestEnable                       = ds.depthTest ? VK_TRUE : VK_FALSE;
        dss.depthWriteEnable                      = ds.depthWrite ? VK_TRUE : VK_FALSE;
        dss.depthCompareOp                        = ToVk(ds.depthCompare);
        dss.stencilTestEnable                     = ds.stencilTest ? VK_TRUE : VK_FALSE;
        dss.front                                 = face(ds.front, ds);
        dss.back                                  = face(ds.back, ds);

        std::array<VkPipelineColorBlendAttachmentState, kMaxColorAttachments> blend{};
        for (uint32_t i = 0; i < fmts.colorCount; ++i)
        {
            const BlendAttachment &a     = desc.blend[i];
            blend[i].blendEnable         = a.enable ? VK_TRUE : VK_FALSE;
            blend[i].srcColorBlendFactor = ToVk(a.srcColor);
            blend[i].dstColorBlendFactor = ToVk(a.dstColor);
            blend[i].colorBlendOp        = ToVk(a.colorOp);
            blend[i].srcAlphaBlendFactor = ToVk(a.srcAlpha);
            blend[i].dstAlphaBlendFactor = ToVk(a.dstAlpha);
            blend[i].alphaBlendOp        = ToVk(a.alphaOp);
            blend[i].colorWriteMask      = ToVk(a.writeMask);
        }
        VkPipelineColorBlendStateCreateInfo cb = {};
        cb.sType                               = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        cb.attachmentCount                     = fmts.colorCount;
        cb.pAttachments                        = blend.data();

        constexpr VkDynamicState dynamics[]  = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                                VK_DYNAMIC_STATE_DEPTH_BIAS};
        VkPipelineDynamicStateCreateInfo dyn = {};
        dyn.sType                            = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dyn.dynamicStateCount                = static_cast<uint32_t>(std::size(dynamics));
        dyn.pDynamicStates                   = dynamics;

        // Dynamic rendering: attachment formats instead of a render pass.
        std::array<VkFormat, kMaxColorAttachments> colorFormats{};
        for (uint32_t i = 0; i < fmts.colorCount; ++i)
            colorFormats[i] = ToVk(fmts.color[i]);
        VkPipelineRenderingCreateInfo rendering = {};
        rendering.sType                         = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
        rendering.colorAttachmentCount          = fmts.colorCount;
        rendering.pColorAttachmentFormats       = colorFormats.data();
        rendering.depthAttachmentFormat = IsDepth(fmts.depthStencil) ? ToVk(fmts.depthStencil) : VK_FORMAT_UNDEFINED;
        rendering.stencilAttachmentFormat =
                HasStencil(fmts.depthStencil) ? ToVk(fmts.depthStencil) : VK_FORMAT_UNDEFINED;

        VkGraphicsPipelineCreateInfo gci = {};
        gci.sType                        = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        gci.pNext                        = &rendering;
        gci.stageCount                   = static_cast<uint32_t>(stages.size());
        gci.pStages                      = stages.data();
        gci.pVertexInputState            = meshPipeline ? nullptr : &vi;
        gci.pInputAssemblyState          = meshPipeline ? nullptr : &ia;
        gci.pTessellationState           = tess ? &ts_ : nullptr;
        gci.pViewportState               = &vp;
        gci.pRasterizationState          = &rast;
        gci.pMultisampleState            = &ms_;
        gci.pDepthStencilState           = &dss;
        gci.pColorBlendState             = &cb;
        gci.pDynamicState                = &dyn;
        gci.layout                       = *layout;
        gci.renderPass                   = VK_NULL_HANDLE;

        PipelineSlot slot;
        slot.layout    = *layout;
        slot.bindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        if (const VkResult vr = vkCreateGraphicsPipelines(device_, pipelineCache_, 1, &gci, nullptr, &slot.pipeline);
            vr != VK_SUCCESS)
        {
            Engine::Log::Error("[RHI/Vulkan] vkCreateGraphicsPipelines failed for '{}' ({})", name,
                               static_cast<int>(vr));
            return std::unexpected(vr == VK_ERROR_OUT_OF_HOST_MEMORY || vr == VK_ERROR_OUT_OF_DEVICE_MEMORY
                                           ? FromVkResult(vr)
                                           : Result::PipelineCreationFailed);
        }

        VkPipeline native   = slot.pipeline;
        const RhiPipeline h = pipelines_.Acquire(std::move(slot));
        if (!h)
        {
            vkDestroyPipeline(device_, native, nullptr);
            return std::unexpected(Result::OutOfHostMemory);
        }
        SetObjectName(VK_OBJECT_TYPE_PIPELINE, ToU64(native), desc.debugName);
        return h;
    }

    // ================================================================ compute pipelines
    Expected<RhiPipeline> VulkanDevice::CreateComputePipeline(const ComputePipelineDesc &desc)
    {
        const char *name = NameOrDefault(desc.debugName);
        const auto *cs   = shaders_.Get(desc.shader);
        if (!cs)
            return std::unexpected(Result::InvalidHandle);
        if (cs->stage != ShaderStage::Compute)
        {
            Engine::Log::Error("[RHI/Vulkan] Pipeline '{}': shader is not a compute stage", name);
            return std::unexpected(Result::InvalidDescription);
        }

        if (cs->reflection.valid)
            for (int i = 0; i < 3; ++i)
                if (cs->reflection.localSize[i] > limits_.maxComputeWorkGroupSize[i])
                {
                    Engine::Log::Error(
                            "[RHI/Vulkan] Pipeline '{}': local size {} exceeds the device limit {} on axis {}", name,
                            cs->reflection.localSize[i], limits_.maxComputeWorkGroupSize[i], i);
                    return std::unexpected(Result::PipelineIncompatible);
                }

        auto layout = GetOrCreatePipelineLayout(desc.layout);
        if (!layout)
            return std::unexpected(layout.error());
        if (const Result r = ValidateShaderAgainstLayout(*cs, desc.layout, name); Failed(r))
            return std::unexpected(r);

        VkComputePipelineCreateInfo ci = {};
        ci.sType                       = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
        ci.stage.sType                 = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage                 = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module                = cs->module;
        ci.stage.pName                 = cs->entry.c_str();
        ci.layout                      = *layout;

        PipelineSlot slot;
        slot.layout    = *layout;
        slot.bindPoint = VK_PIPELINE_BIND_POINT_COMPUTE;
        if (const VkResult vr = vkCreateComputePipelines(device_, pipelineCache_, 1, &ci, nullptr, &slot.pipeline);
            vr != VK_SUCCESS)
        {
            Engine::Log::Error("[RHI/Vulkan] vkCreateComputePipelines failed for '{}' ({})", name,
                               static_cast<int>(vr));
            return std::unexpected(Result::PipelineCreationFailed);
        }

        VkPipeline native   = slot.pipeline;
        const RhiPipeline h = pipelines_.Acquire(std::move(slot));
        if (!h)
        {
            vkDestroyPipeline(device_, native, nullptr);
            return std::unexpected(Result::OutOfHostMemory);
        }
        SetObjectName(VK_OBJECT_TYPE_PIPELINE, ToU64(native), desc.debugName);
        return h;
    }

    void VulkanDevice::Destroy(RhiPipeline h)
    {
        // The VkPipelineLayout is shared through layoutCache_ and lives until device shutdown.
        if (auto s = pipelines_.Release(h))
            Retire({Retired::Kind::Pipeline, 0, ToU64(s->pipeline), nullptr, 0});
    }

    // ================================================================ pipeline cache persistence
    void VulkanDevice::LoadPipelineCacheFile(const char *path, std::vector<std::byte> &outData) const
    {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        if (!in)
            return; // first run: nothing cached yet
        const std::streamsize size = in.tellg();
        if (size <= 0)
            return;
        outData.resize(static_cast<size_t>(size));
        in.seekg(0);
        if (!in.read(reinterpret_cast<char *>(outData.data()), size))
            outData.clear();
        else
            Engine::Log::Info("[RHI/Vulkan] Loaded pipeline cache ({} KiB) from {}", outData.size() / 1024, path);
    }

    Result VulkanDevice::SavePipelineCache(const char *path)
    {
        const std::string target = (path && *path) ? std::string(path) : pipelineCachePath_;
        if (target.empty() || !pipelineCache_)
            return Result::InvalidDescription;

        size_t size = 0;
        if (const VkResult vr = vkGetPipelineCacheData(device_, pipelineCache_, &size, nullptr); vr != VK_SUCCESS)
            return FromVkResult(vr);
        std::vector<std::byte> data(size);
        if (const VkResult vr = vkGetPipelineCacheData(device_, pipelineCache_, &size, data.data());
            vr != VK_SUCCESS && vr != VK_INCOMPLETE)
            return FromVkResult(vr);
        data.resize(size);

        // Write to a temp file and rename, so a crash mid-write never leaves a truncated cache behind.
        std::error_code ec;
        const std::filesystem::path p(target);
        if (p.has_parent_path())
            std::filesystem::create_directories(p.parent_path(), ec);
        const std::filesystem::path tmp = p.string() + ".tmp";
        {
            std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
            if (!out)
                return Result::Unknown;
            out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
            if (!out)
                return Result::Unknown;
        }
        std::filesystem::rename(tmp, p, ec);
        if (ec)
        {
            std::filesystem::remove(tmp, ec);
            return Result::Unknown;
        }
        Engine::Log::Info("[RHI/Vulkan] Saved pipeline cache ({} KiB) to {}", data.size() / 1024, target);
        return Result::Ok;
    }

    // ================================================================ teardown (device idle, retire queue drained)
    void VulkanDevice::ShutdownDescriptorsAndPipelines()
    {
        uint32_t leaked = 0;

        pipelines_.ForEachLive(
                [&](auto, const PipelineSlot &s)
                {
                    ++leaked;
                    vkDestroyPipeline(device_, s.pipeline, nullptr);
                });
        bindLayouts_.ForEachLive(
                [&](auto, const BindLayoutSlot &s)
                {
                    ++leaked;
                    vkDestroyDescriptorSetLayout(device_, s.layout, nullptr);
                });
        // Bind groups are plain sets inside pools; destroying the pools below frees them.
        bindGroups_.ForEachLive([&](auto, const BindGroupSlot &) { ++leaked; });

        {
            std::lock_guard lock(descMutex_);
            for (DescPool &p: descPools_)
                if (p.pool)
                    vkDestroyDescriptorPool(device_, p.pool, nullptr);
            descPools_.clear();
        }
        {
            std::lock_guard lock(layoutCacheMutex_);
            for (auto &[_, l]: layoutCache_)
                vkDestroyPipelineLayout(device_, l, nullptr);
            layoutCache_.clear();
        }

        if (leaked)
            Engine::Log::Warning(
                    "[RHI/Vulkan] {} pipelines/bind layouts/bind groups were still alive at device shutdown", leaked);
    }

} // namespace SF::RHI::Vulkan
