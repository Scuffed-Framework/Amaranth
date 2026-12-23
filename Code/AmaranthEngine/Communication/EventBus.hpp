#pragma once

/*
 * EventBus - an O3DE-style event bus.
 *
 *   struct ISoundEvents : Amaranth::EventBusTraits
 *   {
 *       static constexpr auto AddressPolicy = Amaranth::EventBusAddressPolicy::ById;
 *       using BusIdType                     = int;
 *
 *       virtual void OnPlay(float volume) = 0;
 *       virtual int  GetPriority() const  = 0;
 *   };
 *   using SoundBus = Amaranth::EventBus<ISoundEvents>;
 *
 *   struct Speaker : SoundBus::Handler
 *   {
 *       Speaker(int id) { BusConnect(id); }
 *       void OnPlay(float v) override { ... }
 *       int  GetPriority() const override { return 1; }
 *   };
 *
 *   SoundBus::Broadcast(&ISoundEvents::OnPlay, 0.5f);        // every handler on every address
 *   SoundBus::Event(3, &ISoundEvents::OnPlay, 0.5f);         // only handlers at address 3
 *   int prio = 0;
 *   SoundBus::EventResult(prio, 3, &ISoundEvents::GetPriority);
 *
 * Traits (override by shadowing in your interface, all optional):
 *   AddressPolicy      Single | ById | ByIdAndOrdered           (default Single)
 *   HandlerPolicy      Single | Multiple | MultipleAndOrdered   (default Multiple)
 *                      Ordered requires: bool Compare(const Interface* other) const
 *                      ("this goes before other")
 *   BusIdType          address type (needs operator== and std::hash for ById,
 *                      operator< or BusIdOrderCompare for ByIdAndOrdered / Single)
 *   BusIdOrderCompare  optional comparator type for ByIdAndOrdered
 *   MutexType          NullMutex by default. Use std::recursive_mutex for thread safety
 *                      (dispatch holds the lock, and handlers may re-enter the bus)
 *   EnableEventQueue   enables QueueBroadcast / QueueEvent / QueueFunction
 *                      (uses std::move_only_function when available, else std::function)
 *
 * Connecting/disconnecting from inside a handler during dispatch is safe:
 * disconnects take effect immediately (the handler is skipped), connects are
 * deferred until the outermost dispatch finishes (new handlers don't see the
 * in-flight event).
 */

#include <Core/StlExtensions.hpp>

