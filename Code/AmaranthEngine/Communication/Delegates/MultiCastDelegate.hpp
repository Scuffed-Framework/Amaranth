#pragma once
#include <functional>
#include <vector>

namespace Amaranth
{
    template<typename... Args>
    class MulticastDelegate
    {
    public:
        using Callback = std::function<void(Args...)>;

        template<typename Callable>
        void Add(Callable &&callable)
        {
            callbacks_.emplace_back(std::forward<Callable>(callable));
        }

        void Broadcast(Args... args)
        {
            for (auto &callback: callbacks_)
            {
                callback(args...);
            }
        }

        void operator()(Args... args) { Broadcast(std::forward<Args>(args)...); }

        [[nodiscard]] bool IsBound() const noexcept { return !callbacks_.empty(); }

    private:
        std::vector<Callback> callbacks_;
    };

    template<typename... Args>
    class MulticastDelegate<void(Args...)>
    {
    public:
        void Broadcast(Args... args)
        {
            for (auto &callback: callbacks_)
                callback(args...);
        }

        void operator()(Args... args) { Broadcast(args...); }

    private:
        std::vector<std::function<void(Args...)>> callbacks_;
    };
} // namespace Amaranth
