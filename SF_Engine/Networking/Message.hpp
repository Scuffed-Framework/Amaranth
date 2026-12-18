#pragma once
#include <algorithm>
#include <bit>
#include <concepts>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "Engine/Log/Log.hpp"

namespace SF::Engine::Networking
{
    // Assumed to exist elsewhere in your port:
    //   struct Peer           { static int ActiveCount(); };
    //   struct PendingMessage { static void ClearPool(); };
    //   void Log::Error(const std::string&);   // replaces RiptideLogger.Log(LogType.Error, ...)

    enum class MessageHeaderType : uint8_t
    {
        Unreliable,
        Ack,
        Connect,
        Reject,
        Heartbeat,
        Disconnect,
        Notify,
        Reliable,
        Welcome,
        ClientConnected,
        ClientDisconnected,
    };

    class IPeer
    {
    public:
        std::function<void()> DataReceived;
        std::function<void()> Disconnected;
    };

    enum class MessageSendMode : uint8_t
    {
        Notify     = static_cast<uint8_t>(MessageHeaderType::Notify),
        Unreliable = static_cast<uint8_t>(MessageHeaderType::Unreliable),
        Reliable   = static_cast<uint8_t>(MessageHeaderType::Reliable),
    };

    class Message;

    template<typename T>
    concept MessageSerializable = requires(T t, Message &m) {
        t.Serialize(m);
        t.Deserialize(m);
    };

    class InsufficientCapacityException : public std::runtime_error
    {
    public:
        InsufficientCapacityException(int unwritten, std::string_view what, int bitsNeeded) :
            std::runtime_error("Message only has " + std::to_string(unwritten) +
                               " writable bits, which is not enough for " + std::string(what) + " (" +
                               std::to_string(bitsNeeded) + " bits)!")
        {
        }
    };

    class Message
    {
    public:
        // ---- Constants -------------------------------------------------------------------------------------------
        static constexpr int BitsPerByte       = 8;
        static constexpr int BitsPerSegment    = 64;
        static constexpr int HeaderBits        = 4;
        static constexpr uint8_t HeaderBitmask = (1 << HeaderBits) - 1;

        static constexpr int UnreliableHeaderBits = HeaderBits;
        static constexpr int ReliableHeaderBits   = HeaderBits + 2 * BitsPerByte; // 4 header + 16 sequence id
        static constexpr int NotifyHeaderBits     = HeaderBits + 5 * BitsPerByte; // 4 header + 24 ack + 16 sequence id
        static constexpr int MaxHeaderSize        = NotifyHeaderBits;

        static constexpr int MinUnreliableBytes = (UnreliableHeaderBits + 7) / BitsPerByte;
        static constexpr int MinReliableBytes   = (ReliableHeaderBits + 7) / BitsPerByte;
        static constexpr int MinNotifyBytes     = (NotifyHeaderBits + 7) / BitsPerByte;

        static constexpr int DefaultMaxPayloadSize = 1225;
        static inline uint8_t InstancesPerPeer     = 4;

        // ---- Static size info ------------------------------------------------------------------------------------
        static int MaxSize() { return maxSize; }
        static int MaxPayloadSize() { return maxSize - (MaxHeaderSize + 7) / BitsPerByte; }

        static void SetMaxPayloadSize(int value);

        // ---- Creation --------------------------------------------------------------------------------------------
        /// Completely empty message, no header.
        static Message *Create()
        {
            Message *m = RetrieveFromPool();
            m->readBit = m->writeBit = 0;
            return m;
        }
        /// Doesn't add a message ID (mainly for Notify).
        static Message *Create(MessageSendMode sendMode)
        {
            return RetrieveFromPool()->Init(static_cast<MessageHeaderType>(sendMode));
        }
        static Message *Create(MessageSendMode sendMode, uint16_t id)
        {
            Message *m = RetrieveFromPool()->Init(static_cast<MessageHeaderType>(sendMode));
            m->AddVar(id);
            return m;
        }
        template<typename E>
            requires std::is_enum_v<E>
        static Message *Create(MessageSendMode sendMode, E id)
        {
            return Create(sendMode, static_cast<uint16_t>(id));
        }
        static Message *Create(MessageHeaderType header) { return RetrieveFromPool()->Init(header); }

