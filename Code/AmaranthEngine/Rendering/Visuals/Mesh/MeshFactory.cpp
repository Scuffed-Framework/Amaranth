#include "MeshFactory.hpp"
namespace Amaranth::MeshFactory
{
    // Not static initializers: creating a Model uploads to the GPU and registering it needs the AssetController,
    // neither of which exists at static-init time. (They were also dropped by the linker, since nothing referenced
    // this translation unit.) Engine calls this once the renderer and the asset module are up.
    void RegisterBuiltins()
    {
        BuiltinModelRegistry::Register("__cube__", CreateCube(), Builtin_Cube);
        BuiltinModelRegistry::Register("__sphere__", CreateSphere(), Builtin_Sphere);
        BuiltinModelRegistry::Register("__quad__", CreateQuad(), Builtin_Quad);
    }
} // namespace Amaranth::MeshFactory
