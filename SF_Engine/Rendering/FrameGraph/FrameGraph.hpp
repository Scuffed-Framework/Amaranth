#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <Math/Vector.hpp>
#include <volk.h>

#include <Core/ConstructorManagement.hpp>
#include "AsyncComputeLane.hpp"
#include "EngineRenderpassManager.hpp"
#include "FrameGraphNode.hpp"
#include "FrameGraphTransient.hpp"

// I HATE YOU X11 DIE DIE DIE!!!!
// wayland is better
#ifdef None
    #undef None
#endif
#ifdef Bool
    #undef Bool
#endif
#ifdef Status
    #undef Status
#endif
#ifdef True
    #undef True
#endif
#ifdef False
    #undef False
#endif
namespace SF::Engine
{
    enum class ResourceUsage
    {
        None,
        ColorAttachment,
        DepthStencilAttachment,
        SampledTexture, // Shader Read
        StorageRead,    // Compute Read
        StorageWrite    // Compute Write
    };

    struct Texture
    {
        VkImage image                  = VK_NULL_HANDLE;
        VkImageView view               = VK_NULL_HANDLE;
        VkFormat format                = VK_FORMAT_UNDEFINED;
        VkImageAspectFlags aspect_mask = VK_IMAGE_ASPECT_COLOR_BIT;
    };

    struct ResourceState
    {
        VkImageLayout current_layout     = VK_IMAGE_LAYOUT_UNDEFINED;
        VkPipelineStageFlags2 last_stage = VK_PIPELINE_STAGE_2_NONE;
        VkAccessFlags2 last_access       = VK_ACCESS_2_NONE;

        bool operator==(const ResourceState &) const = default;
    };

    using VulkanStateMapping = ResourceState;

    inline VulkanStateMapping GetVulkanState(const ResourceUsage usage)
    {
        switch (usage)
        {
            case ResourceUsage::ColorAttachment:
                return {.current_layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        .last_stage     = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        .last_access    = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT};
            case ResourceUsage::DepthStencilAttachment:
                return {.current_layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                        .last_stage     = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                          VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                        .last_access    = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT};
            case ResourceUsage::SampledTexture:
                return {.current_layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        .last_stage  = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        .last_access = VK_ACCESS_2_SHADER_READ_BIT};
            case ResourceUsage::StorageRead:
                return {.current_layout = VK_IMAGE_LAYOUT_GENERAL,
                        .last_stage     = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        .last_access    = VK_ACCESS_2_SHADER_READ_BIT};
            case ResourceUsage::StorageWrite:
                return {.current_layout = VK_IMAGE_LAYOUT_GENERAL,
                        .last_stage     = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                        .last_access    = VK_ACCESS_2_SHADER_WRITE_BIT};
            default:
                return {.current_layout = VK_IMAGE_LAYOUT_UNDEFINED,
                        .last_stage     = VK_PIPELINE_STAGE_2_NONE,
                        .last_access    = VK_ACCESS_2_NONE};
        }
    }

    /**
     * @brief Description of a graph-owned transient texture (see FrameGraph::CreateTransientTexture).
     *
     * Transients are allocated by the graph, only for the render stages that touch them, and
     * alias memory with other transients whose stages don't overlap. Their contents are
     * UNDEFINED at the start of each frame (no history), and they may only be used as
     * SampledTexture / StorageRead / StorageWrite (attachments belong to RhiRenderStage).
     */
    struct TransientTextureDesc
    {
        VkFormat format = VK_FORMAT_UNDEFINED;

        // viewRelative: size = view extent * scale, reallocated on FrameGraph::SetViewExtent().
        // otherwise: size is used as given.
        bool viewRelative = true;
        UVec2 size{0, 0};
        float scale = 1.0f;

        uint32_t depth       = 1; // > 1 makes a 3D image
        uint32_t mipLevels   = 1;
        uint32_t arrayLayers = 1;

        VkImageUsageFlags extraUsage = 0; // OR'd with usage derived from how passes declare access
    };