        // ---- Pooling
        static void ExpandPool();

        static void TrimPool();

        /// Returns this message to the pool. The message must not be used afterward.
        void Release()
        {
            if (std::ranges::any_of(pool, [this](const auto &p) { return p.get() == this; }))
                return; // double release, ignore

            if (pool.size() < pool.capacity())
                pool.push_back(std::unique_ptr<Message>(this));
            else
                delete this; // pool is full: the C# GC would collect it, we free it
        }

        // ---- State -----------------------------------------------------------------------------------------------
        [[nodiscard]] MessageSendMode GetSendMode() const { return sendMode; }
        [[nodiscard]] int ReadBits() const { return readBit; }
        [[nodiscard]] int UnreadBits() const { return writeBit - readBit; }
        [[nodiscard]] int WrittenBits() const { return writeBit; }
        [[nodiscard]] int UnwrittenBits() const { return maxBitCount - writeBit; }
        [[nodiscard]] uint8_t BytesInUse() const { return (writeBit + 7) / BitsPerByte; }

        [[nodiscard]] uint64_t *Data() { return data.data(); }
        [[nodiscard]] const uint64_t *Data() const { return data.data(); }
        static std::vector<std::byte> &ByteBuffer() { return byteBuffer; }

        /// Initializes for receiving. The raw bytes must be copied into Data() by the caller.
        Message *Init(uint8_t firstByte, int contentLength, MessageHeaderType &header)
        {
            data[contentLength / sizeof(uint64_t)] = 0;
            data[0]                                = firstByte;
            header                                 = static_cast<MessageHeaderType>(firstByte & HeaderBitmask);
            SetHeader(header);
            writeBit = contentLength * BitsPerByte;
            return this;
        }

        // ---- Message ---------------------------------------------------------------------------------------------
        /// Adds the other message's unread bits. Does not move its read position.
        Message &AddMessage(const Message &other) { return AddMessage(other, other.UnreadBits(), other.readBit); }

        Message &AddMessage(const Message &other, int amount, int startBit)
        {
            if (UnwrittenBits() < amount)
                throw InsufficientCapacityException(UnwrittenBits(), "Message", amount);

            // Copy in <=64 bit chunks; the raw bit helpers handle any alignment.
            for (int copied = 0; copied < amount; copied += BitsPerSegment)
            {
                const int n = std::min(BitsPerSegment, amount - copied);
                SetRaw(GetRaw(n, other.data.data(), startBit + copied), n, data.data(), writeBit + copied);
            }
            writeBit += amount;
            return *this;
        }

        // ---- Raw bits --------------------------------------------------------------------------------------------
        Message &ReserveBits(int amount)
        {
            if (UnwrittenBits() < amount)
                throw InsufficientCapacityException(UnwrittenBits(), "reserved bits", amount);
            writeBit += amount;
            return *this;
        }

        Message &SkipBits(int amount)
        {
            if (UnreadBits() < amount)
                Log::Error("Message only contains {} unread bits, which is not enough to skip {}!",
                           std::to_string(UnreadBits()), std::to_string(amount));
            readBit += amount;
            return *this;
        }

        /// Overwrites bits anywhere in the message without moving the write position.
        Message &SetBits(uint64_t bitfield, int amount, int startBit)
        {
            if (amount > 64)
                throw std::out_of_range("Cannot set more than 64 bits at a time!");
            SetRaw(bitfield, amount, data.data(), startBit);
            return *this;
        }

