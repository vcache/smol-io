#include <smolio/core/daemon.hpp>
#include <smolio/core/yaml-helpers.hpp>
#include <smolio/core/errors.hpp>

#include <gtest/gtest.h>
#include <yaml-cpp/yaml.h>

namespace smolio::core::test
{
    TEST(Daemon, SmokeTest)
    {
        auto makeDaemon = []
        {
            YAML::Node emptyConfig;
            return Daemon(emptyConfig);
        };

        EXPECT_THROW(makeDaemon(), std::exception);
    }

    TEST(Daemon, TrivialConfig)
    {
        std::string const kConfig = R"(
            name: foo-bar
            thread-pools: {}
            modules: {}
        )";

        Daemon daemon(YAML::Load(kConfig));
        EXPECT_EQ(daemon.name(), "foo-bar");
    }

    TEST(Daemon, MissingMandatoryField)
    {
        YAML::Node config = YAML::Load("{}");
        EXPECT_THROW((fetchFields<YAML::Node>(config, "arguments")), Exception);
    }

    TEST(Daemon, NullMandatoryFieldThrows)
    {
        YAML::Node config = YAML::Load("arguments: null");
        EXPECT_THROW((fetchFields<YAML::Node>(config, "arguments")), Exception);
    }

    TEST(Daemon, NullOptionalFieldReturnsNullopt)
    {
        YAML::Node config = YAML::Load("opt: null");
        auto [opt] = fetchFields<std::optional<std::string>>(config, "opt");
        EXPECT_FALSE(opt.has_value());
    }

    TEST(Daemon, ParseDurationWithSpaces)
    {
        YAML::Node node = YAML::Load(" 10ms ");
        auto const duration = node.as<std::chrono::nanoseconds>();
        EXPECT_EQ(duration, std::chrono::milliseconds(10));
    }
}