    /**
     * @brief A resource-dependency graph laid over EngineRenderpassManager's existing passes.
     *
     * WHAT THIS DOES:
     *   - Passes declare, once, which named resources they Create/Read/Write and with what
     *     ResourceUsage.
     *   - Compile() culls passes nothing reads (dead code elimination for renderer features
     *     that are toggled off, e.g. an SSR pass nobody samples this frame), topologically
     *     sorts the survivors, and writes the result back onto the real EngineRenderpass
     *     objects via SetEnabled()/SetOrder(). EngineRenderpassManager's existing
     *     PreRenderStage()/RenderStage() iteration is untouched and just picks up the new
     *     order/enabled-state for free.
     *   - Compile() also detects write-after-write-without-a-read hazards: this is precisely
     *     the atmosphere/hdr bug class (a compute PreRender() write silently discarded by a
     *     later renderpass's LOAD_OP_CLEAR) and gets logged as a warning naming both passes.
     *   - EmitPendingBarriers() hands back a ready-to-record batch of VkImageMemoryBarrier2s
     *     for a given render-stage index, computed once at Compile() time.
     *
     * WHAT THIS DELIBERATELY DOES NOT DO:
     *   - It does not call PreRender()/Render() itself, and does not touch RenderSystem.cpp's
     *     render loop. Every EngineRenderpass's actual Vulkan work still has to run inside the
     *     matching (renderpass, subpass) boundary that RenderSystem.cpp already manages, so
     *     there's no safe way for a general resource graph to also own dispatching those calls
     *     without either duplicating that loop or editing it. See FrameGraph/README notes
     *     (bottom of this file's comment, or the chat message this shipped with) for the exact
     *     one-line hookup instead.
     *   - It does not insert barriers automatically mid-frame. Vulkan barriers can only be
     *     recorded outside an active render pass, and PreRenderStage() is the only point in the
     *     existing loop that's guaranteed to run before a renderpass begins, so a pass has to
     *     explicitly call EmitPendingBarriers() from there. This is a deliberate one-line manual
     *     hook rather than an automatic one threaded through the hot render loop.
     */
    class FrameGraph : NoCopy
    {
    public:
        FrameGraph() = default;

        /**
         * Registers a named, externally-owned resource (an attachment, an offscreen Image2d, an
         * ImageDepth, a baked LUT...). "resolve" is called lazily, only when the graph actually
         * needs to build a barrier for it, so it's safe to import a resource before the
         * underlying Vulkan image exists yet (e.g. before the first ResetRenderStages()). If
         * "resolve" returns a Texture with a VK_NULL_HANDLE image, that access is skipped for
         * this Compile() rather than producing a bogus barrier.
         *
         * @param name
         * @param resolve
         * @param initialState What the resource's layout/stage/access already is when the graph
         *        first touches it (e.g. a baked LUT already sitting in
         *        SHADER_READ_ONLY_OPTIMAL). Defaults to UNDEFINED, appropriate for anything the
         *        graph itself is responsible for creating/clearing first.
         * @param restLayout The layout the image sits in whenever no pass is actively writing it
         *        (render-stage attachments: SHADER_READ_ONLY_OPTIMAL for colour,
         *        DEPTH_STENCIL_READ_ONLY_OPTIMAL for depth; RhiRenderStage::EndStage restores it).
         *        Required for any imported image an async-compute pass touches: queue ownership
         *        transfers must name the exact layout.
         */
        ResourceHandle ImportResource(std::string name, std::function<Texture()> resolve,
                                      const ResourceState &initialState = {},
                                      VkImageLayout restLayout          = VK_IMAGE_LAYOUT_UNDEFINED);

        [[nodiscard]] ResourceHandle FindResource(std::string_view name) const;
        [[nodiscard]] ResourceHandle RequireResource(std::string_view name) const;

        /**
         * Calls the resource's resolver. If outGeneration is given it receives a counter that
         * changes whenever the resolved view changes OR RenderSystem's attachment generation
         * changes (view handles alone can be recycled by the driver, so they're not trusted).
         * Descriptor holders compare this instead of hand-rolled lastImage_/lastGeneration_ pairs
         * (see GraphDescriptorSet). Render-thread only.
         */
        [[nodiscard]] Texture Resolve(ResourceHandle resource, uint64_t *outGeneration = nullptr) const;

        [[nodiscard]] uint64_t GetGeneration(ResourceHandle resource) const
        {
            uint64_t g = 0;
            (void) Resolve(resource, &g);
            return g;
        }

        // ---- Transient resources -------------------------------------------------------------

