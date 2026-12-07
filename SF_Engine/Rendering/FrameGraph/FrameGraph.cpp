#include "FrameGraph.hpp"

#include <algorithm>
#include <cassert>
#include <set>

#include <Engine/Log/Log.hpp>
#include <Rendering/RHI/Images/Image.hpp>
#include <Rendering/RenderSystem.hpp>

namespace SF::Engine
{
    ResourceHandle FrameGraph::ImportResource(std::string name, std::function<Texture()> resolve,
                                              const ResourceState &initialState, const VkImageLayout restLayout)
    {
        assert(resourcesByName.find(name) == resourcesByName.end() &&
               "FrameGraph::ImportResource: a resource with this name is already registered");

        const auto handle = static_cast<ResourceHandle>(resources.size());
        resourcesByName.emplace(name, handle);
        resources.push_back(ResourceEntry{
                .name                     = std::move(name),
                .resolve                  = std::move(resolve),
                .state                    = initialState,
                .lastView                 = VK_NULL_HANDLE,
                .seenAttachmentGeneration = 0,
                .generation               = 0,
                .transient                = std::nullopt,
                .restLayout               = VK_IMAGE_LAYOUT_UNDEFINED,
        });
        resources.back().restLayout = restLayout;
        return handle;
    }

    ResourceHandle FrameGraph::FindResource(std::string_view name) const
    {
        // std::string(name) rather than a transparent-hash lookup: this only ever runs at
        // graph-setup time (a handful of calls total), never per frame, so the extra
        // allocation is a non-issue and not worth widening the map's hasher/comparator for.
        if (const auto it = resourcesByName.find(std::string(name)); it != resourcesByName.end())
            return it->second;
        return static_cast<ResourceHandle>(-1);
    }

    ResourceHandle FrameGraph::RequireResource(std::string_view name) const
    {
        const auto handle = FindResource(name);
        assert(handle != static_cast<ResourceHandle>(-1) &&
               "FrameGraph::RequireResource: no resource registered with this name");
        return handle;
    }

    Texture FrameGraph::Resolve(ResourceHandle resource, uint64_t *outGeneration) const
    {
        assert(resource < resources.size() && "FrameGraph::Resolve: invalid resource handle");
        const auto &entry = resources[resource];
        const Texture tex = entry.resolve ? entry.resolve() : Texture{};

        // "Same resource" = same view AND same engine attachment generation. A recycled view
        // handle value after a rebuild would otherwise look unchanged and leave descriptors
        // pointing at a destroyed image (the GPU-hang bug RenderSystem::GetAttachmentGeneration()
        // exists to prevent). Over-invalidates on resize, which only costs a descriptor rewrite.
        const uint64_t attachmentGen = RenderSystem::Get()->GetAttachmentGeneration();
        if (entry.seenAttachmentGeneration != attachmentGen || entry.lastView != tex.view)
        {
            entry.seenAttachmentGeneration = attachmentGen;
            entry.lastView                 = tex.view;
            ++entry.generation;
        }

        if (outGeneration)
            *outGeneration = entry.generation;
        return tex;
    }

    FrameGraphRenderpassNode &FrameGraph::AddPass(std::string_view name, EngineRenderpass &pass)
    {
        const auto id = static_cast<uint32_t>(nodes.size());

        // Constructed as a named local, then moved in, rather than nodes.emplace_back(...)
        // directly: FrameGraphRenderpassNode's constructor is private (only FrameGraph is a
        // friend), and access control for a constructor invoked deep inside
        // std::deque::emplace_back is checked against libstdc++'s own internals, not against
        // FrameGraph, so emplace_back can't call it even with the friend declaration. A direct
        // construction right here, in FrameGraph's own code, is a context the friendship
        // actually covers; push_back then only needs the public move constructor.
        FrameGraphRenderpassNode temp(name, id, &pass);
        nodes.push_back(std::move(temp));
        return nodes.back();
    }

    void FrameGraph::Read(FrameGraphRenderpassNode &node, ResourceHandle resource, ResourceUsage usage)
    {
        node.AddRead(resource, static_cast<uint32_t>(usage));
    }

    void FrameGraph::Write(FrameGraphRenderpassNode &node, ResourceHandle resource, ResourceUsage usage)
    {
        node.AddWrite(resource, static_cast<uint32_t>(usage));
    }

    void FrameGraph::Create(FrameGraphRenderpassNode &node, ResourceHandle resource, ResourceUsage usage)
    {
        node.AddCreate(resource, static_cast<uint32_t>(usage));
    }

    void FrameGraph::MarkSideEffect(FrameGraphRenderpassNode &node) { node.MarkSideEffect(); }

    void FrameGraph::SetColorTarget(FrameGraphRenderpassNode &node, const uint32_t slot, const ResourceHandle resource)
    {
        if (node.colorTargets.size() <= slot)
            node.colorTargets.resize(slot + 1, ~0u);
        node.colorTargets[slot] = resource;
    }

    void FrameGraph::SetDepthTarget(FrameGraphRenderpassNode &node, const ResourceHandle resource)
    {
        node.depthTarget = resource;
    }

    void FrameGraph::SetQueue(FrameGraphRenderpassNode &node, const FrameGraphRenderpassNode::QueueKind queue)
    {
        node.queue = queue;
    }

