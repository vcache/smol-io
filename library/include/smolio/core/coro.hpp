// TODO: rename to io.hpp/events.hpp

#pragma once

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
    class Pollable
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
        // Pollable doesn't own the 'fd', i.e.
        // it won't be closed on dtor (borrowing semantics).
        // See OwnedPollable for adopt-semantics.
        // Derived classes should declare they ctors as private or
        // protected to enfore usage of Dispatcher::make().
        explicit Pollable(Dispatcher & dispatcher,
                          ThreadPool & threadPool,
                          int fd)
            : _dispatcher(dispatcher)
            , _threadPool(threadPool)
            , _fd(fd)
        {
            assert(_fd >= 0);
            assert(nonBlocking());
        }

    protected:
        enum class PollMode
        {
            kNone,
            kEdgeFullDuplex,
            kOneShotInput,
            kOneShotOutput,
            kLevelInput,
            kEdgeInput,
        };

        // NOTE: this method is thread-safe, but one thread may owerwrite
        //       results of another one. Both threads (reader and writer)
        //       should set the same polling mode to avoid contention/trashing.
        // NOTE: kOneShot* will not be-renstalled when called in serie.
        void setPollMode(PollMode);

        void setInputHandle(std::coroutine_handle<> handle)
        {
            setHandle(_inputHandle, handle);
        }

        void setOutputHandle(std::coroutine_handle<> handle)
        {
            setHandle(_outputHandle, handle);
        }

        Dispatcher & dispatcher() { return _dispatcher; }
        Dispatcher const & dispatcher() const { return _dispatcher; }

        void forgetFd();

    public:
        int fd() const { return _fd; }

        bool nonBlocking() const;

    private:
        // called by Dispatcher
        void maybeResumeInput() { maybeResume(_inputHandle); }
        void maybeResumeOutput() { maybeResume(_outputHandle); }

    private:
        using AtomicCoroHandle = std::atomic<std::coroutine_handle<>>;

        void setHandle(AtomicCoroHandle & current,
                       std::coroutine_handle<> newHandle)
        {
            std::coroutine_handle<> expected = nullptr;
            if (!current.compare_exchange_strong(expected, newHandle,
                                                 std::memory_order_acq_rel,
                                                 std::memory_order_acquire))
            {
                // probably, same operation (read or write) has been run
                // for the same Pollable from a second thread, it is prohibited
                SMOLIO_THROW("handle is already set: \"{}\"", describe());
            }
        }

        void maybeResume(AtomicCoroHandle & maybeHandle)
        {
            if (auto handle = maybeHandle.exchange(nullptr, std::memory_order_acq_rel);
                handle)
            {
                assert(!handle.done());
                handle();
            }
        }

    private:
        Dispatcher &          _dispatcher;
        ThreadPool &          _threadPool;
        int                   _fd = -1;
        AtomicCoroHandle      _inputHandle;
        AtomicCoroHandle      _outputHandle;
        std::atomic<uint32_t> _events = 0;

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

        using Timer = std::variant<std::weak_ptr<PeriodicInstance>, Sleeper>;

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
            if (_worker.joinable()) _worker.join();
        }

        operator bool() const { return _dispatcher.working(); }

        Dispatcher & operator*() { return _dispatcher; }
        Dispatcher const & operator*() const { return _dispatcher; }
        Dispatcher * operator->() { return &_dispatcher; }
        Dispatcher const * operator->() const { return &_dispatcher; }

    private:
        Dispatcher  _dispatcher;
        std::thread _worker;
    };
}
