#pragma once
#include <Globals.hpp>
#include <atomic>

#include <Core/ConstructorManagement.hpp>

namespace SF::Engine
{
    struct spinlock_t : NoTransfer
    {
        std::atomic<int32_t> lock{0};
        void Lock() noexcept;
        void Unlock() noexcept;
    };

    class SpinlockGuard : NoTransfer
    {
        spinlock_t &lock;
        bool locked = true;

    public:
        explicit SpinlockGuard(spinlock_t &l) noexcept : lock{l}
        {
            lock.Lock();
            locked = true;
        }

        void Unlock() noexcept
        {
            if (locked)
            {
                locked = false;
                lock.Unlock();
            }
        }
        ~SpinlockGuard() override { Unlock(); }
    };
} // namespace SF::Engine
