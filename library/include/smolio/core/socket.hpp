#pragma once

#include <smolio/core/errors.hpp>
#include <smolio/core/formatters.hpp>
#include <smolio/core/generic-fd.hpp>
#include <smolio/core/misc.hpp>
#include <smolio/core/task.hpp>

#include <netinet/in.h>
#include <sys/socket.h>

#include <cerrno>
#include <cstring>
#include <format>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <vector>

namespace smolio::core::coro
{
    class Socket
        : public GenericFd
    {
        constexpr static int kFlags = SOCK_NONBLOCK | SOCK_CLOEXEC;

        template<typename AddrInfo>
        class Errors
        {
        public:
            Errors() { _store.reserve(16); }

            std::string join() const
            {
                std::string result;
                for (auto const & [error, func, ai] : _store)
                {
                    assert(ai);
                    if (!result.empty()) result += "; ";
                    result += std::format("{} ({}): {}", *ai, func, ::strerror(error));
                }
                return result;
            }

            template<typename... Args>
            void emplace_back(Args && ... args)
            {
                _store.emplace_back(std::forward<Args>(args)...);
            }

        private:
            using Element = std::tuple<int /* errno */,
                                       char const * /* function */,
                                       typename AddrInfo::Value const * /* ai */>;
            using Store = std::vector<Element>;

            Store _store;
        };

    public:
        using Sptr = std::shared_ptr<Socket>;
        using Wptr = std::weak_ptr<Socket>;

    protected:
        template<typename SockAddr>
        explicit Socket(Dispatcher & dispatcher,
                        ThreadPool & threadPool,
                        int fd, SockAddr const * addr,
                        socklen_t addrlen,
                        socket::Mode mode,
                        socket::Type type)
            : GenericFd(dispatcher, threadPool, fd)
            , _mode(mode)
            , _type(type)
        {
            SMOLIO_INVARIANT(addrlen <= sizeof(_address),
                             "too large addrlen: {} > {}",
                             addrlen, sizeof(_address));
            SMOLIO_INVARIANT(nullptr != addr && 0 != addrlen,
                             "no addr provided: {}/{}",
                             addr ? "empty" : "non-empty", addrlen);

            ::memset(&_address, 0, sizeof(_address));
            std::memcpy(&_address, addr, addrlen);
        }

    public:
        std::string describe() const override
        {
            return std::format("socket ({} {}), {}", _mode, _address, _type);
        }

        /**
         * The address of client, server or bound location
         * (depending on socket's use case).
         * */
        ::sockaddr_storage const & address() const { return _address; }

        socket::Type const & type() const { return _type; }

    public:
        template<typename T>
        void setSockOpt(int level, int optname, T value)
        {
            posix<::setsockopt, ExpectZero>(fd(), level, optname,
                                            &value, sizeof(T));
        }

        template<typename T>
        T getSockOpt(int level, int optname) const
        {
            T result = T();
            socklen_t len = sizeof(T);
            posix<::getsockopt, ExpectZero>(fd(), level, optname,
                                            &result, &len);
            return result;
        }

    public:
        // Returns 0 in case of succees,
        // otherwise an error code (same as in errno).
        // Must be called with co_await.
        auto connect(::sockaddr const * addr, socklen_t addrlen,
                     Timepoint deadline = kNever)
        {
            struct ConnectAwaitable
            {
                int tryConnect() const
                {
                    int result = EINTR;
                    while (EINTR == result)
                    {
                        result = (0 == ::connect(_socket.fd(), _addr, _addrlen))
                               ? 0 : errno;
                    }
                    return result;
                }

                bool await_ready()
                {
                    _errno = tryConnect();
                    return EINPROGRESS != _errno;
                }

                // NOTE: since the socket is in edge-mode, some events may happen between
                //       connect(2) and _socket.setOutputHandle(). If _socket has resume
                //       attempts (w/o a coroutine), then should un-suspend immediately.

                bool await_suspend(std::coroutine_handle<> handle)
                {
                    _socket.clearOutputHandle();
                    _socket.setPollMode(PollMode::kEdgeOutput);
                    return _socket.setOutputHandle(handle, _deadline);
                }

                int await_resume()
                {
                    SMOLIO_INVARIANT(!_socket.outputTimedOut(), "timeout!");
                    if (EINPROGRESS == _errno)
                    {
                        int const err = _socket.getSockOpt<int>(SOL_SOCKET, SO_ERROR);
                        if (0 != err) return err;

                        ::sockaddr_storage ss{};
                        ::socklen_t len = sizeof(ss);
                        if (0 != ::getpeername(_socket.fd(), reinterpret_cast<::sockaddr *>(&ss), &len))
                        {
                            return errno != 0 ? errno : ENOTCONN;
                        }
                        return 0;
                    }
                    return _errno;
                }

                Socket           & _socket;
                ::sockaddr const * _addr = nullptr;
                socklen_t const    _addrlen = 0;
                Timepoint const    _deadline = kNever;
                int                _errno = 0;
            };

            return ConnectAwaitable{*this, addr, addrlen, deadline};
        }

        // Create a new socket, attach to Dispatcher and connect (in a given ThreadPool);
        // Refs to dispatcher and addrInfo must stay alive until Task is done!
        // Must be called with co_await.
        template<typename AddrInfo>
        static Task<Socket::Sptr> connect(ThreadPool & threadPool,
                                          Dispatcher & dispatcher,
                                          AddrInfo const & addrInfo,
                                          Timepoint deadline = kNever)
        {
            Errors<AddrInfo> errors;
            for(auto const & ai : addrInfo)
            {
                SMOLIO_INVARIANT(now() < deadline, "timeout!");

                // try create socket
                int const sockFd = ::socket(ai.ai_family, ai.ai_socktype | kFlags, ai.ai_protocol);
                if (-1 == sockFd)
                {
                    errors.emplace_back(errno, "::socket", &ai);
                    continue;
                }

                // allocate Pollable and attach to Dispatcher
                Socket::Sptr socket = dispatcher.make<Socket>(
                    threadPool, sockFd, ai.ai_addr, ai.ai_addrlen, socket::Mode::kOutbound,
                    socket::Type{ai.ai_family, ai.ai_socktype, ai.ai_protocol});

                // perform async connect
                int const result = co_await socket->connect(ai.ai_addr, ai.ai_addrlen, deadline);
                if (0 == result) co_return socket;
                errors.emplace_back(result, "::connect", &ai);
            }

            // if the creation failed after all attempts
            SMOLIO_THROW("failed to connect: {}", errors.join());
        }

        template<typename AddrInfo>
        static Task<Socket::Sptr> connect(ThreadPool & threadPool,
                                          Dispatcher & dispatcher,
                                          AddrInfo const & addrInfo,
                                          Duration timeout)
        {
            return connect(threadPool, dispatcher, addrInfo, deadlineOf(timeout));
        }

        // Create a new socket, attach to Dispatcher and connect (in the current ThreadPool);
        // Refs to dispatcher and addrInfo must stay alive until Task is done!
        // Must be called with co_await.
        template<typename AddrInfo>
        static Task<Socket::Sptr> connect(Dispatcher & dispatcher,
                                          AddrInfo const & addrInfo,
                                          Timepoint deadline = kNever)
        {
            return connect(Dispatcher::currentThreadPool(),
                           dispatcher, addrInfo, deadline);
        }

        template<typename AddrInfo>
        static Task<Socket::Sptr> connect(Dispatcher & dispatcher,
                                          AddrInfo const & addrInfo,
                                          Duration timeout)
        {
            return connect(dispatcher, addrInfo, deadlineOf(timeout));
        }

    public:
        // Create a new socket, bind, listen and attach to Dispatcher (in a given ThreadPool).
        // Refs to dispatcher, threadPool and addrInfo must stay alive until Task is done!
        // The socket will be attached to Dispatcher.
        template<typename AddrInfo>
        static Socket::Sptr bindAndListen(Dispatcher & dispatcher,
                                          ThreadPool & threadPool,
                                          AddrInfo const & addrInfo,
                                          bool reuseAddr = true,
                                          bool v6Only = false)
        {
            Errors<AddrInfo> errors;
            for(auto const & ai : addrInfo)
            {
                // try create socket
                int const sockFd = ::socket(ai.ai_family, ai.ai_socktype | kFlags, ai.ai_protocol);
                if (-1 == sockFd)
                {
                    errors.emplace_back(errno, "::socket", &ai);
                    continue;
                }

                // allocate Pollable
                Socket::Sptr socket = dispatcher.make<Socket>(
                    threadPool, sockFd, ai.ai_addr, ai.ai_addrlen, socket::Mode::kAcceptor,
                    socket::Type{ai.ai_family, ai.ai_socktype, ai.ai_protocol});

                // setup options
                if (reuseAddr)
                    socket->setSockOpt<int>(SOL_SOCKET, SO_REUSEADDR, 1);

                if (AF_INET6 == ai.ai_family && v6Only)
                    socket->setSockOpt<int>(IPPROTO_IPV6, IPV6_V6ONLY, 1);

                // try to bind
                if (0 != ::bind(socket->fd(), ai.ai_addr, ai.ai_addrlen))
                {
                    errors.emplace_back(errno, "::bind", &ai);
                    continue;
                }

                // try to listen
                if (0 != ::listen(socket->fd(), SOMAXCONN))
                {
                    errors.emplace_back(errno, "::listen", &ai);
                    continue;
                }

                // return
                return socket;
            }

            // if the creation failed after all attempts
            SMOLIO_THROW("failed to bind and listen: {}", errors.join());
        }

        // Just as bindAndListen(ThreadPool &, ...), but the Socket will be bound
        // to the current ThreadPool.
        template<typename AddrInfo>
        static Socket::Sptr bindAndListen(Dispatcher & dispatcher,
                                          AddrInfo const & addrInfo,
                                          bool reuseAddr = true,
                                          bool v6Only = false)
        {
            return bindAndListen(dispatcher, Dispatcher::currentThreadPool(), addrInfo,
                                 reuseAddr, v6Only);
        }

    public:
        // Accept an incoming connection. Should be called after the Socket
        // has been created by bindAndListen().
        // Newly created Socket will be bound to a given ThreadPool.
        // It will be attached to Dispatcher.
        // Ref to threadPoll must stay alive until Task is done!
        // Throws in case of error or broken socket.
        // May return nullptr which should be re-tried.
        // Must be called with co_await.
        auto maybeAccept(ThreadPool & threadPool)
        {
            struct AcceptAwaitable
            {
                int tryAccept()
                {
                    auto * sa = reinterpret_cast<::sockaddr *>(&_acceptedAddr);
                    int result = -1;
                    do
                    {
                        ::socklen_t len = sizeof(_acceptedAddr);
                        result = ::accept4(_acceptor.fd(), sa, &len, kFlags);
                    } while(-1 == result && EINTR == errno);
                    return result;
                }

                bool await_ready()
                {
                    _acceptedFd = tryAccept();
                    _errno = errno;
                    return _acceptedFd >= 0 || (EAGAIN != errno && EWOULDBLOCK != errno);
                }

                // NOTE: since the socket is in edge-mode, some events may happen between
                //       accept(2) and _acceptor.setInputHandle(). If _acceptor has resume
                //       attempts (w/o a coroutine), then should un-suspend immediately.

                bool await_suspend(std::coroutine_handle<> handle)
                {
                    return _acceptor.setInputHandle(handle);
                }

                Socket::Sptr await_resume()
                {
                    if (_acceptedFd < 0 && (EAGAIN == _errno || EWOULDBLOCK == _errno))
                    {
                        _acceptedFd = tryAccept();
                        _errno = errno;
                    }

                    if (_acceptedFd >= 0)
                    {
                        return _acceptor.dispatcher().make<Socket>(
                            _threadPool, _acceptedFd, &_acceptedAddr,
                            sizeof(_acceptedAddr), socket::Mode::kIncoming,
                            _acceptor.type());
                    }
                    else if (EAGAIN == _errno || EWOULDBLOCK == _errno || ECONNABORTED == _errno)
                    {
                        return {}; // non-terminal case, can be to retried
                    }

                    SMOLIO_THROW("::accept4 failed: {}", ::strerror(_errno));
                }

                Socket &           _acceptor;
                ThreadPool &       _threadPool;
                int                _acceptedFd = -1;
                int                _errno = 0;
                ::sockaddr_storage _acceptedAddr{};
            };

            // ensure polling mode (zero cost if didn't change)
            clearInputHandle();
            setPollMode(PollMode::kEdgeInput);

            return AcceptAwaitable{*this, threadPool};
        }

        // Just as accept(ThreadPool &), but new Sockets will be bound
        // to the current ThreadPool.
        auto maybeAccept()
        {
            return maybeAccept(Dispatcher::currentThreadPool());
        }

        // Just like maybeAccept(ThreadPool &) but never returns nullptr.
        Task<Socket::Sptr> accept(ThreadPool & threadPool)
        {
            while(true)
            {
                Socket::Sptr result = co_await maybeAccept(threadPool);
                if (result) co_return result;
            }
            SMOLIO_THROW("not sure how it is possible");
        }

        // Just like maybeAccept() but never returns nullptr.
        Task<Socket::Sptr> accept()
        {
            while(true)
            {
                Socket::Sptr result = co_await maybeAccept();
                if (result) co_return result;
            }
            SMOLIO_THROW("not sure how it is possible");
        }

    private:
        ::sockaddr_storage _address{};
        socket::Mode const _mode = socket::Mode::kOutbound;
        socket::Type const _type{};
    };
}
