#pragma once

#include <smolio/core/errors.hpp>
#include <smolio/core/misc.hpp>

#include <arpa/inet.h>
#include <sys/types.h>  // before socket.h
#include <sys/socket.h> // before netdb.h
#include <sys/un.h>

#include <netdb.h>

#include <cassert>
#include <format>
#include <string>
#include <string_view>

namespace smolio::core::coro::socket
{
    enum class Mode
    {
        kOutbound,
        kAcceptor,
        kIncoming,
    };

    struct Type
    {
        int _family = 0;
        int _socktype = 0;
        int _protocol = 0;
    };

    constexpr std::string_view familyToString(int family) noexcept
    {
        switch (family)
        {
            case AF_UNSPEC: return "AF_UNSPEC";
            case AF_INET:   return "AF_INET";
            case AF_INET6:  return "AF_INET6";
#           ifdef AF_UNIX
            case AF_UNIX:   return "AF_UNIX";
#           endif
            default:        return "AF_UNKNOWN";
        }
    }

    constexpr std::string_view socktypeToString(int socktype) noexcept
    {
        switch (socktype)
        {
            case 0:              return "ANY";
            case SOCK_STREAM:    return "SOCK_STREAM";
            case SOCK_DGRAM:     return "SOCK_DGRAM";
            case SOCK_RAW:       return "SOCK_RAW";
            case SOCK_SEQPACKET: return "SOCK_SEQPACKET";
            default:             return "SOCK_UNKNOWN";
        }
    }

    constexpr std::string_view protocolToString(int protocol) noexcept
    {
        switch (protocol)
        {
            case 0:              return "DEFAULT";
            case IPPROTO_TCP:    return "IPPROTO_TCP";
            case IPPROTO_UDP:    return "IPPROTO_UDP";
            case IPPROTO_ICMP:   return "IPPROTO_ICMP";
            case IPPROTO_ICMPV6: return "IPPROTO_ICMPV6";
            default:             return "IPPROTO_UNKNOWN";
        }
    }
}

template <>
struct std::formatter<::smolio::core::coro::socket::Mode>
    : public std::formatter<std::string>
{
    auto format(::smolio::core::coro::socket::Mode mode,
                std::format_context & ctx) const
    {
        using namespace ::smolio::core::coro::socket;
        switch(mode)
        {
            case Mode::kOutbound:
                return std::formatter<std::string>::format("outbound to", ctx);

            case Mode::kAcceptor:
                return std::formatter<std::string>::format("acceptor at", ctx);

            case Mode::kIncoming:
                return std::formatter<std::string>::format("incoming from", ctx);
        }
        SMOLIO_THROW("unexpected socket mode: {}", static_cast<int>(mode));
    }
};


template <>
struct std::formatter<::smolio::core::coro::socket::Type>
    : public std::formatter<std::string>
{
    auto format(::smolio::core::coro::socket::Type const & type,
                std::format_context & ctx) const
    {
        using namespace ::smolio::core::coro::socket;
        return std::format_to(ctx.out(), "{} {} {}",
                              familyToString(type._family),
                              socktypeToString(type._socktype),
                              protocolToString(type._protocol));
    }
};

template <>
struct std::formatter<::sockaddr_un>
    : public std::formatter<std::string>
{
    auto format(::sockaddr_un const & addr,
                std::format_context & ctx) const
    {
        assert(addr.sun_family == AF_UNIX);
        size_t const pathLen = ::strnlen(addr.sun_path, sizeof(addr.sun_path));
        return std::formatter<std::string>::format(
            std::string(addr.sun_path, pathLen), ctx);
    }
};

template <>
struct std::formatter<::sockaddr_in>
    : public std::formatter<std::string>
{
    auto format(::sockaddr_in const & addr,
                std::format_context & ctx) const
    {
        using namespace ::smolio::core;
        char buffer[INET_ADDRSTRLEN] = {0};
        posix<::inet_ntop, ExpectNonNull>(addr.sin_family,
                                          &addr.sin_addr,
                                          buffer, sizeof(buffer));
        return std::format_to(ctx.out(), "{}:{}",
                              buffer, ::ntohs(addr.sin_port));
    }
};

template <>
struct std::formatter<::sockaddr_in6>
    : public std::formatter<std::string>
{
    auto format(::sockaddr_in6 const & addr,
                std::format_context & ctx) const
    {
        using namespace ::smolio::core;
        char buffer[INET6_ADDRSTRLEN] = {0};
        posix<::inet_ntop, ExpectNonNull>(addr.sin6_family,
                                          &addr.sin6_addr,
                                          buffer, sizeof(buffer));
        return std::format_to(ctx.out(), "[{}]:{}",
                              buffer, ::ntohs(addr.sin6_port));
    }
};

template <>
struct std::formatter<::addrinfo>
    : public std::formatter<std::string>
{
    auto format(::addrinfo const & addr,
                std::format_context & ctx) const
    {
        switch(addr.ai_family)
        {
            case AF_UNSPEC:
                return std::format_to(ctx.out(), "unspec");

            case AF_UNIX:
                SMOLIO_INVARIANT(nullptr != addr.ai_addr, "empty ai_addr");
                return std::format_to(ctx.out(), "unix:{}",
                                      reinterpret_cast<::sockaddr_un const &>(*addr.ai_addr));

            case AF_INET:
                SMOLIO_INVARIANT(nullptr != addr.ai_addr, "empty ai_addr");
                return std::format_to(ctx.out(), "{}",
                                      reinterpret_cast<::sockaddr_in const &>(*addr.ai_addr));

            case AF_INET6:
                SMOLIO_INVARIANT(nullptr != addr.ai_addr, "empty ai_addr");
                return std::format_to(ctx.out(), "{}",
                                      reinterpret_cast<::sockaddr_in6 const &>(*addr.ai_addr));

            default:
                SMOLIO_THROW("unexpected ai_family: {}", static_cast<int>(addr.ai_family));
        }
    }
};

template <>
struct std::formatter<::sockaddr_storage>
    : public std::formatter<std::string>
{
    auto format(::sockaddr_storage const & addr,
                std::format_context & ctx) const
    {
        switch(addr.ss_family)
        {
            case AF_UNSPEC:
                return std::format_to(ctx.out(), "unspec");

            case AF_UNIX:
                return std::format_to(ctx.out(), "unix:{}",
                                      reinterpret_cast<::sockaddr_un const &>(addr));

            case AF_INET:
                return std::format_to(ctx.out(), "ip4:{}",
                                      reinterpret_cast<::sockaddr_in const &>(addr));


            case AF_INET6:
                return std::format_to(ctx.out(), "ip6:{}",
                                      reinterpret_cast<::sockaddr_in6 const &>(addr));

            default:
                SMOLIO_THROW("unexpected ss_family: {}", static_cast<int>(addr.ss_family));
        }
    }
};
