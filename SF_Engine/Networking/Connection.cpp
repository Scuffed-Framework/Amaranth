#include "Connection.hpp"
#include "Peer.hpp"

namespace SF::Engine::Networking
{
    bool Connection::HasConnectAttemptTimedOut() const
    {
        return canTimeout && peer->currentTime - lastHeartbeat > DurationAsMilliseconds(peer->connectionTimeoutTimeMs);
    }

    bool Connection::HasTimedOut() const
    {
        return canTimeout && peer->currentTime - lastHeartbeat > DurationAsMilliseconds(TimeoutTime);
    }

    void Connection::ResetTimeout() { lastHeartbeat = peer->currentTime; }

    void Connection::SendHeartbeat()
    {
        pendingPingId       = lastPingId++;
        pendingPingSendTime = peer->currentTime;

        Message *message = Message::Create(MessageHeaderType::Heartbeat);
        message->Add<uint8_t>(pendingPingId);
        message->Add<int16_t>(rtt);
        Send(message);
    }

    void Connection::HandleHeartbeatResponse(Message *message)
    {
        const auto pingId = message->Get<uint8_t>();

        if (pendingPingId == pingId)
            SetRTT(static_cast<int16_t>(std::max<int64_t>(
                    1, TimePoint(peer->currentTime - pendingPingSendTime).time_since_epoch().count())));

        ResetTimeout();
    }
    bool Connection::ReliableSequencer::ShouldHandle(uint16_t sequenceId)
    {
        int sequenceGap = GetSequenceGap(sequenceId, lastReceivedSeqId);

        if (sequenceGap == 0)
        {
            return false;
        }

        if (sequenceGap > 64)
            Log::Warning("The gap between received sequence IDs was very large ({})!", std::to_string(sequenceGap));

        if (sequenceGap > 0)
        {
            // Once bits have been discarded, never-received messages can no longer be told apart from
            // duplicates, so reliable delivery can't be guaranteed anymore. This disconnect isn't optional.
            if (receivedSeqIds.ShiftBy(sequenceGap))
            {
                Log::Info("Sequence IDs received from connection {} are too far apart to guarantee "
                          "reliable delivery! Disconnecting...",
                          std::to_string(connection.Id));
                connection.peer->Disconnect(&connection, DisconnectReason::PoorConnection);
            }

            lastReceivedSeqId = sequenceId;
        } else
            sequenceGap = -sequenceGap; // older: out of order

        bool doHandle = !receivedSeqIds.IsSet(sequenceGap);
        receivedSeqIds.Set(sequenceGap);

        connection.SendAck(sequenceId, lastReceivedSeqId, receivedSeqIds);
        return doHandle;
    }

    void Connection::UpdateSendAttemptsViolations()
    {
        if (Metrics.RollingReliableSends > static_cast<float>(MaxAvgSendAttempts))
        {
            sendAttemptsViolations++;
            if (sendAttemptsViolations >= AvgSendAttemptsResilience)
                peer->Disconnect(this, DisconnectReason::PoorConnection);
        } else
            sendAttemptsViolations = 0;
    }

    void Connection::UpdateLossViolations()
    {
        if (Metrics.RollingNotifyLossRate > MaxNotifyLoss)
        {
            lossRateViolations++;
            if (lossRateViolations >= NotifyLossResilience)
                peer->Disconnect(this, DisconnectReason::PoorConnection);
        } else
            lossRateViolations = 0;
    }
} // namespace SF::Engine::Networking
