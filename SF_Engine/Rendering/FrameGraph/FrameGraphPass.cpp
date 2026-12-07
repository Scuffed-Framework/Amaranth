#include "FrameGraphPass.hpp"

#include <tracy/Tracy.hpp>

namespace SF::Engine
{
    void LambdaRenderpass::PreRender(const CommandBuffer &commandBuffer)
    {
        if (phase_ == PassBuilder::Phase::PreRender && execute_)
            Run(commandBuffer);
    }

    void LambdaRenderpass::Render(const CommandBuffer &commandBuffer)
    {
        if (phase_ == PassBuilder::Phase::Render && execute_)
            Run(commandBuffer);
    }

    void LambdaRenderpass::Run(const CommandBuffer &commandBuffer)
    {
        // The manager's own zone is named after the C++ type, which is "LambdaRenderpass" for
        // every lambda pass; this nested zone carries the real pass name.
        ZoneTransientN(passZone, name_.c_str(), true);
        PassContext ctx(graph_, commandBuffer);
        execute_(ctx);
    }
} // namespace SF::Engine
