#pragma once

#include <smolio/core/misc.hpp>

#include <functional>

namespace smolio::core
{
    class PeriodicInstance; // private

    using PeriodicCallback = std::function<void()>;

    struct PeriodicParams
    {
        RandomDuration _period;
        MaybeTimepoint _startAfter = std::nullopt;
        MaybeTimepoint _repeatUntil = std::nullopt;
        size_t         _repeats = 0;        // 0 for infinite
        bool           _aligned = false;    // aligned by _period.avg()
    };
}