        template<std::unsigned_integral T>
        Message &PeekBits(int amount, int startBit, T &bitfield) const
        {
            if (amount > static_cast<int>(sizeof(T)) * BitsPerByte)
                throw std::out_of_range("PeekBits: amount exceeds the size of the target type!");
            bitfield = static_cast<T>(GetRaw(amount, data.data(), startBit));
            return const_cast<Message &>(*this);
        }

        template<std::unsigned_integral T>
        Message &AddBits(T bitfield, int amount)
        {
            if (amount > static_cast<int>(sizeof(T)) * BitsPerByte)
                throw std::out_of_range("AddBits: amount exceeds the size of the source type!");
            if (UnwrittenBits() < amount)
                throw InsufficientCapacityException(UnwrittenBits(), "bitfield", amount);

            SetRaw(bitfield, amount, data.data(), writeBit); // SetRaw masks off excess bits
            writeBit += amount;
            return *this;
        }

        template<std::unsigned_integral T>
        Message &GetBits(int amount, T &bitfield)
        {
            PeekBits(amount, readBit, bitfield);
            readBit += amount;
            return *this;
        }

        // ---- Varint (replaces AddVarLong / AddVarULong / GetVarLong / GetVarULong) -------------------------------
        /// Adds any integer using 7 bits of payload per byte. Signed types are zigzag encoded.
        template<std::integral T>
        Message &AddVar(T value)
        {
            uint64_t v;
            if constexpr (std::is_signed_v<T>)
            {
                const int64_t s = static_cast<int64_t>(value);
                v               = (static_cast<uint64_t>(s) << 1) ^ static_cast<uint64_t>(s >> 63); // zig-zag
            } else
                v = static_cast<uint64_t>(value);

            do
            {
                uint8_t byteValue = static_cast<uint8_t>(v & 0x7F);
                v >>= 7;
                if (v != 0)
                    byteValue |= 0x80; // more to come
                Add<uint8_t>(byteValue);
            } while (v != 0);
            return *this;
        }

        template<std::integral T>
        T GetVar()
        {
            uint64_t value = 0;
            int shift      = 0;
            uint8_t byteValue;
            do
            {
                byteValue = Get<uint8_t>();
                if (shift < 64)
                    value |= static_cast<uint64_t>(byteValue & 0x7F) << shift;
                else
                {
                    Log::Error("Varint is too long to fit in 64 bits!");
                    break;
                }
                shift += 7;
            } while (byteValue & 0x80);

            if constexpr (std::is_signed_v<T>)
                return static_cast<T>(static_cast<int64_t>(value >> 1) ^
                                      -static_cast<int64_t>(value & 1)); // zig-zag decode
            else
                return static_cast<T>(value);
        }

        // ---- Generic single values (replaces AddByte/AddShort/AddInt/.../GetDouble etc.) -------------------------
        template<typename T>
        Message &Add(const T &value)
        {
            if constexpr (std::is_same_v<T, bool>)
            {
                RequireWritable(1, "bool");
                SetRaw(value ? 1 : 0, 1, data.data(), writeBit++);
            } else if constexpr (std::is_enum_v<T>)
            {
                Add(static_cast<std::underlying_type_t<T>>(value));
            } else if constexpr (std::is_integral_v<T>)
            {
                constexpr int bits = sizeof(T) * BitsPerByte;
                RequireWritable(bits, "integer");
                SetRaw(static_cast<uint64_t>(static_cast<std::make_unsigned_t<T>>(value)), bits, data.data(), writeBit);
                writeBit += bits;
            } else if constexpr (std::is_same_v<T, float>)
            {
                Add(std::bit_cast<uint32_t>(value));
            } else if constexpr (std::is_same_v<T, double>)
            {
                Add(std::bit_cast<uint64_t>(value));
            } else if constexpr (std::is_convertible_v<const T &, std::string_view>)
            {
                const std::string_view sv = value;
                AddBytes(std::as_bytes(std::span(sv.data(), sv.size()))); // length-prefixed UTF-8 bytes
            } else if constexpr (MessageSerializable<T>)
            {
                const_cast<T &>(value).Serialize(*this);
            } else
                static_assert(sizeof(T) == 0, "Message::Add: unsupported type");
            return *this;
        }

