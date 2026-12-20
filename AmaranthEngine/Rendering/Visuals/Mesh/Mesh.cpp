#include "Mesh.hpp"

#include <Rendering/RenderSystem.hpp>

namespace Amaranth
{
    Mesh::Mesh(Model *model)
    {
        // nullptr = "a builtin": Scene::ResolveMesh() binds it from `sourcePath` once the renderer has registered the
        // builtin models. They don't exist yet while the startup scene is being constructed, so don't touch the
        // registry here.
        if (model != nullptr)
            this->model = *model;

        ID = UUID::Generate();
    }

    void Mesh::Draw(RHI::CommandList &commandBuffer, uint32_t instanceCount) const
    {
        if (!model.Get()) // handle without geometry
            return;

        model.Get()->Draw(commandBuffer, instanceCount);
    }
} // namespace Amaranth
