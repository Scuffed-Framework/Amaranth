#include "Events.hpp" // includes Message

#include "Peer.hpp"

namespace SF::Engine::Networking
{
    void Message::ExpandPool()
    {
        const size_t ideal = static_cast<size_t>(Peer::activeCount) * InstancesPerPeer;
        pool.reserve(std::max(pool.capacity(), ideal * 2)); // x2 for buffer room
        while (pool.size() < ideal)
            pool.push_back(std::unique_ptr<Message>());
    };

    void Message::TrimPool()
    {
        if (Peer::activeCount == 0)
        {
            pool.clear();
            pool.shrink_to_fit();
            pool.reserve(static_cast<size_t>(InstancesPerPeer) * 2);
        } else
        {
            if (const size_t ideal = static_cast<size_t>(Peer::activeCount) * InstancesPerPeer; pool.size() > ideal)
            {
                pool.resize(ideal);
                pool.shrink_to_fit();
                pool.reserve(ideal * 2);
            }
        }
    }

    void Message::SetMaxPayloadSize(const int value)
    {
        if (Peer::activeCount > 0)
            throw std::runtime_error("Changing the MaxPayloadSize is not allowed while a Server or Client is running!");
        if (value < 0)
            throw std::out_of_range("MaxPayloadSize cannot be negative!");

        UpdateSizes(value);
        TrimPool(); // When no peers are active this clears the pool
        PendingMessage::ClearPool();
    }

    void PendingMessage::RetrySend()
    {
        if (!wasCleared)
        {
            TimePoint time = connection->GetPeer()->currentTime;
            if (LastSendTime + DurationAsMilliseconds(connection->SmoothRTT() < 0 ? 25 : connection->SmoothRTT() / 2) <=
                time) // Avoid triggering a resend if the latest resend was less than half an RTT ago
                TrySend();
            else
            {
                std::unique_ptr<Event> delayedEvent = std::make_unique<ResendEvent>(this, time);
                connection->peer->ExecuteLater(std::move(delayedEvent));
            }
        }
    }

    void PendingMessage::TrySend()
    {
        if (sendAttempts >= connection->MaxSendAttempts && connection->CanQualityDisconnect)
        {
            Log::Info("Could not guarantee delivery of a Message! Disconnecting...");
            connection->peer->Disconnect(connection, DisconnectReason::PoorConnection);
            return;
        }

        connection->SendRaw(std::as_bytes(std::span{data}));
        connection->Metrics.SentReliable(size);

        LastSendTime = connection->peer->currentTime;
        sendAttempts++;

        std::unique_ptr<Event> delayedEvent = std::make_unique<ResendEvent>(this, connection->peer->currentTime);
        connection->peer->ExecuteLater(std::move(delayedEvent));
    }
} // namespace SF::Engine::Networking
