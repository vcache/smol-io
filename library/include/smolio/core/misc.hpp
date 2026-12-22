#pragma once

#include <smolio/core/errors.hpp>

#include <boost/core/demangle.hpp>

#include <cassert>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <functional>
#include <limits>
#include <optional>
#include <random>

namespace smolio::core
{
    // Demangle

    template<typename T>
    auto demangle()
    {
        return boost::core::demangle(
            typeid(std::decay_t<T>).name()
        );
    }

    // Posix

    struct ExpectNonNegative
    {
        template<typename T>
        bool operator()(T const t) const noexcept { return t >= 0; }
    };

    struct ExpectZero
    {
        template<typename T>
        bool operator()(T const t) const noexcept { return t == 0; }
    };

    struct ExpectNonNull
    {
        template<typename T>
        bool operator()(T const * t) const noexcept { return t != nullptr; }
    };

    template<auto kSyscall, typename Predicate, typename... Args>
    auto posix(Args && ... args)
    {
        auto result = kSyscall(std::forward<Args>(args)...);
        SMOLIO_INVARIANT(Predicate{}(result), "syscall failed: {}, function: {}",
                         ::strerror(errno), __PRETTY_FUNCTION__);
        return result;
    }

    // Numerics

    inline constexpr static size_t kNoIndex = std::numeric_limits<size_t>::max();

    // Time

    using Timepoint = std::chrono::steady_clock::time_point;
    using MaybeTimepoint = std::optional<Timepoint>;
    using Duration = std::chrono::steady_clock::duration;

    inline constexpr static Timepoint kNoTimepoint = Timepoint::min();
    inline constexpr static Timepoint kNever = Timepoint::max();
    inline constexpr static Duration kInfinite = Duration::max();

    class RandomDuration
    {
    public:
        RandomDuration()
            : RandomDuration(Duration(0))
        {}

        RandomDuration(Duration d)
            : _first(d)
            , _last(d)
        {}

        explicit RandomDuration(Duration first, Duration last)
            : _first(first)
            , _last(last)
        {
            SMOLIO_INVARIANT(first <= last,
                             "invalid duration range: {} > {}",
                             first.count(), last.count());
        }

    public:
        template<typename RndGen>
        Duration operator()(RndGen & rndGen) const
        {
            if (_first == _last) return _first;

            assert(_first <= _last);
            std::uniform_int_distribution<Duration::rep> dist(_first.count(),
                                                              _last.count());
            return Duration(dist(rndGen));
        }

        Duration operator()() const
        {
            thread_local std::mt19937_64 gen(std::random_device{}());
            return operator()(gen);
        }

    public:
        Duration first() const { return _first; }

        Duration last() const { return _last; }

        Duration avg() const
        {
            assert(_last >= _first);
            return _first + (_last - _first) / 2;
        }

    private:
        Duration const _first;
        Duration const _last;
    };

    inline Timepoint now()
    {
        return std::chrono::steady_clock::now();
    }

    inline Timepoint deadlineOf(Duration d)
    {
        return d < kInfinite ? now() + d : kNever;
    }

    inline bool isExpired(Timepoint deadline,
                          Timepoint now)
    {
        return deadline <= now;
    }

    // Overloaded

    template<class... Ts>
    struct Overloaded: Ts...
    {
        using Ts::operator()...;
    };

    // RAII Wrappers

    class Defer final
    {
        Defer(Defer const &) = delete;
        Defer & operator=(Defer const &) = delete;

    public:
        template<typename Callback>
        explicit Defer(Callback && callback)
            : _callback(std::forward<Callback>(callback))
        {}

        ~Defer()
        {
            if (_callback) _callback();
        }

    private:
        std::function<void()> _callback;
    };

    // Templates

    template<typename T>
    class CtorWrapper final : public T
    {
    public:
        template<typename... Args>
        CtorWrapper(Args && ... args)
            : T(std::forward<Args>(args)...)
        {}
    };

    // Debugging

#   ifdef NDEBUG
        inline constexpr bool kIsDebug = false;
#   else
        inline constexpr bool kIsDebug = true;
#   endif
}
