#include <smolio/core/dispatcher.hpp>
#include <smolio/core/errors.hpp>
#include <smolio/core/generic-fd.hpp>
#include <smolio/core/misc.hpp>
#include <smolio/core/task.hpp>
#include <smolio/core/thread-pool.hpp>

#include <gtest/gtest.h>

#include <fcntl.h>
#include <unistd.h> // for pipe(2)

#include <cassert>
#include <cerrno>
#include <cstring>
#include <vector>

namespace smolio::core::coro::test
{
    TEST(GenericFd, SmokeTest)
    {
        // make pipes
        int fds[2];
        posix<::pipe2, ExpectZero>(fds, O_CLOEXEC | O_NONBLOCK);

        // make dispatcher and thread pool
        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        auto readSide = disp->make<GenericFd>(threadPool, fds[0]);
        auto writeSide = disp->make<GenericFd>(threadPool, fds[1]);

        // make task factory
        auto task = [&]() -> Task<std::vector<uint8_t>>
        {
            std::vector<uint8_t> const input{1, 2, 3, 4, 5};
            co_await writeSide->writeAll(input.data(), input.size());

            std::vector<uint8_t> output{0, 0, 0, 0, 0};
            co_await readSide->readAll(output.data(), output.size());

            co_return output;
        };

        // build and run task
        auto result = task().runSync();
        EXPECT_EQ(result, (std::vector<uint8_t>{1, 2, 3, 4, 5}));
    }

    TEST(GenericFd, HandleConflict)
    {
        int fds[2];
        posix<::pipe2, ExpectZero>(fds, O_CLOEXEC | O_NONBLOCK);

        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        auto readSide = disp->make<GenericFd>(threadPool, fds[0]);

        std::atomic<int> conflictsCaught = 0;
        std::atomic<int> readsCompleted = 0;

        auto makeReader = [&]() -> Task<void>
        {
            uint8_t byte = 0;
            try
            {
                co_await readSide->read(&byte, 1);
                ++readsCompleted;
            }
            catch (Exception const &)
            {
                ++conflictsCaught;
            }
        };

        auto t1 = makeReader();
        auto t2 = makeReader();
        t1.runAsync(threadPool);
        t2.runAsync(threadPool);

        // Wait until one task catches the conflict and finishes
        while (conflictsCaught.load() == 0)
        {
            std::this_thread::yield();
        }

        EXPECT_EQ(conflictsCaught.load(), 1);

        // Write byte to unblock the remaining suspended reader
        uint8_t val = 42;
        posix<::write, ExpectNonNegative>(fds[1], &val, 1);

        t1.getAsync();
        t2.getAsync();

        EXPECT_EQ(readsCompleted.load(), 1);
        EXPECT_EQ(conflictsCaught.load(), 1);

        // After previous conflict resolution, subsequent read must succeed without throwing
        auto subsequentRead = [&]() -> Task<void>
        {
            uint8_t writeVal = 84;
            posix<::write, ExpectNonNegative>(fds[1], &writeVal, 1);
            uint8_t byte = 0;
            co_await readSide->read(&byte, 1);
            EXPECT_EQ(byte, writeVal);
        };

        EXPECT_NO_THROW(subsequentRead().runSync(threadPool));

        ::close(fds[1]);
    }

    TEST(GenericFd, ReadTimeout)
    {
        // make pipes
        int fds[2];
        posix<::pipe2, ExpectZero>(fds, O_CLOEXEC | O_NONBLOCK);

        // make dispatcher and thread pool
        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        auto readSide = disp->make<GenericFd>(threadPool, fds[0]);
        Duration const timeout = std::chrono::milliseconds(100);

        // make task factory
        auto task = [&]() -> Task<std::vector<uint8_t>>
        {
            std::vector<uint8_t> output{0, 0, 0, 0, 0};
            co_await readSide->read(output.data(), output.size(), timeout);
            co_return output;
        };

        // build and run task
        Timepoint begin = now();
        EXPECT_THROW(task().runSync(threadPool), Exception);
        Duration timeSpent = now() - begin;
        EXPECT_GE(timeSpent, timeout);
    }

