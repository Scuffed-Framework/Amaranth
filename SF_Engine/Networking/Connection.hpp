#pragma once

#include <Core/BitField.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <functional>
#include <span>
#include <unordered_map>
#include <variant>
#include "Core/StlExtensions.hpp"
#include "Message.hpp"

namespace SF::Engine::Networking
{
    class Peer;
    using port_t = uint16_t;

    struct IpV4Address
    {
        std::array<uint8_t, 4> Address{};
    };

    struct IpV6Address
    {
        std::array<uint8_t, 16> Address{};
    };

    struct SocketAddress
    {
        std::variant<IpV4Address, IpV6Address> Address;
        port_t Port{};
    };

    enum ConnectionState
    {
        Disconnected,
        Established,
        Listen,
        SyncSent
    };

    struct ConnectionInfo
    {
        SocketAddress Address{};
        ConnectionState State{};
    };

    enum class DisconnectReason : uint8_t
    {
        NeverConnected,
        ConnectionRejected,
        TransportError,
        TimedOut,
        Kicked,
        ServerStopped,
        Disconnected,
        PoorConnection
    };

    enum class RejectReason : uint8_t
    {
        NoConnection,
        AlreadyConnected,
        ServerFull,
        Rejected,
        Custom
    };

    class ConnectionMetrics
    {
    public:
        int UnreliableBytesIn{}, UnreliableBytesOut{};

        int UnreliableIn{}, UnreliableOut{};

        int NotifyBytesIn{}, NotifyBytesOut{};

        int NotifyIn{}, NotifyOut{};

        int NotifyDiscarded{}, NotifyLost{}, NotifyDelivered{};

        std::vector<float> RollingNotifyLost, RollingNotifyDelivered{};

        int ReliableBytesIn{}, ReliableBytesOut{}, ReliableIn{}, ReliableOut{}, ReliableDiscarded{}, ReliableUniques{};

        float RollingReliableSends{};
        int BytesIn    = UnreliableBytesIn + NotifyBytesIn + ReliableBytesIn,
            BytesOut   = UnreliableBytesOut + NotifyBytesOut + ReliableBytesOut;
        int MessagesIn = UnreliableIn + NotifyIn + ReliableIn, MessagesOut = UnreliableOut + NotifyOut + ReliableOut;

        float RollingNotifyLossRate = *RollingNotifyLost.data() / 64.0f;

        const unsigned long ULongLeftBit = 1ul << 63;
        unsigned long notifyLossTracker;
        int notifyBufferCount;

        ConnectionMetrics()
        {
            Reset();
            RollingNotifyDelivered = std::vector<float>(64, 0);
            RollingNotifyLost      = std::vector<float>(64, 0);
            notifyLossTracker      = 0;
            notifyBufferCount      = 0;
            RollingReliableSends   = 0;
        }

        void Reset()
        {
            UnreliableBytesIn  = 0;
            UnreliableBytesOut = 0;
            UnreliableIn       = 0;
            UnreliableOut      = 0;

            NotifyBytesIn   = 0;
            NotifyBytesOut  = 0;
            NotifyIn        = 0;
            NotifyOut       = 0;
            NotifyDiscarded = 0;
            NotifyLost      = 0;
            NotifyDelivered = 0;

            ReliableBytesIn   = 0;
            ReliableBytesOut  = 0;
            ReliableIn        = 0;
            ReliableOut       = 0;
            ReliableDiscarded = 0;
            ReliableUniques   = 0;
        }

        void ReceivedUnreliable(int byteCount)
        {
            UnreliableBytesIn += byteCount;
            UnreliableIn++;
        }

        void SentUnreliable(int byteCount)
        {
            UnreliableBytesOut += byteCount;
            UnreliableOut++;
        }

        void ReceivedNotify(int byteCount)
        {
            NotifyBytesIn += byteCount;
            NotifyIn++;
        }

        void SentNotify(int byteCount)
        {
            NotifyBytesOut += byteCount;
            NotifyOut++;
        }

        void DeliveredNotify()
        {
            NotifyDelivered++;

            if (notifyBufferCount < 64)
            {
                RollingNotifyDelivered.emplace_back(1);
                notifyBufferCount++;
            } else if ((notifyLossTracker & ULongLeftBit) == 0)
            {
                // The one being removed from the buffer was not delivered
                RollingNotifyDelivered.emplace_back(1);
                RollingNotifyLost.pop_back();
            }

            notifyLossTracker <<= 1;
            notifyLossTracker |= 1;
        }

