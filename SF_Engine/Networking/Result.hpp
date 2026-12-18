#pragma once
#include <functional>

namespace SF::Engine::Networking
{
    enum NetworkResult
    {
        Ok,
    };

    enum ConnectionState
    {
        NotConnected,
        Connecting,
        Pending,
        Connected,
        Disconnecting
    };

    class Connection
    {
    public:
        std::function<unsigned short()> OnDelivered;
        std::function<unsigned short()> OnLost;
    };
} // namespace SF::Engine::Networking
