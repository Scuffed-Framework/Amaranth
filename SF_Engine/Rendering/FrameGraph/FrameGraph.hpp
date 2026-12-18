#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <Core/ConstructorManagement.hpp>
#include <Math/Math.hpp>
#include <Rendering/RHI/Device.hpp>

#include "FrameGraphDraw.hpp"

// X11 / Xlib macro hygiene (same as the rest of the render code)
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
    using ResourceHandle                             = uint32_t;
    using PassHandle                                 = uint32_t;
    inline constexpr ResourceHandle kInvalidResource = ~0u;
    inline constexpr PassHandle kInvalidPass         = ~0u;

    /// How a pass touches an image. Drives barriers, usage flags, attachment load ops and culling.
    enum class ResourceUsage : uint8_t
    {
        None,
        ColorAttachment,        ///< written as a colour attachment (blend reads included)
        DepthStencilAttachment, ///< depth test + write
        DepthStencilRead,       ///< depth test only, read-only (can be sampled in the same pass)
        SampledTexture,         ///< shader read
        StorageRead,            ///< storage image, read
        StorageWrite,           ///< storage image, write (or read-write)
        TransferSrc,
        TransferDst
    };

    /// A resolved image: what a pass gets from PassContext::Get().
    struct GraphImage
    {
        RHI::RhiImage image{};
        RHI::RhiImageView view{};
        RHI::ImageFormat format = RHI::ImageFormat::Undefined;
        uint32_t width = 0, height = 0, depth = 1, mipLevels = 1, arrayLayers = 1;

        explicit operator bool() const { return static_cast<bool>(image) && static_cast<bool>(view); }
    };

    /// Description of a graph-owned image (FrameGraph::CreateImage).
    ///
    /// Transient (default): contents are UNDEFINED at the start of every frame, the image is allocated only if a
    /// surviving pass uses it, and images with identical descriptions and non-overlapping lifetimes share one
    /// physical image (pooling).
    /// Persistent: allocated once, never shared, contents survive across frames (history / ping-pong targets).
    struct GraphImageDesc
    {
        RHI::ImageFormat format = RHI::ImageFormat::Undefined;

        // viewRelative: size = view extent * scale, reallocated on FrameGraph::SetViewExtent(). Otherwise `size`.
        bool viewRelative = true;
        UVec2 size{0, 0};
        float scale = 1.0f;

        uint32_t depth       = 1; // > 1 makes a 3D image
        uint32_t mipLevels   = 1; // 0 = the full mip chain for the allocated size (re-evaluated on resize)
        uint32_t arrayLayers = 1;

        RHI::ImageUsageFlags extraUsage = RHI::ImageUsageFlags::None; // OR'd with usage derived from declared access
        bool persistent                 = false;
        /// Persistent colour images only: filled with zeros each time the image is (re)allocated, so history
        /// buffers never start with garbage. Costs one tiny render pass per allocation.
        bool clearOnAllocate = false;
        /// The value clearOnAllocate fills with (rgba). Some history buffers mean "empty" as e.g. (0,0,0,1).
        std::array<float, 4> clearValue{0.0f, 0.0f, 0.0f, 0.0f};

        /// A cube image (6 faces, square: the face edge is `size` or the scaled view size). The default view is a
        /// cube view; storage bindings automatically get a 2D-array view (GetSubresourceView's `asArray`).
        bool cube = false;

        bool operator==(const GraphImageDesc &) const = default;
    };

    class PassBuilder;
    class PassContext;
    using PassExecuteFn = std::function<void(PassContext &)>;
    using PassDeclareFn = std::function<PassExecuteFn(PassBuilder &)>;

    /**
     * @brief The renderer's frame graph: the thing that actually drives a frame.
     *
     * Passes declare, once, the images they create / read / write and which of them are attachments. The graph then
     *   - culls passes whose output nothing reads (passes writing the backbuffer, imported or persistent images,
     *     or marked SideEffect are the roots),
     *   - orders the survivors (dependency order, declaration order as the tiebreak),
     *   - allocates graph-owned images and pools them by lifetime,
     *   - plans every barrier and layout transition (RHI::ResourceState based),
     *   - and at Execute() records them, begins/ends dynamic rendering around every pass that declared
     *     attachments (viewport/scissor included), and calls the pass's execute function.
     * There are no render stages, subpasses or Pipeline::Stage; a pass's pipelines are built from the formats of
     * the attachments it declared (PassBuilder::Targets()).
     *
     * Barrier state is tracked per physical image at runtime: the first access each frame transitions from the
     * state the previous frame left the image in (not from Undefined), so frames in flight and memory shared by
     * pooled transients are ordered correctly.
     *
     * Not yet ported from the Vulkan-era graph: async compute (passes flagged AsyncCompute run inline on the
     * graphics queue) and MSAA attachments.
     */
    class FrameGraph : NoCopy
    {
    public:
        FrameGraph();
        ~FrameGraph() override;

        // ---------------------------------------------------------------- resources

        /**
         * Registers an externally-owned image (baked LUT, engine texture...). `resolve` is called lazily and may
         * return an empty GraphImage while the image doesn't exist yet. `restState` is the state the image is in
         * whenever the graph isn't using it: the graph transitions it back there at the end of each frame, so
         * outside code (uploads, bakes) can keep treating it as ShaderResource.
         */
        ResourceHandle ImportImage(std::string name, std::function<GraphImage()> resolve,
                                   RHI::ResourceState restState = RHI::ResourceState::ShaderResource);

        /// Registers a graph-owned image (see GraphImageDesc). Declare accesses with Create/Read/Write.
        ResourceHandle CreateImage(std::string name, const GraphImageDesc &desc);

        /// The swapchain image of the frame being recorded. Writing it makes a pass a cull root.
        [[nodiscard]] ResourceHandle Backbuffer() const { return backbuffer_; }

        [[nodiscard]] ResourceHandle FindResource(std::string_view name) const;
        [[nodiscard]] ResourceHandle RequireResource(std::string_view name) const;
        [[nodiscard]] const std::string &NameOf(ResourceHandle resource) const { return resources_[resource].name; }

        /// Current image of a resource. `outGeneration` (optional) changes whenever the underlying image/view
        /// changes (resize, reallocation), so descriptor holders only rewrite what actually changed.
        [[nodiscard]] GraphImage Resolve(ResourceHandle resource, uint64_t *outGeneration = nullptr) const;

        [[nodiscard]] uint64_t GetGeneration(ResourceHandle resource) const
        {
            uint64_t g = 0;
            (void) Resolve(resource, &g);
            return g;
        }

        /// Format of a resource; known at declare time for graph-owned images and the backbuffer.
        [[nodiscard]] RHI::ImageFormat FormatOf(ResourceHandle resource) const;

        /// A view of a mip/layer sub-range of a resource's image (cached; invalidated when the image is
        /// reallocated). The full-range view is Resolve().view. `asArray` views a cube image as a 2D array
        /// (needed to write it as a storage image).
        [[nodiscard]] RHI::RhiImageView GetSubresourceView(ResourceHandle resource, uint32_t baseMip, uint32_t mipCount,
                                                           uint32_t baseLayer = 0, uint32_t layerCount = 1,
                                                           bool asArray = false) const;

        // ---------------------------------------------------------------- per-frame inputs

        /// The size view-relative images are scaled from. Call every frame; reallocates on change.
        void SetViewExtent(const UVec2 &extent);
        [[nodiscard]] const UVec2 &GetViewExtent() const { return viewExtent_; }

        /// Format of the backbuffer, needed at declare time (pipelines that render to it). Does not change per frame.
        void SetBackbufferFormat(RHI::ImageFormat format) { backbufferFormat_ = format; }

        /// The image acquired for this frame. Must be called before Execute().
        void SetBackbuffer(const RHI::SwapchainImage &image, RHI::ImageFormat format, const UVec2 &extent);

        // ---------------------------------------------------------------- passes

        /// Registers a pass. `declare` runs immediately (declare phase) and returns the function executed every
        /// frame the pass survives culling. Passes can be added/removed at runtime; the graph recompiles lazily.
        PassHandle AddPass(std::string_view name, PassDeclareFn declare);
        void RemovePass(PassHandle pass);

        /// A disabled pass behaves as if it were not registered (it is culled, and so is anything only it feeds).
        void SetPassEnabled(PassHandle pass, bool enabled);
        [[nodiscard]] bool IsPassEnabled(PassHandle pass) const;
        [[nodiscard]] bool IsPassCulled(PassHandle pass) const;

        // ---------------------------------------------------------------- compile / execute

        /// Culls, orders, pools transients and plans barriers. Runs automatically when the pass set changed.
        void Compile();
        void Invalidate() { compiled_ = false; }
        [[nodiscard]] bool IsCompiled() const { return compiled_; }

        /// Records the whole frame into `cmd` (which must be recording on the graphics queue).
        void Execute(RHI::CommandList &cmd);

        [[nodiscard]] size_t GetPassCount() const;
        [[nodiscard]] size_t GetSurvivingPassCount() const { return order_.size(); }

    private:
        friend class PassBuilder;
        friend class PassContext;

        struct Access
        {
            ResourceHandle id;
            ResourceUsage usage;
        };

        struct ColorTarget
        {
            ResourceHandle resource = kInvalidResource;
            RHI::ClearColor clear{};
        };

        struct DepthTarget
        {
            ResourceHandle resource = kInvalidResource;
            bool readOnly           = false;
            RHI::ClearDepthStencil clear{};
        };

        struct PlannedImageBarrier
        {
            ResourceHandle resource;
            uint32_t slot;
            bool beforeIsFrameStart; // resolved at record time from the slot's runtime state
            RHI::ResourceState before;
            RHI::ResourceState after;
        };

        struct PassNode
        {
            std::string name;
            PassExecuteFn execute;
            std::vector<Access> creates, reads, writes;
            std::vector<ColorTarget> colorTargets;
            std::optional<DepthTarget> depthTarget;
            bool sideEffect  = false;
            bool enabled     = true;
            bool removed     = false;
            bool culled      = false;
            bool async       = false;
            int32_t refCount = 0;

            // Plan (rebuilt by Compile()).
            std::vector<PlannedImageBarrier> imageBarriers;
            std::vector<RHI::MemoryBarrier> memoryBarriers;

            [[nodiscard]] bool Creates(ResourceHandle id) const;
            [[nodiscard]] bool Touches(ResourceHandle id) const;
        };

        struct PhysicalImage
        {
            GraphImageDesc key; // pooling key (what makes two resources shareable)
            RHI::ImageUsageFlags usage = RHI::ImageUsageFlags::None;
            bool persistent            = false;
            bool needsClear            = false; // clearOnAllocate pending for the freshly (re)allocated image
            ResourceHandle owner       = kInvalidResource; // persistent images keep their identity across recompiles
            std::string debugName;
            int32_t lastUse = -1; // pooling bookkeeping (position in `order_`)

            // Allocation (done lazily once the view extent is known).
            RHI::RhiImage image{};
            RHI::RhiImageView view{};
            RHI::ImageDesc imageDesc{};
            UVec2 allocatedFor{0, 0};
            uint64_t generation = 1;

            RHI::ResourceState state     = RHI::ResourceState::Undefined; // runtime: state the image is really in
            RHI::ResourceState planFinal = RHI::ResourceState::Undefined; // plan: state after the last pass

            mutable std::map<uint64_t, RHI::RhiImageView> subViews;
        };

        struct ResourceEntry
        {
            enum class Kind : uint8_t
            {
                Imported,
                Owned,
                Backbuffer
            };

            std::string name;
            Kind kind = Kind::Imported;

            // Imported
            std::function<GraphImage()> resolve;
            RHI::ResourceState rest = RHI::ResourceState::ShaderResource;

            // Owned
            GraphImageDesc desc;
            int32_t physical = -1; // index into physicals_ once planned

            // Imported / Backbuffer: runtime tracked state
            RHI::ResourceState state     = RHI::ResourceState::Undefined;
            RHI::ResourceState planFinal = RHI::ResourceState::Undefined;
            RHI::RhiImage lastImage{};

            // Change tracking for Resolve()
            mutable RHI::RhiImageView lastView{};
            mutable uint64_t generation = 1;

            // Plan
            int32_t firstUse = -1, lastUse = -1;
            RHI::ImageUsageFlags usage = RHI::ImageUsageFlags::None;
            bool touched               = false;

            mutable std::map<uint64_t, RHI::RhiImageView> subViews; // imported images' sub-views
            mutable RHI::RhiImage subViewImage{};                   // the image those views were made for
        };

        // ---- compile steps
        [[nodiscard]] std::vector<std::vector<uint32_t>> BuildDependencyEdges() const;
        void Cull(const std::vector<std::vector<uint32_t>> &dependsOn);
        void TopoSort(const std::vector<std::vector<uint32_t>> &dependsOn);
        void DetectHazards() const;
        void PlanResources();
        void PlanBarriers();

        // ---- runtime
        void AllocatePhysicalImages();
        void FreePhysical(PhysicalImage &p);
        void EmitBarriers(RHI::CommandList &cmd, const PassNode &node);
        void EmitFinalBarriers(RHI::CommandList &cmd);
        bool BeginPassRendering(RHI::CommandList &cmd, const PassNode &node, UVec2 &outExtent);
        [[nodiscard]] GraphImage ResolveInternal(ResourceHandle resource) const;
        [[nodiscard]] RHI::ResourceState &RuntimeState(ResourceHandle resource);
        [[nodiscard]] uint32_t SlotOf(ResourceHandle resource) const;

        // deque: AddPass() hands out indices, and the plan keeps pointers into nodes for the whole frame.
        std::deque<PassNode> nodes_;
        std::vector<ResourceEntry> resources_;
        std::unordered_map<std::string, ResourceHandle> resourcesByName_;
        std::vector<PhysicalImage> physicals_;
        std::vector<uint32_t> order_; // node indices, post-Compile() execution order

        ResourceHandle backbuffer_ = kInvalidResource;
        RHI::SwapchainImage backbufferImage_{};
        RHI::ImageFormat backbufferFormat_ = RHI::ImageFormat::Undefined;
        UVec2 backbufferExtent_{0, 0};

        UVec2 viewExtent_{0, 0};
        bool compiled_        = false;
        bool allocationDirty_ = true;
        bool warnedAsync_     = false;
    };
} // namespace SF::Engine
