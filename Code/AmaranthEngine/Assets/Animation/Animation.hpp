#pragma once
#include <Math/Time.hpp>
#include <string>
#include "Keyframe.hpp"
#include "Skeleton/AnimSkeleton.hpp"

namespace Amaranth
{
    class Animation : public DragAndDropObjectTag
    {
        DurationAsMilliseconds length;
        std::vector<Keyframe> keyframes;
        Entity *actingObject = nullptr;
        UUID uuid;
        std::string name;

    public:
        Animation(const DurationAsMilliseconds &length, std::vector<Keyframe> keyframes) :
            length(length), keyframes(std::move(keyframes))
        {
        }

        [[nodiscard]] const DurationAsMilliseconds &GetLength() const { return length; }
        [[nodiscard]] const std::vector<Keyframe> &GetKeyframes() const { return keyframes; }

        void SetActiveObject(Entity &entity) { actingObject = &entity; }
        [[nodiscard]] const Entity &GetActingObject() const { return *actingObject; }

        [[nodiscard]] UUID GetUUID() const { return uuid; }

        void SetName(std::string value) { name = std::move(value); }
        [[nodiscard]] const std::string &GetName() const { return name; }
    };
} // namespace Amaranth
