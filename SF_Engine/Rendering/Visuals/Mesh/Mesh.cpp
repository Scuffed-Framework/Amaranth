#include "Mesh.hpp"
#include <Assets/AssetPipeline.hpp>
#include <Rendering/RHI/Memory/Buffer.hpp>

#include "Rendering/RenderSystem.hpp"

namespace SF::Engine
{
    Mesh::Mesh(Model *model)
    {
        if (model == nullptr)
            model = BuiltinModelRegistry::Find("__cube__");
        this->model = *model;

        ID = UUID::Generate();
    }

    void Mesh::Draw(RHI::CommandList &commandBuffer, uint32_t instanceCount) const
    {
        if (!model.Get()) // handle without geometry
            return;

        model.Get()->Draw(commandBuffer, instanceCount);
    }
} // namespace SF::Engine
