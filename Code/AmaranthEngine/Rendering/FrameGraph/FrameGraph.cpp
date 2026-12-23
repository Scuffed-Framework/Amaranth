#include "FrameGraph.hpp"

#include <algorithm>
#include <cassert>
#include <set>

#include <Engine/Log/Log.hpp>

#include "FrameGraphPass.hpp"

namespace Amaranth
{
    namespace
    {
        using RHI::ResourceState;

        ResourceState StateFor(const ResourceUsage usage)
        {
            switch (usage)
            {
                case ResourceUsage::ColorAttachment:
                    return ResourceState::RenderTarget;
                case ResourceUsage::DepthStencilAttachment:
                    return ResourceState::DepthWrite;
                case ResourceUsage::DepthStencilRead:
                    return ResourceState::DepthRead;
                case ResourceUsage::SampledTexture:
                    return ResourceState::ShaderResource;
                case ResourceUsage::StorageRead:
                case ResourceUsage::StorageWrite:
                    return ResourceState::UnorderedAccess;
                case ResourceUsage::TransferSrc:
                    return ResourceState::CopySource;
                case ResourceUsage::TransferDst:
                    return ResourceState::CopyDest;
                default:
                    return ResourceState::Undefined;
            }
        }

        bool IsWriteUsage(const ResourceUsage usage)
        {
            return usage == ResourceUsage::ColorAttachment || usage == ResourceUsage::DepthStencilAttachment ||
                   usage == ResourceUsage::StorageWrite || usage == ResourceUsage::TransferDst;
        }

        bool IsReadOnlyState(const ResourceState s)
        {
            return s == ResourceState::ShaderResource || s == ResourceState::DepthRead ||
                   s == ResourceState::CopySource || s == ResourceState::Present;
        }

        RHI::ImageUsageFlags UsageFlagsFor(const ResourceUsage usage)
        {
            using U = RHI::ImageUsageFlags;
            switch (usage)
            {
                case ResourceUsage::ColorAttachment:
                    return U::ColorAttachment;
                case ResourceUsage::DepthStencilAttachment:
                case ResourceUsage::DepthStencilRead:
                    return U::DepthStencil | U::Sampled; // read-only depth can be sampled in the same pass
                case ResourceUsage::SampledTexture:
                    return U::Sampled;
                case ResourceUsage::StorageRead:
                case ResourceUsage::StorageWrite:
                    return U::Storage;
                case ResourceUsage::TransferSrc:
                    return U::TransferSrc;
                case ResourceUsage::TransferDst:
                    return U::TransferDst;
                default:
                    return U::None;
            }
        }

        constexpr uint64_t SubKey(uint32_t baseMip, uint32_t mipCount, uint32_t baseLayer, uint32_t layerCount,
                                  bool asArray)
        {
            return (static_cast<uint64_t>(baseMip & 0x7FFF) << 48) | (static_cast<uint64_t>(mipCount & 0xFFFF) << 32) |
                   (static_cast<uint64_t>(baseLayer & 0xFFFF) << 16) | static_cast<uint64_t>(layerCount & 0xFFFF) |
                   (asArray ? (1ull << 63) : 0ull);
        }

        constexpr uint32_t kExternalSlotBase = 0x80000000u;
    } // namespace

    // ------------------------------------------------------------------------------------------
    // PassNode helpers
    // ------------------------------------------------------------------------------------------

    bool FrameGraph::PassNode::Creates(const ResourceHandle id) const
    {
        return std::ranges::any_of(creates, [id](const Access &a) { return a.id == id; });
    }

    bool FrameGraph::PassNode::Touches(const ResourceHandle id) const
    {
        const auto has = [id](const Access &a) { return a.id == id; };
        return std::ranges::any_of(creates, has) || std::ranges::any_of(reads, has) || std::ranges::any_of(writes, has);
    }

    // ------------------------------------------------------------------------------------------
    // Construction / resources
    // ------------------------------------------------------------------------------------------

    FrameGraph::FrameGraph()
    {
        ResourceEntry bb;
        bb.name                        = "backbuffer";
        bb.kind                        = ResourceEntry::Kind::Backbuffer;
        bb.state                       = ResourceState::Undefined;
        backbuffer_                    = 0;
        resourcesByName_["backbuffer"] = backbuffer_;
        resources_.push_back(std::move(bb));
    }

    FrameGraph::~FrameGraph()
    {
        if (!RHI::HasMainDevice())
            return;

        RHI::Device &dev = RHI::MainDevice();
        for (auto &p: physicals_)
            FreePhysical(p);
        for (auto &e: resources_)
        {
            for (const auto &[key, view]: e.subViews)
                dev.Destroy(view);
            e.subViews.clear();
        }
    }