        /**
         * Registers a graph-owned texture. Declare accesses with Create/Read/Write like any other
         * resource; at Compile() the graph works out which render stages touch it, derives the
         * VkImageUsageFlags from the declared usages, aliases it with other transients whose
         * stages don't overlap, and plans its layout transitions. Resolve()/GetGeneration() work as
         * for imports (the image can change on resize; GraphDescriptorSet handles that).
         */
        ResourceHandle CreateTransientTexture(std::string name, const TransientTextureDesc &desc);

        /// The size ViewRelative transients are scaled from (call each frame; reallocates on change).
        void SetViewExtent(const UVec2 &extent);

        /**
         * The layout a transient is in while "renderStage" runs. SHADER_READ_ONLY_OPTIMAL if the
         * stage only samples it, GENERAL if any pass in that stage uses it as storage (then sampled
         * descriptors for it in that stage must use GENERAL too). UNDEFINED if unused there.
         */
        [[nodiscard]] VkImageLayout GetPlannedLayout(ResourceHandle resource, uint32_t renderStage) const;

        /// Layout transitions for every transient used by this render stage. Call once, before the
        /// stage's first PreRender (RenderSystem does).
        void EmitStageEntryBarriers(uint32_t renderStageIndex, const CommandBuffer &commandBuffer) const;

        /// Memory barriers between passes of one stage that touch the same transient (RAW/WAW/WAR).
        /// Call right before the pass's PreRender (EngineRenderpassManager does, via its hook).
        void EmitPassBarriers(const EngineRenderpass &pass, const CommandBuffer &commandBuffer) const;

        // ---- Declared render targets / queue assignment (used by PassBuilder) ---------------------

        void SetColorTarget(FrameGraphRenderpassNode &node, uint32_t slot, ResourceHandle resource);
        void SetDepthTarget(FrameGraphRenderpassNode &node, ResourceHandle resource);
        void SetQueue(FrameGraphRenderpassNode &node, FrameGraphRenderpassNode::QueueKind queue);

        /// Format of the image a resource currently resolves to (VK_FORMAT_UNDEFINED if none yet).
        [[nodiscard]] VkFormat FormatOf(ResourceHandle resource) const
        {
            // Transients know their format before they're allocated (declare-time pipeline creation).
            if (const auto &t = resources[resource].transient)
                return t->desc.format;
            return Resolve(resource).format;
        }

        // ---- Async compute ---------------------------------------------------------------------
        //
        // Passes flagged PassBuilder::AsyncCompute() record their PreRender() into a command buffer
        // for the dedicated compute queue. Per render stage that has such passes the graph plans one
        // fork/join pair:
        //   fork : at the start of the stage's PreRender sweep, the graphics command buffer is cut
        //          (images the async passes touch are RELEASED to the compute family) and compute starts
        //   join : just before the first graphics pass that consumes an async result (or the next
        //          stage's entry / frame end if none in this stage); images are released back and
        //          acquired on graphics, whose next submission waits for the compute work
        // Graphics work recorded between fork and join runs concurrently with the compute queue.
        // Without a dedicated compute family (or timeline semaphores) every async flag is ignored
        // and the passes simply run inline, as before.
        //
        // RenderSystem drives these; passes never call them.
        void AsyncBeginFrame(size_t slot, size_t slotCount);
        void AsyncJoinAtStageEntry(uint32_t renderStage, const CommandBuffer &gfx);
        void AsyncFork(uint32_t renderStage, const CommandBuffer &gfx);
        void AsyncEndOfSweep(uint32_t renderStage, const CommandBuffer &gfx);
        void AsyncFinish(const CommandBuffer &gfx);

        /// Per-pass hook for EngineRenderpassManager::PreRenderStage: performs a due join, returns the
        /// command buffer this pass must record into (compute buffer for async passes).
        const CommandBuffer &BeginPass(const EngineRenderpass &pass, const CommandBuffer &gfx);

        /**
         * Wraps an already-registered EngineRenderpass (owned by EngineRenderpassManager) as a
         * graph node. Call once per pass, right after EngineRenderpassManager::Add<T>() is a
         * natural spot, then declare its resource dependencies with Read/Write/Create before
         * calling Compile(). Returns a reference valid for the lifetime of the FrameGraph.
         */
        FrameGraphRenderpassNode &AddPass(std::string_view name, EngineRenderpass &pass);