        template<typename T>
        T Get()
        {
            if constexpr (std::is_same_v<T, bool>)
            {
                if (UnreadBits() < 1)
                    return NotEnoughBits("bool", false);
                return GetRaw(1, data.data(), readBit++) != 0;
            } else if constexpr (std::is_enum_v<T>)
            {
                return static_cast<T>(Get<std::underlying_type_t<T>>());
            } else if constexpr (std::is_integral_v<T>)
            {
                constexpr int bits = sizeof(T) * BitsPerByte;
                if (UnreadBits() < bits)
                    return NotEnoughBits("integer", T{});
                const T v = static_cast<T>(static_cast<std::make_unsigned_t<T>>(GetRaw(bits, data.data(), readBit)));
                readBit += bits;
                return v;
            } else if constexpr (std::is_same_v<T, float>)
            {
                return std::bit_cast<float>(Get<uint32_t>());
            } else if constexpr (std::is_same_v<T, double>)
            {
                return std::bit_cast<double>(Get<uint64_t>());
            } else if constexpr (std::is_same_v<T, std::string>)
            {
                size_t length = GetVar<uint64_t>(); // length in bytes, NOT characters
                if (static_cast<size_t>(UnreadBits()) < length * BitsPerByte)
                {
                    Log::Error("Message doesn't contain enough bits for the string! Returning shortened string.");
                    length = UnreadBits() / BitsPerByte;
                }
                std::string s(length, '\0');
                ReadBytes(std::as_writable_bytes(std::span(s.data(), s.size())));
                return s;
            } else if constexpr (MessageSerializable<T>)
            {
                T t{};
                t.Deserialize(*this);
                return t;
            } else
                static_assert(sizeof(T) == 0, "Message::Get: unsupported type");
            return {};
        }

        // ---- Arrays (replaces every AddXs/GetXs overload) ---------------------------------------------------------
        template<typename T>
        Message &AddArray(std::span<const T> array, bool includeLength = true)
        {
            if (includeLength)
                AddVar<uint64_t>(array.size());

            if constexpr (std::is_same_v<T, uint8_t> || std::is_same_v<T, std::byte>)
                AddRawBytes(std::as_bytes(array));
            else if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>)
            {
                RequireWritable(static_cast<int>(array.size() * sizeof(T) * BitsPerByte), "array");
                for (const T &v: array)
                    Add(v);
            } else
            {
                for (const T &v: array)
                    Add(v);
            }
            return *this;
        }
        template<typename T>
        Message &AddArray(const std::vector<T> &array, bool includeLength = true)
        {
            return AddArray<T>(std::span<const T>(array), includeLength);
        }

        template<typename T>
        std::vector<T> GetArray()
        {
            return GetArray<T>(static_cast<size_t>(GetVar<uint64_t>()));
        }

        template<typename T>
        std::vector<T> GetArray(size_t amount)
        {
            std::vector<T> array;
            if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>)
            {
                const size_t bitsPerElem = sizeof(T) * BitsPerByte;
                if (static_cast<size_t>(UnreadBits()) < amount * bitsPerElem)
                {
                    Log::Error("Message doesn't contain enough bits for the array! Returned array will contain default "
                               "elements.");
                    array.assign(amount, T{});
                    amount = UnreadBits() / bitsPerElem;
                    for (size_t i = 0; i < amount; i++)
                        array[i] = Get<T>();
                    return array;
                }
            } else if constexpr (std::is_same_v<T, bool>)
            {
                if (static_cast<size_t>(UnreadBits()) < amount)
                {
                    Log::Error("Message doesn't contain enough bits for the array! Returned array will contain default "
                               "elements.");
                    array.assign(amount, false);
                    amount = UnreadBits();
                    for (size_t i = 0; i < amount; i++)
                        array[i] = Get<bool>();
                    return array;
                }
            }

