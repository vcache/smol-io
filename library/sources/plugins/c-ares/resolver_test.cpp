#include <smolio/core/daemon.hpp>
#include <smolio/core/errors.hpp>
#include <smolio/core/socket.hpp>
#include <smolio/core/task.hpp>
#include <smolio/core/thread-pool.hpp>
#include <smolio/plugins/c-ares/addr-info.hpp>
#include <smolio/plugins/c-ares/formatters.hpp>
#include <smolio/plugins/c-ares/resolver.hpp>

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

#include <array>
#include <string>
#include <thread>
#include <vector>

namespace smolio::plugins::cares::test
{
    namespace
    {
        static std::string const kConfig = R"(
            name: foo-bar
            thread-pools:
                default:
                    threads: auto
            modules:
                async-resolver:
                    plugin: c-ares::resolver
                    thread-pool: default
                    arguments: {}
        )";
    }

    TEST(CAresResolver, SmokeTest)
    {
        core::Daemon daemon(YAML::Load(kConfig));
        ASSERT_TRUE(daemon.isReady());

        Resolver & resolver = daemon.moduleAs<Resolver>("async-resolver");
        core::ThreadPool & threadPool = daemon.threadPool("default");

        auto task = [&]() -> core::coro::Task<plugins::cares::AddrInfo>
        {
            auto addrInfo = co_await resolver.resolve(
                "127.0.0.1", "12345", AF_INET, SOCK_STREAM, IPPROTO_TCP);
            co_return addrInfo;
        };

        AddrInfo addrInfo = task().runSync(threadPool);
        EXPECT_NE(addrInfo.begin(), addrInfo.end());
        EXPECT_GE(std::ranges::distance(addrInfo), 1);

        using Strings = std::vector<std::string>;
        Strings strings;
        for(auto const & ai: addrInfo)
        {
            strings.emplace_back(std::format("{}", ai));
        }
        EXPECT_EQ(strings, Strings{"127.0.0.1:12345"});
    }

    TEST(CAresResolver, HappyPath)
    {
        core::Daemon daemon(YAML::Load(kConfig));
        ASSERT_TRUE(daemon.isReady());

        Resolver & resolver = daemon.moduleAs<Resolver>("async-resolver");
        core::ThreadPool & threadPool = daemon.threadPool("default");

        auto task = [&]() -> core::coro::Task<void>
        {
            AddrInfo serverAi = co_await resolver.resolve(
                "127.0.0.1", "12348", AF_INET, SOCK_STREAM, IPPROTO_TCP);
            auto acceptor = core::coro::Socket::bindAndListen(daemon.dispatcher(), serverAi);

            // Server task
            auto server = [&]() -> core::coro::Task<void>
            {
                core::coro::Socket::Sptr incoming;
                incoming = co_await acceptor->accept();
                assert(incoming);

                std::array<uint8_t, 5> buf{};
                co_await incoming->readAll(buf.data(), buf.size());
                co_await incoming->writeAll(buf.data(), buf.size());
            };

            auto serverTask = server();
            serverTask.runAsync(threadPool);

            // Client task resolving via c-ares
            AddrInfo clientAi = co_await resolver.resolve(
                "127.0.0.1", "12348", AF_INET, SOCK_STREAM, IPPROTO_TCP);
            auto clientSock = co_await core::coro::Socket::connect(daemon.dispatcher(), clientAi);
            assert(clientSock);

            std::vector<uint8_t> const req{1, 3, 5, 7, 9};
            co_await clientSock->writeAll(req.data(), req.size());

            std::vector<uint8_t> resp(req.size(), 0);
            co_await clientSock->readAll(resp.data(), resp.size());
            EXPECT_EQ(req, resp);

            serverTask.getAsync();
        };

        task().runSync(threadPool);
    }

    TEST(CAresResolver, FailedPreconditions)
    {
        core::Daemon daemon(YAML::Load(kConfig));
        ASSERT_TRUE(daemon.isReady());

        Resolver & resolver = daemon.moduleAs<Resolver>("async-resolver");
        core::ThreadPool & threadPool = daemon.threadPool("default");

        auto taskEmptyNode = [&]() -> core::coro::Task<void>
        {
            co_await resolver.resolve("", "12345");
        };
        EXPECT_THROW(taskEmptyNode().runSync(threadPool),
                     core::Exception);

        auto taskEmptyService = [&]() -> core::coro::Task<void>
        {
            co_await resolver.resolve("127.0.0.1", "");
        };
        EXPECT_THROW(taskEmptyService().runSync(threadPool),
                     core::Exception);
    }

    TEST(CAresResolver, MoveAssignment)
    {
        core::Daemon daemon(YAML::Load(kConfig));
        ASSERT_TRUE(daemon.isReady());

        Resolver & resolver = daemon.moduleAs<Resolver>("async-resolver");
        core::ThreadPool & threadPool = daemon.threadPool("default");

        auto task = [&]() -> core::coro::Task<void>
        {
            AddrInfo info1 = co_await resolver.resolve(
                "127.0.0.1", "8080", AF_INET, SOCK_STREAM);
            AddrInfo info2 = co_await resolver.resolve(
                "127.0.0.1", "9090", AF_INET, SOCK_STREAM);

            EXPECT_NE(info1.begin(), info1.end());
            EXPECT_NE(info2.begin(), info2.end());

            info1 = std::move(info2);

            EXPECT_NE(info1.begin(), info1.end());
            EXPECT_EQ(info2.begin(), info2.end());
        };

        task().runSync(threadPool);
    }

    TEST(CAresResolver, ForwardIteratorConcepts)
    {
        static_assert(std::forward_iterator<AddrInfo::Iterator>);
    }

    TEST(CAresResolver, ResolutionFailure)
    {
        core::Daemon daemon(YAML::Load(kConfig));
        ASSERT_TRUE(daemon.isReady());

        Resolver & resolver = daemon.moduleAs<Resolver>("async-resolver");
        core::ThreadPool & threadPool = daemon.threadPool("default");

        auto task = [&]() -> core::coro::Task<void>
        {
            // non-existent domain should fail gracefully and throw Exception
            co_await resolver.resolve("nonexistent.invalid.domain.test", "80");
        };

        EXPECT_THROW(task().runSync(threadPool), core::Exception);
    }

    TEST(CAresResolver, ConcurrentResolutions)
    {
        core::Daemon daemon(YAML::Load(kConfig));
        ASSERT_TRUE(daemon.isReady());

        Resolver & resolver = daemon.moduleAs<Resolver>("async-resolver");
        core::ThreadPool & threadPool = daemon.threadPool("default");

        auto resolveOne = [&](std::string ip) -> core::coro::Task<AddrInfo>
        {
            co_return co_await resolver.resolve(ip, "8080", AF_INET, SOCK_STREAM);
        };

        std::vector<core::coro::Task<AddrInfo>> tasks;
        for (int i = 1; i <= 10; ++i)
        {
            tasks.emplace_back(resolveOne(std::format("127.0.0.{}", i)));
        }

        for (auto & t : tasks)
        {
            t.runAsync(threadPool);
        }

        for (size_t i = 0; i < tasks.size(); ++i)
        {
            AddrInfo res = tasks[i].getAsync();
            EXPECT_NE(res.begin(), res.end());
            EXPECT_EQ(std::format("{}", *res.begin()), std::format("127.0.0.{}:8080", i + 1));
        }
    }
}
