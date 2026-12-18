#include "MeshFactory.hpp"
namespace SF::Engine::MeshFactory
{
    static bool c0 = BuiltinModelRegistry::Register("__cube__", CreateCube());
    static bool c1 = BuiltinModelRegistry::Register("__sphere__", CreateSphere());
    static bool c2 = BuiltinModelRegistry::Register("__quad__", CreateQuad());
} // namespace SF::Engine::MeshFactory
