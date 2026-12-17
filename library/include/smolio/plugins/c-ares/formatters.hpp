#pragma once

#if !defined(SMOLIO_HAS_CARES)
#   error "c-ares support is disabled or c-ares library was not found during build"
#endif

#include <smolio/core/coro/socket/formatters.hpp>
#include <smolio/plugins/c-ares/addr-info.hpp>

template <>
struct std::formatter<::ares_addrinfo_node>
    : public std::formatter<std::string>
{
    auto format(::ares_addrinfo_node const & addr,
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
