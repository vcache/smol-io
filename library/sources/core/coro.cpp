#include <smolio/core/coro.hpp>

#include <smolio/core/coro/task.hpp>
#include <smolio/core/errors.hpp>
#include <smolio/core/logging.hpp>
#include <smolio/core/thread-pool.hpp>

#include <core/coro/periodic-instance.hpp>

#include <fcntl.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cassert>
#include <csignal>
#include <cstring>
#include <errno.h>
#include <limits>

namespace smolio::core
{
    // Pollable

    Pollable::~Pollable()
    {
        forgetFd();
    }

    bool Pollable::nonBlocking() const
    {
        int const flags = posix<::fcntl, ExpectNonNegative>(fd(), F_GETFL, 0);
        return (flags & O_NONBLOCK) != 0;
    }

    void Pollable::setPollMode(PollMode pollMode)
    {
        uint32_t const kMandatory = EPOLLERR | EPOLLHUP;

        switch(pollMode)
        {
            case PollMode::kNone:
                _dispatcher.update(*this, 0);
                break;

            case PollMode::kEdgeFullDuplex:
                _dispatcher.update(*this, kMandatory | EPOLLIN | EPOLLOUT | EPOLLET);
                break;

            case PollMode::kEdgeInput:
                _dispatcher.update(*this, kMandatory | EPOLLIN | EPOLLET);
                break;

            case PollMode::kEdgeOutput:
                _dispatcher.update(*this, kMandatory | EPOLLOUT | EPOLLET);
                break;

            case PollMode::kLevelFullDuplex:
                _dispatcher.update(*this, kMandatory | EPOLLIN | EPOLLOUT);
                break;

            case PollMode::kLevelInput:
                _dispatcher.update(*this, kMandatory | EPOLLIN);
                break;

            case PollMode::kLevelOutput:
                _dispatcher.update(*this, kMandatory | EPOLLOUT);
                break;
        }
    }

    void Pollable::setPollMode(bool level, bool input, bool output)
    {
        if (level)
        {
            if (input && output)
            {
                setPollMode(PollMode::kLevelFullDuplex);
            }
            else if (input)
            {
                setPollMode(PollMode::kLevelInput);
            }
            else if (output)
            {
                setPollMode(PollMode::kLevelOutput);
            }
            else
            {
                setPollMode(PollMode::kNone);
            }
        }
        else
        {
            if (input && output)
            {
                setPollMode(PollMode::kEdgeFullDuplex);
            }
            else if (input)
            {
                setPollMode(PollMode::kEdgeInput);
            }
            else if (output)
            {
                setPollMode(PollMode::kEdgeOutput);
            }
            else
            {
                setPollMode(PollMode::kNone);
            }
        }
    }

    void Pollable::forgetFd()
    {
        _dispatcher.detach(*this);
        _fd = -1;
        _inputHandle.store(kNoCoroutineSet, std::memory_order_release);
        _outputHandle.store(kNoCoroutineSet, std::memory_order_release);
    }

    // NOTE: it may set Timer twice/thrice/..., but it should be safe and
    //       pretty rare occassion.
    // NOTE: it may set Timer earlier than existing once, but
    //       it also should be safe.
    void Pollable::maybeSetupTimer()
    {
        if (Timepoint const deadline = this->deadline();
            deadline < kNever)
        {
            _dispatcher.setTimer(deadline, weak_from_this());
        }
    }

    // OwnedPollable

    OwnedPollable::~OwnedPollable()
    {
        if (int const fd = Pollable::fd();
            fd >= 0) // NOTE: copy fd() for forget+close call
        {
            forgetFd();
            if (-1 == ::close(fd))
            {
                // NOTE: don't throw since it is destructor
                SMOLIO_ERROR("failed to ::close({}): {}",
                             fd, ::strerror(errno));
            }
        }
    }

    // Dispatcher

    Dispatcher::Dispatcher() try
    {
        // disable signals
        std::signal(SIGPIPE, SIG_IGN);

        // setup epoll infrastructure
        _epollFd = posix<::epoll_create1, ExpectNonNegative>(EPOLL_CLOEXEC);

        // setup epoll's notificator routines
        _eventFd = posix<::eventfd, ExpectNonNegative>(0, EFD_CLOEXEC | EFD_NONBLOCK);
        ::epoll_event event
        {
            .events = EPOLLIN,
            .data = ::epoll_data{.fd = _eventFd},
        };
        posix<::epoll_ctl, ExpectZero>(_epollFd, EPOLL_CTL_ADD, _eventFd, &event);
    }
    catch(...)
    {
        ::close(_epollFd);
        ::close(_eventFd);
        _epollFd = _eventFd = -1;
        throw;
    }

