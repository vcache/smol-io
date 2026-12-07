#include <smolio/core/coro.hpp>
#include <smolio/core/coro/generic-fd.hpp>
#include <smolio/core/coro/task.hpp>
#include <smolio/core/errors.hpp>
#include <smolio/core/misc.hpp>
#include <smolio/core/thread-pool.hpp>

#include <gtest/gtest.h>

#include <fcntl.h>
#include <unistd.h> // for pipe(2)

#include <cassert>
#include <cerrno>
#include <cstring>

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
            std::vector<uint8_t> const   input{1, 2, 3, 4, 5};
            co_await writeSide->writeAll(input.data(), input.size());

            std::vector<uint8_t> output{0, 0, 0, 0, 0};
            co_await readSide->readAll(output.data(), output.size());

            co_return output;
        };

        // build and run task
        auto result = task().runSync();
        EXPECT_EQ(result, (std::vector<uint8_t>{1, 2, 3, 4, 5}));
    }
}
