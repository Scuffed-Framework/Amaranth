#pragma once
#include <Assets/AssetPipeline.hpp>

namespace Amaranth
{
    class ShaderAsset : public AssetBase
    {
        AMARANTH_RTTI(ShaderAsset, AssetBase)
    public:
        std::filesystem::path shaderPath;

        void Save() override {}

        bool Load(const InputDataVariant &) override { return true; }
    };
} // namespace Amaranth
