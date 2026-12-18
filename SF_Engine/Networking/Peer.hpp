#pragma once
#include <Math/Time.hpp>
#include <queue>

#include "Communication/Events/EventDispatcher.hpp"
#include "Connection.hpp"
#include "Events.hpp"
#include "Message.hpp"

namespace SF::Engine::Networking
{
    struct MessageToHandle
    {
        Message &message;
        MessageHeaderType header;
        Connection &fromConnection;

        MessageToHandle(Message &message, const MessageHeaderType header, Connection &fromConnection) :
            message(message), header(header), fromConnection(fromConnection)
        {
        }
    };

    class Peer
    {
        std::queue<MessageToHandle> messagesToHandle{};
        std::priority_queue<std::unique_ptr<Event>, std::vector<std::unique_ptr<Event>>, EventCompare> eventQueue;

    public:
        virtual ~Peer() = default;

        int timeoutTime;
        int heartbeatIntervalMs     = 1000;
        int connectionTimeoutTimeMs = 1000;

        static int activeCount;

        TimePoint currentTime;
        Stopwatch timer;

        Peer() = default;

    protected:
        void StartTime()
        {
            currentTime = {};
            timer.Restart();
        }

        virtual void Heartbeat() = 0;

    public:
        virtual void Update()
        {
            currentTime = std::chrono::steady_clock::now();

            while (!eventQueue.empty())
            {
                const std::unique_ptr<Event> event = std::move(const_cast<std::unique_ptr<Event> &>(eventQueue.top()));
                eventQueue.pop();
                event->Invoke();
            }
        }

        virtual void Disconnect(Connection *connection, DisconnectReason reason) = 0;

        void ExecuteLater(std::unique_ptr<Event> delayedEvent) { eventQueue.push(std::move(delayedEvent)); }

    protected:
        static void IncreaseActiveCount()
        {
            activeCount++;
            Message::ExpandPool();
        }

        static void DecreaseActiveCount()
        {
            activeCount--;
            if (activeCount < 0)
                activeCount = 0;

            Message::TrimPool();
        }
    };
} // namespace SF::Engine::Networking
