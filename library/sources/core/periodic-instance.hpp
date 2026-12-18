#pragma once

#include <smolio/core/errors.hpp>
#include <smolio/core/misc.hpp>
#include <smolio/core/periodic.hpp>
#include <smolio/core/thread-pool.hpp>

namespace smolio::core
{
    class PeriodicInstance
    {
        Timepoint nextAlignedTp(Timepoint tp) const
        {
            auto period = _params._period.avg();
            SMOLIO_INVARIANT(period.count() > 0, "period must be positive");

            auto const ticks = tp.time_since_epoch().count();
            auto const step = period.count();

            auto rem = ticks % step;
            if (rem < 0) rem += step;

            auto const currentBucket = ticks - rem;
            auto const nextBucket = currentBucket + step;

            return Timepoint{Duration{nextBucket}};
        }

    public:
        explicit PeriodicInstance(ThreadPool & threadPool,
                                  PeriodicParams const & params,
                                  PeriodicCallback callback)
            : _threadPool(threadPool)
            , _params(params)
            , _callback(std::move(callback))
            , _startTime(_params._startAfter ? *_params._startAfter : now())
            , _executed(0)
        {}

        ThreadPool & threadPool() const { return _threadPool; }

        PeriodicCallback const & callback() const { return _callback; }

        Timepoint deadline() const
        {
            // the first run
            if (0 == _executed)
            {
                return _params._aligned ? nextAlignedTp(_startTime)
                                        : _startTime;
            }

            // the repeating run
            Timepoint const now = core::now();

            // eval the next deadline
            return _params._aligned ? nextAlignedTp(now)
                                    : now + _params._period();
        }

        bool expired() const
        {
            if (0 != _params._repeats &&
                _executed >= _params._repeats)
            {
                return true;
            }

            if (_params._repeatUntil &&
                *_params._repeatUntil < now())
            {
                return true;
            }

            return false;
        }

        void increase()
        {
            assert(_executed != std::numeric_limits<size_t>::max());
            ++_executed;
        }

    private:
        ThreadPool         & _threadPool;
        PeriodicParams const _params;
        PeriodicCallback     _callback;
        Timepoint const      _startTime;
        size_t               _executed;
    };
}
