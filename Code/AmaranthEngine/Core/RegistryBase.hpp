#pragma once
#include "ConstructorManagement.hpp"

namespace Amaranth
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
} // namespace Amaranth
