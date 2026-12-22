#pragma once

#if !defined(SMOLIO_HAS_CARES)
#   error "c-ares support is disabled or the library wasn't found"
#endif

#include <smolio/core/errors.hpp>
#include <smolio/core/module.hpp>
#include <smolio/plugins/c-ares/addr-info.hpp>

#include <ares.h> // TODO: maybe move that into .cpp-file

#include <coroutine>
#include <memory>
#include <mutex>
#include <vector>

namespace smolio::core { class ThreadPool; }

namespace smolio::plugins::cares
{
    class ResolverPlugin; // private class
    struct Config;

    class Resolver final
        : public core::ModuleMaker<Resolver>
    {
    public:
        // Leaked implementation detail :'(. Please ignore it.
        struct ImplBuffer
        {
            core::ThreadPool      & _threadPool;
            AddrInfo                _addrInfo{};
            std::coroutine_handle<> _handle{};
            int                     _status = 0;
        };

        // Must be called with co_await.
        // The call is thread-safe.
        // Will be executed in the current ThreadPool.
        auto resolve(std::string node,      // copy to avoid dangling ref
                     std::string service,   // copy to avoid dangling ref
                     int family = AF_UNSPEC,// AF_*
                     int socktype = 0,      // SOCK_*
                     int protocol = 0,      // IPPROTO_*
                     int flags = 0)         // ARES_AI_*
        {
            struct Awaitable
            {
                Resolver  & _resolver;
                std::string _node;
                std::string _service;
                int         _family = 0;
                int         _socktype = 0;
                int         _protocol = 0;
                int         _flags = 0;

                ImplBuffer  _buffer{_resolver.threadPool()};

                bool await_ready() { return false; }
                void await_suspend(std::coroutine_handle<> handle)
                {
                    _buffer._handle = handle;
                    _resolver.resolve(_node, _service, _family, _socktype,
                                      _protocol, _flags, _buffer);
                }
                AddrInfo await_resume()
                {
                    SMOLIO_INVARIANT(ARES_SUCCESS == _buffer._status,
                                     "ares getaddrinfo failed: {}",
                                     ::ares_strerror(_buffer._status));
                    return std::move(_buffer._addrInfo);
                }
            };

            return Awaitable{*this, std::move(node), std::move(service),
                             family, socktype, protocol, flags};
        }

    public:
        ~Resolver() override;

    private:
        Resolver(core::ThreadPool & threadPool,
                 core::Dispatcher & dispatcher,
                 Config const & config);
        void onInit() override;
        void onDestroy() override;
        bool isReady() const;

        void resolve(std::string const & node,
                     std::string const & service,
                     int family, int socktype,
                     int protocol, int flags,
                     ImplBuffer & implBuffer);

        class AresPollable;
        using AresPollableSptr = std::shared_ptr<AresPollable>;

        void ensurePollables(int fd); // thread-unsafe !
        AresPollableSptr fetchPollable(int fd);
        void setPollable(int fd, AresPollableSptr const &);
        AresPollableSptr erasePollable(int fd);

        static void sockStateCallback(void *, ::ares_socket_t, int, int);
        static void addrinfoCallback(void *, int, int, ::ares_addrinfo *);

        static int configure(Config const &, ::ares_options &, std::vector<char *> &);
        static void configureChannel(Config const &, ::ares_channel);

    private:
        struct AresDestroy
        {
            void operator()(::ares_channel_t * p) const noexcept { ::ares_destroy(p); }
        };

        using AresPollables = std::vector<AresPollableSptr>;
        using AresChannelUptr = std::unique_ptr<::ares_channel_t, AresDestroy>;

        AresChannelUptr    _channel;
        AresPollables      _pollables;
        std::mutex         _pollablesMutex;

        friend class ResolverPlugin;
        friend class ImplBuffer;
        friend class AresPollable;
    };
}
