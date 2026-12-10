#pragma once

#include <smolio/core/misc.hpp>

#include <cassert>
#include <chrono>
#include <ctime>
#include <queue>
#include <utility>

namespace smolio::core
{
    // Manager for user-space timers,
    // milliseconds precision.
    template<typename T>
    class Timers
    {
    public:
        void calcDeadline(Timepoint now, ::timespec & ts) const
        {
            if (_queue.empty()) return;
            if (Element const & top = _queue.top();
                top._ts <= now)
            {
                ts.tv_sec = 0;
                ts.tv_nsec = 0;
            }
            else
            {
                auto diff = top._ts - now;
                auto secs = std::chrono::duration_cast<std::chrono::seconds>(diff);
                auto nsecs = std::chrono::duration_cast<std::chrono::nanoseconds>(diff - secs);

                ts.tv_sec = static_cast<time_t>(secs.count());
                ts.tv_nsec = static_cast<long>(nsecs.count());
            }
        }

    public:
        template<typename U>
        void add(Timepoint deadline, U && data)
        {
            _queue.emplace(deadline, std::forward<U>(data));
        }

    public:
        bool empty() const { return _queue.empty(); }

        Timepoint deadline() const { assert(!empty()); return _queue.top()._ts; }

        bool topExpired(Timepoint now) const
        {
            if (_queue.empty()) return false;
            Element const & top = _queue.top();
            return top._ts <= now;
        }

        T popTop()
        {
            assert(!_queue.empty());
            T data = std::move(const_cast<Element &>(_queue.top())._data);
            _queue.pop();
            return data;
        }

    private:
        struct Element
        {
            Timepoint _ts;
            T         _data;
        };

        struct ElementCmp
        {
            // as in std::grater<> for ascending order in priority_queue
            bool operator()(Element const & lhs,
                            Element const & rhs) const
            {
                return rhs._ts < lhs._ts;
            }
        };

        using Queue = std::priority_queue<Element,
                                          std::vector<Element>,
                                          ElementCmp>;

        Queue _queue;
    };
}
