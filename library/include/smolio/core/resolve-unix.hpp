#pragma once

#include <smolio/core/coro/socket/formatters.hpp>

#include <sys/un.h>

#include <cassert>
#include <cstring>
#include <iterator>
#include <string>

namespace smolio::core
{
    class UnixSocketAddrInfo
    {
        // Despite that it can be easy copied, copy ctors are deleted
        // in order to keep consistency with NetDbAddrInfo and CAresDbAddrInfo.
        UnixSocketAddrInfo(UnixSocketAddrInfo const &) = delete;
        UnixSocketAddrInfo& operator=(UnixSocketAddrInfo const &) = delete;

    public:
        struct AiData
        {
            int          ai_family = AF_UNIX;
            int          ai_socktype = SOCK_STREAM;
            int          ai_protocol = 0;
            socklen_t    ai_addrlen = 0;
            ::sockaddr * ai_addr = nullptr;
        };

        explicit UnixSocketAddrInfo(std::string const & path)
        {
            SMOLIO_INVARIANT(path.size() < sizeof(_addr.sun_path),
                             "too large unix-domain socket path: \"{}\"", path);

            ::memset(&_addr, 0, sizeof(_addr));
            ::strncpy(_addr.sun_path, path.c_str(), sizeof(_addr.sun_path) - 1);
            assert(_addr.sun_path[path.size()] == '\0');
            _addr.sun_family = AF_UNIX;

            _data.ai_addrlen = sizeof(_addr);
            _data.ai_addr = reinterpret_cast<sockaddr *>(&_addr);
        }

    public:
        // NOTE: Move-semantics actually perform copying, because
        //       there is nothing to steal.

        UnixSocketAddrInfo(UnixSocketAddrInfo && other)
            : _addr(other._addr)
            , _data(other._data)
        {
            _data.ai_addr = reinterpret_cast<sockaddr *>(&_addr);
        }

        UnixSocketAddrInfo& operator=(UnixSocketAddrInfo && other)
        {
            _addr = other._addr;
            _data = other._data;
            _data.ai_addr = reinterpret_cast<sockaddr *>(&_addr);
            return *this;
        }

    public:
        class Iterator
        {
        public:
            using iterator_category = std::forward_iterator_tag;
            using difference_type   = std::ptrdiff_t;
            using value_type        = AiData;
            using pointer           = AiData const *;
            using reference         = AiData const &;

            Iterator() = default;

            explicit Iterator(AiData const * addrinfo)
                : _addrinfo(addrinfo)
            {}

            AiData const & operator*() const { assert(_addrinfo); return *_addrinfo; }

            AiData const * operator->() const { assert(_addrinfo); return _addrinfo; }

            Iterator & operator++()
            {
                assert(_addrinfo);
                _addrinfo = nullptr;
                return *this;
            }

            Iterator operator++(int)
            {
                Iterator result(*this);
                assert(_addrinfo);
                _addrinfo = nullptr;
                return result;
            }

            bool operator==(Iterator const & other) const = default;

        private:
            AiData const * _addrinfo = nullptr;
        };

    public:
        auto begin() const { return Iterator(&_data); }
        auto end() const { return Iterator(nullptr); }

        using Value = AiData;

    private:
        ::sockaddr_un _addr{};
        AiData        _data{};
    };

    static_assert(std::forward_iterator<UnixSocketAddrInfo::Iterator>);
}

template <>
struct std::formatter<::smolio::core::UnixSocketAddrInfo::AiData>
    : public std::formatter<std::string>
{
    auto format(::smolio::core::UnixSocketAddrInfo::AiData const & addrInfo,
                std::format_context& ctx) const
    {
        assert(addrInfo.ai_addrlen == sizeof(::sockaddr_un));
        SMOLIO_INVARIANT(addrInfo.ai_addr != nullptr, "empty ai_addr");
        auto sun = reinterpret_cast<::sockaddr_un const *>(addrInfo.ai_addr);
        return std::format_to(ctx.out(), "{}", *sun);
    }
};
