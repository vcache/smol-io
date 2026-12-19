#pragma once

#include <atomic>

namespace smolio::core
{
    // Atomic flag that is compatible with std::unique_lock
    class MaybeMutex
    {
        MaybeMutex(MaybeMutex const &) = delete;
        MaybeMutex & operator=(MaybeMutex const &) = delete;

    public:
        MaybeMutex() noexcept = default;

        [[nodiscard]] bool try_lock() noexcept
        {
            return !_locked.test(std::memory_order_relaxed)
                && !_locked.test_and_set(std::memory_order_acquire);
        }

        void unlock() noexcept
        {
            _locked.clear(std::memory_order_release);
        }

    private:
        std::atomic_flag _locked = ATOMIC_FLAG_INIT;
    };
}