#pragma once

#include <smolio/core/errors.hpp>
#include <smolio/core/misc.hpp>

#include <atomic>
#include <cassert>
#include <coroutine>
#include <type_traits>

namespace smolio::core
{
    template<typename Data = void>
    class CoroBridge
    {
        inline static constexpr bool kVoid = std::is_void_v<Data>;

        struct Void {};
        using DataStore = std::conditional_t<kVoid, Void, Data>;

    public:
        bool setHandle(std::coroutine_handle<> handle,
                       Timepoint deadline)
        {
            if constexpr (!kVoid) { _data = Data{}; }
            _timedOut = false;
            _deadline = deadline;
            return setHandle(handle);
        }

        void clear(bool force = false)
        {
            if (force)
            {
                _handlePtr.store(kNoCoroutineSet, std::memory_order_release);
            }
            else
            {
                void * expected = kHasMissingResume;
                _handlePtr.compare_exchange_strong(expected, kNoCoroutineSet,
                                                   std::memory_order_acq_rel,
                                                   std::memory_order_acquire);
            }

            if constexpr (!kVoid) { _data = Data{}; }
            _timedOut = false;
            _deadline = kNever;
        }

        template<typename T, typename Function> requires (!kVoid)
        void maybeResume(T && data, bool timedOut, Function callback)
        {
            _data = std::forward<T>(data);
            _timedOut = timedOut;
            _deadline = kNever;
            callback();
            maybeResume();
        }

        template<typename Function> requires (kVoid)
        void maybeResume(bool timedOut, Function callback)
        {
            _timedOut = timedOut;
            _deadline = kNever;
            callback();
            maybeResume();
        }

        auto const & data() const { return _data; }
        bool timedOut() const { return _timedOut; }
        Timepoint deadline() const { return _deadline; }
        bool expired(Timepoint now) const { return isExpired(_deadline, now); }
        bool hasHandle() const { return nullptr != _handlePtr.load(std::memory_order_acquire); }

    private:
        bool setHandle(std::coroutine_handle<> newHandle)
        {
            // assuming it is impossible
            assert(newHandle.address() != kHasMissingResume);
            assert(newHandle.address() != kNoCoroutineSet);

            void * expected = kNoCoroutineSet;
            while (true)
            {
                if (expected == kNoCoroutineSet)
                {
                    if (_handlePtr.compare_exchange_weak(expected, newHandle.address(),
                                                         std::memory_order_acq_rel,
                                                         std::memory_order_acquire))
                    {
                        // no coroutine was previously set (as expected), return true (allow suspend)
                        return true;
                    }
                }
                else if (expected == kHasMissingResume)
                {
                    if (_handlePtr.compare_exchange_weak(expected, kNoCoroutineSet,
                                                         std::memory_order_acq_rel,
                                                         std::memory_order_acquire))
                    {
                        // there were resume attempts, should reject suspension
                        return false;
                    }
                }
                else
                {
                    // probably, same operation (read or write) has been run
                    // for the same Pollable from a second thread, it is prohibited
                    SMOLIO_THROW("handle is already set");
                }
            }
        }

        void maybeResume()
        {
            void * address = _handlePtr.load(std::memory_order_acquire);

            // no address set, should signal missing event
            while(true)
            {
                if (kNoCoroutineSet == address)
                {
                    if (_handlePtr.compare_exchange_weak(address, kHasMissingResume,
                                                         std::memory_order_acq_rel,
                                                         std::memory_order_acquire))
                    {
                        return;
                    }
                }
                else if (address == kHasMissingResume)
                {
                    // nothing to do, already signalled
                    return;
                }
                else
                {
                    if (_handlePtr.compare_exchange_weak(address, kNoCoroutineSet,
                                                         std::memory_order_acq_rel,
                                                         std::memory_order_acquire))
                    {
                        std::coroutine_handle<> handle = std::coroutine_handle<>::from_address(address);
                        assert(handle && !handle.done());
                        handle();
                        return;
                    }
                }
            }
        }

    private:
        using HandlePtr = std::atomic<void *>;
        inline static void * const kNoCoroutineSet = nullptr;
        inline static void * const kHasMissingResume = reinterpret_cast<void *>(std::uintptr_t(1));
        static_assert(HandlePtr::is_always_lock_free);

        HandlePtr _handlePtr = nullptr;
        Timepoint _deadline = kNever;

        [[no_unique_address]]
        DataStore _data{};

        bool      _timedOut = false;
    };
}