    ResourceHandle FrameGraph::ImportImage(std::string name, std::function<GraphImage()> resolve,
                                           const RHI::ResourceState restState)
    {
        assert(!resourcesByName_.contains(name) && "FrameGraph::ImportImage: name already registered");

        const auto handle = static_cast<ResourceHandle>(resources_.size());
        resourcesByName_.emplace(name, handle);

        ResourceEntry e;
        e.name    = std::move(name);
        e.kind    = ResourceEntry::Kind::Imported;
        e.resolve = std::move(resolve);
        e.rest    = restState;
        e.state   = restState;
        resources_.push_back(std::move(e));
        compiled_ = false;
        return handle;
    }

    ResourceHandle FrameGraph::CreateImage(std::string name, const GraphImageDesc &desc)
    {
        assert(!resourcesByName_.contains(name) && "FrameGraph::CreateImage: name already registered");

        const auto handle = static_cast<ResourceHandle>(resources_.size());
        resourcesByName_.emplace(name, handle);

        ResourceEntry e;
        e.name = std::move(name);
        e.kind = ResourceEntry::Kind::Owned;
        e.desc = desc;
        resources_.push_back(std::move(e));
        compiled_ = false;
        return handle;
    }

    ResourceHandle FrameGraph::FindResource(const std::string_view name) const
    {
        // Setup-time lookup only (a handful of calls per pass declaration), so the string copy is fine.
        if (const auto it = resourcesByName_.find(std::string(name)); it != resourcesByName_.end())
            return it->second;
        return kInvalidResource;
    }

    ResourceHandle FrameGraph::RequireResource(const std::string_view name) const
    {
        const auto handle = FindResource(name);
        if (handle == kInvalidResource)
            Log::Error("FrameGraph::RequireResource: no resource named '{}'", name);
        assert(handle != kInvalidResource && "FrameGraph::RequireResource: no resource registered with this name");
        return handle;
    }

    RHI::ImageFormat FrameGraph::FormatOf(const ResourceHandle resource) const
    {
        const auto &e = resources_[resource];
        switch (e.kind)
        {
            case ResourceEntry::Kind::Owned:
                return e.desc.format;
            case ResourceEntry::Kind::Backbuffer:
                return backbufferFormat_;
            case ResourceEntry::Kind::Imported:
                return ResolveInternal(resource).format;
        }
        return RHI::ImageFormat::Undefined;
    }

    GraphImage FrameGraph::ResolveInternal(const ResourceHandle resource) const
    {
        const auto &e = resources_[resource];
        switch (e.kind)
        {
            case ResourceEntry::Kind::Imported:
                return e.resolve ? e.resolve() : GraphImage{};

            case ResourceEntry::Kind::Backbuffer:
            {
                GraphImage g;
                if (!backbufferImage_.image)
                    return g;
                g.image  = backbufferImage_.image;
                g.view   = backbufferImage_.view;
                g.format = backbufferFormat_;
                g.width  = backbufferExtent_.x;
                g.height = backbufferExtent_.y;
                return g;
            }

            case ResourceEntry::Kind::Owned:
            {
                GraphImage g;
                if (e.physical < 0 || static_cast<size_t>(e.physical) >= physicals_.size())
                    return g;
                const PhysicalImage &p = physicals_[e.physical];
                if (!p.image)
                    return g;
                g.image       = p.image;
                g.view        = p.view;
                g.format      = p.imageDesc.format;
                g.width       = p.imageDesc.extent.x;
                g.height      = p.imageDesc.extent.y;
                g.depth       = p.imageDesc.extent.z;
                g.mipLevels   = p.imageDesc.mipLevels;
                g.arrayLayers = p.imageDesc.arrayLayers;
                return g;
            }
        }
        return {};
    }

    GraphImage FrameGraph::Resolve(const ResourceHandle resource, uint64_t *outGeneration) const
    {
        assert(resource < resources_.size() && "FrameGraph::Resolve: invalid resource handle");
        const auto &e      = resources_[resource];
        const GraphImage g = ResolveInternal(resource);

        // Handles carry a generation, so a recycled slot compares unequal: a changed view means "rewrite descriptors".
        if (e.lastView != g.view)
        {
            e.lastView = g.view;
            ++e.generation;
        }
        if (outGeneration)
            *outGeneration = e.generation;
        return g;
    }

