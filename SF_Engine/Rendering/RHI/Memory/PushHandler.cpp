#include "PushHandler.hpp"

namespace SF::Engine
{
    PushHandler::PushHandler(bool multipipeline) : multipipeline_(multipipeline) {}

    PushHandler::PushHandler(const Shader::UniformBlock &uniformBlock, bool multipipeline) :
        multipipeline_(multipipeline), uniformBlock_(uniformBlock),
        data_(std::make_unique<std::byte[]>(uniformBlock_->GetSize()))
    {
    }

    bool PushHandler::Update(const std::optional<Shader::UniformBlock> &uniformBlock)
    {
        if ((multipipeline_ && !uniformBlock_) || (!multipipeline_ && uniformBlock_ != uniformBlock))
        {
            uniformBlock_ = uniformBlock;
            data_         = std::make_unique<std::byte[]>(uniformBlock_->GetSize());
            return false;
        }

        return true;
    }

    void PushHandler::BindPush(RHI::CommandList &cmd) const
    {
        if (!uniformBlock_ || !data_)
            return;

        cmd.PushConstants(uniformBlock_->GetStages(), 0,
                          std::span<const std::byte>(data_.get(), static_cast<size_t>(uniformBlock_->GetSize())));
    }
} // namespace SF::Engine