#include <algorithm>
#include <cassert>
#include <compare>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Amaranth
{
    enum class EventBusAddressPolicy
    {
        Single,         // one address, Broadcast only
        ById,           // many addresses (unordered)
        ByIdAndOrdered, // many addresses, dispatched in id order
    };

    enum class EventBusHandlerPolicy
    {
        Single,             // at most one handler per address
        Multiple,           // many handlers, connection order
        MultipleAndOrdered, // many handlers, sorted via Interface::Compare
    };

    struct NullBusId
    {
        constexpr auto operator<=>(const NullBusId &) const = default;
    };

    struct EventBusTraits
    {
        EventBusTraits()                              = default;
        EventBusTraits(const EventBusTraits &)            = default;
        EventBusTraits &operator=(const EventBusTraits &) = default;
        virtual ~EventBusTraits()                     = default;

        static constexpr EventBusAddressPolicy AddressPolicy = EventBusAddressPolicy::Single;
        static constexpr EventBusHandlerPolicy HandlerPolicy = EventBusHandlerPolicy::Multiple;
        static constexpr bool EnableEventQueue           = false;

        using BusIdType = NullBusId;
        using MutexType = NullMutex;
    };

    //  Result helpers

    // Collects every handler's return value.
    template<typename T>
    struct EventBusAggregateResults
    {
        std::vector<T> values;
    };

    // Folds every handler's return value: value = op(value, result).
    template<typename T, typename Op = std::plus<T>>
    struct EventBusReduceResult
    {
        T value{};
        Op op{};

        explicit EventBusReduceResult(T init = T{}, Op o = Op{}) : value(std::move(init)), op(std::move(o)) {}
    };

    namespace EventBusDetail
    {
        // C++23: queued callables may capture move-only arguments (unique_ptr, etc.).
        // Older standards fall back to std::function, which needs copyable captures.
#if defined(__cpp_lib_move_only_function) && __cpp_lib_move_only_function >= 202110L
        using QueuedFunction = std::move_only_function<void()>;
#else
        using QueuedFunction = std::function<void()>;
#endif

        // Default: last handler wins.
        template<typename R, typename V>
        void StoreResult(R &result, V &&value)
        {
            result = std::forward<V>(value);
        }

        template<typename T, typename V>
        void StoreResult(EventBusAggregateResults<T> &result, V &&value)
        {
            result.values.push_back(std::forward<V>(value));
        }

        template<typename T, typename Op, typename V>
        void StoreResult(EventBusReduceResult<T, Op> &result, V &&value)
        {
            result.value = result.op(result.value, std::forward<V>(value));
        }

        template<typename Traits, typename Id, typename = void>
        struct IdCompare
        {
            using type = std::less<Id>;
        };

        template<typename Traits, typename Id>
        struct IdCompare<Traits, Id, std::void_t<typename Traits::BusIdOrderCompare>>
        {
            using type = Traits::BusIdOrderCompare;
        };
    } // namespace EventBusDetail

    //  The bus

    template<typename Interface, typename Traits = Interface>
    class EventBus
    {
    public:
        using InterfaceType = Interface;
        using BusIdType     = Traits::BusIdType;
        using MutexType     = Traits::MutexType;

        static constexpr EventBusAddressPolicy AddressPolicy = Traits::AddressPolicy;
        static constexpr EventBusHandlerPolicy HandlerPolicy = Traits::HandlerPolicy;
        static constexpr bool EnableEventQueue           = Traits::EnableEventQueue;

    private:
        struct Address
        {
            std::vector<Interface *> handlers; // may contain nullptr tombstones while dispatching
        };

        using AddressMap = std::conditional_t<
                AddressPolicy == EventBusAddressPolicy::ById, std::unordered_map<BusIdType, std::unique_ptr<Address>>,
                std::map<BusIdType, std::unique_ptr<Address>, typename EventBusDetail::IdCompare<Traits, BusIdType>::type>>;

        struct Context
        {
            MutexType mutex;
            AddressMap addresses;
            std::vector<std::pair<BusIdType, Interface *>> pending; // connects requested mid-dispatch
            int depth  = 0;
            bool dirty = false; // tombstones present

            std::mutex queueMutex;
            std::vector<EventBusDetail::QueuedFunction> queue;
        };

        static Context &GetContext()
        {
            static Context context;
            return context;
        }

        struct DispatchGuard
        {
            Context &ctx;
            explicit DispatchGuard(Context &c) : ctx(c) { ++ctx.depth; }
            ~DispatchGuard()
            {
                if (--ctx.depth == 0)
                    Flush(ctx);
            }
            DispatchGuard(const DispatchGuard &)            = delete;
            DispatchGuard &operator=(const DispatchGuard &) = delete;
        };

        static Address *FindAddress(Context &ctx, const BusIdType &id)
        {
            auto it = ctx.addresses.find(id);
            return it == ctx.addresses.end() ? nullptr : it->second.get();
        }

        static size_t CountHandlers(Context &ctx, const BusIdType &id)
        {
            size_t count = 0;
            if (Address *addr = FindAddress(ctx, id))
                count += static_cast<size_t>(std::count_if(addr->handlers.begin(), addr->handlers.end(),
                                                           [](Interface *h) { return h != nullptr; }));
            for (auto &p: ctx.pending)
                if (p.first == id)
                    ++count;
            return count;
        }

        static void InsertNow(Context &ctx, Interface *handler, const BusIdType &id)
        {
            auto &slot = ctx.addresses[id];
            if (!slot)
                slot = std::make_unique<Address>();

            auto &v = slot->handlers;
            if constexpr (HandlerPolicy == EventBusHandlerPolicy::MultipleAndOrdered)
            {
                v.insert(std::upper_bound(v.begin(), v.end(), handler,
                                          [](const Interface *a, const Interface *b) { return a->Compare(b); }),
                         handler);
            } else
            {
                v.push_back(handler);
            }
        }

        // Called with depth == 0 and the lock held.
        static void Flush(Context &ctx)
        {
            const bool changed = ctx.dirty || !ctx.pending.empty();
            if (!changed)
                return;

            if (ctx.dirty)
            {
                for (auto &entry: ctx.addresses)
                    std::erase_if(entry.second->handlers, [](Interface *h) { return h == nullptr; });
                ctx.dirty = false;
            }

            if (!ctx.pending.empty())
            {
                auto pending = std::move(ctx.pending);
                ctx.pending.clear();
                for (auto &p: pending)
                    InsertNow(ctx, p.second, p.first);
            }

            std::erase_if(ctx.addresses, [](auto &kv) { return kv.second->handlers.empty(); });
        }

        static bool Connect(Interface *handler, const BusIdType &id)
        {
            Context &ctx = GetContext();
            std::scoped_lock lock(ctx.mutex);

            if constexpr (HandlerPolicy == EventBusHandlerPolicy::Single)
            {
                if (CountHandlers(ctx, id) > 0)
                {
                    assert(false && "EventBus: HandlerPolicy::Single already has a handler at this address");
                    return false;
                }
            }

            if (ctx.depth > 0)
                ctx.pending.emplace_back(id, handler);
            else
                InsertNow(ctx, handler, id);
            return true;
        }

        static void Disconnect(Interface *handler, const BusIdType &id)
        {
            Context &ctx = GetContext();
            std::scoped_lock lock(ctx.mutex);

            // Still waiting to be connected? Just drop the request.
            auto pit = std::find_if(ctx.pending.begin(), ctx.pending.end(),
                                    [&](auto &p) { return p.second == handler && p.first == id; });
            if (pit != ctx.pending.end())
            {
                ctx.pending.erase(pit);
                return;
            }

            Address *addr = FindAddress(ctx, id);
            if (!addr)
                return;

            auto it = std::find(addr->handlers.begin(), addr->handlers.end(), handler);
            if (it == addr->handlers.end())
                return;

            if (ctx.depth > 0)
            {
                *it       = nullptr; // tombstone, compacted when the outermost dispatch ends
                ctx.dirty = true;
            } else
            {
                addr->handlers.erase(it);
                if (addr->handlers.empty())
                    ctx.addresses.erase(id);
            }
        }

        // f(Interface*) -> bool (continue?) or void
        template<typename F>
        static bool VisitAddress(Address &addr, F &f)
        {
            // No insertion happens while depth > 0, so indices stay valid.
            for (size_t i = 0; i < addr.handlers.size(); ++i)
            {
                Interface *h = addr.handlers[i];
                if (!h)
                    continue;

                if constexpr (std::is_void_v<std::invoke_result_t<F &, Interface *>>)
                    f(h);
                else if (!f(h))
                    return false;
            }
            return true;
        }

        template<typename F>
        static void VisitAll(F &f)
        {
            Context &ctx = GetContext();
            std::scoped_lock lock(ctx.mutex);
            DispatchGuard guard(ctx);

            for (auto &entry: ctx.addresses)
                if (!VisitAddress(*entry.second, f))
                    return;
        }

        template<typename F>
        static void VisitId(const BusIdType &id, F &f)
        {
            Context &ctx = GetContext();
            std::scoped_lock lock(ctx.mutex);
            DispatchGuard guard(ctx);

            if (Address *addr = FindAddress(ctx, id))
                VisitAddress(*addr, f);
        }

    public:
        //  Handler base: `struct MyHandler : MyBus::Handler`
        class Handler : public Interface
        {
        public:
            Handler() = default;
            // Copies never inherit connections.
            Handler(const Handler &) : Interface() {}
            Handler &operator=(const Handler &) { return *this; }

            ~Handler() override { BusDisconnect(); }

            bool BusConnect()
                requires(AddressPolicy == EventBusAddressPolicy::Single)
            {
                return ConnectImpl(BusIdType{});
            }

            bool BusConnect(const BusIdType &id)
                requires(AddressPolicy != EventBusAddressPolicy::Single)
            {
                return ConnectImpl(id);
            }

            void BusDisconnect()
            {
                auto ids = std::move(ids_);
                ids_.clear();
                for (auto &id: ids)
                    EventBus::Disconnect(this, id);
            }

            void BusDisconnect(const BusIdType &id)
                requires(AddressPolicy != EventBusAddressPolicy::Single)
            {
                auto it = std::find(ids_.begin(), ids_.end(), id);
                if (it == ids_.end())
                    return;
                ids_.erase(it);
                EventBus::Disconnect(this, id);
            }

            [[nodiscard]] bool BusIsConnected() const { return !ids_.empty(); }

            [[nodiscard]] bool BusIsConnectedId(const BusIdType &id) const
            {
                return std::find(ids_.begin(), ids_.end(), id) != ids_.end();
            }

        private:
            bool ConnectImpl(const BusIdType &id)
            {
                if (BusIsConnectedId(id))
                    return true;
                if (!EventBus::Connect(this, id))
                    return false;
                ids_.push_back(id);
                return true;
            }

            std::vector<BusIdType> ids_;
        };

        //  Dispatch --

        // Calls fn on every handler at every address.
        template<typename Fn, typename... Args>
        static void Broadcast(Fn &&fn, Args &&...args)
        {
            auto visitor = [&](Interface *h) { std::invoke(fn, h, args...); };
            VisitAll(visitor);
        }

        // Calls fn on every handler at one address.
        template<typename Fn, typename... Args>
        static void Event(const BusIdType &id, Fn &&fn, Args &&...args)
            requires(AddressPolicy != EventBusAddressPolicy::Single)
        {
            auto visitor = [&](Interface *h) { std::invoke(fn, h, args...); };
            VisitId(id, visitor);
        }

        // result: plain value (last handler wins), EventBusAggregateResults<T>, or EventBusReduceResult<T, Op>
        template<typename R, typename Fn, typename... Args>
        static void BroadcastResult(R &result, Fn &&fn, Args &&...args)
        {
            auto visitor = [&](Interface *h) { EventBusDetail::StoreResult(result, std::invoke(fn, h, args...)); };
            VisitAll(visitor);
        }

        template<typename R, typename Fn, typename... Args>
        static void EventResult(R &result, const BusIdType &id, Fn &&fn, Args &&...args)
            requires(AddressPolicy != EventBusAddressPolicy::Single)
        {
            auto visitor = [&](Interface *h) { EventBusDetail::StoreResult(result, std::invoke(fn, h, args...)); };
            VisitId(id, visitor);
        }

        // f(Interface*) -> bool (return false to stop) or void.
        template<typename F>
        static void EnumerateHandlers(F &&f)
        {
            VisitAll(f);
        }

        template<typename F>
        static void EnumerateHandlersId(const BusIdType &id, F &&f)
            requires(AddressPolicy != EventBusAddressPolicy::Single)
        {
            VisitId(id, f);
        }

        //  Queries

        [[nodiscard]] static bool HasHandlers() { return GetTotalNumOfEventHandlers() > 0; }

        [[nodiscard]] static bool HasHandlers(const BusIdType &id)
            requires(AddressPolicy != EventBusAddressPolicy::Single)
        {
            Context &ctx = GetContext();
            std::scoped_lock lock(ctx.mutex);
            Address *addr = FindAddress(ctx, id);
            return addr &&
                   std::any_of(addr->handlers.begin(), addr->handlers.end(), [](Interface *h) { return h != nullptr; });
        }

        [[nodiscard]] static size_t GetTotalNumOfEventHandlers()
        {
            Context &ctx = GetContext();
            std::scoped_lock lock(ctx.mutex);
            size_t total = 0;
            for (auto &entry: ctx.addresses)
                for (Interface *h: entry.second->handlers)
                    total += h != nullptr;
            return total;
        }

        // Note: with a real mutex the pointer may dangle once the lock is released.
        [[nodiscard]] static Interface *FindFirstHandler()
        {
            Context &ctx = GetContext();
            std::scoped_lock lock(ctx.mutex);
            for (auto &entry: ctx.addresses)
                for (Interface *h: entry.second->handlers)
                    if (h)
                        return h;
            return nullptr;
        }

        [[nodiscard]] static Interface *FindFirstHandler(const BusIdType &id)
            requires(AddressPolicy != EventBusAddressPolicy::Single)
        {
            Context &ctx = GetContext();
            std::scoped_lock lock(ctx.mutex);
            if (Address *addr = FindAddress(ctx, id))
                for (Interface *h: addr->handlers)
                    if (h)
                        return h;
            return nullptr;
        }

        //  Queued events (EnableEventQueue = true) -
        // Arguments are decay-copied (or moved) into the queued callable. Handlers still receive
        // them as lvalues, so move-only arguments must be taken by reference/pointer.
        // Without C++23 move_only_function the arguments must be copy-constructible.

        static void QueueFunction(EventBusDetail::QueuedFunction fn)
            requires(EnableEventQueue)
        {
            Context &ctx = GetContext();
            std::lock_guard lock(ctx.queueMutex);
            ctx.queue.push_back(std::move(fn));
        }

        template<typename Fn, typename... Args>
        static void QueueBroadcast(Fn &&fn, Args &&...args)
            requires(EnableEventQueue)
        {
            QueueFunction([f   = std::decay_t<Fn>(std::forward<Fn>(fn)),
                           tup = std::make_tuple(std::forward<Args>(args)...)]() mutable
                          { std::apply([&](auto &...a) { EventBus::Broadcast(f, a...); }, tup); });
        }

        template<typename Fn, typename... Args>
        static void QueueEvent(const BusIdType &id, Fn &&fn, Args &&...args)
            requires(EnableEventQueue && AddressPolicy != EventBusAddressPolicy::Single)
        {
            QueueFunction([id, f = std::decay_t<Fn>(std::forward<Fn>(fn)),
                           tup = std::make_tuple(std::forward<Args>(args)...)]() mutable
                          { std::apply([&](auto &...a) { EventBus::Event(id, f, a...); }, tup); });
        }

        // Runs everything queued so far. Events queued while executing run on the next call.
        static void ExecuteQueuedEvents()
            requires(EnableEventQueue)
        {
            Context &ctx = GetContext();
            std::vector<EventBusDetail::QueuedFunction> local;
            {
                std::lock_guard lock(ctx.queueMutex);
                local.swap(ctx.queue);
            }
            for (auto &fn: local)
                fn();
        }

        static void ClearQueuedEvents()
            requires(EnableEventQueue)
        {
            Context &ctx = GetContext();
            std::lock_guard lock(ctx.queueMutex);
            ctx.queue.clear();
        }

        [[nodiscard]] static bool HasQueuedEvents()
            requires(EnableEventQueue)
        {
            Context &ctx = GetContext();
            std::lock_guard lock(ctx.queueMutex);
            return !ctx.queue.empty();
        }
    };

} // namespace Amaranth