        /// <summary>Updates the metrics associated with losing a notify message.</summary>
        void LostNotify()
        {
            NotifyLost++;

            if (notifyBufferCount < 64)
            {
                RollingNotifyLost.push_back(1);
                notifyBufferCount++;
            } else if ((notifyLossTracker & ULongLeftBit) != 0)
            {
                // The one being removed from the buffer was delivered
                RollingNotifyDelivered.pop_back();
                RollingNotifyLost.push_back(1);
            }

            notifyLossTracker <<= 1;
        }

        /// <summary>Updates the metrics associated with receiving a reliable message.</summary>
        /// <param name="byteCount">The number of bytes that were received.</param>
        void ReceivedReliable(int byteCount)
        {
            ReliableBytesIn += byteCount;
            ReliableIn++;
        }

        /// <summary>Updates the metrics associated with sending a reliable message.</summary>
        /// <param name="byteCount">The number of bytes that were sent.</param>
        void SentReliable(int byteCount)
        {
            ReliableBytesOut += byteCount;
            ReliableOut++;
        }
    };

    // Named ConnectionStatus (not ConnectionState) so it doesn't clash with SF::Engine::ConnectionState.
    enum class ConnectionStatus : uint8_t
    {
        NotConnected, // No connection established, or it has been closed
        Connecting,   // Still trying to establish a connection
        Pending,      // Server is still deciding whether to allow the connection
        Connected,    // Connection established
    };

    class Connection
    {
    public:
        Peer *peer = nullptr;

        // ---- Events (Action<T> -> std::function) -----------------------------------------------------------------
        std::function<void(uint16_t)> NotifyDelivered;   // notify message with given sequence ID delivered
        std::function<void(uint16_t)> NotifyLost;        // notify message with given sequence ID lost
        std::function<void(Message *)> NotifyReceived;   // notify message received
        std::function<void(uint16_t)> ReliableDelivered; // reliable message with given sequence ID delivered

        uint16_t Id = 0;

        // ---- Public settings -------------------------------------------------------------------------------------
        int TimeoutTime               = 0;    // ms without heartbeats before disconnect
        bool CanQualityDisconnect     = true; // when false, the Max* limits below never trigger a disconnect
        int MaxAvgSendAttempts        = 5;
        int AvgSendAttemptsResilience = 64;
        int MaxSendAttempts           = 15;
        float MaxNotifyLoss           = 0.05f; // 5%
        int NotifyLossResilience      = 64;

        ConnectionMetrics Metrics;

        Connection() : notify(*this), reliable(*this), state(ConnectionStatus::Connecting) {}
        virtual ~Connection() = default;

        Connection(const Connection &)            = delete;
        Connection &operator=(const Connection &) = delete;

        // ---- State queries ---------------------------------------------------------------------------------------
        [[nodiscard]] bool IsNotConnected() const { return state == ConnectionStatus::NotConnected; }
        [[nodiscard]] bool IsConnecting() const { return state == ConnectionStatus::Connecting; }
        [[nodiscard]] bool IsPending() const { return state == ConnectionStatus::Pending; }
        [[nodiscard]] bool IsConnected() const { return state == ConnectionStatus::Connected; }

        /// Round trip time in ms, -1 if not calculated yet.
        [[nodiscard]] int16_t RTT() const { return rtt; }
        /// Smoothed RTT in ms, -1 if not calculated yet. Slower to react but resistant to temporary spikes.
        [[nodiscard]] int16_t SmoothRTT() const { return smoothRtt; }

        [[nodiscard]] bool CanTimeout() const { return canTimeout; }
        void SetCanTimeout(bool value)
        {
            if (value)
                ResetTimeout();
            canTimeout = value;
        }

        [[nodiscard]] Peer *GetPeer() const { return peer; }
        [[nodiscard]] bool HasTimedOut() const;

        [[nodiscard]] bool HasConnectAttemptTimedOut() const;

        void Initialize(Peer *p, int timeoutTime)
        {
            peer        = p;
            TimeoutTime = timeoutTime;
        }

        void ResetTimeout();

        uint16_t Send(Message *message, const bool shouldRelease = true)
        {
            uint16_t sequenceId = 0;
            if (message->GetSendMode() == MessageSendMode::Notify)
            {
                sequenceId           = notify.InsertHeader(*message);
                const int byteAmount = message->BytesInUse();
                std::memcpy(Message::ByteBuffer().data(), message->Data(), byteAmount);
                SendRaw({Message::ByteBuffer().data(), static_cast<size_t>(byteAmount)});
                Metrics.SentNotify(byteAmount);
            } else if (message->GetSendMode() == MessageSendMode::Unreliable)
            {
                const int byteAmount = message->BytesInUse();
                std::memcpy(Message::ByteBuffer().data(), message->Data(), byteAmount);
                SendRaw({Message::ByteBuffer().data(), static_cast<size_t>(byteAmount)});
                Metrics.SentUnreliable(byteAmount);
            } else
            {
                sequenceId                    = reliable.NextSequenceId();
                PendingMessage pendingMessage = PendingMessage::Create(sequenceId, *message, this);
                pendingMessages.emplace(sequenceId, &pendingMessage);
                pendingMessage.TrySend();
                Metrics.ReliableUniques++;
            }

            if (shouldRelease)
                message->Release();

            return sequenceId;
        }

