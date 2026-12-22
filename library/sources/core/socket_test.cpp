#include <smolio/core/dispatcher.hpp>
#include <smolio/core/errors.hpp>
#include <smolio/core/misc.hpp>
#include <smolio/core/resolve-netdb.hpp>
#include <smolio/core/resolve-unix.hpp>
#include <smolio/core/socket.hpp>
#include <smolio/core/task.hpp>
#include <smolio/core/thread-pool.hpp>

#include <gtest/gtest.h>

#include <array>
#include <cassert>
#include <cerrno>
#include <cstring>
#include <latch>
#include <vector>

namespace smolio::core::coro::test
{
    // NOTE: ThreadPool must be destroyed AFTER DispatcherRunner,
    //       because DispatcherRunner has it's own thread that
    //       may perform some activity using Pollable's ThreadPools.

    TEST(Socket, SmokeTestNetDb)
    {
        // make dispatcher
        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        // Sync (blocking) resolver
        // Should be non-existing host/port
        NetDbAddrInfo addrInfo("127.0.0.1", "0",
                               AF_INET, SOCK_STREAM, IPPROTO_TCP);

        // make task factory
        auto task = [&]() -> Task<void>
        {
            auto socket = co_await Socket::connect(*disp, addrInfo);
            (void)socket;
        };

        // build and run task
        EXPECT_THROW(task().runSync(threadPool), Exception);
    }

    TEST(Socket, SmokeTestUnix)
    {
        // make dispatcher
        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        // Sync (blocking) resolver
        // Should be non-existing host/port
        UnixSocketAddrInfo addrInfo("/tmp/smolio-non-existing");

        // make task factory
        auto task = [&]() -> Task<void>
        {
            auto socket = co_await Socket::connect(*disp, addrInfo);
            (void)socket;
        };

        // build and run task
        EXPECT_THROW(task().runSync(threadPool), Exception);
    }

    TEST(Socket, ClientServer)
    {
        // make dispatcher
        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        // Resolve endpoint
        NetDbAddrInfo addrInfo("127.0.0.1", "12345",
                               AF_INET, SOCK_STREAM, IPPROTO_TCP);

        // Processor task (an echo server)
        std::vector<Task<void>> processorTasks;
        auto processor = [&](Socket::Sptr incoming) -> Task<void>
        {
            assert(incoming);
            std::array<uint8_t, 128> buffer;
            while (true)
            {
                int read = co_await incoming->read(buffer.data(), buffer.size());
                if (0 == read) break;
                assert(static_cast<size_t>(read) <= buffer.size());
                co_await incoming->writeAll(buffer.data(), read);
            }
        };

        // Server task (acceptor)
        std::latch serverLatch(1);
        auto server = [&]() -> Task<void>
        {
            auto acceptor = Socket::bindAndListen(*disp, addrInfo);
            serverLatch.count_down();
            while(true)
            {
                Socket::Sptr incoming = co_await acceptor->accept();
                assert(incoming);
                processorTasks.emplace_back(processor(incoming));
                processorTasks.back().runAsync(threadPool);
            }
        };

        auto serverTask = server();
        serverTask.runAsync(threadPool);
        serverLatch.wait();

        // Client task
        using ByteByffer = std::vector<uint8_t>;
        auto client = [&](ByteByffer const & input) -> Task<ByteByffer>
        {
            auto socket = co_await Socket::connect(*disp, addrInfo);
            assert(socket);

            co_await socket->writeAll(input.data(), input.size());

            ByteByffer result(input.size(), 0);
            co_await socket->readAll(result.data(), result.size());

            co_return result;
        };

        static const ByteByffer kRequest {2, 3, 5, 7, 11, 13, 17, 19, 23, 29};
        ByteByffer response = client(kRequest).runSync(threadPool);
        EXPECT_EQ(kRequest, response);

        threadPool.shutdown();
    }

    TEST(Socket, AcceptFail)
    {
        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        // Create an unbound, non-listening socket
        int const sockFd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);
        ASSERT_GE(sockFd, 0);

        ::sockaddr_in sa{};
        sa.sin_family = AF_INET;
        auto notListening = disp->make<Socket>(
            threadPool, sockFd, &sa, sizeof(sa), socket::Mode::kAcceptor,
            socket::Type{AF_INET, SOCK_STREAM, IPPROTO_TCP});

        auto task = [&]() -> Task<void>
        {
            // Calling accept on a socket that is not
            // listening must throw Exception (EINVAL)
            co_await notListening->accept();
        };

