#pragma once
#include <functional>

namespace Amaranth::Networking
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
} // namespace Amaranth::Networking
