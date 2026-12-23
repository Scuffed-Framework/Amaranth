#pragma once
#include "CommandList.hpp"
#include "Types.hpp"

namespace Amaranth::RHI
{
    /// Maps the engine's legacy per-image "resting layout" onto the RHI's ResourceState (what barriers speak).
    /// General is treated as read/write shader access (storage images), matching how the engine used it.
    [[nodiscard]] constexpr ResourceState StateFromLayout(ImageLayout layout) noexcept
    {
        switch (layout)
        {
            case ImageLayout::Undefined:
                return ResourceState::Undefined;
            case ImageLayout::General:
                return ResourceState::UnorderedAccess;
            case ImageLayout::ColorAttachment:
                return ResourceState::RenderTarget;
            case ImageLayout::DepthStencilAttachment:
                return ResourceState::DepthWrite;
            case ImageLayout::DepthStencilReadOnly:
                return ResourceState::DepthRead;
            case ImageLayout::ShaderReadOnly:
                return ResourceState::ShaderResource;
            case ImageLayout::TransferSrc:
                return ResourceState::CopySource;
            case ImageLayout::TransferDst:
                return ResourceState::CopyDest;
            case ImageLayout::Present:
                return ResourceState::Present;
        }
        return ResourceState::Undefined;
    }

    [[nodiscard]] constexpr const char *ToString(ImageLayout l) noexcept
    {
        switch (l)
        {
            case ImageLayout::Undefined:
                return "Undefined";
            case ImageLayout::General:
                return "General";
            case ImageLayout::ColorAttachment:
                return "ColorAttachment";
            case ImageLayout::DepthStencilAttachment:
                return "DepthStencilAttachment";
            case ImageLayout::DepthStencilReadOnly:
                return "DepthStencilReadOnly";
            case ImageLayout::ShaderReadOnly:
                return "ShaderReadOnly";
            case ImageLayout::TransferSrc:
                return "TransferSrc";
            case ImageLayout::TransferDst:
                return "TransferDst";
            case ImageLayout::Present:
                return "Present";
        }
        return "Undefined";
    }
} // namespace Amaranth::RHI
