#include <smolio/plugins/c-ares/resolver.hpp>

#include <plugins/c-ares/config.hpp>

#include <smolio/core/dispatcher.hpp>
#include <smolio/core/errors.hpp>
#include <smolio/core/logging.hpp>
#include <smolio/core/task.hpp>

#include <ares.h>
#include <sys/epoll.h>

#include <cassert>
#include <chrono>
#include <cstring>

namespace smolio::plugins::cares
{
    // Resolver::AresPollable

    // TODO: Resolver can be re-designed to work in edge-trigger mode,
    //       see ::ares_set_socket_functions()

    class Resolver::AresPollable
        : public core::Pollable
    {
    private:
        auto fetchEvents()
        {
            struct Awaitable
            {
                AresPollable           & _pollable;
                ::ares_channel_t const * _channel;

                bool await_ready() { return false; }

                bool await_suspend(std::coroutine_handle<> handle)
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
                    return _pollable.setEventsHandle(handle, deadline);
                }

                std::pair<uint32_t, bool> await_resume()
                {
                    return std::make_pair(_pollable.events(),
                                          _pollable.eventsTimedOut());
                }
            };

            clearEventsHandle();
            return Awaitable{*this, _resolver._channel.get()};
        }

    public:
        AresPollable(core::Dispatcher & dispatcher,
                     Resolver & resolver, int socketFd)
            : core::Pollable(dispatcher, resolver.threadPool(), socketFd)
            , _resolver(resolver)
            , _task(nullptr)
        {}

        ~AresPollable() { stop(); }

    public:
        void start()
        {
            _working.store(true, std::memory_order_release);
            _task = [](AresPollable & pollable) -> core::coro::Task<void>
            {
                while(pollable._working.load(std::memory_order_acquire))
                {
                    auto [events, timedOut] = co_await pollable.fetchEvents();

                    if (!pollable._working.load(std::memory_order_acquire))
                        break;

                    int const fd = pollable.fd();
                    if (timedOut)
                    {
                        ::ares_process_fd(pollable._resolver._channel.get(),
                                          ARES_SOCKET_BAD, ARES_SOCKET_BAD);
                    }
                    else if (0 != events)
                    {
                        ::ares_process_fd(pollable._resolver._channel.get(),
                            (events & (EPOLLIN | EPOLLERR | EPOLLHUP)) ? fd : ARES_SOCKET_BAD,
                            (events & (EPOLLOUT | EPOLLERR | EPOLLHUP)) ? fd : ARES_SOCKET_BAD);
                    }
                }
            }(*this);
            _task.runAsync(_resolver.threadPool());
        }

        void stop()
        {
            if (_working.exchange(false, std::memory_order_acq_rel))
            {
                setPollMode(PollMode::kNone);
                maybeResumeEvents(0, false);
                forgetFd(); // forget fd prematurely (before dtor), since
                            // Pollable's Sptr may be stored (in some
                            // internal structures, such as ThreadPool).
                // NOTE: stop() is called from sockStateCallback() which is
                //       called from ::ares_process_fd() which is called from
                //       ThreadPool::processElement() (that's why use_count > 1,
                //       and explicit stop() is neccesary and can't be replaced
                //       by dtor).
            }
        }

        void setModes(bool readable, bool writable)
        {
            setPollMode(true, readable, writable);
        }

        std::string describe() const override { return "c-ares request"; }