    std::vector<std::vector<uint32_t>> FrameGraph::BuildDependencyEdges() const
    {
        std::vector<std::vector<uint32_t>> dependsOn(nodes.size());
        std::unordered_map<ResourceHandle, uint32_t> lastWriter;

        for (uint32_t i = 0; i < nodes.size(); ++i)
        {
            const auto &node = nodes[i];

            // A Write depends on whatever produced the resource before it, same as a Read does:
            // most passes in this engine accumulate onto a render target via blend state (GBuffer
            // -> DeferredLight -> Atmosphere composite all draw onto "hdr" without ever sampling
            // it as a texture), which is exactly as real a data dependency on the prior pass as an
            // explicit shader read would be. Only Create is exempt. It explicitly means "I don't
            // care what was here", so it doesn't chain onto a prior producer.
            for (const auto &r: node.each(FrameGraphRenderpassNode::Read{}))
                if (const auto it = lastWriter.find(r.id); it != lastWriter.end())
                    dependsOn[i].push_back(it->second);
            for (const auto &w: node.each(FrameGraphRenderpassNode::Write{}))
                if (const auto it = lastWriter.find(w.id); it != lastWriter.end())
                    dependsOn[i].push_back(it->second);

            for (const auto &c: node.each(FrameGraphRenderpassNode::Create{}))
                lastWriter[c.id] = i;
            for (const auto &w: node.each(FrameGraphRenderpassNode::Write{}))
                lastWriter[w.id] = i;
        }

        return dependsOn;
    }

    void FrameGraph::Cull(const std::vector<std::vector<uint32_t>> &dependsOn)
    {
        const auto n = static_cast<uint32_t>(nodes.size());

        std::vector<bool> necessary(n, false);
        std::vector<uint32_t> stack;

        for (uint32_t i = 0; i < n; ++i)
        {
            nodes[i].refCount = 0;
            if (nodes[i].HasSideEffect())
            {
                necessary[i] = true;
                stack.push_back(i);
            }
        }

        // Backward reachability from every side-effect node: anything a necessary node
        // transitively depends on is necessary too. refCount is bumped on every traversed edge
        // (not just the first time a dependency is discovered) so it ends up as an accurate
        // "how many surviving passes actually read this pass's output" diagnostic count,
        // matching what FrameGraphNode::RefCount()/CanExecute() expect.
        while (!stack.empty())
        {
            const uint32_t i = stack.back();
            stack.pop_back();

            for (const uint32_t dep: dependsOn[i])
            {
                if (!necessary[dep])
                {
                    necessary[dep] = true;
                    stack.push_back(dep);
                }
                nodes[dep].refCount++;
            }
        }

        for (uint32_t i = 0; i < n; ++i)
        {
            nodes[i].SetCulled(!necessary[i]);
            nodes[i].GetPass()->SetEnabled(necessary[i]);
        }
    }

    void FrameGraph::TopoSort(const std::vector<std::vector<uint32_t>> &dependsOn)
    {
        const auto n = static_cast<uint32_t>(nodes.size());

        std::vector<uint32_t> indegree(n, 0);
        std::vector<std::vector<uint32_t>> dependents(n);

        for (uint32_t i = 0; i < n; ++i)
        {
            if (nodes[i].IsCulled())
                continue;

            // Every dependency of a surviving node is itself necessarily surviving -- Cull()
            // marks a node's entire transitive dependency closure as necessary, so this can't
            // point at a culled node.
            for (const uint32_t d: dependsOn[i])
            {
                dependents[d].push_back(i);
                indegree[i]++;
            }
        }

        // Kahn's algorithm, with the "ready" set ordered by declaration index so that, among
        // several passes that could legally run next, the one declared earliest wins -- keeps
        // the compiled order stable and predictable rather than depending on hash/insertion
        // iteration order.
        std::set<uint32_t> ready;
        for (uint32_t i = 0; i < n; ++i)
            if (!nodes[i].IsCulled() && indegree[i] == 0)
                ready.insert(i);

        order.clear();
        order.reserve(n);

        while (!ready.empty())
        {
            const uint32_t i = *ready.begin();
            ready.erase(ready.begin());
            order.push_back(i);

            for (const uint32_t dependent: dependents[i])
                if (--indegree[dependent] == 0)
                    ready.insert(dependent);
        }

        const auto survivingCount =
                static_cast<size_t>(std::ranges::count_if(nodes, [](const auto &node) { return !node.IsCulled(); }));

        if (order.size() != survivingCount)
            Log::Error("FrameGraph::Compile: cycle detected among surviving passes ({} of {} passes could be "
                       "ordered) -- two passes are declared as reading resources the other one writes. Execution "
                       "order was left partial; the un-orderable passes were NOT disabled, so they'll still run, "
                       "just in whatever order EngineRenderpassManager's stage/order tiebreak picks.",
                       order.size(), survivingCount);

        for (uint32_t rank = 0; rank < order.size(); ++rank)
            nodes[order[rank]].GetPass()->SetOrder(static_cast<int>(rank));
    }

