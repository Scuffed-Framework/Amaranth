#pragma once

#include "RTTI.hpp"

namespace Amaranth::Reflection
{
    class ReflectContext
    {
        AMARANTH_RTTI_BASE(ReflectContext)
    public:
        virtual ~ReflectContext() = default;
    };
} // namespace Amaranth::Reflection