        virtual void SendRaw(std::span<const std::byte> data) = 0;

        void ProcessNotify(const std::byte *dataBuffer, int amount, Message *message)
        {
            const auto *buf = reinterpret_cast<const uint8_t *>(dataBuffer);
            notify.UpdateReceivedAcks(static_cast<uint16_t>(ReadBits(buf, Message::HeaderBits, 16)),
                                      static_cast<uint8_t>(ReadBits(buf, Message::HeaderBits + 16, 8)));

            Metrics.ReceivedNotify(amount);
            if (notify.ShouldHandle(static_cast<uint16_t>(ReadBits(buf, Message::HeaderBits + 24, 16))))
            {
                std::memcpy(reinterpret_cast<std::byte *>(message->Data()) + 1, dataBuffer + 1, amount - 1); // payload

                if (NotifyReceived)
                    NotifyReceived(message);
            } else
                Metrics.NotifyDiscarded++;

            message->Release();
        }

        bool ShouldHandle(uint16_t sequenceId) { return reliable.ShouldHandle(sequenceId); }

        void LocalDisconnect()
        {
            state = ConnectionStatus::NotConnected;

            for (auto &pending: pendingMessages | std::views::values)
                pending = nullptr;
            pendingMessages.clear();
        }

        void ClearMessage(uint16_t sequenceId)
        {
            auto it = pendingMessages.find(sequenceId);
            if (it == pendingMessages.end())
                return;

            it->second = nullptr;
            pendingMessages.erase(it);

            try
            {
                if (ReliableDelivered)
                    ReliableDelivered(sequenceId);
            } catch ([[maybe_unused]] const std::exception &ex)
            {
            }

            UpdateSendAttemptsViolations();
        }

        void SetPending()
        {
            if (IsConnecting())
            {
                state = ConnectionStatus::Pending;
                ResetTimeout();
            }
        }

        void HandleAck(Message *message)
        {
            const auto remoteLastReceivedSeqId = message->Get<uint16_t>();
            const auto remoteAcksBitField      = message->Get<uint16_t>();
            const auto ackedSeqId = message->Get<bool>() ? message->Get<uint16_t>() : remoteLastReceivedSeqId;

            ClearMessage(ackedSeqId);
            reliable.UpdateReceivedAcks(remoteLastReceivedSeqId, remoteAcksBitField);
        }

        // ---- Server side
        void SendWelcome()
        {
            Message *message = Message::Create(MessageHeaderType::Welcome);
            message->Add<uint16_t>(Id);
            Send(message);
        }

        /// Returns whether the connection is now connected.
        bool HandleWelcomeResponse(Message *message)
        {
            if (!IsPending())
                return false;

            if (const auto id = message->Get<uint16_t>(); Id != id)
                Log::Error("Client has assumed ID {} instead of {}!", std::to_string(id), std::to_string(Id));

            state = ConnectionStatus::Connected;
            ResetTimeout();
            return true;
        }

        void HandleHeartbeat(Message *message)
        {
            if (!IsConnected())
                return; // a client that isn't fully connected shouldn't be sending heartbeats

            RespondHeartbeat(message->Get<uint8_t>());
            SetRTT(message->Get<int16_t>());
            ResetTimeout();
        }

        // ---- Client side
        void HandleWelcome(Message *message)
        {
            Id    = message->Get<uint16_t>();
            state = ConnectionStatus::Connected;
            ResetTimeout();
            RespondWelcome();
        }

        void SendHeartbeat();

        void HandleHeartbeatResponse(Message *message);

    protected:
        // ---- Overridable notify events
        virtual void OnNotifyDelivered(uint16_t sequenceId)
        {
            Metrics.DeliveredNotify();

            try
            {
                if (NotifyDelivered)
                    NotifyDelivered(sequenceId);
            } catch ([[maybe_unused]] const std::exception &ex)
            {
            }

            UpdateLossViolations();
        }

