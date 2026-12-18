#include <smolio/plugins/c-ares/resolver.hpp>

#include <smolio/core/dispatcher.hpp>
#include <smolio/core/coro/task.hpp>
#include <smolio/core/errors.hpp>

#include <ares.h>
#include <sys/epoll.h>

#include <cassert>
#include <cstring>

namespace smolio::plugins::cares
{
    // Resolver::AresPollable

    class Resolver::AresPollable
        : public core::Pollable
    {
    private:
        auto fetchEvents()
        {
            struct Awaitable
            {
                AresPollable         & _pollable;
                ::ares_channel const & _channel;

                bool await_ready() { return false; }

                void await_suspend(std::coroutine_handle<> handle)
                {
                    ::timeval tv;
                    core::Timepoint deadline = core::kNever;
                    if (nullptr != ::ares_timeout(_channel, nullptr /* maxtv */, &tv))
                    {
                        using namespace std::chrono;
                        auto const timeout = duration_cast<core::Duration>(
                            seconds(tv.tv_sec) + microseconds(tv.tv_usec));
                        deadline = core::now() + timeout;
                    }
                    _pollable.setEventsHandle(handle, deadline);
                }

                std::pair<uint32_t, bool> await_resume()
                {
                    return std::make_pair(_pollable.events(),
                                          _pollable.eventsTimedOut());
                }
            };

            clearEventsHandle();
            return Awaitable{*this, _resolver._channel};
        }

    public:
        AresPollable(core::Dispatcher & dispatcher,
                     Resolver & resolver, int socketFd)
            : core::Pollable(dispatcher, resolver.threadPool(), socketFd)
            , _resolver(resolver)
            , _task([this] -> core::coro::Task<void>
                {
                    // TODO: will dtor stop it safely ??
                    while(true) // will be stopped by dtor
                    {
                        auto [events, timedOut] = co_await fetchEvents();

                        if (timedOut)
                        {
                            ::ares_process_fd(_resolver._channel, ARES_SOCKET_BAD, ARES_SOCKET_BAD);
                        }
                        else if (0 != events)
                        {
                            ::ares_process_fd(_resolver._channel,
                                (events & (EPOLLIN | EPOLLERR | EPOLLHUP)) ? fd() : ARES_SOCKET_BAD,
                                (events & (EPOLLOUT | EPOLLERR | EPOLLHUP)) ? fd() : ARES_SOCKET_BAD);
                        }
                    }
                }())
        {
            _task.runAsync(resolver.threadPool());
        }

        void setModes(bool readable, bool writable)
        {
            setPollMode(true, readable, writable);
        }

        std::string describe() const override { return "c-ares request"; }

    private:
        Resolver             & _resolver;
        core::coro::Task<void> _task;
    };

    // Resolver

    Resolver::Resolver(core::ThreadPool & threadPool,
                       core::Dispatcher & dispatcher)
        : ModuleMaker(threadPool, dispatcher)
    {
        SMOLIO_INVARIANT(ARES_TRUE == ::ares_threadsafety(),
                         "expecting thread-safe c-ares");

        // TODO: config timeouts, attempts etc

        // prepare options
        ::ares_options options;
        std::memset(&options, 0, sizeof(options));
        options.sock_state_cb = sockStateCallback;
        options.sock_state_cb_data = this;

        // build c-ares channel
        int const status = ::ares_init_options(&_channel, &options, ARES_OPT_SOCK_STATE_CB);
        SMOLIO_INVARIANT(ARES_SUCCESS == status, "ares_init_options failed: {}",
                         ::ares_strerror(status));
    }

    Resolver::~Resolver()
    {
        {
            std::unique_lock<std::mutex> lock(_pollablesMutex);
            _pollables.clear();
        }

        ::ares_destroy(_channel);
    }

    void Resolver::sockStateCallback(void * data, ::ares_socket_t fd,
                                     int readable, int writable)
    {
        Resolver * resolver = reinterpret_cast<Resolver *>(data);
        assert(resolver);

        // assuming only one thread can call sockStateCallback for
        // a given 'fd', so that, no lock is needed between
        // fetchPollable() and setPollable();
        AresPollableSptr pollable = resolver->fetchPollable(fd);
        if (!pollable)
        {
            pollable = resolver->dispatcher().make<AresPollable>(*resolver, fd);
            resolver->setPollable(fd, pollable);
        }

        pollable->setModes(readable, writable);
        if (!readable && !writable)
        {
            resolver->erasePollable(fd);
        }
    }

    void Resolver::ensurePollables(int fd)
    {
        assert(fd >= 0);
        if (_pollables.size() <= static_cast<size_t>(fd))
        {
            _pollables.resize(std::max<size_t>(_pollables.size(), fd + 1));
        }
    }

    Resolver::AresPollableSptr Resolver::fetchPollable(int fd)
    {
        SMOLIO_INVARIANT(fd >= 0, "bad fd: {}", fd);
        std::unique_lock<std::mutex> lock(_pollablesMutex);
        ensurePollables(fd);
        return _pollables[fd];
    }

    void Resolver::setPollable(int fd, AresPollableSptr const & pollable)
    {
        SMOLIO_INVARIANT(fd >= 0, "bad fd: {}", fd);
        std::unique_lock<std::mutex> lock(_pollablesMutex);
        ensurePollables(fd);
        _pollables[fd] = pollable;
    }

    void Resolver::erasePollable(int fd)
    {
        SMOLIO_INVARIANT(fd >= 0, "bad fd: {}", fd);
        std::unique_lock<std::mutex> lock(_pollablesMutex);
        if (static_cast<size_t>(fd) < _pollables.size())
            _pollables[fd].reset();
    }

    void Resolver::addrinfoCallback(void * arg, int status, int /*timeouts*/,
                                    ::ares_addrinfo * result)
    {
        auto * buffer = reinterpret_cast<Resolver::ImplBuffer *>(arg);
        assert(buffer);

        buffer->_status = status;
        if (ARES_SUCCESS == status)
        {
            buffer->_addrInfo = AddrInfo(result);
        }

        assert(buffer->_handle);
        buffer->_threadPool.enqueue(buffer->_handle);
    }

    void Resolver::resolve(std::string const & node,
                           std::string const & service,
                           int family, int socktype,
                           int protocol, int flags,
                           ImplBuffer & implBuffer)
    {
        ::ares_addrinfo_hints hints;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = family;
        hints.ai_socktype = socktype;
        hints.ai_protocol = protocol;
        hints.ai_flags = flags;

        SMOLIO_INVARIANT(!node.empty(), "node (hostname or IP address) must not be empty; "
                         "specify an explicit address (e.g. \"0.0.0.0\", \"::\", or \"127.0.0.1\")");

        SMOLIO_INVARIANT(!service.empty(), "empty service name provided; port/service name "
                         "must be set explicitly for \"{}\"", node);

        assert(ARES_TRUE == ::ares_threadsafety());
        ::ares_getaddrinfo(_channel, node.c_str(), service.c_str(), &hints,
                           addrinfoCallback, &implBuffer);
    }

    void Resolver::onInit() {}
    void Resolver::onDestroy() {}
    bool Resolver::isReady() const { return true; }
}