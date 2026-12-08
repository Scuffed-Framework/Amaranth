#pragma once
#include "ConstructorManagement.hpp"

namespace SF::Engine
{
    template<typename Derived>
    class Registry : NoMove, NoCopy
    {
    public:
        static Derived &Get()
        {
            static Derived instance;
            return instance;
        }
    };
} // namespace SF::Engine