        /// Updates metrics. For uncertain messages use OnNotifyAssumedLost instead.
        virtual void OnNotifyLost(uint16_t sequenceId)
        {
            Metrics.LostNotify();

            try
            {
                if (NotifyLost)
                    NotifyLost(sequenceId);
            } catch ([[maybe_unused]] const std::exception &ex)
            {
            }

            UpdateLossViolations();
        }

        /// Acks only cover recent sequence IDs; anything older is uncertain. Reports lost WITHOUT touching metrics.
        virtual void OnNotifyAssumedLost(uint16_t sequenceId)
        {
            try
            {
                if (NotifyLost)
                    NotifyLost(sequenceId);
            } catch ([[maybe_unused]] const std::exception &ex)
            {
            }
        }

    private:
        // ---- Message sequencing ----------------------------------------------------------------------------------
        class Sequencer
        {
        public:
            virtual ~Sequencer() = default;

            uint16_t NextSequenceId() { return nextSequenceId++; }

            virtual bool ShouldHandle(uint16_t sequenceId)                                                   = 0;
            virtual void UpdateReceivedAcks(uint16_t remoteLastReceivedSeqId, uint16_t remoteReceivedSeqIds) = 0;

        protected:
            explicit Sequencer(Connection &c) : connection(c) {}

            Connection &connection;
            uint16_t lastReceivedSeqId = 0; // latest message we want to acknowledge
            Bitfield receivedSeqIds;        // messages we have (or haven't) received
            uint16_t lastAckedSeqId = 0;    // latest message we've received an ack for
            Bitfield ackedSeqIds{false};    // messages we sent that have (or haven't) been acked

        private:
            uint16_t nextSequenceId = 1;
        };

        class NotifySequencer final : public Sequencer
        {
        public:
            explicit NotifySequencer(Connection &c) : Sequencer(c) {}

            uint16_t InsertHeader(Message &message)
            {
                const uint16_t sequenceId = NextSequenceId();
                const uint64_t notifyBits =
                        static_cast<uint64_t>(lastReceivedSeqId) |
                        (static_cast<uint64_t>(receivedSeqIds.First8) << (2 * Message::BitsPerByte)) |
                        (static_cast<uint64_t>(sequenceId) << (3 * Message::BitsPerByte));
                message.SetBits(notifyBits, 5 * Message::BitsPerByte, Message::HeaderBits);
                return sequenceId;
            }

            /// Duplicate and out of order messages are filtered out.
            bool ShouldHandle(uint16_t sequenceId) override
            {
                const int sequenceGap = GetSequenceGap(sequenceId, lastReceivedSeqId);

                if (sequenceGap > 0)
                {
                    // newer than the previous one
                    receivedSeqIds.ShiftBy(sequenceGap);
                    lastReceivedSeqId = sequenceId;

                    if (receivedSeqIds.IsSet(sequenceGap))
                        return false;

                    receivedSeqIds.Set(sequenceGap);
                    return true;
                }
                return false; // older or same: out of order or duplicate
            }

            void UpdateReceivedAcks(const uint16_t remoteLastReceivedSeqId,
                                    const uint16_t remoteReceivedSeqIds) override
            {
                int sequenceGap = GetSequenceGap(remoteLastReceivedSeqId, lastAckedSeqId);

                if (sequenceGap > 0)
                {
                    if (sequenceGap > 1)
                    {
                        // Messages in the gap. 9 because a gap of 1 means consecutive IDs and the notify bitfield is 8
                        // bits.
                        while (sequenceGap > 9)
                        {
                            lastAckedSeqId++;
                            sequenceGap--;
                            // Nothing is known about messages this far back; assume lost without affecting metrics
                            connection.OnNotifyAssumedLost(lastAckedSeqId);
                        }

                        const int bitCount = sequenceGap - 1;
                        int bit            = 1 << bitCount;
                        for (int i = 0; i < bitCount; i++)
                        {
                            lastAckedSeqId++;
                            bit >>= 1;
                            if ((remoteReceivedSeqIds & bit) == 0)
                                connection.OnNotifyLost(lastAckedSeqId);
                            else
                                connection.OnNotifyDelivered(lastAckedSeqId);
                        }
                    }

                    lastAckedSeqId = remoteLastReceivedSeqId;
                    connection.OnNotifyDelivered(lastAckedSeqId);
                }
            }
        };

        class ReliableSequencer final : public Sequencer
        {
        public:
            explicit ReliableSequencer(Connection &c) : Sequencer(c) {}

            /// Duplicates are filtered out, out of order messages are handled.
            bool ShouldHandle(uint16_t sequenceId) override;