    RHI::RhiImageView FrameGraph::GetSubresourceView(const ResourceHandle resource, const uint32_t baseMip,
                                                     const uint32_t mipCount, const uint32_t baseLayer,
                                                     const uint32_t layerCount, const bool asArray) const
    {
        const auto &e      = resources_[resource];
        const GraphImage g = ResolveInternal(resource);
        if (!g)
            return {};

        if (!asArray && baseMip == 0 && mipCount >= g.mipLevels && baseLayer == 0 && layerCount >= g.arrayLayers)
            return g.view;
        if (e.kind == ResourceEntry::Kind::Backbuffer)
            return {};

        RHI::Device &dev = RHI::MainDevice();

        std::map<uint64_t, RHI::RhiImageView> *cache = &e.subViews;
        if (e.kind == ResourceEntry::Kind::Owned)
            cache = &physicals_[e.physical].subViews;
        else if (e.subViewImage != g.image)
        {
            // Imported image changed since the cache was filled: those views point at a dead image.
            for (const auto &[key, view]: e.subViews)
                dev.Destroy(view);
            e.subViews.clear();
            e.subViewImage = g.image;
        }

        const uint64_t key = SubKey(baseMip, mipCount, baseLayer, layerCount, asArray);
        if (const auto it = cache->find(key); it != cache->end())
            return it->second;

        RHI::ImageViewDesc vd;
        vd.image      = g.image;
        vd.baseMip    = baseMip;
        vd.mipCount   = mipCount;
        vd.baseLayer  = baseLayer;
        vd.layerCount = layerCount;
        vd.asArray    = asArray;
        auto view     = dev.CreateImageView(vd);
        if (!view)
        {
            Log::Error("FrameGraph: sub-resource view creation failed for '{}': {}", e.name,
                       RHI::ToString(view.error()));
            return {};
        }
        cache->emplace(key, *view);
        return *view;
    }

    // ------------------------------------------------------------------------------------------
    // Per-frame inputs
    // ------------------------------------------------------------------------------------------

    void FrameGraph::SetViewExtent(const UVec2 &extent)
    {
        if (extent.x == 0 || extent.y == 0) // minimised window
            return;
        if (extent == viewExtent_)
            return;

        viewExtent_      = extent;
        allocationDirty_ = true;
    }

    void FrameGraph::SetBackbuffer(const RHI::SwapchainImage &image, const RHI::ImageFormat format, const UVec2 &extent)
    {
        backbufferImage_  = image;
        backbufferFormat_ = format;
        backbufferExtent_ = extent;
        // A freshly acquired swapchain image has undefined contents.
        resources_[backbuffer_].state = ResourceState::Undefined;
    }

    // ------------------------------------------------------------------------------------------
    // Passes
    // ------------------------------------------------------------------------------------------

    PassHandle FrameGraph::AddPass(const std::string_view name, PassDeclareFn declare)
    {
        const auto id = static_cast<PassHandle>(nodes_.size());
        nodes_.emplace_back();
        PassNode &node = nodes_.back();
        node.name      = std::string(name);

        PassBuilder builder(*this, node);
        node.execute = declare(builder); // declare phase

        compiled_ = false;
        return id;
    }

    void FrameGraph::RemovePass(const PassHandle pass)
    {
        if (pass >= nodes_.size())
            return;
        nodes_[pass].removed = true;
        nodes_[pass].execute = nullptr; // drop captures (they may own the pass)
        compiled_            = false;
    }

    void FrameGraph::SetPassEnabled(const PassHandle pass, const bool enabled)
    {
        if (pass >= nodes_.size() || nodes_[pass].enabled == enabled)
            return;
        nodes_[pass].enabled = enabled;
        compiled_            = false;
    }

    bool FrameGraph::IsPassEnabled(const PassHandle pass) const
    {
        return pass < nodes_.size() && nodes_[pass].enabled && !nodes_[pass].removed;
    }

    bool FrameGraph::IsPassCulled(const PassHandle pass) const { return pass >= nodes_.size() || nodes_[pass].culled; }

    size_t FrameGraph::GetPassCount() const
    {
        return static_cast<size_t>(std::ranges::count_if(nodes_, [](const PassNode &n) { return !n.removed; }));
    }

    // ------------------------------------------------------------------------------------------
    // Compile: dependencies, culling, ordering, hazards
    // ------------------------------------------------------------------------------------------

    std::vector<std::vector<uint32_t>> FrameGraph::BuildDependencyEdges() const
    {
        std::vector<std::vector<uint32_t>> dependsOn(nodes_.size());
        std::unordered_map<ResourceHandle, uint32_t> lastWriter;

        for (uint32_t i = 0; i < nodes_.size(); ++i)
        {
            const PassNode &node = nodes_[i];
            if (node.removed || !node.enabled)
                continue;

            // A Write depends on whatever produced the resource before it, same as a Read: passes here accumulate
            // onto render targets through blending (GBuffer -> DeferredLight -> Atmosphere all draw onto "hdr"
            // without ever sampling it), which is as real a data dependency as a shader read. Only Create is exempt:
            // it means "I don't care what was here".
            for (const auto &r: node.reads)
                if (const auto it = lastWriter.find(r.id); it != lastWriter.end())
                    dependsOn[i].push_back(it->second);
            for (const auto &w: node.writes)
                if (const auto it = lastWriter.find(w.id); it != lastWriter.end())
                    dependsOn[i].push_back(it->second);

            for (const auto &c: node.creates)
                lastWriter[c.id] = i;
            for (const auto &w: node.writes)
                lastWriter[w.id] = i;
        }
        return dependsOn;
    }

