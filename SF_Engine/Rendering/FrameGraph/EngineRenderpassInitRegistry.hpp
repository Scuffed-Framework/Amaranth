#pragma once

#include <functional>
#include <type_traits>
#include <utility>
#include <vector>

namespace SF::Engine
{
    class Renderer;

    /**
     * Static init hooks for pass classes. A pass type opts in by deriving from SFERenderpassAutoInit<T> and defining
     * `static void PreInit(Renderer &)` and/or `static void Init(Renderer &)`; the hooks run (PreInit first, in
     * registration order) when the renderer calls RunInitCallbacks(). Typical use: registering a pass's UI
     * controls, its settings, or its shared GPU resources before the passes themselves are added.
     */
    class EngineRenderpassInitRegistry
    {
    public:
        using InitFn = std::function<void(Renderer &)>;

        static EngineRenderpassInitRegistry &Get()
        {
            static EngineRenderpassInitRegistry instance;
            return instance;
        }

        void Register(InitFn fn) { fns_.push_back(std::move(fn)); }

        void RunAll(Renderer &renderer) const
        {
            for (auto &fn: fns_)
                fn(renderer);
        }

    private:
        std::vector<InitFn> fns_;
    };

    template<typename TDerived>
    class SFERenderpassAutoInit
    {
        template<typename T, typename = void>
        struct HasPreInit : std::false_type
        {
        };
        template<typename T>
        struct HasPreInit<T, std::void_t<decltype(T::PreInit(std::declval<Renderer &>()))>> : std::true_type
        {
        };

        template<typename T, typename = void>
        struct HasInit : std::false_type
        {
        };
        template<typename T>
        struct HasInit<T, std::void_t<decltype(T::Init(std::declval<Renderer &>()))>> : std::true_type
        {
        };

        struct Registrar
        {
            Registrar()
            {
                if constexpr (HasPreInit<TDerived>::value)
                    EngineRenderpassInitRegistry::Get().Register(&TDerived::PreInit);

                if constexpr (HasInit<TDerived>::value)
                    EngineRenderpassInitRegistry::Get().Register(&TDerived::Init);
            }
        };

        inline static Registrar registrar_{};
    };
} // namespace SF::Engine