    Dispatcher::~Dispatcher()
    {
        shutdown();

        {
            std::unique_lock<std::mutex> lock(_pollablesMutex);
            _pollables.clear();
        }

        ::close(_epollFd);
        _epollFd = -1;

        ::close(_eventFd);
        _eventFd = -1;
    }

    void Dispatcher::notifyEventFd()
    {
        // Always ready for write, won't write less then 8 bytes,
        // unless some error happened.
        assert(_eventFd >= 0);
        uint64_t const v = 1;
        auto const written = posix<::write, ExpectNonNegative>(_eventFd, &v, sizeof(v));
        SMOLIO_INVARIANT(sizeof(v) == written, "write wrote {} bytes instead {}",
                         written, sizeof(v));
    }

    void Dispatcher::drainEventFd()
    {
        assert(_eventFd >= 0);
        uint64_t result = 0;
        auto const read = posix<::read, ExpectNonNegative>(_eventFd, &result, sizeof(result));
        SMOLIO_INVARIANT(sizeof(result) == read, "read read {} bytes instead {}",
                         read, sizeof(result));
    }

    void Dispatcher::attach(Pollable & pollable)
    {
        SMOLIO_INVARIANT(pollable.fd() >= 0, "cannot attach invalid fd: {} ({})",
                         pollable.fd(), pollable.describe());

        // insert Pollable into the internal storage
        auto weak = pollable.weak_from_this();
        {
            std::unique_lock<std::mutex> lock(_pollablesMutex);
            _pollables.resize(std::max<size_t>(_pollables.size(), pollable.fd() + 1));
            _pollables[pollable.fd()] = std::move(weak);
        }

        // register Pollable's fd in epoll queue
        ::epoll_event event
        {
            .events = 0,
            .data = ::epoll_data{.fd = pollable.fd()},
        };
        posix<::epoll_ctl, ExpectZero>(_epollFd, EPOLL_CTL_ADD,
                                       pollable.fd(), &event);
    }

    void Dispatcher::detach(Pollable const & pollable) noexcept
    {
        int const fd = pollable.fd();
        if (fd >= 0 && _epollFd >= 0)
        {
            if (0 != ::epoll_ctl(_epollFd, EPOLL_CTL_DEL, fd, nullptr))
            {
                SMOLIO_ERROR("::epoll_ctl failed: {}", ::strerror(errno));
            }

            std::unique_lock<std::mutex> lock(_pollablesMutex);
            if (static_cast<size_t>(fd) < _pollables.size())
            {
                _pollables[fd].reset();
            }
        }
    }

    void Dispatcher::update(Pollable & pollable, uint32_t events)
    {
        assert(attached(pollable));

        uint32_t expected = pollable._events.load(std::memory_order_acquire);
        while (expected != events)
        {
            ::epoll_event event
            {
                .events = events,
                .data = ::epoll_data{.fd = pollable.fd()},
            };
            posix<::epoll_ctl, ExpectZero>(_epollFd, EPOLL_CTL_MOD,
                                           pollable.fd(), &event);

            if (pollable._events.compare_exchange_weak(expected, events,
                                                       std::memory_order_acq_rel,
                                                       std::memory_order_acquire))
            {
                break;
            }
        }
    }

    bool Dispatcher::attached(Pollable const & p) const
    {
        SMOLIO_INVARIANT(p.fd() >= 0, "bad fd: {} ({})", p.fd(), p.describe());
        size_t const index = static_cast<size_t>(p.fd());

        std::unique_lock<std::mutex> lock(_pollablesMutex);
        return index < _pollables.size() &&
               _pollables[index].lock() == p.shared_from_this();
    }

    template<typename T>
    void Dispatcher::setTimer(Timepoint deadline, T && data)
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

    void Dispatcher::setSleeper(Timepoint tp, Sleeper && sleeper)
    {
        setTimer(tp, std::move(sleeper));
    }

    ThreadPool & Dispatcher::currentThreadPool()
    {
        return ThreadPool::current();
    }

    Dispatcher::PeriodicToken Dispatcher::schedule(ThreadPool & threadPool,
                                                   PeriodicParams const & params,
                                                   PeriodicCallback callback)
    {
        auto result = std::make_shared<PeriodicInstance>(threadPool, params, std::move(callback));
        setTimer(result->deadline(), std::weak_ptr<PeriodicInstance>(result));
        return result;
    }

