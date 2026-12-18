#pragma once

#include <Core/UUID.hpp>
#include "URL.hpp"

namespace Amaranth::Networking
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
} // namespace Amaranth::Networking
