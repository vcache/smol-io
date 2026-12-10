#pragma once

#include <smolio/core/errors.hpp>
#include <smolio/core/misc.hpp>

#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>

#include <cassert>
#include <format>
#include <iterator>
#include <string>
#include <utility>

namespace smolio::core
{
    // NOTE: this class is not non-blocking, therefore
    //       it's ctor will block the thread until resolution
    class NetDbAddrInfo
    {
        NetDbAddrInfo(NetDbAddrInfo const &) = delete;
        NetDbAddrInfo & operator=(NetDbAddrInfo const &) = delete;

    public:
        explicit NetDbAddrInfo(std::string const & node,
                               std::string const & service,
                               int domain = AF_UNSPEC,  // AF_UNIX, AF_INET, AF_INET6, etc
                               int socktype = 0,        // SOCK_STREAM, SOCK_DGRAM, etc
                               int protocol = 0,        // 0 for automaic, or IPPROTO_TCP/IPPROTO_UDP
                               int flags = 0)           // flags such as AI_PASSIVE
        {
            ::addrinfo hints{};
            ::memset(&hints, 0, sizeof(hints));
            hints.ai_family = domain;
            hints.ai_socktype = socktype;
            hints.ai_protocol = protocol;
            hints.ai_flags = flags;

            SMOLIO_INVARIANT(!node.empty(), "node (hostname or IP address) must not be empty; "
                             "specify an explicit address (e.g. \"0.0.0.0\", \"::\", or \"127.0.0.1\")");

            SMOLIO_INVARIANT(!service.empty(), "empty service name provided; port/service name "
                             "must be set explicitly for \"{}\"", node);

            ::addrinfo * result = nullptr;
            int const error = ::getaddrinfo(node.c_str(), service.c_str(), &hints, &result);
            SMOLIO_INVARIANT(0 == error, "::getaddrinfo failed for "
                             "node = \"{}\"; service = \"{}\": {}",
                             node, service, ::gai_strerror(error));
            _addrinfo = result;
        }

        ~NetDbAddrInfo()
        {
            if (_addrinfo) ::freeaddrinfo(_addrinfo);
        }

    public:
        NetDbAddrInfo(NetDbAddrInfo && other)
            : _addrinfo(std::exchange(other._addrinfo, nullptr))
        {}

        NetDbAddrInfo & operator=(NetDbAddrInfo && other)
        {
            NetDbAddrInfo tmp(std::move(other));
            std::swap(_addrinfo, tmp._addrinfo);
            return *this;
        }

    public:
        class Iterator
        {
        public:
            using iterator_category = std::forward_iterator_tag;
            using difference_type   = std::ptrdiff_t;
            using value_type        = ::addrinfo;
            using pointer           = ::addrinfo const *;
            using reference         = ::addrinfo const &;

            Iterator() = default;

            explicit Iterator(::addrinfo const * addrinfo)
                : _addrinfo(addrinfo)
            {}

            ::addrinfo const & operator*() const { assert(_addrinfo); return *_addrinfo; }

            ::addrinfo const * operator->() const { assert(_addrinfo); return _addrinfo; }

            Iterator & operator++()
            {
                assert(_addrinfo);
                _addrinfo = _addrinfo->ai_next;
                return *this;
            }

            Iterator operator++(int)
            {
                Iterator result(*this);
                assert(_addrinfo);
                _addrinfo = _addrinfo->ai_next;
                return result;
            }

            bool operator==(Iterator const & other) const = default;

        private:
            ::addrinfo const * _addrinfo = nullptr;
        };

    public:
        auto begin() const { return Iterator(_addrinfo); }
        auto end() const { return Iterator(nullptr); }

        using Value = ::addrinfo;

    private:
        ::addrinfo * _addrinfo = nullptr;
    };

    static_assert(std::forward_iterator<NetDbAddrInfo::Iterator>);
}