        // Declares that "node" reads "resource" as "usage", whether that happens in the pass's
        // PreRender() (compute) or Render() (subpass) step.
        void Read(FrameGraphRenderpassNode &node, ResourceHandle resource, ResourceUsage usage);

        // Declares that "node" writes "resource" as "usage", where the resource already has
        // meaningful contents from an earlier pass this frame (so Compile()'s hazard detector
        // treats this as consuming, not stomping, whatever came before, pair it with a Read of
        // the same resource on this node if this pass also reads it back).
        void Write(FrameGraphRenderpassNode &node, ResourceHandle resource, ResourceUsage usage);

        // Declares that "node" is the FIRST writer of "resource" this frame: it fully
        // (re)initializes the resource and doesn't care about, or intentionally discards,
        // whatever was there before (a render target being cleared, a compute dispatch that
        // fully overwrites a buffer). Distinguishing Create from Write is what lets Compile()'s
        // hazard detector flag "X wrote resource R, then Y re-created R with nothing ever
        // reading X's output in between", exactly the atmosphere/hdr bug shape.
        void Create(FrameGraphRenderpassNode &node, ResourceHandle resource, ResourceUsage usage);

        // Marks a node as always executing regardless of whether anything reads its outputs,
        // use for anything with an externally-visible effect: final composite/present passes,
        // GPU readback, debug overlays.
        void MarkSideEffect(FrameGraphRenderpassNode &node);

        /**
         * Culls dead passes, topologically sorts the survivors, logs any write-after-write
         * hazards, and rebuilds the pending barrier plan. Call once after registering all
         * passes and their dependencies, and again any time a pass is added/removed or its
         * dependencies change at runtime (e.g. a graphics-settings toggle that adds/removes a
         * whole pipeline pass). Cheap enough to not worry about beyond that, it's O(passes +
         * accesses), no allocdriven-per-frame cost, which is what makes Execute-side
         * (EmitPendingBarriers) fast: it's just replaying a precomputed list.
         */
        void Compile();

        /**
         * Records the batch of image barriers needed before "renderStageIndex"'s renderpass
         * begins (i.e. before RenderSystem::StartRenderpass() is called for that render stage
         * this frame). Call this from the LAST PreRender() that runs for that render stage,
         * concretely, the pass registered at that render stage's highest subpass index that has
         * a PreRender(). Safe to call every frame; it's just replaying the plan Compile() built.
         */
        void EmitPendingBarriers(uint32_t renderStageIndex, const CommandBuffer &commandBuffer) const;

        [[nodiscard]] bool IsCompiled() const { return compiled; }
        void Invalidate() { compiled = false; }

        [[nodiscard]] size_t GetPassCount() const { return nodes.size(); }
        [[nodiscard]] size_t GetSurvivingPassCount() const { return order.size(); }

    private:
        struct TransientInfo
        {
            TransientTextureDesc desc;
            // Filled by BuildTransientPlan() from the surviving passes' declared accesses.
            VkImageUsageFlags usage = 0;
            uint32_t firstSlot      = ~0u; // render stage indices
            uint32_t lastSlot       = 0;
            bool used               = false;
            int allocIndex          = -1; // index into transientAlloc, -1 = not allocated
        };

        struct ResourceEntry
        {
            std::string name;
            std::function<Texture()> resolve;
            ResourceState state{}; // persists across frames/Compile() calls

            // Change tracking for Resolve(); mutable because Resolve() is logically const.
            mutable VkImageView lastView              = VK_NULL_HANDLE;
            mutable uint64_t seenAttachmentGeneration = 0;
            mutable uint64_t generation               = 1;

            std::optional<TransientInfo> transient; // set for CreateTransientTexture() resources

            VkImageLayout restLayout = VK_IMAGE_LAYOUT_UNDEFINED; // see ImportResource()
        };

        struct AsyncTransfer
        {
            ResourceHandle resource;
            VkImageLayout layout; // layout held across the queue ownership transfer
        };

        struct AsyncGroup
        {
            enum class JoinKind
            {
                BeforePass,   // before joinPass's PreRender (first graphics consumer in the same stage)
                AtStageEntry, // start of render stage joinStage (consumer is in a later stage)
                FrameEnd      // no consumer: end of frame
            };

            uint32_t stage = 0;
            std::vector<AsyncTransfer> transfers;
            JoinKind joinKind                = JoinKind::FrameEnd;
            const EngineRenderpass *joinPass = nullptr;
            uint32_t joinStage               = 0;
        };

