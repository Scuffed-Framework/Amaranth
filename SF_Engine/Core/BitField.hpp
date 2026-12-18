#pragma once
#include "Math/Math.hpp"

namespace SF::Engine
{
    class Bitfield
    {
    public:
        const int SegmentSize    = sizeof(unsigned int) * 8;
        const size_t MaxSegments = 32;
        std::vector<unsigned int> segments;

        uint8_t First8         = static_cast<uint8_t>(segments[0]);
        unsigned short First16 = static_cast<unsigned short>(segments[0]);

        bool isDynamicCapacity;
        int count;
        int capacity;

        explicit Bitfield(const bool isDynamicCapacity = true) : count(0)
        {
            segments                = std::vector<unsigned int>(4, 0);
            capacity                = segments.size() * SegmentSize;
            this->isDynamicCapacity = isDynamicCapacity;
        }

        bool HasCapacityFor(const int amount, int &outOverflow) const
        {
            outOverflow = std::min(count + amount - capacity, count);
            return outOverflow < 0;
        }

        bool ShiftBy(const int amount)
        {
            bool discardedBits        = false;
            const size_t segmentShift = amount / SegmentSize; // How many WHOLE segments we have to shift by
            const int bitShift        = amount % SegmentSize; // How many bits we have to shift by

            if (!isDynamicCapacity)
                count = std::min(count + amount, SegmentSize);
            else if (int overflow = 0; !HasCapacityFor(amount, overflow))
            {
                Trim();
                count += amount;

                if (count > capacity)
                {
                    const int increaseBy = std::min(segmentShift + 1, MaxSegments - segments.size());
                    for (int i = 0; i < increaseBy; i++)
                        segments.emplace_back(0);

                    capacity = segments.size() * SegmentSize;
                    if (count > capacity)
                    {
                        count         = capacity;
                        discardedBits = true;
                    }
                }
            } else
                count += amount;

            // Work from the last segment backwards so that no segment is overwritten before its bits have been moved
            for (int s = segments.size() - 1; s > -1; s--)
            {
                const int source         = s - segmentShift;
                unsigned int shiftedBits = source > -1 ? segments[source] << bitShift : 0;
                if (bitShift > 0 && source > 0)
                    shiftedBits |= segments[source - 1] >>
                                   (SegmentSize - bitShift); // Carry over the bits shifted out of the previous segment

                segments[s] = shiftedBits;
            }

            return discardedBits;
        }

        bool CheckAndTrimLast(int &outCheckedPosition)
        {
            outCheckedPosition            = count;
            const int bit                 = count - 1;
            const unsigned int bitToCheck = static_cast<unsigned int>(1 << (bit % SegmentSize));
            const bool isSet              = (segments[bit / SegmentSize] & bitToCheck) != 0;
            count--;
            return isSet;
        }

        /// <summary>Trims all bits from the end of the bitfield until an unset bit is encountered.</summary>

        void Trim()
        {
            while (count > 0 && IsSet(count))
                count--;
        }

        /// <summary>Sets the given bit to 1.</summary>
        /// <param name="bit">The bit to set.</param>
        /// <exception cref="ArgumentOutOfRangeException"><paramref name="bit"/> is less than 1.</exception>
        void Set(int bit)
        {
            if (bit < 1)
                throw std::runtime_error("Bitfield bit must be greater than zero!");

            bit--;
            const size_t s      = bit / SegmentSize;
            const auto bitToSet = static_cast<unsigned int>(1 << (bit % SegmentSize));
            if (s < segments.size())
                segments[s] |= bitToSet;
        }

        bool IsSet(int bit) const
        {
            if (bit > count)
                return true;

            if (bit < 1)
                return false;

            bit--;
            const size_t s        = bit / SegmentSize;
            const auto bitToCheck = static_cast<unsigned int>(1 << (bit % SegmentSize));
            if (s < segments.size())
                return (segments[s] & bitToCheck) != 0;

            return true;
        }

        /// <summary>Combines this bitfield with the given bits.</summary>
        /// <param name="other">The bits to OR into the bitfield.</param>
        void Combine(const unsigned short other) { segments[0] |= other; }
    };
} // namespace SF::Engine
