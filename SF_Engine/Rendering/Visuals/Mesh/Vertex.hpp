#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <vector>

#include <Math/Math.hpp>
#include <Rendering/RHI/Shaders/Shader.hpp>

namespace SF::Engine
{
    /**
     * @breif Animation Joint data
     */
    struct JointData
    {
        Ui32Vec3 Id;
        Vec3 Weight;

        bool operator==(const JointData &rhs) const { return Id == rhs.Id && Weight == rhs.Weight; }
    };

    /**
     * @brief Canonical engine vertex : position, normal, UV, tangent.
     * Matches the layout expected by standard engine shaders.
     * location 0 = position, 1 = normal, 2 = texCoord, 3 = tangent
     */
    struct Vertex
    {
        Vec3 position{};
        Vec3 color{};
        Vec3 texCoord{}; // 2d UV: u, v, 0
        Vec3 tangent{};
        Vec3 bitangent{};
        Vec3 normal{};

        std::optional<JointData> jointData = {};

        bool operator==(const Vertex &rhs) const
        {
            return position == rhs.position && color == rhs.color && texCoord == rhs.texCoord &&
                   tangent == rhs.tangent && normal == rhs.normal && jointData == rhs.jointData;
        }

        static RHI::VertexBinding GetBindingDescription()
        {
            return {.binding = 0, .stride = sizeof(Vertex), .rate = RHI::VertexInputRate::PerVertex};
        }

        static std::array<RHI::VertexAttribute, 5> GetAttributeDescriptions()
        {
            using VF = RHI::VertexFormat;
            return {{
                    {.location = 0, .binding = 0, .format = VF::Float3, .offset = offsetof(Vertex, position)},
                    {.location = 1, .binding = 0, .format = VF::Float3, .offset = offsetof(Vertex, normal)},
                    {.location = 2,
                     .binding  = 0,
                     .format   = VF::Float3,
                     .offset   = offsetof(Vertex, texCoord)}, // full UVW
                    {.location = 3, .binding = 0, .format = VF::Float3, .offset = offsetof(Vertex, tangent)},
                    {.location = 4, .binding = 0, .format = VF::Float3, .offset = offsetof(Vertex, color)},
            }};
        }

        static Shader::VertexInput GetVertexInput()
        {
            using VF = RHI::VertexFormat;

            std::vector bindings{GetBindingDescription()};

            std::vector<RHI::VertexAttribute> attrs{
                    {.location = 0, .binding = 0, .format = VF::Float3, .offset = offsetof(Vertex, position)},
                    {.location = 1, .binding = 0, .format = VF::Float3, .offset = offsetof(Vertex, normal)},
                    {.location = 2, .binding = 0, .format = VF::Float2, .offset = offsetof(Vertex, texCoord)},
                    {.location = 3, .binding = 0, .format = VF::Float3, .offset = offsetof(Vertex, tangent)},
            };

            return {std::move(bindings), std::move(attrs)};
        }
    };

    constexpr Vertex MakeVertex(const Vec3 &pos, const Vec3 &normal, const Vec2 &uv, const Vec3 &tangent)
    {
        Vertex v;
        v.position  = pos;
        v.normal    = normal;
        v.texCoord  = Vec3(uv.x, uv.y, 0.0f);
        v.tangent   = tangent;
        v.bitangent = cross(normal, tangent);
        v.color     = Vec3(1.0f);
        return v;
    }
} // namespace SF::Engine