    void FrameGraph::DetectHazards() const
    {
        // Only a Create is ever flagged as a potential stomp: a Write is a read-modify-write (it
        // depends on and consumes whatever came before, per BuildDependencyEdges above), so a
        // Create->Write->Write chain is completely normal accumulation and never a hazard. What's
        // NOT normal is a Create landing on a resource that something already Wrote (or Created)
        // this frame without that earlier output ever being consumed -- that's a silent stomp,
        // and it's exactly the atmosphere/hdr bug shape: a compute PreRender() Write into "hdr",
        // then the renderpass's implicit clear (a Create, from the graph's point of view) wiping
        // it before anything read it.
        struct LastProducer
        {
            uint32_t nodeIdx;
            bool consumedSince;
        };

        std::unordered_map<ResourceHandle, LastProducer> last;

        // Deliberately walks raw declaration order (0..nodes.size()), NOT the post-cull `order`
        // list -- this has to run and warn regardless of whether Cull() would also end up
        // disabling the offending pass. A write that's immediately clobbered with nothing
        // consuming it is exactly the kind of thing Cull() correctly (and silently) turns off,
        // which is the right call for saving the wasted GPU work, but means the warning would
        // never fire if this only looked at survivors -- and "why did my pass stop running" is a
        // much worse debugging experience than a warning explaining the mis-wiring up front.
        for (uint32_t idx = 0; idx < nodes.size(); ++idx)
        {
            const auto &node = nodes[idx];

            for (const auto &r: node.each(FrameGraphRenderpassNode::Read{}))
                if (const auto it = last.find(r.id); it != last.end())
                    it->second.consumedSince = true;
            for (const auto &w: node.each(FrameGraphRenderpassNode::Write{}))
                if (const auto it = last.find(w.id); it != last.end())
                    it->second.consumedSince = true;

            for (const auto &c: node.each(FrameGraphRenderpassNode::Create{}))
            {
                if (const auto it = last.find(c.id); it != last.end() && !it->second.consumedSince)
                {
                    Log::Warning("FrameGraph: '{}' (re)creates resource '{}', discarding whatever '{}' left there -- "
                                 "nothing ever read or wrote (i.e. consumed) '{}'s output first, so that work is "
                                 "wasted at best. This is exactly the atmosphere/hdr clear-after-compute bug shape: a "
                                 "renderpass clearing an attachment a compute pass just wrote into, with nothing "
                                 "consuming the compute output first.",
                                 nodes[idx].Name(), resources[c.id].name, nodes[it->second.nodeIdx].Name(),
                                 nodes[it->second.nodeIdx].Name());
                }
                last[c.id] = {idx, false};
            }

            for (const auto &w: node.each(FrameGraphRenderpassNode::Write{}))
                if (!last.contains(w.id))
                    last[w.id] = {idx, false};
        }
    }

    void FrameGraph::BuildBarrierPlan()
    {
        // Two passes over `order`, both updating resources[].state via the exact same
        // transitions, because every transition sets state unconditionally to
        // GetVulkanState(usage) regardless of what it was before, the state a resource ends
        // this frame in is a fixed point independent of where the pass started. Pass 1 finds
        // that fixed point (the true "end of last frame" state, since this same plan repeats
        // every frame); pass 2 replays the identical sequence starting from it and records the
        // real barrier list, so the very first access of a persistent resource each frame gets
        // a correct srcStage/srcAccess instead of an assumed-UNDEFINED one. See the frame graph
        // hookup notes for the worked example (this is what makes cross-frame WAR hazards on
        // reused resources like atmoColorRT_-style ping-pong targets come out correct).
        for (int pass = 0; pass < 2; ++pass)
        {
            const bool recording = (pass == 1);
            if (recording)
                pendingBarriers.clear();

            for (const uint32_t idx: order)
            {
                const auto &node          = nodes[idx];
                const uint32_t stageIndex = node.GetPass()->GetStage().first;

                const auto transition = [&](ResourceHandle id, ResourceUsage usage)
                {
                    auto &res = resources[id];
                    // Transients are synchronised by BuildTransientPlan() (image barriers with layouts).
                    if (res.transient)
                        return;
                    const auto target = GetVulkanState(usage);

                    if (res.state == target)
                        return;

                    if (recording)
                        pendingBarriers.push_back(PendingBarrier{stageIndex, res.state.last_stage,
                                                                 res.state.last_access, target.last_stage,
                                                                 target.last_access});

                    res.state = target;
                };

                for (const auto &[id, flags]: node.each(FrameGraphRenderpassNode::Read{}))
                    transition(id, static_cast<ResourceUsage>(flags));
                for (const auto &[id, flags]: node.each(FrameGraphRenderpassNode::Create{}))
                    transition(id, static_cast<ResourceUsage>(flags));
                for (const auto &[id, flags]: node.each(FrameGraphRenderpassNode::Write{}))
                    transition(id, static_cast<ResourceUsage>(flags));
            }
        }
    }

    void FrameGraph::Compile()
    {
        const auto dependsOn = BuildDependencyEdges();
        DetectHazards();
        Cull(dependsOn);
        TopoSort(dependsOn);
        BuildBarrierPlan();
        BuildTransientPlan();
        AllocateTransients();
        BuildAsyncPlan();

        // Declared render targets must match what the pass's stage/subpass will actually bind: the
        // pass's pipelines are built from one of the two, and a mismatch is a validation error at draw.
        for (const uint32_t idx: order)
        {
            const auto &node = nodes[idx];
            if (node.ColorTargets().empty() && !node.DepthTarget())
                continue;

            const auto stage = node.GetPass()->GetStage();
            const auto *rs   = RenderSystem::Get()->GetRenderStage(stage.first);
            if (!rs || stage.second >= rs->GetSubpasses().size())
                continue;

            const auto formats = rs->GetSubpassFormats(stage.second);
            bool match         = formats.color.size() == node.ColorTargets().size();
            for (size_t i = 0; match && i < formats.color.size(); ++i)
                match = node.ColorTargets()[i] != ~0u && FormatOf(node.ColorTargets()[i]) == formats.color[i];
            if (match && node.DepthTarget())
                match = FormatOf(*node.DepthTarget()) == formats.depth;

            if (!match)
                Log::Warning("FrameGraph: pass '{}' declares render targets that don't match the formats of its "
                             "stage ({}, {}). Pipelines built from the declaration will fail validation if the "
                             "pass still renders into that stage.",
                             node.Name(), stage.first, stage.second);
        }

        compiled = true;
    }

