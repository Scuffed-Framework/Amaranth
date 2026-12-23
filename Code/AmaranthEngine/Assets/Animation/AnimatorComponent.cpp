#include "AnimatorComponent.hpp"

namespace Amaranth
{
    void AnimatorComponent::Reset()
    {
        Registrar<AnimatorComponent>::Reset();
        playing = false;
    }
} // namespace Amaranth