            void UpdateReceivedAcks(uint16_t remoteLastReceivedSeqId, uint16_t remoteReceivedSeqIds) override
            {
                const int sequenceGap = GetSequenceGap(remoteLastReceivedSeqId, lastAckedSeqId);

                if (sequenceGap > 0)
                {
                    int overflow = 0;
                    if (!ackedSeqIds.HasCapacityFor(sequenceGap, overflow))
                    {
                        for (int i = 0; i < overflow; i++)
                        {
                            // Resend unacked messages about to be pushed out of the bitfield
                            int checkedPosition = 0;
                            if (!ackedSeqIds.CheckAndTrimLast(checkedPosition))
                                connection.ResendMessage(static_cast<uint16_t>(lastAckedSeqId - checkedPosition));
                            else
                                connection.ClearMessage(static_cast<uint16_t>(lastAckedSeqId - checkedPosition));
                        }
                    }

                    ackedSeqIds.ShiftBy(sequenceGap);
                    lastAckedSeqId = remoteLastReceivedSeqId;

                    for (int i = 0; i < 16; i++)
                    {
                        // Clear newly acknowledged messages
                        if (!ackedSeqIds.IsSet(i + 1) && (remoteReceivedSeqIds & (1 << i)) != 0)
                            connection.ClearMessage(static_cast<uint16_t>(lastAckedSeqId - (i + 1)));
                    }

                    ackedSeqIds.Combine(remoteReceivedSeqIds);
                    ackedSeqIds.Set(sequenceGap); // make sure the bit for the previous acked ID is set
                    connection.ClearMessage(remoteLastReceivedSeqId);
                } else if (sequenceGap < 0)
                {
                    ackedSeqIds.Set(-sequenceGap); // out of order ack
                } else
                {
                    ackedSeqIds.Combine(remoteReceivedSeqIds); // duplicate ack
                }
            }
        };

        // ---- Private helpers -------------------------------------------------------------------------------------
        /// Reads up to 16 bits (little-endian, LSB-first) from a raw packet buffer.
        static uint32_t ReadBits(const uint8_t *buf, int bitPos, int count)
        {
            const int byteIndex = bitPos / 8;
            const int offset    = bitPos % 8;
            const int needed    = (offset + count + 7) / 8;

            uint32_t v = 0;
            for (int i = 0; i < needed; i++)
                v |= static_cast<uint32_t>(buf[byteIndex + i]) << (8 * i);

            return (v >> offset) & ((1u << count) - 1);
        }

        void SetRTT(int16_t value)
        {
            smoothRtt = rtt == -1 ? value
                                  : static_cast<int16_t>(std::max(1.0f, static_cast<float>(smoothRtt) * 0.7f +
                                                                                static_cast<float>(value) * 0.3f));
            rtt       = value;
        }

        void ResendMessage(const uint16_t sequenceId)
        {
            if (auto it = pendingMessages.find(sequenceId); it != pendingMessages.end())
                it->second->RetrySend();
        }

        void UpdateSendAttemptsViolations();

        void UpdateLossViolations();

        void SendAck(uint16_t forSeqId, uint16_t lastReceivedSeqId, const Bitfield &receivedSeqIds)
        {
            Message *message = Message::Create(MessageHeaderType::Ack);
            message->Add<uint16_t>(lastReceivedSeqId);
            message->Add<uint16_t>(receivedSeqIds.First16);

            if (forSeqId == lastReceivedSeqId)
                message->Add<bool>(false);
            else
            {
                message->Add<bool>(true);
                message->Add<uint16_t>(forSeqId);
            }

            Send(message);
        }

        void RespondHeartbeat(uint8_t pingId)
        {
            Message *message = Message::Create(MessageHeaderType::Heartbeat);
            message->Add<uint8_t>(pingId);
            Send(message);
        }

        void RespondWelcome()
        {
            Message *message = Message::Create(MessageHeaderType::Welcome);
            message->Add<uint16_t>(Id);
            Send(message);
        }

        // ---- Data

        NotifySequencer notify;
        ReliableSequencer reliable;
        std::unordered_map<uint16_t, PendingMessage *>
                pendingMessages; // reliable messages awaiting ack, by sequence ID

        ConnectionStatus state;
        int16_t rtt       = -1;
        int16_t smoothRtt = -1;
        bool canTimeout   = true;

        int sendAttemptsViolations = 0;
        int lossRateViolations     = 0;

        uint8_t lastPingId            = 0;
        uint8_t pendingPingId         = 0;
        TimePoint pendingPingSendTime = {};
        TimePoint lastHeartbeat       = {};

        friend class Peer; // Peer/Server/Client need to set Id and call the  helpers
    };
} // namespace SF::Engine::Networking
