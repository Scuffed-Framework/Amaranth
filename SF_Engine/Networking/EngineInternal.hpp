#pragma once

#include <Core/UUID.hpp>
#include "URL.hpp"

namespace SF::Engine::Networking
{
    // hide this at all cost
    struct IPAddress
    {
    };
    struct AddressOrUUID
    {
        UUID id;
    };
    inline void ClientConnect() {}
    inline void ServerNewMap() {}
} // namespace SF::Engine::Networking
