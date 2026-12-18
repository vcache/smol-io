#include <smolio/core/dispatcher.hpp>
#include <smolio/core/coro/generic-fd.hpp>
#include <smolio/core/coro/task.hpp>
#include <smolio/core/thread-pool.hpp>

#include <thread>

#include <gtest/gtest.h>
#include <sys/eventfd.h>

namespace smolio::core::test
{
    TEST(Dispatcher, SmokeTest)
    {
        Dispatcher dispatcher;

        ASSERT_FALSE(dispatcher.working());

        std::jthread worker(
            [&dispatcher](){ dispatcher.run(); });

        // wait until 'dispatcher' starts
        dispatcher.waitWorking(true);
        ASSERT_TRUE(dispatcher.working());

        dispatcher.shutdown();

        // wait until 'dispatcher' ends
        dispatcher.waitWorking(false);
        ASSERT_TRUE(!dispatcher.working());
    }

    TEST(Dispatcher, Make)
    {
        ThreadPool threadPool(1);
        Dispatcher dispatcher;

        auto pollable = dispatcher.make<coro::GenericFd>(
            threadPool, ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK));
        EXPECT_TRUE(dispatcher.attached(*pollable));
    }

    TEST(Dispatcher, SleepFor)
    {
        using namespace std::chrono_literals;

        ThreadPool threadPool(1);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        auto task = [&]() -> coro::Task<Duration>
        {
            Timepoint begin = now();
            co_await disp->sleepFor(2s);
            co_return now() - begin;
        };

        auto duration = task().runSync(threadPool);

        EXPECT_GE(duration, 2000ms);
        EXPECT_LE(duration, 2100ms);
    }

    TEST(Dispatcher, SleepUntil)
    {
        using namespace std::chrono_literals;

        ThreadPool threadPool(1);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        auto task = [&]() -> coro::Task<Duration>
        {
            Timepoint begin = now();
            co_await disp->sleepUntil(now() + 2s);
            co_return now() - begin;
        };

        auto duration = task().runSync(threadPool);

        EXPECT_GE(duration, 2000ms);
        EXPECT_LE(duration, 2100ms);
    }

    TEST(Dispatcher, PeriodicRepeat)
    {
        using namespace std::chrono_literals;

        ThreadPool threadPool(1);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        size_t counter = 0;
        auto token = disp->schedule(threadPool,
            PeriodicParams{ ._period = Duration(10ms) },
            [&counter]() { ++counter; });

        std::this_thread::sleep_for(1s);
        token.reset();

        EXPECT_EQ(counter, 100);
    }

    TEST(Dispatcher, PeriodicLimitCycles)
    {
        using namespace std::chrono_literals;

        ThreadPool threadPool(1);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        size_t counter = 0;
        auto token = disp->schedule(threadPool,
            PeriodicParams{ ._period = Duration(10ms), ._repeats = 5 },
            [&counter]() { ++counter; });

        std::this_thread::sleep_for(500ms);
        token.reset();

        EXPECT_EQ(counter, 5);
    }

    TEST(Dispatcher, PeriodicLimitTime)
    {
        using namespace std::chrono_literals;

        ThreadPool threadPool(1);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        size_t counter = 0;
        auto token = disp->schedule(threadPool,
            PeriodicParams
            {
                ._period = Duration(10ms),
                ._repeatUntil = now() + 500ms
            },
            [&counter]() { ++counter; });

        std::this_thread::sleep_for(1s);
        token.reset();

        EXPECT_EQ(counter, 51);
    }

    TEST(Dispatcher, PeriodicStartOffset)
    {
        using namespace std::chrono_literals;

        ThreadPool threadPool(1);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        size_t counter = 0;
        auto token = disp->schedule(threadPool,
            PeriodicParams
            {
                ._period = Duration(10ms),
                ._startAfter = now() + 500ms
            },
            [&counter]() { ++counter; });

        std::this_thread::sleep_for(1s);
        token.reset();

        EXPECT_EQ(counter, 50);
    }

    TEST(Dispatcher, PeriodicOneShot)
    {
        using namespace std::chrono_literals;

        ThreadPool threadPool(1);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        size_t counter = 0;
        auto token = disp->schedule(threadPool,
            PeriodicParams
            {
                ._period = Duration(),
                ._startAfter = now() + 500ms,
                ._repeats = 1,
            },
            [&counter]() { ++counter; });

        std::this_thread::sleep_for(1s);
        token.reset();

        EXPECT_EQ(counter, 1);
    }

    TEST(Dispatcher, PeriodicAligned)
    {
        using namespace std::chrono_literals;

        ThreadPool threadPool(1);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        bool allAligned = true;
        auto token = disp->schedule(threadPool,
            PeriodicParams
            {
                ._period = Duration(100ms),
                ._repeats = 5,
                ._aligned = true,
            },
            [&]()
            {
                auto ms = floor<std::chrono::milliseconds>(now()).time_since_epoch().count();
                bool isAligned = 0 == (ms % 100);
                allAligned &= isAligned;
            });

        std::this_thread::sleep_for(1s);
        token.reset();

        EXPECT_TRUE(allAligned);
    }

    TEST(Dispatcher, EarlierTimer)
    {
        using namespace std::chrono_literals;

        ThreadPool threadPool(1);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        // Schedule a long timer first so epoll has a long timeout
        auto token = disp->schedule(threadPool,
            PeriodicParams
            {
                ._period = Duration(),
                ._startAfter = now() + 2s,
                ._repeats = 1,
            },
            []() {});

        // Schedule a short sleeper: it must wake Dispatcher immediately
        auto shortTask = [&]() -> coro::Task<Duration>
        {
            Timepoint begin = now();
            co_await disp->sleepFor(50ms);
            co_return now() - begin;
        };

        auto duration = shortTask().runSync(threadPool);
        token.reset();

        EXPECT_GE(duration, 50ms);
        EXPECT_LE(duration, 500ms);
    }

    TEST(Task, ThreadPoolLess)
    {
        auto syncTask = []() -> coro::Task<int>
        {
            co_return 42;
        };

        int const res = syncTask().runSync();
        EXPECT_EQ(res, 42);
    }

    TEST(Task, ThreadPoolLessFail)
    {
        struct SuspendOnce
        {
            bool await_ready() const noexcept { return false; }
            void await_suspend(std::coroutine_handle<>) const noexcept {}
            void await_resume() const noexcept {}
        };

        auto suspendingTask = []() -> coro::Task<int>
        {
            co_await SuspendOnce{};
            co_return 42;
        };

        EXPECT_THROW(suspendingTask().runSync(), Exception);
    }

    TEST(Task, NonDefaultConstructible)
    {
        struct NonDefault
        {
            int value;
            explicit NonDefault(int v) : value(v) {}
            NonDefault() = delete;
        };

        auto task = []() -> coro::Task<NonDefault>
        {
            co_return NonDefault(123);
        };

        EXPECT_EQ(task().runSync().value, 123);
    }
}