        EXPECT_THROW(task().runSync(threadPool), Exception);
    }

    TEST(Socket, FormatSockaddrStorage)
    {
        ::sockaddr_in sa{};
        sa.sin_family = AF_INET;
        sa.sin_port = htons(8080);
        posix<::inet_pton, ExpectNonNegative>(AF_INET, "127.0.0.1", &sa.sin_addr);

        ::sockaddr_storage ss{};
        std::memcpy(&ss, &sa, sizeof(sa));

        EXPECT_EQ(std::format("{}", ss), "ip4:127.0.0.1:8080");
    }

    TEST(Socket, FormatSockaddrStorageUnspec)
    {
        ::sockaddr_storage ss{};
        ss.ss_family = AF_UNSPEC;
        EXPECT_EQ(std::format("{}", ss), "unspec");
    }

    TEST(Socket, AcceptAfterSuspend)
    {
        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        NetDbAddrInfo addrInfo("127.0.0.1", "12346",
                               AF_INET, SOCK_STREAM, IPPROTO_TCP);
        auto acceptor = Socket::bindAndListen(*disp, threadPool, addrInfo);

        std::latch suspendedLatch(1);
        auto acceptTask = [&]() -> Task<Socket::Sptr>
        {
            suspendedLatch.count_down();
            Socket::Sptr accepted;
            while (!accepted)
            {
                // TODO: it shouldn't be done in loop! Empty Sptr should mean disconnect?
                accepted = co_await acceptor->accept(threadPool);
            }
            co_return accepted;
        };

        auto task = acceptTask();
        task.runAsync(threadPool);

        suspendedLatch.wait();
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));

        auto client = Socket::connect(threadPool, *disp, addrInfo).runSync(threadPool);
        ASSERT_TRUE(client);

        Socket::Sptr accepted = task.getAsync();
        EXPECT_NE(accepted, nullptr);
    }

    TEST(Resolve, NetDbMoveAssignment)
    {
        NetDbAddrInfo info1("127.0.0.1", "8080", AF_INET, SOCK_STREAM);
        NetDbAddrInfo info2("127.0.0.1", "9090", AF_INET, SOCK_STREAM);

        EXPECT_NE(info1.begin(), info1.end());
        EXPECT_NE(info2.begin(), info2.end());

        info1 = std::move(info2);

        EXPECT_NE(info1.begin(), info1.end());
        EXPECT_EQ(info2.begin(), info2.end());
    }

    TEST(Resolve, NetDbEmptyNodeThrows)
    {
        EXPECT_THROW((NetDbAddrInfo("", "12347",
                                   AF_INET, SOCK_STREAM,
                                   IPPROTO_TCP, AI_PASSIVE)), Exception);
    }

    TEST(Resolve, NetDbEmptyServiceThrows)
    {
        EXPECT_THROW((NetDbAddrInfo("127.0.0.1", "",
                                   AF_INET, SOCK_STREAM,
                                   IPPROTO_TCP, AI_PASSIVE)), Exception);
    }

    TEST(Resolve, NetDbExplicitWildcard)
    {
        EXPECT_NO_THROW((NetDbAddrInfo("0.0.0.0", "12347",
                                       AF_INET, SOCK_STREAM,
                                       IPPROTO_TCP, AI_PASSIVE)));
    }

    TEST(Resolve, ForwardIteratorConcepts)
    {
        static_assert(std::forward_iterator<NetDbAddrInfo::Iterator>);
        static_assert(std::forward_iterator<UnixSocketAddrInfo::Iterator>);

        UnixSocketAddrInfo unixInfo("/tmp/test.sock");
        EXPECT_EQ(std::ranges::distance(unixInfo), 1);
    }

    TEST(Resolve, FormatAddrInfoUnixAndUnspec)
    {
        ::addrinfo unspecAi{};
        unspecAi.ai_family = AF_UNSPEC;
        EXPECT_EQ(std::format("{}", unspecAi), "unspec");

        ::sockaddr_un sun{};
        sun.sun_family = AF_UNIX;
        std::strncpy(sun.sun_path, "/tmp/sock", sizeof(sun.sun_path) - 1);

        ::addrinfo unixAi{};
        unixAi.ai_family = AF_UNIX;
        unixAi.ai_addr = reinterpret_cast<::sockaddr *>(&sun);
        EXPECT_EQ(std::format("{}", unixAi), "unix:/tmp/sock");
    }

    TEST(Socket, ConnectTimeout)
    {
        ThreadPool threadPool(2);
        DispatcherRunner disp;
        ASSERT_TRUE(disp);

        NetDbAddrInfo const addrInfo("192.0.2.1", "12345", // TEST-NET-1
                                     AF_INET, SOCK_STREAM, IPPROTO_TCP);
        Duration const timeout = std::chrono::milliseconds(100);

        auto client = [&]() -> Task<void>
        {
            co_await Socket::connect(*disp, addrInfo, timeout);
        };

        Timepoint begin = now();
        EXPECT_THROW(client().runSync(threadPool), Exception);
        EXPECT_GE(now() - begin, timeout); // TODO: check it only in case of timeout

        threadPool.shutdown();
    }
}