    void Dispatcher::run()
    {
        static constexpr int kMaxEvents = 128;
        ::epoll_event events[kMaxEvents];

        setWorking(true);
        Defer dropWorking([this] { setWorking(false); });

        std::vector<Timer> expired;
        while (working())
        {
            // calculate closest timer
            ::timespec timeout{1, 0};
            {
                std::unique_lock<std::mutex> lock(_timersMutex);
                _timers.calcDeadline(now(), timeout);
            }

            // run epoll wait
            int const count = ::epoll_pwait2(_epollFd, events, kMaxEvents, &timeout, nullptr);

            // fire expired timers
            auto const now = core::now();
            {
                expired.clear();
                std::unique_lock<std::mutex> lock(_timersMutex);
                while (_timers.topExpired(now))
                    expired.push_back(_timers.popTop());
            }

            for (auto const & timer : expired)
            {
                std::visit(Overloaded
                {
                    [this](std::weak_ptr<PeriodicInstance> const & wperiodic)
                    {
                        if (auto periodic = wperiodic.lock(); periodic)
                        {
                            ThreadPool & threadPool = periodic->threadPool();
                            threadPool.enqueue(wperiodic, periodic->callback());

                            periodic->increase();
                            if (!periodic->expired())
                            {
                                setTimer(periodic->deadline(), wperiodic);
                            }
                        }
                    },
                    [](Sleeper const & sleeper)
                    {
                        assert(sleeper.second);
                        sleeper.second->enqueue(sleeper.first);
                    },
                    [now](Pollable::Wptr const & wpollable)
                    {
                        if (auto pollable = wpollable.lock(); pollable)
                        {
                            ThreadPool & threadPool = pollable->_threadPool;
                            if (pollable->isEventsMode())
                            {
                                if (pollable->isEventsExpired(now))
                                {
                                    threadPool.enqueue(ThreadPool::Events{wpollable, 0, true});
                                }
                            }
                            else
                            {
                                if (pollable->isInputExpired(now))
                                {
                                    threadPool.enqueue(ThreadPool::Input{wpollable, true});
                                }

                                if (pollable->isOutputExpired(now))
                                {
                                    threadPool.enqueue(ThreadPool::Output{wpollable, true});
                                }
                            }
                        }
                    }
                }, timer);
            }

            // process handled descriptors
            if(-1 == count)
            {
                if (EINTR != errno) // EINTR is a signal or timeout, just skip it
                {
                    SMOLIO_THROW("epoll_wait failed ({}): {}",
                                 _epollFd, ::strerror(errno));
                }
            }
            else
            {
                for(int i = 0; i < count; ++i)
                {
                    ::epoll_event const & event = events[i];

                    // special case for _eventFd
                    if (event.data.fd == _eventFd)
                    {
                        drainEventFd();
                        continue;
                    }

                    // try fetch Pollable
                    Pollable::Sptr pollable = [this, &event]
                    {
                        std::unique_lock<std::mutex> lock(_pollablesMutex);
                        if (static_cast<size_t>(event.data.fd) < _pollables.size())
                        {
                            return _pollables[event.data.fd].lock();
                        }
                        return Pollable::Sptr{};
                    }();

                    // enqueue processing if Pollable is alive
                    if(pollable)
                    {
                        ThreadPool & threadPool = pollable->_threadPool;
                        if (pollable->isEventsMode())
                        {
                            threadPool.enqueue(ThreadPool::Events{pollable->weak_from_this(),
                                                                  event.events, false});
                        }
                        else
                        {
                            bool const isTerminal = event.events & (EPOLLERR | EPOLLHUP);

                            if ((event.events & EPOLLIN) || isTerminal)
                            {
                                threadPool.enqueue(ThreadPool::Input{pollable->weak_from_this(), false});
                            }

                            if ((event.events & EPOLLOUT) || isTerminal)
                            {
                                threadPool.enqueue(ThreadPool::Output{pollable->weak_from_this(), false});
                            }
                        }
                    }
                }
            }
        }
    }

    void Dispatcher::shutdown()
    {
        setWorking(false);
        notifyEventFd();
    }

    void Dispatcher::setWorking(bool newValue)
    {
        _working.store(newValue, std::memory_order_release);
        _working.notify_all();
    }
}
