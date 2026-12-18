// TODO: rename to io.hpp/events.hpp

#pragma once

#include <smolio/core/coro-bridge.hpp>
#include <smolio/core/errors.hpp>
#include <smolio/core/misc.hpp>
#include <smolio/core/periodic.hpp>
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
    class Dispatcher;
    class ThreadPool;

    // Pollable is a multi-threaded full-dupplex object.
    // It can be moved between threads (and between thread pools), but
    // only a signle thread can either read or write. In other words,
    // no more tham two thread can use a Pollable (one is for reading, and
    // another for writing). Two (or more) readers (or writers) aren't allowed;
    // Note that refs to Dispatcher and ThreadPool can become dangling, thereby
    // the user is resposible to ensure lifetimes of Pollables, Dispatcher and
    // ThreadPool.
    class Pollable // TODO: move into pollable.hpp
        : public std::enable_shared_from_this<Pollable>
    {
        Pollable(Pollable const &)= delete;
        Pollable & operator=(Pollable const &)= delete;
        Pollable(Pollable &&)= delete;
        Pollable & operator=(Pollable &&)= delete;

    public:
        using Sptr = std::shared_ptr<Pollable>;
        using Wptr = std::weak_ptr<Pollable>;

        virtual ~Pollable();

        // Some short human-readable description (such as filename, socket IP, http url, etc).
        // Will be used for logs and error messages.
        virtual std::string describe() const = 0;

    protected:
        using EventsBridge = CoroBridge<uint32_t>;

        struct InputOutputBridge
        {
            CoroBridge<void> _input;
            CoroBridge<void> _output;
        };

        using Bridge = std::variant<EventsBridge, InputOutputBridge>;

        // Pollable doesn't own the 'fd', i.e.
        // it won't be closed on dtor (borrowing semantics).
        // See OwnedPollable for adopt-semantics.
        // Derived classes should declare they ctors as private or
        // protected to enfore usage of Dispatcher::make().
        explicit Pollable(Dispatcher & dispatcher,
                          ThreadPool & threadPool,
                          int fd/*, Bridge bridge*/)
            : _dispatcher(dispatcher)
            , _threadPool(threadPool)
            , _fd(fd)
            //, _bridge(std::move(bridge))
        {
            assert(_fd >= 0);
            assert(nonBlocking());
        }

    protected:
        enum class PollMode
        {
            kNone,
            kEdgeFullDuplex,
            kEdgeInput,
            kEdgeOutput,
            kLevelFullDuplex,
            kLevelInput,
            kLevelOutput,
        };

        // NOTE: this method is thread-safe, but one thread may owerwrite
        //       results of another one. Both threads (reader and writer)
        //       should set the same polling mode to avoid contention/trashing.
        void setPollMode(PollMode);

        // a synonim for setPollMode(PollMode)
        void setPollMode(bool level, bool input, bool output);

        bool setEventsHandle(std::coroutine_handle<> handle,
                             Timepoint deadline = kNever)
        {
            if (_eventsBridge.setHandle(handle, deadline))
            {
                maybeSetupTimer();
                return true;
            }
            return false;
        }

        bool setInputHandle(std::coroutine_handle<> handle,
                            Timepoint deadline = kNever)
        {
            if (_inputBridge.setHandle(handle, deadline))
            {
                maybeSetupTimer();
                return true;
            }
            return false;
        }

        bool setOutputHandle(std::coroutine_handle<> handle,
                             Timepoint deadline = kNever)
        {
            if (_outputBridge.setHandle(handle, deadline))
            {
                maybeSetupTimer();
                return true;
            }
            return false;
        }

        void clearEventsHandle() { _eventsBridge.clear(); }
        void clearInputHandle()  { _inputBridge.clear();  }
        void clearOutputHandle() { _outputBridge.clear(); }

        uint32_t events() const { return _eventsBridge.data(); }

        // set after resume
        bool eventsTimedOut() const { return _eventsBridge.timedOut(); }
        bool inputTimedOut() const  { return _inputBridge.timedOut();  }
        bool outputTimedOut() const { return _outputBridge.timedOut(); }

        Dispatcher & dispatcher() { return _dispatcher; }
        Dispatcher const & dispatcher() const { return _dispatcher; }

        void forgetFd();

    public:
        int fd() const { return _fd; }

        bool nonBlocking() const;

    private:
        // called by Dispatcher
        bool isEventsMode() const { return _eventsBridge.hasHandle(); }

        void maybeResumeEvents(uint32_t events, bool timedOut)
        {
            _eventsBridge.maybeResume(events, timedOut, []{});

            // Not called maybeSetTimer() because, "events"-mode must
            // not be shared with "input-output"-mode.
            assert(_inputBridge.deadline() == kNever);
            assert(_outputBridge.deadline() == kNever);
        }

        void maybeResumeInput(bool timedOut)
        {
            // call maybeSetupTimer() in case if _outputDeadline is still set
            _inputBridge.maybeResume(timedOut, [this]{ maybeSetupTimer(); });
        }

        void maybeResumeOutput(bool timedOut)
        {
            // call maybeSetupTimer() in case if _inputDeadline is still set
            _outputBridge.maybeResume(timedOut, [this]{ maybeSetupTimer(); });
        }

        bool isEventsExpired(Timepoint now) const { return _eventsBridge.expired(now); }
        bool isInputExpired(Timepoint now) const  { return _inputBridge.expired(now);  }
        bool isOutputExpired(Timepoint now) const { return _outputBridge.expired(now); }

    private:
        Timepoint deadline() const
        {
            return std::min<Timepoint>({_eventsBridge.deadline(),
                                        _inputBridge.deadline(),
                                        _outputBridge.deadline()});
        }

        void maybeSetupTimer();

    private:
        Dispatcher &          _dispatcher;
        ThreadPool &          _threadPool;
        int                   _fd = -1;
        std::atomic<uint32_t> _events = 0;

        CoroBridge<uint32_t>  _eventsBridge;
        CoroBridge<void>      _inputBridge;
        CoroBridge<void>      _outputBridge;

        friend class Dispatcher;
        friend class ThreadPool;
    };

    // OwnedPollable

    class OwnedPollable
        : public Pollable
    {
    public:
        using Sptr = std::shared_ptr<OwnedPollable>;
        using Wptr = std::weak_ptr<OwnedPollable>;

        ~OwnedPollable() override; // will call ::close(2) for _fd

        using Pollable::Pollable; // NOTE: it will be protected
    };

    // Dispatcher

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
        void setTimer(Timepoint tp, T && data);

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