        struct StageEntryBarrier
        {
            uint32_t stage;
            ResourceHandle resource;
            VkImageLayout oldLayout;
            VkImageLayout newLayout;
            VkPipelineStageFlags2 dstStage;
            VkAccessFlags2 dstAccess;
        };

        struct PassMemoryBarrier
        {
            VkPipelineStageFlags2 srcStage = 0;
            VkAccessFlags2 srcAccess       = 0;
            VkPipelineStageFlags2 dstStage = 0;
            VkAccessFlags2 dstAccess       = 0;
        };

        struct TransientKey
        {
            ResourceHandle handle;
            VkFormat format;
            uint32_t width, height, depth, mips, layers;
            VkImageUsageFlags usage;
            uint32_t firstSlot, lastSlot;

            bool operator==(const TransientKey &) const = default;
        };

        struct PendingBarrier
        {
            uint32_t renderStageIndex;
            // Execution + memory dependency only, deliberately NO VkImage and NO layout
            // transition. Every resource this graph models today is a framebuffer attachment whose
            // layouts are owned by its renderpass (initialLayout/finalLayout); a graph-issued layout
            // transition on top of that disagreed with the real layout, and caching VkImage handles
            // at Compile() time left barriers pointing at destroyed images after any window resize.
            VkPipelineStageFlags2 srcStage;
            VkAccessFlags2 srcAccess;
            VkPipelineStageFlags2 dstStage;
            VkAccessFlags2 dstAccess;
        };

        // Shared by Cull()/TopoSort(): for each node, which OTHER node indices it must run
        // after, derived from "the last Create/Write of a resource before this Read of it, in
        // declaration order". The graph doesn't version resources, so a Read always binds to
        // whichever Create/Write for that handle was declared most recently before it, if two
        // passes are meant to write the same resource independently of each other's timing,
        // give them separate resource handles.
        [[nodiscard]] std::vector<std::vector<uint32_t>> BuildDependencyEdges() const;

        void Cull(const std::vector<std::vector<uint32_t>> &dependsOn);
        void TopoSort(const std::vector<std::vector<uint32_t>> &dependsOn);
        void DetectHazards() const;
        void BuildBarrierPlan();
        void BuildTransientPlan();
        void AllocateTransients();
        void BuildAsyncPlan();
        void RecordOwnershipTransfers(const CommandBuffer &cmd, const AsyncGroup &group, uint32_t srcFamily,
                                      uint32_t dstFamily, bool release) const;
        void DoFork(size_t group, CommandBuffer &gfx);
        void DoJoin(CommandBuffer &gfx);
        [[nodiscard]] Texture ResolveTransient(ResourceHandle resource) const;

        // deque, not vector: AddPass() returns a reference the caller uses immediately
        // afterward to declare Read/Write/Create. A vector reallocating on a later AddPass()
        // call would silently invalidate that reference; a deque never does on back-insertion
        // (same reasoning as DescriptorSetWrites::bufferInfos in DescriptorSetBuilder.hpp).
        std::deque<FrameGraphRenderpassNode> nodes;
        std::vector<ResourceEntry> resources;
        std::unordered_map<std::string, ResourceHandle> resourcesByName;

        std::vector<uint32_t> order; // node indices, post-Compile() execution order
        std::vector<PendingBarrier> pendingBarriers;

        // Transient plan (rebuilt by Compile()).
        std::vector<StageEntryBarrier> stageEntryBarriers;
        std::unordered_map<const EngineRenderpass *, PassMemoryBarrier> passBarriers;
        std::map<std::pair<ResourceHandle, uint32_t>, VkImageLayout> plannedLayouts;

        std::unique_ptr<TransientAllocator> transientAlloc;
        std::vector<Texture> transientTextures;  // by allocIndex
        std::vector<TransientKey> transientKeys; // what transientAlloc currently holds
        UVec2 viewExtent{0, 0};

        // Async compute plan (rebuilt by Compile()) and runtime state.
        std::vector<AsyncGroup> asyncGroups; // at most one per render stage, ascending
        std::unordered_set<const EngineRenderpass *> asyncPasses;
        std::unique_ptr<AsyncComputeLane> lane;
        int activeGroup = -1;

        bool compiled = false;
    };
} // namespace SF::Engine
