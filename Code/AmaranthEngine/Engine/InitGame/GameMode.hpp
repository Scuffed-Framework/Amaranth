#pragma once
#include <Configuration/Configurable.hpp>

namespace Amaranth
{
    struct GameModeBase //: public Configurable
    {
        virtual ~GameModeBase() = default;

        // Override to implement game mode behavior
        virtual void OnStart() {}
        virtual void OnStop() {}
    };
}