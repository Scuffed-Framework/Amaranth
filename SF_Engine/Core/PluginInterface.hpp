#pragma once

namespace SF::Engine
{
    enum PluginResult
    {
        StopAndDeallocate,
        Stop,
        Continue
    };

    class PluginInterface
    {
    public:
        virtual ~PluginInterface() = default;

        virtual void OnAttach() {}
        virtual void OnDetach() {}

        virtual void Update() {}

        virtual PluginResult OnReceive();
    };
} // namespace SF::Engine
