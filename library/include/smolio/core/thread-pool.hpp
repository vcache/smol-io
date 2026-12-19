#pragma once

#include <smolio/core/coro-bridge.hpp>
#include <smolio/core/errors.hpp>
#include <smolio/core/periodic.hpp>

#include <atomic>
#include <condition_variable>
#include <coroutine>
#include <deque>
#include <latch>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace smolio::core
{
    class Pollable;

    class ThreadPool final // TODO make it private
    {
        ThreadPool(ThreadPool const &) = delete;
        ThreadPool & operator=(ThreadPool const &) = delete;

        ThreadPool(ThreadPool &&) = delete;
        ThreadPool & operator=(ThreadPool &&) = delete;

    public:
        using Sptr = std::shared_ptr<ThreadPool>;

        // Pass threadCount=0 thread for automatic.
        // Will block until workers started.
        explicit ThreadPool(size_t threadCount = 0);

        ~ThreadPool();

        // Should be called before destruction of structures
        // that are still has references to ThreadPool. For example:
        //
        //  ThreadPool threadPool;
        //  Dispather dispatcher;
        //  ...
        //  threadPool.shutdown(); // wait until workers done
        //  // dtor of dispatcher
        //  // dtor of threadPool
        void shutdown();

        static ThreadPool & current()
        {
            SMOLIO_INVARIANT(_currentPool,
                             "didn't called from PoolThread's thread");
            return *_currentPool;
        }

    public:
        struct Events
        {
            std::weak_ptr<Pollable> _pollable;
            uint32_t                _events = 0;
            bool                    _timedOut = false;
        };

        struct Input
        {
            std::weak_ptr<Pollable> _pollable;
            bool                    _timedOut = false;
        };

        struct Output
        {
            std::weak_ptr<Pollable> _pollable;
            bool                    _timedOut = false;
        };

        void enqueue(Input &&);
        void enqueue(Output &&);
        void enqueue(Events &&);
        void enqueue(std::weak_ptr<PeriodicInstance>,
                     PeriodicCallback);
        void enqueue(std::coroutine_handle<>);

    private:
        void worker(std::stop_token stoken);

        template<typename T>
        void enqueueElement(T && element);

    private:
        using Periodic = std::pair<std::weak_ptr<PeriodicInstance>,
                                   PeriodicCallback>;
        using Element = std::variant<Events, Input, Output,
                                     Periodic, std::coroutine_handle<>>;
        using Queue = std::deque<Element>;

        using Threads = std::vector<std::jthread>;

        void processElement(Element &&) const;

        // basic infrastructure
        size_t const                _threadCount;
        std::latch                  _initBarrier;
        Threads                     _threads;

        // queue infrastructure
        Queue                       _queue;
        std::mutex                  _mutex;
        std::condition_variable     _cv;

        // cross-thread interaction
        inline static thread_local ThreadPool * _currentPool = nullptr;
    };
}
