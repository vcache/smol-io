#pragma once

#if !defined(SMOLIO_HAS_CARES)
#   error "c-ares support is disabled or c-ares library was not found during build"
#endif

#include <ares.h>

#include <cassert>
#include <iterator>
#include <utility>

namespace smolio::plugins::cares
{
    class AddrInfo
    {
        AddrInfo(AddrInfo const &) = delete;
        AddrInfo & operator=(AddrInfo const &) = delete;

    public:
        AddrInfo() = default;

        explicit AddrInfo(::ares_addrinfo * addrinfo)
            : _addrinfo(addrinfo)
        {}

        ~AddrInfo()
        {
            if (_addrinfo) ::ares_freeaddrinfo(_addrinfo);
        }

        AddrInfo(AddrInfo && other) noexcept
            : _addrinfo(std::exchange(other._addrinfo, nullptr))
        {}

        AddrInfo & operator=(AddrInfo && other) noexcept
        {
            AddrInfo tmp(std::move(other));
            std::swap(_addrinfo, tmp._addrinfo);
            return *this;
        }

    public:
        class Iterator
        {
        public:
            using iterator_category = std::forward_iterator_tag;
            using difference_type   = std::ptrdiff_t;
            using value_type        = ::ares_addrinfo_node;
            using pointer           = ::ares_addrinfo_node const *;
            using reference         = ::ares_addrinfo_node const &;

            Iterator() = default;

            explicit Iterator(::ares_addrinfo_node const * node)
                : _node(node)
            {}

            ::ares_addrinfo_node const & operator*() const
            {
                assert(_node);
                return *_node;
            }

            ::ares_addrinfo_node const * operator->() const
            {
                assert(_node);
                return _node;
            }

            Iterator & operator++()
            {
                assert(_node);
                _node = _node->ai_next;
                return *this;
            }

            Iterator operator++(int)
            {
                Iterator result(*this);
                assert(_node);
                _node = _node->ai_next;
                return result;
            }

            bool operator==(Iterator const & other) const = default;

        private:
            ::ares_addrinfo_node const * _node = nullptr;
        };

        auto begin() const { return Iterator(_addrinfo ? _addrinfo->nodes : nullptr); }
        auto end() const { return Iterator(nullptr); }

        using Value = ::ares_addrinfo_node;

    private:
        ::ares_addrinfo * _addrinfo = nullptr;
    };

    static_assert(std::forward_iterator<AddrInfo::Iterator>);
}