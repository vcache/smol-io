#include <smolio/core/thread-pool.hpp>

#include <smolio/core/dispatcher.hpp>
#include <smolio/core/logging.hpp>
#include <smolio/core/misc.hpp>

namespace smolio::core
{
    ThreadPool::ThreadPool(size_t threadCount)
        : _threadCount(0 == threadCount ? std::max<size_t>(1, std::thread::hardware_concurrency())
                                        : threadCount)
        , _initBarrier(_threadCount)
    {
        _threads.reserve(_threadCount);
        for(size_t i = 0; i < _threadCount; ++i)
        {
            _threads.emplace_back(
                [this](std::stop_token stoken){ worker(stoken); });
        }
        _initBarrier.wait();
    }

    ThreadPool::~ThreadPool()
    {
        shutdown();
    }

    void ThreadPool::shutdown()
    {
        for(std::jthread & worker : _threads)
        {
            worker.request_stop();
        }
        {
            std::unique_lock<std::mutex> lock(_mutex);
            _cv.notify_all();
        }
        _threads.clear(); // explicit join()
    }

    void ThreadPool::enqueue(Input && input)
    {
        enqueueElement(std::move(input));
    }

    void ThreadPool::enqueue(Output && output)
    {
        enqueueElement(std::move(output));
    }

    void ThreadPool::enqueue(Events && events)
    {
        enqueueElement(std::move(events));
    }

    void ThreadPool::enqueue(std::weak_ptr<PeriodicInstance> wptr,
                             PeriodicCallback callback)
    {
        enqueueElement(Periodic(std::move(wptr), std::move(callback)));
    }

    void ThreadPool::enqueue(std::coroutine_handle<> handle)
    {
        enqueueElement(handle);
    }

    template<typename T>
    void ThreadPool::enqueueElement(T && element)
    {
        {
            std::unique_lock<std::mutex> lock(_mutex);
            _queue.emplace_back(std::forward<T>(element));
        }
        _cv.notify_one();
    }

    void ThreadPool::processElement(Element && element) const
    {
        std::visit(Overloaded
        {
            [] (Events const & v)
            {
                if (auto pollable = v._pollable.lock(); pollable)
                {
                    pollable->maybeResumeEvents(v._events, v._timedOut);
                }
            },
            [] (Input const & v)
            {
                if (auto pollable = v._pollable.lock(); pollable)
                {
                    pollable->maybeResumeInput(v._timedOut);
                }
            },
            [] (Output const & v)
            {
                if (auto pollable = v._pollable.lock(); pollable)
                {
                    pollable->maybeResumeOutput(v._timedOut);
                }
            },
            [] (Periodic const & v)
            {
                if (auto periodic = v.first.lock();
                    periodic && v.second)
                {
                    v.second();
                }
            },
            [] (std::coroutine_handle<> const & v)
            {
                if (v) v();
            },
        }, element);
    }

    void ThreadPool::worker(std::stop_token stoken)
    {
        _currentPool = this;
        _initBarrier.count_down();
        while (!stoken.stop_requested())
        {
            // wait for and fetch event
            std::unique_lock<std::mutex> lock(_mutex);
            _cv.wait(lock, [&stoken, this]{ return stoken.stop_requested() || !_queue.empty(); });

            if (stoken.stop_requested()) break;

            assert(!_queue.empty());
            Element current = std::move(_queue.front());
            _queue.pop_front();

            lock.unlock();

            // process the event
            try
            {
                processElement(std::move(current));
            }
            catch(std::exception const & e)
            {
                SMOLIO_ERROR("job failed: {}", e.what());
            }
            catch(...)
            {
                SMOLIO_ERROR("job failed: (unknown exception)");
            }
        }
    }
}