    void FrameGraph::Cull(const std::vector<std::vector<uint32_t>> &dependsOn)
    {
        const auto n = static_cast<uint32_t>(nodes_.size());

        // Roots: anything with an effect outside the frame's transient data.
        const auto isRoot = [&](const PassNode &node)
        {
            if (node.sideEffect)
                return true;
            const auto externallyVisible = [&](const std::vector<Access> &list)
            {
                return std::ranges::any_of(list,
                                           [&](const Access &a)
                                           {
                                               const auto &e = resources_[a.id];
                                               return e.kind != ResourceEntry::Kind::Owned || e.desc.persistent;
                                           });
            };
            return externallyVisible(node.creates) || externallyVisible(node.writes);
        };

        std::vector<bool> necessary(n, false);
        std::vector<uint32_t> stack;
        for (uint32_t i = 0; i < n; ++i)
        {
            nodes_[i].refCount = 0;
            if (nodes_[i].removed || !nodes_[i].enabled)
                continue;
            if (isRoot(nodes_[i]))
            {
                necessary[i] = true;
                stack.push_back(i);
            }
        }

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
                nodes_[dep].refCount++;
            }
        }

        for (uint32_t i = 0; i < n; ++i)
            nodes_[i].culled = !necessary[i];
    }

    void FrameGraph::TopoSort(const std::vector<std::vector<uint32_t>> &dependsOn)
    {
        const auto n = static_cast<uint32_t>(nodes_.size());

        std::vector<uint32_t> indegree(n, 0);
        std::vector<std::vector<uint32_t>> dependents(n);
        for (uint32_t i = 0; i < n; ++i)
        {
            if (nodes_[i].culled)
                continue;
            for (const uint32_t d: dependsOn[i])
            {
                dependents[d].push_back(i);
                indegree[i]++;
            }
        }

        // Kahn's algorithm; among ready passes the earliest-declared wins, so the order is stable.
        std::set<uint32_t> ready;
        for (uint32_t i = 0; i < n; ++i)
            if (!nodes_[i].culled && indegree[i] == 0)
                ready.insert(i);

        order_.clear();
        order_.reserve(n);
        while (!ready.empty())
        {
            const uint32_t i = *ready.begin();
            ready.erase(ready.begin());
            order_.push_back(i);
            for (const uint32_t d: dependents[i])
                if (--indegree[d] == 0)
                    ready.insert(d);
        }

        const auto surviving =
                static_cast<size_t>(std::ranges::count_if(nodes_, [](const PassNode &p) { return !p.culled; }));
        if (order_.size() != surviving)
            Log::Error("FrameGraph::Compile: cycle among surviving passes ({} of {} could be ordered). The "
                       "un-orderable passes will not run this frame.",
                       order_.size(), surviving);
    }

    void FrameGraph::DetectHazards() const
    {
        // A Create landing on a resource something already wrote without anything consuming it in between is a
        // silent stomp (the old atmosphere/hdr "compute wrote it, the next pass cleared it" bug shape). Walks raw
        // declaration order, not the culled order, so it also fires for passes the cull is about to drop.
        struct LastProducer
        {
            uint32_t nodeIdx;
            bool consumedSince;
        };
        std::unordered_map<ResourceHandle, LastProducer> last;

        for (uint32_t idx = 0; idx < nodes_.size(); ++idx)
        {
            const PassNode &node = nodes_[idx];
            if (node.removed || !node.enabled)
                continue;

            for (const auto &r: node.reads)
                if (const auto it = last.find(r.id); it != last.end())
                    it->second.consumedSince = true;
            for (const auto &w: node.writes)
                if (const auto it = last.find(w.id); it != last.end())
                    it->second.consumedSince = true;

            for (const auto &c: node.creates)
            {
                if (const auto it = last.find(c.id); it != last.end() && !it->second.consumedSince)
                    Log::Warning("FrameGraph: '{}' re-creates '{}', discarding what '{}' left there; nothing read or "
                                 "wrote it in between, so that work is wasted.",
                                 node.name, resources_[c.id].name, nodes_[it->second.nodeIdx].name);
                last[c.id] = {idx, false};
            }
            for (const auto &w: node.writes)
                if (!last.contains(w.id))
                    last[w.id] = {idx, false};
        }
    }

    // ------------------------------------------------------------------------------------------
    // Compile: resource lifetimes, pooling, barrier plan
    // ------------------------------------------------------------------------------------------

    namespace
    {
        /// A pass may declare several usages of one resource (Write colour + an attachment declaration, a depth
        /// attachment that is also sampled...). PlanBarriers() reduces them to one per resource: the graph
        /// transitions a resource once per pass, to one state. A write wins (reading what you render to is a
        /// feedback loop, warned about); among reads a read-only depth attachment wins because its state is also
        /// valid for sampling.
        struct Declared
        {
            ResourceHandle id;
            ResourceUsage usage;
        };
    } // namespace

    void FrameGraph::PlanResources()
    {
        for (auto &e: resources_)
        {
            e.firstUse = e.lastUse = -1;
            e.usage                = RHI::ImageUsageFlags::None;
            e.touched              = false;
            e.physical             = -1;
        }

        for (size_t pos = 0; pos < order_.size(); ++pos)
        {
            const PassNode &node = nodes_[order_[pos]];
            const auto visit     = [&](const std::vector<Access> &list)
            {
                for (const auto &a: list)
                {
                    auto &e   = resources_[a.id];
                    e.touched = true;
                    e.usage |= UsageFlagsFor(a.usage);
                    if (e.firstUse < 0)
                        e.firstUse = static_cast<int32_t>(pos);
                    e.lastUse = static_cast<int32_t>(pos);
                }
            };
            visit(node.creates);
            visit(node.reads);
            visit(node.writes);
        }

        // ---- pool owned images. Sorted by first use; a physical image is reusable once its previous occupant's
        //      last use is strictly before the new first use. Persistent images are never shared.
        std::vector<PhysicalImage> previous = std::move(physicals_);
        physicals_.clear();

        std::vector<ResourceHandle> owned;
        for (ResourceHandle h = 0; h < resources_.size(); ++h)
            if (resources_[h].kind == ResourceEntry::Kind::Owned && resources_[h].touched)
                owned.push_back(h);
        std::ranges::stable_sort(owned, [&](const ResourceHandle a, const ResourceHandle b)
                                 { return resources_[a].firstUse < resources_[b].firstUse; });

        for (const ResourceHandle h: owned)
        {
            auto &e = resources_[h];

            int32_t target = -1;
            if (!e.desc.persistent)
            {
                for (size_t i = 0; i < physicals_.size(); ++i)
                {
                    const PhysicalImage &p = physicals_[i];
                    if (!p.persistent && p.key == e.desc && p.lastUse < e.firstUse)
                    {
                        target = static_cast<int32_t>(i);
                        break;
                    }
                }
            }

            if (target < 0)
            {
                PhysicalImage p;
                p.key        = e.desc;
                p.persistent = e.desc.persistent;
                p.owner      = e.desc.persistent ? h : kInvalidResource;
                p.debugName  = e.name;
                physicals_.push_back(std::move(p));
                target = static_cast<int32_t>(physicals_.size()) - 1;
            }

            PhysicalImage &p = physicals_[target];
            p.usage |= e.usage;
            p.lastUse  = e.lastUse;
            e.physical = target;
        }

        // ---- keep existing allocations whose description, usage and identity are unchanged (adding an unrelated
        //      pass at runtime shouldn't reallocate every transient)
        std::vector<bool> claimed(previous.size(), false);
        for (auto &p: physicals_)
        {
            for (size_t i = 0; i < previous.size(); ++i)
            {
                PhysicalImage &old = previous[i];
                if (claimed[i] || !old.image || old.persistent != p.persistent || !(old.key == p.key) ||
                    old.owner != p.owner || old.usage != p.usage)
                    continue;

                p.image        = old.image;
                p.view         = old.view;
                p.imageDesc    = old.imageDesc;
                p.allocatedFor = old.allocatedFor;
                p.generation   = old.generation;
                p.state        = old.state;
                p.subViews     = std::move(old.subViews);
                old.image      = {};
                old.view       = {};
                old.subViews.clear();
                claimed[i] = true;
                break;
            }
        }
        for (auto &old: previous)
            FreePhysical(old); // anything not adopted (no-op for adopted/empty ones)

        allocationDirty_ = true;
    }

    void FrameGraph::PlanBarriers()
    {
        struct Sim
        {
            ResourceState state = ResourceState::Undefined;
            bool lastWrite      = false;
            bool seen           = false;
        };
        std::unordered_map<uint32_t, Sim> sim;

        for (auto &n: nodes_)
        {
            n.imageBarriers.clear();
            n.memoryBarriers.clear();
        }

        for (const uint32_t idx: order_)
        {
            PassNode &node = nodes_[idx];

            // ---- one merged usage per resource
            std::vector<Declared> merged;
            const auto add = [&](const std::vector<Access> &list)
            {
                for (const auto &a: list)
                {
                    if (a.usage == ResourceUsage::None)
                        continue;
                    auto it = std::ranges::find(merged, a.id, &Declared::id);
                    if (it == merged.end())
                    {
                        merged.push_back({a.id, a.usage});
                        continue;
                    }

                    const bool curWrite = IsWriteUsage(it->usage), newWrite = IsWriteUsage(a.usage);
                    if (curWrite && !newWrite && StateFor(it->usage) != StateFor(a.usage))
                    {
                        Log::Warning("FrameGraph: pass '{}' both writes and reads '{}' (feedback loop); the read "
                                     "state is ignored",
                                     node.name, resources_[a.id].name);
                    } else if (!curWrite && newWrite)
                    {
                        Log::Warning("FrameGraph: pass '{}' both reads and writes '{}' (feedback loop); the read "
                                     "state is ignored",
                                     node.name, resources_[a.id].name);
                        it->usage = a.usage;
                    } else if (!curWrite && !newWrite && a.usage == ResourceUsage::DepthStencilRead)
                    {
                        it->usage = a.usage; // read-only depth is also valid for sampling
                    }
                }
            };
            add(node.creates);
            add(node.writes);
            add(node.reads);

            std::vector<ResourceState> memoryStates;

            for (const auto &d: merged)
            {
                const auto &entry = resources_[d.id];
                if (entry.kind == ResourceEntry::Kind::Owned && entry.physical < 0)
                    continue;

                const uint32_t slot   = SlotOf(d.id);
                const ResourceState s = StateFor(d.usage);
                const bool isWrite    = IsWriteUsage(d.usage);
                Sim &st               = sim[slot];

                if (!st.seen)
                {
                    const bool backbufferResource = entry.kind == ResourceEntry::Kind::Backbuffer;
                    node.imageBarriers.push_back({d.id, slot, !backbufferResource, ResourceState::Undefined, s});
                    st.seen = true;
                } else if (st.state != s)
                {
                    node.imageBarriers.push_back({d.id, slot, false, st.state, s});
                } else if (st.lastWrite || isWrite)
                {
                    if (std::ranges::find(memoryStates, s) == memoryStates.end())
                        memoryStates.push_back(s);
                }

                st.state     = s;
                st.lastWrite = isWrite;
            }

            for (const ResourceState s: memoryStates)
                node.memoryBarriers.push_back({s, s});
        }

        // End-of-frame state per slot (runtime tracking continues from here next frame).
        for (auto &p: physicals_)
            p.planFinal = ResourceState::Undefined;
        for (auto &e: resources_)
            e.planFinal = ResourceState::Undefined;
        for (const auto &[slot, st]: sim)
        {
            if (slot & kExternalSlotBase)
                resources_[slot & ~kExternalSlotBase].planFinal = st.state;
            else
                physicals_[slot].planFinal = st.state;
        }
    }

    void FrameGraph::Compile()
    {
        for (auto &n: nodes_)
            n.culled = true; // Cull() clears it for survivors; removed/disabled passes stay culled

        const auto dependsOn = BuildDependencyEdges();
        DetectHazards();
        Cull(dependsOn);
        TopoSort(dependsOn);
        PlanResources();
        PlanBarriers();

        compiled_ = true;
        Log::Info("FrameGraph: compiled {} of {} passes", order_.size(), GetPassCount());
    }

    // ------------------------------------------------------------------------------------------
    // Allocation
    // ------------------------------------------------------------------------------------------

    uint32_t FrameGraph::SlotOf(const ResourceHandle resource) const
    {
        const auto &e = resources_[resource];
        if (e.kind == ResourceEntry::Kind::Owned)
            return static_cast<uint32_t>(e.physical);
        return kExternalSlotBase | resource;
    }

    RHI::ResourceState &FrameGraph::RuntimeState(const ResourceHandle resource)
    {
        auto &e = resources_[resource];
        if (e.kind == ResourceEntry::Kind::Owned && e.physical >= 0)
            return physicals_[e.physical].state;
        return e.state;
    }

    void FrameGraph::FreePhysical(PhysicalImage &p)
    {
        if (RHI::HasMainDevice())
        {
            RHI::Device &dev = RHI::MainDevice();
            for (const auto &[key, view]: p.subViews)
                dev.Destroy(view);
            if (p.view)
                dev.Destroy(p.view);
            if (p.image)
                dev.Destroy(p.image); // deferred by the device: frames in flight stay valid
        }
        p.subViews.clear();
        p.view  = {};
        p.image = {};
    }

    void FrameGraph::AllocatePhysicalImages()
    {
        RHI::Device &dev = RHI::MainDevice();

        for (auto &p: physicals_)
        {
            UVec2 size = p.key.size;
            if (p.key.viewRelative)
            {
                if (viewExtent_.x == 0 || viewExtent_.y == 0)
                    continue; // size unknown until SetViewExtent(); retried then
                size.x = std::max(1u, static_cast<uint32_t>(static_cast<float>(viewExtent_.x) * p.key.scale));
                size.y = std::max(1u, static_cast<uint32_t>(static_cast<float>(viewExtent_.y) * p.key.scale));
            }

            RHI::ImageUsageFlags usage = p.usage | p.key.extraUsage;
            if (usage == RHI::ImageUsageFlags::None)
                usage = RHI::ImageUsageFlags::Sampled;
            if (p.key.clearOnAllocate)
                usage |= RHI::ImageUsageFlags::ColorAttachment; // the zero-fill is a render-pass clear

            // A pass may write an image as storage and sample it in a later dispatch of the same pass (SSR, clouds).
            // The graph only sees one declared usage per pass, so every storage image must also be sampleable.
            if (RHI::HasFlag(usage, RHI::ImageUsageFlags::Storage))
                usage |= RHI::ImageUsageFlags::Sampled;

            if (p.image && p.allocatedFor == size && p.imageDesc.usage == usage)
                continue;

            FreePhysical(p);

            // mipLevels == 0: the full chain for this size (floor(log2(max side)) + 1).
            uint32_t mips = p.key.mipLevels;
            if (mips == 0)
            {
                mips = 1;
                for (uint32_t side = std::max(size.x, size.y); side > 1; side >>= 1)
                    ++mips;
            }

            RHI::ImageDesc d;
            d.extent      = {size.x, size.y, std::max(1u, p.key.depth)};
            d.type        = p.key.cube        ? RHI::ImageType::Cube
                            : p.key.depth > 1 ? RHI::ImageType::Image3D
                                              : RHI::ImageType::Image2D;
            d.format      = p.key.format;
            d.usage       = usage;
            d.memory      = RHI::MemoryUsage::DeviceLocal;
            d.samples     = 1;
            d.mipLevels   = mips;
            d.arrayLayers = p.key.cube ? 6u : p.key.arrayLayers;
            d.debugName   = p.debugName.c_str();

            auto image = dev.CreateImage(d);
            if (!image)
            {
                Log::Error("FrameGraph: failed to allocate '{}' ({}x{}, format {}): {}", p.debugName, size.x, size.y,
                           static_cast<int>(d.format), RHI::ToString(image.error()));
                continue;
            }

            RHI::ImageViewDesc vd;
            vd.image  = *image;
            auto view = dev.CreateImageView(vd);
            if (!view)
            {
                Log::Error("FrameGraph: failed to create a view for '{}': {}", p.debugName,
                           RHI::ToString(view.error()));
                dev.Destroy(*image);
                continue;
            }

            p.image        = *image;
            p.view         = *view;
            p.imageDesc    = d;
            p.allocatedFor = size;
            p.state        = ResourceState::Undefined; // fresh image
            p.needsClear   = p.key.clearOnAllocate;
            ++p.generation;
        }

        allocationDirty_ = false;
    }

    // ------------------------------------------------------------------------------------------
    // Execution
    // ------------------------------------------------------------------------------------------

    void FrameGraph::EmitBarriers(RHI::CommandList &cmd, const PassNode &node)
    {
        std::vector<RHI::ImageBarrier> images;
        images.reserve(node.imageBarriers.size());

        for (const auto &pb: node.imageBarriers)
        {
            const GraphImage g = ResolveInternal(pb.resource);
            if (!g.image)
                continue; // import not available yet (or an allocation failed, already logged)

            const ResourceState before = pb.beforeIsFrameStart ? RuntimeState(pb.resource) : pb.before;
            if (pb.beforeIsFrameStart && before == pb.after && IsReadOnlyState(before))
                continue; // read-only -> same read-only state: nothing to do

            RHI::ImageBarrier b;
            b.image  = g.image;
            b.before = before;
            b.after  = pb.after;
            images.push_back(b);
        }

        if (!images.empty() || !node.memoryBarriers.empty())
            cmd.Barrier(images, {}, node.memoryBarriers);
    }

    void FrameGraph::EmitFinalBarriers(RHI::CommandList &cmd)
    {
        std::vector<RHI::ImageBarrier> images;

        for (ResourceHandle h = 0; h < resources_.size(); ++h)
        {
            auto &e = resources_[h];
            if (!e.touched)
                continue;

            if (e.kind == ResourceEntry::Kind::Owned)
            {
                // Runtime state continues from the plan's last state next frame.
                if (e.physical >= 0)
                    physicals_[e.physical].state = physicals_[e.physical].planFinal;
                continue;
            }

            const ResourceState target = e.kind == ResourceEntry::Kind::Backbuffer ? ResourceState::Present : e.rest;
            if (target == ResourceState::Undefined || e.planFinal == ResourceState::Undefined)
            {
                e.state = e.planFinal;
                continue;
            }

            if (e.planFinal != target)
            {
                if (const GraphImage g = ResolveInternal(h); g.image)
                {
                    RHI::ImageBarrier b;
                    b.image  = g.image;
                    b.before = e.planFinal;
                    b.after  = target;
                    images.push_back(b);
                }
            }
            e.state = target;
        }

        if (!images.empty())
            cmd.Barrier(images);
    }

    bool FrameGraph::BeginPassRendering(RHI::CommandList &cmd, const PassNode &node, UVec2 &outExtent)
    {
        RHI::RenderingInfo info;
        uint32_t width = ~0u, height = ~0u;

        const auto fit = [&](const GraphImage &g)
        {
            width  = std::min(width, g.width);
            height = std::min(height, g.height);
        };

        for (const auto &ct: node.colorTargets)
        {
            if (ct.resource == kInvalidResource)
            {
                Log::Error("FrameGraph: pass '{}' has a gap in its colour attachment slots; pass skipped", node.name);
                return false;
            }
            const GraphImage g = ResolveInternal(ct.resource);
            if (!g)
            {
                Log::Error("FrameGraph: pass '{}': colour attachment '{}' has no image; pass skipped", node.name,
                           resources_[ct.resource].name);
                return false;
            }

            RHI::RenderAttachment a;
            a.view                        = g.view;
            a.state                       = ResourceState::RenderTarget;
            a.load                        = node.Creates(ct.resource) ? RHI::LoadOp::Clear : RHI::LoadOp::Load;
            a.store                       = RHI::StoreOp::Store;
            a.clearColor                  = ct.clear;
            info.color[info.colorCount++] = a;
            fit(g);
        }

        if (node.depthTarget)
        {
            const auto &dt     = *node.depthTarget;
            const GraphImage g = ResolveInternal(dt.resource);
            if (!g)
            {
                Log::Error("FrameGraph: pass '{}': depth attachment '{}' has no image; pass skipped", node.name,
                           resources_[dt.resource].name);
                return false;
            }

            RHI::RenderAttachment a;
            a.view               = g.view;
            a.state              = dt.readOnly ? ResourceState::DepthRead : ResourceState::DepthWrite;
            a.load               = (!dt.readOnly && node.Creates(dt.resource)) ? RHI::LoadOp::Clear : RHI::LoadOp::Load;
            a.store              = RHI::StoreOp::Store;
            a.clearDepthStencil  = dt.clear;
            info.depthStencil    = a;
            info.hasDepthStencil = true;
            fit(g);
        }

        if (width == ~0u || width == 0 || height == 0)
        {
            Log::Error("FrameGraph: pass '{}' has no renderable attachment extent; pass skipped", node.name);
            return false;
        }

        info.area      = {0, 0, width, height};
        info.debugName = node.name.c_str();
        outExtent      = {width, height};

        // Dynamic state persists for the pass; set it up front so the pass can just draw.
        cmd.SetViewport({0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f});
        cmd.SetScissor({0, 0, width, height});
        cmd.BeginRendering(info);
        return true;
    }

    void FrameGraph::Execute(RHI::CommandList &cmd)
    {
        if (!compiled_)
            Compile();
        if (allocationDirty_)
            AllocatePhysicalImages();

        // Persistent images that asked for it start every (re)allocation as zeros (history buffers).
        for (auto &p: physicals_)
        {
            if (!p.needsClear || !p.image)
                continue;
            p.needsClear = false;

            RHI::ImageBarrier toTarget;
            toTarget.image  = p.image;
            toTarget.before = p.state;
            toTarget.after  = ResourceState::RenderTarget;
            cmd.Barrier(std::span(&toTarget, 1));

            RHI::RenderingInfo info;
            info.area = {0, 0, p.allocatedFor.x, p.allocatedFor.y};
            // Array images (history buffers with layers) are cleared layer by layer; cube images are not clearable this
            // way (a cube view can't be an attachment).
            info.layerCount          = p.key.cube ? 1u : std::max(1u, p.imageDesc.arrayLayers);
            info.color[0].view       = p.view;
            info.color[0].load       = RHI::LoadOp::Clear;
            info.color[0].store      = RHI::StoreOp::Store;
            info.color[0].clearColor = {p.key.clearValue[0], p.key.clearValue[1], p.key.clearValue[2],
                                        p.key.clearValue[3]};
            info.colorCount          = 1;
            info.debugName           = "FrameGraph.ClearOnAllocate";
            cmd.BeginRendering(info);
            cmd.EndRendering();
            p.state = ResourceState::RenderTarget;
        }

        for (const uint32_t idx: order_)
        {
            PassNode &node = nodes_[idx];

            if (node.async && !warnedAsync_)
            {
                warnedAsync_ = true;
                Log::Info("FrameGraph: async compute is not ported to the RHI yet; AsyncCompute passes run inline "
                          "on the graphics queue");
            }

            cmd.BeginDebugGroup(node.name.c_str());
            EmitBarriers(cmd, node);

            UVec2 extent{0, 0};
            bool rendering = false;
            if (!node.colorTargets.empty() || node.depthTarget)
            {
                if (!BeginPassRendering(cmd, node, extent))
                {
                    cmd.EndDebugGroup();
                    continue;
                }
                rendering = true;
            }

            if (node.execute)
            {
                PassContext ctx(*this, cmd, extent);
                node.execute(ctx);
            }

            if (rendering)
                cmd.EndRendering();
            cmd.EndDebugGroup();
        }

        EmitFinalBarriers(cmd);
    }
} // namespace Amaranth