    private:
        Resolver             & _resolver;
        core::coro::Task<void> _task;
        std::atomic<bool>      _working = false;
    };

    // Resolver

    Resolver::Resolver(core::ThreadPool & threadPool,
                       core::Dispatcher & dispatcher,
                       Config const & config)
        : ModuleMaker(threadPool, dispatcher)
    {
        SMOLIO_INVARIANT(ARES_TRUE == ::ares_threadsafety(),
                         "expecting thread-safe c-ares");

        // prepare options
        ::ares_options options;
        std::memset(&options, 0, sizeof(options));
        options.sock_state_cb = sockStateCallback;
        options.sock_state_cb_data = this;

        std::vector<char *> domainPtrs;
        int const optmask = ARES_OPT_SOCK_STATE_CB |
                            configure(config, options, domainPtrs);

        // build c-ares channel
        int const status = ::ares_init_options(std::out_ptr(_channel), &options, optmask);
        SMOLIO_INVARIANT(ARES_SUCCESS == status, "ares_init_options failed: {}",
                         ::ares_strerror(status));

        configureChannel(config, _channel.get());
    }

    Resolver::~Resolver() {}

    // TODO: should be noexcept?
    void Resolver::sockStateCallback(void * data, ::ares_socket_t fd,
                                     int readable, int writable)
    {
        Resolver * resolver = reinterpret_cast<Resolver *>(data);
        assert(resolver);

        if (bool const shutdown = !readable && !writable;
            shutdown)
        {
            if (AresPollableSptr pollable = resolver->erasePollable(fd); pollable)
            {
                pollable->stop();
            }
        }
        else
        {
            // assuming only one thread can call sockStateCallback for
            // a given 'fd', so that, no lock is needed between
            // fetchPollable() and setPollable();
            // also assuming that _pollables vector is only grow;
            AresPollableSptr pollable = resolver->fetchPollable(fd);
            if (!pollable)
            {
                pollable = resolver->dispatcher().make<AresPollable>(*resolver, fd);
                resolver->setPollable(fd, pollable);
                pollable->start();
            }
            assert(pollable);
            pollable->setModes(readable, writable);
        }
    }

    void Resolver::ensurePollables(int fd)
    {
        assert(fd >= 0);
        _pollables.resize(std::max<size_t>(_pollables.size(), fd + 1));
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

    Resolver::AresPollableSptr Resolver::erasePollable(int fd)
    {
        SMOLIO_INVARIANT(fd >= 0, "bad fd: {}", fd);
        AresPollableSptr result;
        {
            std::unique_lock<std::mutex> lock(_pollablesMutex);
            if (static_cast<size_t>(fd) < _pollables.size())
                std::swap(result, _pollables[fd]);
        }
        return result;
    }

    // TODO: should be noexcept?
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
        else if (result)
        {
            ::ares_freeaddrinfo(result);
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
        ::ares_getaddrinfo(_channel.get(), node.c_str(), service.c_str(), &hints,
                           addrinfoCallback, &implBuffer);
    }

    void Resolver::onInit() {}

    void Resolver::onDestroy()
    {
        std::vector<AresPollableSptr> pollables;
        {
            std::unique_lock<std::mutex> lock(_pollablesMutex);
            pollables.swap(_pollables);
        }

        for (auto & pollable : pollables)
        {
            if (pollable)
            {
                pollable->stop();
            }
        }

#       ifndef NDEBUG
        {
            std::unique_lock<std::mutex> lock(_pollablesMutex);
            assert(_pollables.empty());
        }
#       endif
    }

    bool Resolver::isReady() const { return true; }

    int Resolver::configure(Config const & in, ::ares_options & out,
                            std::vector<char *> & domainPtrs)
    {
        int optmask = 0;

#       define SMOLIO_FLAG_HELPER(x) {#x, x}
        static const std::unordered_map<std::string, int> kFlagsMapping
        {
            SMOLIO_FLAG_HELPER(ARES_FLAG_USEVC),
            SMOLIO_FLAG_HELPER(ARES_FLAG_PRIMARY),
            SMOLIO_FLAG_HELPER(ARES_FLAG_IGNTC),
            SMOLIO_FLAG_HELPER(ARES_FLAG_NORECURSE),
            SMOLIO_FLAG_HELPER(ARES_FLAG_STAYOPEN),
            SMOLIO_FLAG_HELPER(ARES_FLAG_NOSEARCH),
            SMOLIO_FLAG_HELPER(ARES_FLAG_NOALIASES),
            SMOLIO_FLAG_HELPER(ARES_FLAG_NOCHECKRESP),
            SMOLIO_FLAG_HELPER(ARES_FLAG_EDNS),
            SMOLIO_FLAG_HELPER(ARES_FLAG_NO_DFLT_SVR),
            SMOLIO_FLAG_HELPER(ARES_FLAG_DNS0x20),
        };
#       undef SMOLIO_FLAG_HELPER

        auto toMs = [&](std::string_view name, std::chrono::nanoseconds ns)
        {
            using namespace std::chrono;
            auto const ms = duration_cast<milliseconds>(ns);
            if (auto const truncated = ns - ms;
                truncated != nanoseconds::zero())
            {
                SMOLIO_WARNING("field \"{}\" was truncated to milliseconds {}", name, ns);
            }
            return static_cast<int>(ms.count());
        };

        auto toSec = [&](std::string_view name, std::chrono::nanoseconds ns)
        {
            using namespace std::chrono;
            auto const sec = duration_cast<seconds>(ns);
            if (auto const truncated = ns - sec;
                truncated != nanoseconds::zero())
            {
                SMOLIO_WARNING("field \"{}\" was truncated to seconds: {}", name, ns);
            }
            return static_cast<size_t>(sec.count());
        };

        // flags
        if (in._flags)
        {
            for (std::string const & flag : *in._flags)
            {
                auto it = kFlagsMapping.find(flag);
                SMOLIO_INVARIANT(it != kFlagsMapping.cend(), "bad flag: \"{}\"", flag);
                out.flags |= it->second;
            }
            optmask |= ARES_OPT_FLAGS;
        }

        // timeout
        if (in._timeout)
        {
            out.timeout = toMs("timeout", *in._timeout);
            SMOLIO_INVARIANT(out.timeout > 0, "bad timeout value: {}", out.timeout);
            optmask |= ARES_OPT_TIMEOUTMS;
        }

        // tries
        if (in._tries)
        {
            out.tries = *in._tries;
            SMOLIO_INVARIANT(out.tries > 0, "bad tries value: {}", out.tries);
            optmask |= ARES_OPT_TRIES;
        }

        // ndots
        if (in._ndots)
        {
            out.ndots = *in._ndots;
            SMOLIO_INVARIANT(out.ndots >= 0, "bad ndots value: {}", out.ndots);
            optmask |= ARES_OPT_NDOTS;
        }

        // udp-port
        if (in._udpPort)
        {
            SMOLIO_INVARIANT(*in._udpPort > 0 && *in._udpPort <= 65535,
                             "bad udpPort value: {}", *in._udpPort);
            out.udp_port = static_cast<unsigned short>(*in._udpPort);
            optmask |= ARES_OPT_UDP_PORT;
        }

        // tcp-port
        if (in._tcpPort)
        {
            SMOLIO_INVARIANT(*in._tcpPort > 0 && *in._tcpPort <= 65535,
                             "bad tcpPort value: {}", *in._tcpPort);
            out.tcp_port = static_cast<unsigned short>(*in._tcpPort);
            optmask |= ARES_OPT_TCP_PORT;
        }

        // domains
        if (in._domains)
        {
            SMOLIO_INVARIANT(!in._domains->empty(),
                             "domains must not be empty");
            domainPtrs.reserve(in._domains->size());
            for (std::string const & domain : *in._domains)
            {
                domainPtrs.push_back(const_cast<char *>(domain.c_str()));
            }
            out.domains = domainPtrs.data();
            out.ndomains = static_cast<int>(domainPtrs.size());
            optmask |= ARES_OPT_DOMAINS;
        }

        // lookups
        if (in._lookups)
        {
            SMOLIO_INVARIANT(!in._lookups->empty(),
                             "lookups must not be empty");
            out.lookups = const_cast<char *>(in._lookups->c_str());
            optmask |= ARES_OPT_LOOKUPS;
        }

        // socket-send-buffer-size
        if (in._socketSendBufferSize)
        {
            out.socket_send_buffer_size = *in._socketSendBufferSize;
            SMOLIO_INVARIANT(out.socket_send_buffer_size > 0,
                             "bad socketSendBufferSize value: {}",
                             out.socket_send_buffer_size);
            optmask |= ARES_OPT_SOCK_SNDBUF;
        }

        // socket-receive-buffer-size
        if (in._socketReceiveBufferSize)
        {
            out.socket_receive_buffer_size = *in._socketReceiveBufferSize;
            SMOLIO_INVARIANT(out.socket_receive_buffer_size > 0,
                             "bad socketReceiveBufferSize value: {}",
                             out.socket_receive_buffer_size);
            optmask |= ARES_OPT_SOCK_RCVBUF;
        }

        // ednspsz
        if (in._ednspsz)
        {
            out.ednspsz = *in._ednspsz;
            SMOLIO_INVARIANT(out.ednspsz > 0, "bad ednspsz value: {}", out.ednspsz);
            optmask |= ARES_OPT_EDNSPSZ;
        }

        // resolve-conf-path
        if (in._resolveConfPath)
        {
            SMOLIO_INVARIANT(!in._resolveConfPath->empty(),
                             "resolveConfPath must not be empty");
            out.resolvconf_path = const_cast<char *>(in._resolveConfPath->c_str());
            optmask |= ARES_OPT_RESOLVCONF;
        }

        // hosts-path
        if (in._hostsPath)
        {
            SMOLIO_INVARIANT(!in._hostsPath->empty(),
                             "hostsPath must not be empty");
            out.hosts_path = const_cast<char *>(in._hostsPath->c_str());
            optmask |= ARES_OPT_HOSTS_FILE;
        }

        // udp-max-queries
        if (in._udpMaxQueries)
        {
            out.udp_max_queries = *in._udpMaxQueries;
            SMOLIO_INVARIANT(out.udp_max_queries > 0,
                             "bad udpMaxQueries value: {}", out.udp_max_queries);
            optmask |= ARES_OPT_UDP_MAX_QUERIES;
        }

        // max-timeout
        if (in._maxTimeout)
        {
            out.maxtimeout = toMs("max-timeout", *in._maxTimeout);
            SMOLIO_INVARIANT(out.maxtimeout > 0,
                             "bad maxTimeout value: {}", out.maxtimeout);
            optmask |= ARES_OPT_MAXTIMEOUTMS;
        }


        // qcache-max-ttl
        if (in._qcacheMaxTtl)
        {
            out.qcache_max_ttl = toSec("qcache-max-ttl", *in._qcacheMaxTtl);
            optmask |= ARES_OPT_QUERY_CACHE;
        }

        // failover-options
        if (in._failoverOptions)
        {
            out.server_failover_opts.retry_chance = in._failoverOptions->_retryChance;
            out.server_failover_opts.retry_delay = in._failoverOptions->_retryDelay;
            optmask |= ARES_OPT_SERVER_FAILOVER;
        }

        return optmask;
    }

    void Resolver::configureChannel(Config const & in, ::ares_channel_t * channel)
    {
        assert(channel);

        // servers
        if (in._servers)
        {
            SMOLIO_INVARIANT(!in._servers->empty(), "servers must not be empty");
            std::string serversCsv;
            for (size_t i = 0; i < in._servers->size(); ++i)
            {
                if (i > 0) serversCsv += ',';
                serversCsv += (*in._servers)[i];
            }
            int const status = ::ares_set_servers_ports_csv(channel, serversCsv.c_str());
            SMOLIO_INVARIANT(ARES_SUCCESS == status,
                             "ares_set_servers_ports_csv failed: {}",
                             ::ares_strerror(status));
        }

        // sortlist
        if (in._sortlist)
        {
            SMOLIO_INVARIANT(!in._sortlist->empty(), "sortlist must not be empty");
            std::string sortlistStr;
            for (size_t i = 0; i < in._sortlist->size(); ++i)
            {
                if (i > 0) sortlistStr += ' ';
                sortlistStr += (*in._sortlist)[i];
            }
            int const status = ::ares_set_sortlist(channel, sortlistStr.c_str());
            SMOLIO_INVARIANT(ARES_SUCCESS == status,
                             "ares_set_sortlist failed: {}",
                             ::ares_strerror(status));
        }
    }
}
