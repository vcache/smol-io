// TODO: rename to dispatcher.hpp

#pragma once

#include <smolio/core/errors.hpp>
#include <smolio/core/misc.hpp>
#include <smolio/core/periodic.hpp>
#include <smolio/core/pollable.hpp>
#include <smolio/core/timers.hpp>

#include <atomic>
#include <cassert>
#include <coroutine>
#include <memory>
#include <mutex>
#include <thread>
#include <utility> // for std::forward
#include <variant>
#include <vector>

namespace smolio::core
{
    class ThreadPool;

    // This class is thread-safe with the following nuance:
    //  - assuming attach/update/detach/attached won't be called for the same Pollable
    //    from different threads (that makes no sense!), so that, syscalls can be done
    //    without having _pollablesMutex locked.
    class Dispatcher
    {
        Dispatcher(Dispatcher const &)= delete;
        Dispatcher & operator=(Dispatcher const &)= delete;
        Dispatcher(Dispatcher &&)= delete;
        Dispatcher & operator=(Dispatcher &&)= delete;

        template<typename T>
        class CtorWrapper : public T
        {
        public:
            template<typename... Args>
            CtorWrapper(Args && ... args)
                : T(std::forward<Args>(args)...)
            {}
        };

    public:
        Dispatcher();
        ~Dispatcher();

    public:
        // It will enter a loop (until shutdown() called),
        // so it make sense to call it inside a separate thread,
        // or use DispatcherRunner;
        void run();

        void shutdown();

        bool working() const { return _working.load(std::memory_order_relaxed); }
        void waitWorking(bool working) { _working.wait(!working, std::memory_order_acquire); }

    public:
        bool attached(Pollable const & p) const;

        // Should be used instead direct call to Pollable's ctor
        // (or any of it's derived classes).
        template<typename T, typename... Args>
        auto make(Args && ... args)
        {
            auto result = std::make_shared<CtorWrapper<T>>(*this, std::forward<Args>(args)...);
            attach(*result);
            return result;
        }

    public:
        using PeriodicToken = std::shared_ptr<PeriodicInstance>;

        // NOTE: the returned Sptr will be the only copy,
        //       once it's expired the periodic will be destroyed.
        //       The callback will be always executed inside the
        //       give ThreadPool.
        PeriodicToken schedule(ThreadPool & threadPool,
                               PeriodicParams const & params,
                               PeriodicCallback callback);

        PeriodicToken schedule(PeriodicParams const & params,
                               PeriodicCallback callback)
        {
            return schedule(currentThreadPool(), params, callback);
        }

        // NOTE: must called with co_await inside a coroutine task.
        //       Will be continued in the same ThreadPool, not necessary
        //       in the same thread.
        auto sleepUntil(Timepoint deadline)
        {
            return SleepAwaitable{*this, currentThreadPool(), deadline};
        }

        // See sleepUntil() notes.
        auto sleepFor(Duration d) { return sleepUntil(now() + d); }

    public:
        void setWorking(bool);

        static ThreadPool & currentThreadPool();

    private:
        // While atteached, Dispatcher will hold a copy of Pollable::Sptr,
        // and thus will extend Pollable's lifetime.
        void attach(Pollable &);
        void detach(Pollable const &) noexcept; // supposed to be called from dtor
        void update(Pollable &, uint32_t events);

    private:
        using Sleeper = std::pair<std::coroutine_handle<>, ThreadPool *>;

        struct SleepAwaitable
        {
            Dispatcher & _dispatcher;
            ThreadPool & _threadPool;
            Timepoint    _deadline;

            bool await_ready() { return _deadline <= now(); }
            void await_suspend(std::coroutine_handle<> handle)
            {
                _dispatcher.setTimer(_deadline, Sleeper(handle, &_threadPool));
            }
            void await_resume() {}
        };

        friend class SleepAwaitable;

        template<typename T>
        void setTimer(Timepoint deadline, T && data)
        {
            bool isEarlier = false;
            {
                std::unique_lock<std::mutex> lock(_timersMutex);
                isEarlier = _timers.empty() || deadline < _timers.deadline();
                _timers.add(deadline, std::forward<T>(data));
            }
            if (isEarlier)
            {
                notifyEventFd();
            }
        }

        void setSleeper(Timepoint tp, Sleeper &&);

    private:
        void notifyEventFd();
        void drainEventFd();

    private:
        using Pollables = std::vector<Pollable::Wptr>;

        using Timer = std::variant<std::weak_ptr<PeriodicInstance>,
                                   Sleeper, Pollable::Wptr>;

        int                 _epollFd = -1;
        int                 _eventFd = -1;
        Pollables           _pollables;
        core::Timers<Timer> _timers;
        std::atomic<bool>   _working = false;

        mutable std::mutex  _pollablesMutex;
        mutable std::mutex  _timersMutex;

        friend class Pollable;
    };

    // DispatcherRunner

    class DispatcherRunner final
    {
    public:
        template<typename... Args>
        explicit DispatcherRunner(Args && ... args)
            : _dispatcher(std::forward<Args>(args)...)
            , _worker([this](){ _dispatcher.run(); })
        {
            _dispatcher.waitWorking(true);
        }

        ~DispatcherRunner()
        {
            _dispatcher.shutdown();
            _dispatcher.waitWorking(false);
        }

        operator bool() const { return _dispatcher.working(); }

        Dispatcher & operator*() { return _dispatcher; }
        Dispatcher const & operator*() const { return _dispatcher; }
        Dispatcher * operator->() { return &_dispatcher; }
        Dispatcher const * operator->() const { return &_dispatcher; }

    private:
        Dispatcher   _dispatcher;
        std::jthread _worker;
    };
}