    TEST(GenericFd, ReadAllTimeoutTrivial)
    {
        // make pipes
        int fds[2];
        posix<::pipe2, ExpectZero>(fds, O_CLOEXEC | O_NONBLOCK);

        // make dispatcher and thread pool
        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        auto readSide = disp->make<GenericFd>(threadPool, fds[0]);
        Duration const timeout = std::chrono::milliseconds(100);

        // make task factory
        auto task = [&]() -> Task<std::vector<uint8_t>>
        {
            std::vector<uint8_t> output{0, 0, 0, 0, 0};
            co_await readSide->readAll(output.data(), output.size(), timeout);
            co_return output;
        };

        // build and run task
        Timepoint begin = now();
        EXPECT_THROW(task().runSync(threadPool), Exception);
        Duration timeSpent = now() - begin;
        EXPECT_GE(timeSpent, timeout);
    }

    TEST(GenericFd, ReadAllTimeoutSlowWriter)
    {
        // make pipes
        int fds[2];
        posix<::pipe2, ExpectZero>(fds, O_CLOEXEC | O_NONBLOCK);

        // make dispatcher and thread pool
        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        auto readSide = disp->make<GenericFd>(threadPool, fds[0]);
        auto writeSide = disp->make<GenericFd>(threadPool, fds[1]);

        Duration const timeout = std::chrono::milliseconds(100);

        // make task factory
        auto reader = [&]() -> Task<std::vector<uint8_t>>
        {
            std::vector<uint8_t> output{0, 0, 0, 0, 0};
            co_await readSide->readAll(output.data(), output.size(), timeout);
            co_return output;
        };

        // make task factory
        auto writer = [&]() -> Task<void>
        {
            std::vector<uint8_t> const input{1};
            for(size_t i = 0; i < 10; i++)
            {
                co_await writeSide->write(input.data(), input.size());
                co_await disp->sleepFor(timeout / 3);
            }
        };

        auto writeTask = writer();
        writeTask.runAsync(threadPool);

        // build and run task
        Timepoint begin = now();
        EXPECT_THROW(reader().runSync(threadPool), Exception);
        Duration timeSpent = now() - begin;
        EXPECT_GE(timeSpent, timeout);

        writeTask.getAsync(); // wait until finish
    }

    namespace
    {
        void fillPipe(int writeFd)
        {
            uint8_t const chunk[4096] = {0};
            while (true)
            {
                if (ssize_t const res = ::write(writeFd, chunk, sizeof(chunk));
                    res < 0)
                {
                    if (EAGAIN == errno || EWOULDBLOCK == errno)
                        break;
                    SMOLIO_THROW("unexpected error while filling pipe: {}",
                                 ::strerror(errno));
                }
            }
        }
    }

    TEST(GenericFd, WriteTimeout)
    {
        int fds[2];
        posix<::pipe2, ExpectZero>(fds, O_CLOEXEC | O_NONBLOCK);

        // Fill the pipe buffer until full so write() encounters EAGAIN
        fillPipe(fds[1]);

        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        auto writeSide = disp->make<GenericFd>(threadPool, fds[1]);
        Duration const timeout = std::chrono::milliseconds(100);

        auto task = [&]() -> Task<void>
        {
            uint8_t const data[1] = {1};
            co_await writeSide->write(data, sizeof(data), timeout);
        };

        Timepoint begin = now();
        EXPECT_THROW(task().runSync(threadPool), Exception);
        Duration timeSpent = now() - begin;
        EXPECT_GE(timeSpent, timeout);

        ::close(fds[0]);
    }

    TEST(GenericFd, WriteAllTimeout)
    {
        int fds[2];
        posix<::pipe2, ExpectZero>(fds, O_CLOEXEC | O_NONBLOCK);

        // Fill the pipe buffer until full so writeAll() encounters EAGAIN
        fillPipe(fds[1]);

        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        auto writeSide = disp->make<GenericFd>(threadPool, fds[1]);
        Duration const timeout = std::chrono::milliseconds(100);

        auto task = [&]() -> Task<void>
        {
            uint8_t const data[1] = {1};
            co_await writeSide->writeAll(data, sizeof(data), timeout);
        };

        Timepoint begin = now();
        EXPECT_THROW(task().runSync(threadPool), Exception);
        Duration timeSpent = now() - begin;
        EXPECT_GE(timeSpent, timeout);

        ::close(fds[0]);
    }
}
