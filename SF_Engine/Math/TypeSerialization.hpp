#pragma once
#include <EntityComponentSystem/Entity.hpp>
#include <LowLevel/XML/XMLModule.hpp>

namespace SF::Engine
{
    template<glm::length_t L, typename T>
    inline void SerializeVec(XMLNode &node, const std::string &name, const glm::vec<L, T> &v)
    {
        XMLNode child = node.AddChild(name);
        child.SetAttribute("x", v.x);
        child.SetAttribute("y", v.y);

        if constexpr (L >= 3)
            child.SetAttribute("z", v.z);

        if constexpr (L == 4)
            child.SetAttribute("w", v.w);
    }

    template<int L, typename T>
    inline void DeserializeVec(const XMLNode &node, const std::string &name, glm::vec<L, T> &out,
                               const std::type_identity_t<glm::vec<L, T>> &defaultVal = {})
    {
        out = defaultVal;

        XMLNode child = node.GetChild(name);
        if (!child.IsValid())
            return;

        child.GetAttribute("x", out.x);
        child.GetAttribute("y", out.y);

        if constexpr (L >= 3)
            child.GetAttribute("z", out.z);

        if constexpr (L == 4)
            child.GetAttribute("w", out.w);
    }

    template<glm::length_t C, glm::length_t R, typename T, glm::qualifier Q>
    inline void SerializeMat(XMLNode &node, const std::string &name, const glm::mat<C, R, T, Q> &m)
    {
        XMLNode child = node.AddChild(name);
        for (glm::length_t c = 0; c < C; ++c)
        {
            SerializeVec(child, "column" + std::to_string(c), m[c]);
        }
    }

    template<glm::length_t C, glm::length_t R, typename T, glm::qualifier Q>
    inline void DeserializeMat(const XMLNode &node, const std::string &name, glm::mat<C, R, T, Q> &out,
                               const std::type_identity_t<glm::mat<C, R, T, Q>> &defaultVal = glm::mat<C, R, T, Q>(1))
    {
        out = defaultVal;

        XMLNode child = node.GetChild(name);
        if (!child.IsValid())
            return;

        for (glm::length_t c = 0; c < C; ++c)
        {
            DeserializeVec(child, "column" + std::to_string(c), out[c], defaultVal[c]);
        }
    }

    template<typename T>
    inline void SerializeQuaternion(XMLNode &node, const std::string &name, const glm::qua<T> &v)
    {
        XMLNode child = node.AddChild(name);
        if (!child.IsValid())
            return;

        child.SetAttribute("x", v.x);
        child.SetAttribute("y", v.y);
        child.SetAttribute("z", v.z);
        child.SetAttribute("w", v.w);
    }

    template<typename T>
    inline void DeserializeQuaternion(const XMLNode &node, const std::string &name, glm::qua<T> &out,
                                      const std::type_identity_t<glm::qua<T>> &defaultVal = glm::qua<T>(1))
    {
        out = defaultVal;

        XMLNode child = node.GetChild(name);
        if (!child.IsValid())
            return;

        child.GetAttribute("x", out.x);
        child.GetAttribute("y", out.y);
        child.GetAttribute("z", out.z);
        child.GetAttribute("w", out.w);

        out = glm::normalize(out);
    }
} // namespace SF::Engine