    void FrameGraph::EmitPendingBarriers(uint32_t renderStageIndex, const CommandBuffer &commandBuffer) const
    {
        VkPipelineStageFlags2 srcStage = 0, dstStage = 0;
        VkAccessFlags2 srcAccess = 0, dstAccess = 0;
        bool any = false;
        for (const auto &pending: pendingBarriers)
        {
            if (pending.renderStageIndex != renderStageIndex)
                continue;
            srcStage |= pending.srcStage;
            srcAccess |= pending.srcAccess;
            dstStage |= pending.dstStage;
            dstAccess |= pending.dstAccess;
            any = true;
        }

        if (!any)
            return;

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
        VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
        barrier.pNext         = nullptr;
        barrier.srcStageMask  = srcStage;
        barrier.srcAccessMask = srcAccess;
        barrier.dstStageMask  = dstStage;
        barrier.dstAccessMask = dstAccess;

        VkDependencyInfo dependencyInfo{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
        dependencyInfo.pNext              = nullptr;
        dependencyInfo.memoryBarrierCount = 1;
        dependencyInfo.pMemoryBarriers    = &barrier;
#pragma GCC diagnostic pop

        vkCmdPipelineBarrier2(commandBuffer, &dependencyInfo);
    }

    // ------------------------------------------------------------------------------------------
    // Transient resources
    // ------------------------------------------------------------------------------------------

    namespace
    {
        VkImageUsageFlags UsageFlagsFor(const ResourceUsage usage)
        {
            switch (usage)
            {
                case ResourceUsage::SampledTexture:
                    return VK_IMAGE_USAGE_SAMPLED_BIT;
                case ResourceUsage::StorageRead:
                case ResourceUsage::StorageWrite:
                    return VK_IMAGE_USAGE_STORAGE_BIT;
                default:
                    return 0;
            }
        }

        bool IsWriteAccess(const VkAccessFlags2 access)
        {
            return (access &
                    (VK_ACCESS_2_SHADER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                     VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT)) != 0;
        }
    } // namespace

    ResourceHandle FrameGraph::CreateTransientTexture(std::string name, const TransientTextureDesc &desc)
    {
        const auto handle = ImportResource(std::move(name), [this, h = static_cast<ResourceHandle>(resources.size())]
                                           { return ResolveTransient(h); });
        resources[handle].transient = TransientInfo{.desc = desc};
        return handle;
    }

    Texture FrameGraph::ResolveTransient(const ResourceHandle resource) const
    {
        const auto &info = resources[resource].transient;
        if (!info || info->allocIndex < 0 || static_cast<size_t>(info->allocIndex) >= transientTextures.size())
            return {};
        return transientTextures[info->allocIndex];
    }

    VkImageLayout FrameGraph::GetPlannedLayout(const ResourceHandle resource, const uint32_t renderStage) const
    {
        const auto it = plannedLayouts.find({resource, renderStage});
        return it == plannedLayouts.end() ? VK_IMAGE_LAYOUT_UNDEFINED : it->second;
    }

    void FrameGraph::SetViewExtent(const UVec2 &extent)
    {
        if (extent.x == 0 || extent.y == 0) // minimised window
            return;
        if (extent.x == viewExtent.x && extent.y == viewExtent.y)
            return;

        viewExtent = extent;
        if (compiled)
            AllocateTransients();
    }

    void FrameGraph::BuildTransientPlan()
    {
        stageEntryBarriers.clear();
        passBarriers.clear();
        plannedLayouts.clear();

        for (auto &r: resources)
        {
            if (!r.transient)
                continue;
            r.transient->usage     = 0;
            r.transient->firstSlot = ~0u;
            r.transient->lastSlot  = 0;
            r.transient->used      = false;
        }

        // Per (transient, render stage): which layout/stages/accesses the stage's passes need.
        struct StageUse
        {
            bool general                   = false;
            bool sampled                   = false;
            VkPipelineStageFlags2 dstStage = 0;
            VkAccessFlags2 dstAccess       = 0;
        };
        std::map<std::pair<ResourceHandle, uint32_t>, StageUse> stageUse;

        // Calls fn(id, usage) for every access of `node` that targets a (valid) transient.
        const auto forEachTransientAccess = [&](const FrameGraphRenderpassNode &node, auto &&fn)
        {
            const auto visit = [&](const auto &list)
            {
                for (const auto &[id, flags]: list)
                {
                    if (!resources[id].transient)
                        continue;
                    const auto usage = static_cast<ResourceUsage>(flags);
                    if (usage == ResourceUsage::ColorAttachment || usage == ResourceUsage::DepthStencilAttachment)
                    {
                        Log::Error("FrameGraph: pass '{}' uses transient '{}' as an attachment. Transients can only "
                                   "be sampled/storage; attachments belong to RhiRenderStage. Access ignored.",
                                   node.Name(), resources[id].name);
                        continue;
                    }
                    if (usage == ResourceUsage::None)
                        continue;
                    fn(id, usage);
                }
            };
            visit(node.each(FrameGraphRenderpassNode::Read{}));
            visit(node.each(FrameGraphRenderpassNode::Create{}));
            visit(node.each(FrameGraphRenderpassNode::Write{}));
        };

        // 1. Usage flags, lifetimes, per-stage needs (surviving passes only: culled passes never run).
        for (const uint32_t idx: order)
        {
            const auto &node     = nodes[idx];
            const uint32_t stage = node.GetPass()->GetStage().first;

            forEachTransientAccess(node,
                                   [&](const ResourceHandle id, const ResourceUsage usage)
                                   {
                                       auto &info = *resources[id].transient;
                                       info.usage |= UsageFlagsFor(usage);
                                       info.firstSlot = std::min(info.firstSlot, stage);
                                       info.lastSlot  = std::max(info.lastSlot, stage);
                                       info.used      = true;

                                       const auto state = GetVulkanState(usage);
                                       auto &su         = stageUse[{id, stage}];
                                       su.general |= (usage == ResourceUsage::StorageRead ||
                                                      usage == ResourceUsage::StorageWrite);
                                       su.sampled |= (usage == ResourceUsage::SampledTexture);
                                       su.dstStage |= state.last_stage;
                                       su.dstAccess |= state.last_access;
                                   });
        }

        // 2. One layout per (transient, stage); a transition into it at the start of the stage.
        {
            ResourceHandle currentId = ~0u;
            VkImageLayout prev       = VK_IMAGE_LAYOUT_UNDEFINED;
            for (const auto &[key, su]: stageUse) // ordered by (resource, stage)
            {
                const auto [id, stage] = key;
                if (id != currentId)
                {
                    currentId = id;
                    prev      = VK_IMAGE_LAYOUT_UNDEFINED; // first use this frame: contents are dead
                }

                const VkImageLayout layout =
                        su.general ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

                if (su.general && su.sampled)
                    Log::Warning("FrameGraph: transient '{}' is used both as storage and sampled in render stage {}. "
                                 "Its planned layout there is GENERAL, so sampled descriptors for it in that stage "
                                 "must use VK_IMAGE_LAYOUT_GENERAL (see FrameGraph::GetPlannedLayout).",
                                 resources[id].name, stage);

                plannedLayouts[key] = layout;
                stageEntryBarriers.push_back({stage, id, prev, layout, su.dstStage, su.dstAccess});
                prev = layout;
            }
        }

        // 3. Barriers between passes inside one stage (same layout, so memory dependencies only).
        struct Pending
        {
            VkPipelineStageFlags2 stage = 0;
            VkAccessFlags2 access       = 0;
            bool write                  = false;
        };
        std::map<std::pair<ResourceHandle, uint32_t>, Pending> pending;

        for (const uint32_t idx: order)
        {
            const auto &node     = nodes[idx];
            const uint32_t stage = node.GetPass()->GetStage().first;

            PassMemoryBarrier acc;
            bool any = false;

            forEachTransientAccess(node,
                                   [&](const ResourceHandle id, const ResourceUsage usage)
                                   {
                                       const auto state   = GetVulkanState(usage);
                                       const bool isWrite = IsWriteAccess(state.last_access);
                                       auto &p            = pending[{id, stage}];

                                       // RAW / WAW if something earlier wrote; WAR if this writes after earlier reads.
                                       if (p.write || (isWrite && p.stage != 0))
                                       {
                                           acc.srcStage |= p.stage;
                                           acc.srcAccess |= p.access;
                                           acc.dstStage |= state.last_stage;
                                           acc.dstAccess |= state.last_access;
                                           any = true;
                                           p   = {};
                                       }
                                       p.stage |= state.last_stage;
                                       p.access |= state.last_access;
                                       p.write |= isWrite;
                                   });

            if (any)
                passBarriers[node.GetPass()] = acc;
        }
    }

    void FrameGraph::AllocateTransients()
    {
        std::vector<TransientImageRequest> requests;
        std::vector<TransientKey> keys;
        std::vector<ResourceHandle> handles;

        for (ResourceHandle h = 0; h < resources.size(); ++h)
        {
            const auto &t = resources[h].transient;
            if (!t || !t->used)
                continue;

            uint32_t w = t->desc.size.x, hgt = t->desc.size.y;
            if (t->desc.viewRelative)
            {
                if (viewExtent.x == 0 || viewExtent.y == 0)
                    continue; // size unknown until SetViewExtent(); retried then
                w   = std::max(1u, static_cast<uint32_t>(static_cast<float>(viewExtent.x) * t->desc.scale));
                hgt = std::max(1u, static_cast<uint32_t>(static_cast<float>(viewExtent.y) * t->desc.scale));
            }

            const VkImageUsageFlags usage = t->usage | t->desc.extraUsage;

            TransientImageRequest r;
            r.format      = t->desc.format;
            r.extent      = {w, hgt, std::max(1u, t->desc.depth)};
            r.mipLevels   = t->desc.mipLevels;
            r.arrayLayers = t->desc.arrayLayers;
            r.usage       = usage;
            r.type        = t->desc.depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
            r.firstSlot   = t->firstSlot;
            r.lastSlot    = t->lastSlot;
            r.debugName   = resources[h].name;

            requests.push_back(r);
            handles.push_back(h);
            keys.push_back(
                    {h, r.format, w, hgt, r.extent.depth, r.mipLevels, r.arrayLayers, usage, r.firstSlot, r.lastSlot});
        }

        // Nothing changed (Compile() re-run, SetViewExtent() to the same size): keep the images.
        if (transientAlloc && keys == transientKeys)
            return;

        if (!transientAlloc)
            transientAlloc = std::make_unique<TransientAllocator>();

        // Old images may still be referenced by in-flight frames. Rare (resize / pass-set change).
        vkDeviceWaitIdle(*RenderSystem::Get()->GetLogicalDevice());

        transientAlloc->Allocate(requests);
        transientKeys = keys;

        transientTextures.assign(requests.size(), Texture{});
        for (auto &r: resources)
            if (r.transient)
                r.transient->allocIndex = -1;

        for (size_t i = 0; i < handles.size(); ++i)
        {
            const auto &img = transientAlloc->Get(i);
            transientTextures[i] =
                    Texture{.image = img.image, .view = img.view, .format = img.format, .aspect_mask = img.aspect};
            resources[handles[i]].transient->allocIndex = static_cast<int>(i);
        }
    }

    void FrameGraph::EmitStageEntryBarriers(const uint32_t renderStageIndex, const CommandBuffer &commandBuffer) const
    {
        std::vector<VkImageMemoryBarrier2> barriers;
        for (const auto &b: stageEntryBarriers)
        {
            if (b.stage != renderStageIndex)
                continue;

            const Texture t = ResolveTransient(b.resource);
            if (t.image == VK_NULL_HANDLE)
                continue;

            VkImageMemoryBarrier2 ib{};
            ib.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            // Wait for whatever used this memory before: the previous frame, the previous stage, or
            // another transient aliasing the same bytes.
            ib.srcStageMask        = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
            ib.srcAccessMask       = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
            ib.dstStageMask        = b.dstStage;
            ib.dstAccessMask       = b.dstAccess;
            ib.oldLayout           = b.oldLayout;
            ib.newLayout           = b.newLayout;
            ib.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            ib.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            ib.image               = t.image;
            ib.subresourceRange    = {t.aspect_mask, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
            barriers.push_back(ib);
        }

        if (barriers.empty())
            return;

        VkDependencyInfo dep{};
        dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
        dep.pImageMemoryBarriers    = barriers.data();
        vkCmdPipelineBarrier2(commandBuffer, &dep);
    }

    void FrameGraph::EmitPassBarriers(const EngineRenderpass &pass, const CommandBuffer &commandBuffer) const
    {
        const auto it = passBarriers.find(&pass);
        if (it == passBarriers.end())
            return;

        VkMemoryBarrier2 mb{};
        mb.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
        mb.srcStageMask  = it->second.srcStage;
        mb.srcAccessMask = it->second.srcAccess;
        mb.dstStageMask  = it->second.dstStage;
        mb.dstAccessMask = it->second.dstAccess;

        VkDependencyInfo dep{};
        dep.sType              = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.memoryBarrierCount = 1;
        dep.pMemoryBarriers    = &mb;
        vkCmdPipelineBarrier2(commandBuffer, &dep);
    }

    // ------------------------------------------------------------------------------------------
    // Async compute
    // ------------------------------------------------------------------------------------------

    namespace
    {
        template<typename F>
        void ForEachAccess(const FrameGraphRenderpassNode &node, F &&fn)
        {
            for (const auto &a: node.each(FrameGraphRenderpassNode::Read{}))
                fn(a.id);
            for (const auto &a: node.each(FrameGraphRenderpassNode::Create{}))
                fn(a.id);
            for (const auto &a: node.each(FrameGraphRenderpassNode::Write{}))
                fn(a.id);
        }
    } // namespace

    void FrameGraph::BuildAsyncPlan()
    {
        using QueueKind = FrameGraphRenderpassNode::QueueKind;

        asyncGroups.clear();
        asyncPasses.clear();
        activeGroup = -1;

        const auto isAsync = [&](const uint32_t n) { return nodes[n].Queue() == QueueKind::AsyncCompute; };
        if (std::ranges::none_of(order, isAsync))
            return;

        const auto *device = RenderSystem::Get()->GetLogicalDevice();
        if (!device->SupportsAsyncCompute())
        {
            Log::Info("FrameGraph: async compute requested but unavailable (needs a dedicated compute queue "
                      "family and timeline semaphores); async passes run inline on the graphics queue");
            return;
        }
        if (!lane)
            lane = std::make_unique<AsyncComputeLane>();

        const auto dependsOn = BuildDependencyEdges();

        constexpr size_t kCulled = ~size_t{0};
        std::vector<size_t> pos(nodes.size(), kCulled);
        for (size_t i = 0; i < order.size(); ++i)
            pos[order[i]] = i;

        const auto stageOf = [&](const uint32_t n) { return nodes[n].GetPass()->GetStage().first; };

        std::set<uint32_t> stages;
        for (const uint32_t idx: order)
            if (isAsync(idx))
                stages.insert(stageOf(idx));

        for (const uint32_t s: stages)
        {
            std::vector<uint32_t> candidates; // execution order
            for (const uint32_t idx: order)
                if (isAsync(idx) && stageOf(idx) == s)
                    candidates.push_back(idx);
            std::unordered_set<uint32_t> members(candidates.begin(), candidates.end());

            size_t joinPos      = kCulled;
            uint32_t joinNode   = ~0u;
            uint32_t laterStage = ~0u;

            for (bool changed = true; changed;)
            {
                changed = false;

                // (1) Fork happens at the start of the stage's sweep, so an async pass can't depend
                //     on graphics work of its own stage: that work hasn't been recorded yet.
                for (const uint32_t m: candidates)
                {
                    if (!members.contains(m))
                        continue;
                    for (const uint32_t d: dependsOn[m])
                    {
                        if (pos[d] == kCulled || stageOf(d) != s || members.contains(d))
                            continue;
                        Log::Warning("FrameGraph: async pass '{}' depends on graphics-queue pass '{}' of the same "
                                     "render stage; it runs inline.",
                                     nodes[m].Name(), nodes[d].Name());
                        members.erase(m);
                        changed = true;
                        break;
                    }
                }

                // (2) Earliest graphics consumer of any member's output decides where to join.
                joinPos    = kCulled;
                joinNode   = ~0u;
                laterStage = ~0u;
                for (const uint32_t idx: order)
                {
                    if (members.contains(idx))
                        continue;
                    const bool consumes =
                            std::ranges::any_of(dependsOn[idx], [&](const uint32_t d) { return members.contains(d); });
                    if (!consumes)
                        continue;

                    const uint32_t cs = stageOf(idx);
                    if (cs == s)
                    {
                        if (pos[idx] < joinPos)
                        {
                            joinPos  = pos[idx];
                            joinNode = idx;
                        }
                    } else if (cs > s)
                        laterStage = std::min(laterStage, cs);
                }

                // (3) A member that sits after that consumer would be recorded after the join.
                if (joinNode != ~0u)
                    for (const uint32_t m: candidates)
                        if (members.contains(m) && pos[m] > joinPos)
                        {
                            Log::Warning("FrameGraph: async pass '{}' is declared after its first consumer '{}' in "
                                         "render stage {}; it runs inline.",
                                         nodes[m].Name(), nodes[joinNode].Name(), s);
                            members.erase(m);
                            changed = true;
                        }
            }

            if (members.empty())
                continue;

            // Images the group touches change queue family at fork and back at join.
            AsyncGroup g;
            g.stage = s;
            std::set<ResourceHandle> touched;
            for (const uint32_t m: candidates)
                if (members.contains(m))
                    ForEachAccess(nodes[m], [&](const ResourceHandle r) { touched.insert(r); });

            bool ok = true;
            for (const ResourceHandle r: touched)
            {
                const VkImageLayout layout = resources[r].transient ? GetPlannedLayout(r, s) : resources[r].restLayout;
                if (layout == VK_IMAGE_LAYOUT_UNDEFINED)
                {
                    Log::Error("FrameGraph: async group of render stage {} touches '{}', whose layout isn't known. "
                               "Pass restLayout to FrameGraph::ImportResource() (imports) or use it only as "
                               "sampled/storage (transients). The group runs inline.",
                               s, resources[r].name);
                    ok = false;
                    break;
                }
                g.transfers.push_back({r, layout});
            }
            if (!ok)
                continue;

            if (joinNode != ~0u)
            {
                g.joinKind = AsyncGroup::JoinKind::BeforePass;
                g.joinPass = nodes[joinNode].GetPass();
            } else if (laterStage != ~0u)
            {
                g.joinKind  = AsyncGroup::JoinKind::AtStageEntry;
                g.joinStage = laterStage;
            }

            // While the compute queue owns an image, no graphics pass may touch it.
            const auto inWindow = [&](const uint32_t n)
            {
                const uint32_t ns = stageOf(n);
                switch (g.joinKind)
                {
                    case AsyncGroup::JoinKind::BeforePass:
                        return ns == s && pos[n] < joinPos;
                    case AsyncGroup::JoinKind::AtStageEntry:
                        return ns >= s && ns < g.joinStage;
                    default:
                        return ns >= s;
                }
            };
            for (const uint32_t idx: order)
            {
                if (members.contains(idx) || !inWindow(idx))
                    continue;
                ForEachAccess(nodes[idx],
                              [&](const ResourceHandle r)
                              {
                                  if (ok && touched.contains(r))
                                  {
                                      Log::Error("FrameGraph: graphics pass '{}' uses '{}' while the async compute "
                                                 "group of render stage {} owns it (queue ownership). The group "
                                                 "runs inline.",
                                                 nodes[idx].Name(), resources[r].name, s);
                                      ok = false;
                                  }
                              });
                if (!ok)
                    break;
            }
            if (!ok)
                continue;

            for (const uint32_t m: candidates)
                if (members.contains(m))
                    asyncPasses.insert(nodes[m].GetPass());

            Log::Info("FrameGraph: render stage {} runs {} pass(es) on the async compute queue ({} image(s) "
                      "transferred)",
                      s, members.size(), g.transfers.size());
            asyncGroups.push_back(std::move(g));
        }
    }

    void FrameGraph::RecordOwnershipTransfers(const CommandBuffer &cmd, const AsyncGroup &group,
                                              const uint32_t srcFamily, const uint32_t dstFamily,
                                              const bool release) const
    {
        std::vector<VkImageMemoryBarrier2> barriers;
        for (const auto &t: group.transfers)
        {
            const Texture tex = Resolve(t.resource);
            if (tex.image == VK_NULL_HANDLE)
                continue;

            VkImageAspectFlags aspect = tex.aspect_mask;
            if (Image::HasStencil(tex.format))
                aspect |= VK_IMAGE_ASPECT_STENCIL_BIT; // transfers must cover every aspect of the image

            // A queue family ownership transfer is a release on the source queue + a matching acquire
            // on the destination queue (same families, same layouts). Layout is deliberately unchanged:
            // passes keep working with the layouts they use today.
            VkImageMemoryBarrier2 b{};
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
            if (release)
            {
                b.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                b.srcAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
                // dst scope is ignored for a release (the semaphore provides it)
            } else
            {
                b.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
                b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
                // src scope is ignored for an acquire
            }
            b.oldLayout           = t.layout;
            b.newLayout           = t.layout;
            b.srcQueueFamilyIndex = srcFamily;
            b.dstQueueFamilyIndex = dstFamily;
            b.image               = tex.image;
            b.subresourceRange    = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
            barriers.push_back(b);
        }

        if (barriers.empty())
            return;

        VkDependencyInfo dep{};
        dep.sType                   = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
        dep.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size());
        dep.pImageMemoryBarriers    = barriers.data();
        vkCmdPipelineBarrier2(cmd, &dep);
    }

    void FrameGraph::DoFork(const size_t group, CommandBuffer &gfx)
    {
        const auto *dev       = RenderSystem::Get()->GetLogicalDevice();
        const uint32_t gfxFam = dev->GetGraphicsFamily();
        const uint32_t cmpFam = dev->GetComputeFamily();
        const auto &g         = asyncGroups[group];

        RecordOwnershipTransfers(gfx, g, gfxFam, cmpFam, true);      // release on graphics
        CommandBuffer &compute = lane->Fork(gfx);                    // submits gfx's segment, signals fork value
        RecordOwnershipTransfers(compute, g, gfxFam, cmpFam, false); // acquire on compute
        activeGroup = static_cast<int>(group);
    }

    void FrameGraph::DoJoin(CommandBuffer &gfx)
    {
        const auto *dev       = RenderSystem::Get()->GetLogicalDevice();
        const uint32_t gfxFam = dev->GetGraphicsFamily();
        const uint32_t cmpFam = dev->GetComputeFamily();
        const auto &g         = asyncGroups[activeGroup];

        RecordOwnershipTransfers(lane->Compute(), g, cmpFam, gfxFam, true); // release on compute
        lane->Join(gfx);                                                    // submit compute, gate gfx
        RecordOwnershipTransfers(gfx, g, cmpFam, gfxFam, false);            // acquire on graphics
        activeGroup = -1;
    }

    void FrameGraph::AsyncBeginFrame(const size_t slot, const size_t slotCount)
    {
        if (!lane)
            return;
        // A frame abandoned mid-fork (stale swapchain) leaves the compute buffer recording: close it.
        if (lane->Active())
            lane->Compute().End();
        activeGroup = -1;
        lane->BeginFrame(slot, slotCount);
    }

    void FrameGraph::AsyncJoinAtStageEntry(const uint32_t renderStage, const CommandBuffer &gfx)
    {
        if (activeGroup < 0)
            return;
        const auto &g = asyncGroups[activeGroup];
        if (g.joinKind == AsyncGroup::JoinKind::AtStageEntry && g.joinStage <= renderStage)
            DoJoin(const_cast<CommandBuffer &>(gfx)); // the object is the frame's own non-const buffer
    }

    void FrameGraph::AsyncFork(const uint32_t renderStage, const CommandBuffer &gfx)
    {
        if (!lane)
            return;
        for (size_t i = 0; i < asyncGroups.size(); ++i)
        {
            if (asyncGroups[i].stage != renderStage)
                continue;
            auto &cmd = const_cast<CommandBuffer &>(gfx);
            if (activeGroup >= 0)
                DoJoin(cmd); // one compute buffer at a time: close the previous group first
            DoFork(i, cmd);
            return;
        }
    }

    void FrameGraph::AsyncEndOfSweep(const uint32_t renderStage, const CommandBuffer &gfx)
    {
        if (activeGroup < 0)
            return;
        const auto &g = asyncGroups[activeGroup];
        if (g.stage == renderStage && g.joinKind == AsyncGroup::JoinKind::BeforePass)
            DoJoin(const_cast<CommandBuffer &>(gfx));
    }

    void FrameGraph::AsyncFinish(const CommandBuffer &gfx)
    {
        if (activeGroup >= 0)
            DoJoin(const_cast<CommandBuffer &>(gfx));
    }

    const CommandBuffer &FrameGraph::BeginPass(const EngineRenderpass &pass, const CommandBuffer &gfx)
    {
        if (activeGroup < 0)
            return gfx;

        const auto &g = asyncGroups[activeGroup];
        if (g.joinKind == AsyncGroup::JoinKind::BeforePass && g.joinPass == &pass)
            DoJoin(const_cast<CommandBuffer &>(gfx));

        if (activeGroup >= 0 && asyncPasses.contains(&pass))
            return lane->Compute();
        return gfx;
    }
} // namespace SF::Engine