            array.reserve(amount);
            for (size_t i = 0; i < amount; i++)
                array.push_back(Get<T>());
            return array;
        }

        /// Raw byte buffers with optional length prefix (fast memcpy path when byte-aligned).
        Message &AddBytes(std::span<const std::byte> bytes, bool includeLength = true)
        {
            if (includeLength)
                AddVar<uint64_t>(bytes.size());
            return AddRawBytes(bytes);
        }

        std::vector<std::byte> GetBytes() { return GetBytes(static_cast<size_t>(GetVar<uint64_t>())); }
        std::vector<std::byte> GetBytes(size_t amount)
        {
            std::vector<std::byte> v(amount);
            ReadBytes(v);
            return v;
        }

    private:
        // ---- Internals -------------------------------------------------------------------------------------------
        static inline int maxSize      = 0;
        static inline int maxBitCount  = 0;
        static inline int maxArraySize = 0;
        static inline std::vector<std::byte> byteBuffer;
        static std::vector<std::unique_ptr<Message>> pool;

        static void UpdateSizes(int maxPayloadSize)
        {
            maxSize     = (MaxHeaderSize + 7) / BitsPerByte + maxPayloadSize;
            maxBitCount = maxSize * BitsPerByte;
            // +1 so a full message's end position still lands inside the array
            maxArraySize = maxBitCount / BitsPerSegment + 1;
            byteBuffer.assign(maxSize, std::byte{0});
        }
        static inline const bool sizesInitialised = (Message::UpdateSizes(DefaultMaxPayloadSize), true);

        Message() : data(maxArraySize, 0) {}

        static Message *RetrieveFromPool()
        {
            if (!pool.empty())
            {
                Message *m = pool.back().release();
                pool.pop_back();
                return m;
            }
            return new Message();
        }

        Message *Init(MessageHeaderType header)
        {
            data[0] = static_cast<uint8_t>(header);
            SetHeader(header);
            return this;
        }

        void SetHeader(MessageHeaderType header)
        {
            if (header == MessageHeaderType::Notify)
            {
                readBit = writeBit = NotifyHeaderBits;
                sendMode           = MessageSendMode::Notify;
            } else if (header >= MessageHeaderType::Reliable)
            {
                readBit = writeBit = ReliableHeaderBits;
                sendMode           = MessageSendMode::Reliable;
            } else
            {
                readBit = writeBit = UnreliableHeaderBits;
                sendMode           = MessageSendMode::Unreliable;
            }
        }

        void RequireWritable(int bits, std::string_view what) const
        {
            if (UnwrittenBits() < bits)
                throw InsufficientCapacityException(UnwrittenBits(), what, bits);
        }

        template<typename T>
        T NotEnoughBits(std::string_view typeName, T fallback)
        {
            Log::Error("Message only contains {} unread bits, which is not enough to retrieve a value of type {}!'",
                       std::to_string(UnreadBits()), std::string(typeName) + "'!");
            return fallback;
        }

        Message &AddRawBytes(std::span<const std::byte> bytes)
        {
            const int bits = static_cast<int>(bytes.size()) * BitsPerByte;
            RequireWritable(bits, "byte array");

            if (writeBit % BitsPerByte == 0)
            {
                // Byte-aligned: plain memcpy (assumes little-endian, same as Buffer.BlockCopy in the original)
                std::memcpy(reinterpret_cast<std::byte *>(data.data()) + writeBit / BitsPerByte, bytes.data(),
                            bytes.size());
                writeBit += bits;
            } else
            {
                for (std::byte b: bytes)
                    Add(static_cast<uint8_t>(b));
            }
            return *this;
        }

        void ReadBytes(std::span<std::byte> out)
        {
            size_t amount = out.size();
            if (static_cast<size_t>(UnreadBits()) < amount * BitsPerByte)
            {
                Log::Error(
                        "Message doesn't contain enough bits for the byte array! Returned array will contain default "
                        "elements.");
                amount = UnreadBits() / BitsPerByte;
            }

            if (readBit % BitsPerByte == 0)
            {
                std::memcpy(out.data(), reinterpret_cast<const std::byte *>(data.data()) + readBit / BitsPerByte,
                            amount);
                readBit += static_cast<int>(amount) * BitsPerByte;
            } else
            {
                for (size_t i = 0; i < amount; i++)
                    out[i] = static_cast<std::byte>(Get<uint8_t>());
            }
        }

        /// Writes the low `amount` bits of `value` at `startBit`, preserving all surrounding bits.
        static void SetRaw(uint64_t value, int amount, uint64_t *seg, int startBit)
        {
            if (amount <= 0)
                return;
            const uint64_t mask = amount == 64 ? ~0ull : ((1ull << amount) - 1);
            value &= mask;

            const int pos = startBit / BitsPerSegment;
            const int bit = startBit % BitsPerSegment;

            seg[pos] = (seg[pos] & ~(mask << bit)) | (value << bit);

            if (bit + amount > BitsPerSegment) // spills into the next segment (bit > 0 here)
            {
                const int over = bit + amount - BitsPerSegment;
                seg[pos + 1]   = (seg[pos + 1] & ~((1ull << over) - 1)) | (value >> (BitsPerSegment - bit));
            }
        }

        /// Reads `amount` bits (<= 64) starting at `startBit`.
        static uint64_t GetRaw(int amount, const uint64_t *seg, int startBit)
        {
            if (amount <= 0)
                return 0;
            const uint64_t mask = amount == 64 ? ~0ull : ((1ull << amount) - 1);

            const int pos = startBit / BitsPerSegment;
            const int bit = startBit % BitsPerSegment;

            uint64_t v = seg[pos] >> bit;
            if (bit + amount > BitsPerSegment)
                v |= seg[pos + 1] << (BitsPerSegment - bit);
            return v & mask;
        }

        MessageSendMode sendMode = MessageSendMode::Notify;
        std::vector<uint64_t> data;
        int readBit  = 0;
        int writeBit = 0;
    };

    class PendingMessage
    {
    public:
        TimePoint LastSendTime;
        DurationAsMilliseconds RetryTime;


        static std::vector<std::unique_ptr<PendingMessage>> pool;
        std::vector<uint8_t> data;

    private:
        class Connection *connection = nullptr;
        uint32_t size                = 0;
        uint8_t sendAttempts         = 0;
        bool wasCleared              = false;

        PendingMessage() { data = std::vector<uint8_t>(Message::MaxSize(), 0); }

    public:
        static PendingMessage Create(ushort sequenceId, Message message, Connection *connection)
        {
            PendingMessage pendingMessage = RetrieveFromPool();
            pendingMessage.connection     = connection;

            message.SetBits(sequenceId, sizeof(ushort) * 8, Message::HeaderBits);
            pendingMessage.size = static_cast<uint32_t>(message.BytesInUse());
            std::memcpy(pendingMessage.data.data(), message.Data(), pendingMessage.size);

            pendingMessage.sendAttempts = 0;
            pendingMessage.wasCleared   = false;
            return pendingMessage;
        }

        static PendingMessage RetrieveFromPool()
        {
            PendingMessage message;
            if (pool.size() > 0)
            {
                message = *pool[pool.size() - 1].get();
                pool.erase(pool.end() - 1);
            } else
                message = PendingMessage{};

            return message;
        }

        static void ClearPool() { pool.clear(); }

        void Release()
        {
            if (!std::ranges::any_of(pool, [this](const auto &ptr) { return ptr.get() == this; }))
            {
                pool.emplace_back(this);
            }
        }

        void RetrySend();

        void TrySend();
    };
} // namespace SF::Engine::Networking
