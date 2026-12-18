#pragma once
#include <string>

#include <Engine/VersionSemantic.hpp>

namespace Amaranth
{

    struct AppInfo
    {
    public:
        std::string name;
        Version version;
    };
} // namespace Amaranth
