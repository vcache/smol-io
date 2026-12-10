#pragma once

#include <smolio/core/thread-pool.hpp>

#include <cassert>
#include <coroutine>
#include <exception>
#include <optional>
#include <semaphore>
#include <type_traits>
#include <utility>

namespace smolio::core::coro
{
    namespace impl
    {
        template<typename Promise>
        struct FinalAwaiter
        {
            bool await_ready() const noexcept { return false; }

            std::coroutine_handle<>
            await_suspend(std::coroutine_handle<Promise> handle) const noexcept
            {
                if (auto parentHandle = handle.promise().parentHandle();
                    parentHandle)
                {
                    return parentHandle;
                }
                handle.promise().releaseSemaphore();
                return std::noop_coroutine();
            }

            void await_resume() const noexcept { }
        };

        class BasePromise
        {
        public:
            auto parentHandle() const noexcept { return _parentHandle; }

            void setParentHandle(std::coroutine_handle<> handle)
            {
                assert(!_parentHandle);
                _parentHandle = handle;
            }

            void setSemaphore(std::binary_semaphore * semaphore)
            {
                _semaphore = semaphore;
            }

            void releaseSemaphore() noexcept
            {
                if (_semaphore) _semaphore->release();
            }

            void maybeRethrow()
            {
                if (_exception) std::rethrow_exception(_exception);
            }

        public:
            std::suspend_always initial_suspend() noexcept { return {}; }
            void unhandled_exception() noexcept { _exception = std::current_exception(); }

        private:
            std::coroutine_handle<> _parentHandle = nullptr;
            std::binary_semaphore * _semaphore = nullptr;
            std::exception_ptr      _exception = nullptr;
        };

        template<typename Derived,
                 typename Result>
        class Promise
            : public BasePromise
        {
        public:
            impl::FinalAwaiter<Derived> final_suspend() noexcept { return {}; }
            void return_value(Result value) noexcept { _result.emplace(std::move(value)); }
            Result & result() noexcept { assert(_result.has_value()); return *_result; }

        private:
            std::optional<Result> _result;
        };

        template<typename Derived>
        class Promise<Derived, void>
            : public BasePromise
        {
        public:
            impl::FinalAwaiter<Derived> final_suspend() noexcept { return {}; }
            void return_void() noexcept {}
            void result() noexcept {}
        };
    }

    template<typename Result>
    class Task final
    {
        Task(Task const &) = delete;
        Task & operator=(Task const&) = delete;

    public:
        class promise_type
            : public impl::Promise<promise_type, Result>
        {
        public:
            Task get_return_object()
            {
                return Task(std::coroutine_handle<promise_type>::from_promise(*this));
            }
        };

        explicit Task(std::coroutine_handle<promise_type> handle)
            : _handle(handle)
        {}

        Task(Task && other) noexcept
            : _handle(std::exchange(other._handle, nullptr))
            , _semaphore(std::move(other._semaphore))
        {}

        ~Task() { if (_handle) _handle.destroy(); }

        Task & operator=(Task && other) noexcept
        {
            Task tmp(std::move(other));
            std::swap(_handle, tmp._handle);
            std::swap(_semaphore, tmp._semaphore);
            return *this;
        }

    public:
        bool await_ready() const noexcept { return _handle.done(); }

        auto await_suspend(std::coroutine_handle<> handle) noexcept
        {
            _handle.promise().setParentHandle(handle);
            return _handle;
        }

        Result await_resume()
        {
            _handle.promise().maybeRethrow();
            if constexpr(!std::is_same_v<void, Result>)
            {
                return std::move(_handle.promise().result());
            }
        }

    public:
        // Run in the current thread (cannot suspend on
        // timers, io or anything requires ThreadPool).
        Result runSync()
        {
            assert(_handle);
            _handle.resume();
            SMOLIO_INVARIANT(_handle.done(),
                "runSync() cannot be used with tasks that suspend; "
                "use runSync(ThreadPool &) or runAsync(ThreadPool &)");
            _handle.promise().maybeRethrow();
            if constexpr(!std::is_same_v<void, Result>)
            {
                return std::move(_handle.promise().result());
            }
        }

        // Run in the ThreadPool and wait for result
        Result runSync(ThreadPool & threadPool)
        {
            runAsync(threadPool);
            return getAsync();
        }

        void runAsync(ThreadPool & threadPool)
        {
            assert(_handle);
            assert(!_semaphore);
            _semaphore = std::make_unique<std::binary_semaphore>(0);
            _handle.promise().setSemaphore(_semaphore.get());
            threadPool.enqueue(_handle);
        }

        Result getAsync()
        {
            assert(_semaphore);

            _semaphore->acquire();
            _semaphore.reset();
            _handle.promise().maybeRethrow();

            if constexpr(!std::is_same_v<void, Result>)
            {
                return std::move(_handle.promise().result());
            }
        }

        void destroy()
        {
            if (_handle)
            {
                _handle.destroy();
                _handle = nullptr;
            }
        }

    private:
        std::coroutine_handle<promise_type>    _handle;
        std::unique_ptr<std::binary_semaphore> _semaphore;
  };
}
