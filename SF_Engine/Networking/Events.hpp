#pragma once
#include "Communication/Events/EventDispatcher.hpp"
#include "Message.hpp"

namespace SF::Engine::Networking
{
    class ResendEvent : public Event
    {
        class PendingMessage *message;
        TimePoint initiatedAtTime;

    public:
        ResendEvent(PendingMessage *message, const TimePoint initiatedAtTime) :
            message(message), initiatedAtTime(initiatedAtTime)
        {
        }

        void Invoke() override
        {
            if (initiatedAtTime ==
                message->LastSendTime) // If this isn't the case then the message has been resent already
                message->RetrySend();
        }
    };
} // namespace SF::Engine::Networking
