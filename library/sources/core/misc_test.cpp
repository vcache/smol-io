#include <smolio/core/misc.hpp>

#include <gtest/gtest.h>
#include <gmock/gmock.h>

namespace smolio::core::test
{
    TEST(Misc, RandomDuration_Trivial)
    {
        RandomDuration rd;
        EXPECT_EQ(rd.first(), rd.last());
        EXPECT_EQ(rd.first(), rd.avg());
        EXPECT_EQ(rd.first(), rd());
        EXPECT_EQ(rd.first(), rd());
        EXPECT_EQ(rd.first(), rd());
        EXPECT_EQ(rd.first(), rd());
        EXPECT_EQ(rd.first(), rd());
    }

    TEST(Misc, RandomDuration_Singular)
    {
        using namespace std::chrono_literals;

        auto const duration = 15s;

        RandomDuration rd(duration);
        EXPECT_EQ(rd.first(), duration);
        EXPECT_EQ(rd.last(), duration);
        EXPECT_EQ(rd.avg(), duration);
        EXPECT_EQ(rd(), duration);
        EXPECT_EQ(rd(), duration);
        EXPECT_EQ(rd(), duration);
        EXPECT_EQ(rd(), duration);
        EXPECT_EQ(rd(), duration);
        EXPECT_EQ(rd(), duration);
    }

    TEST(Misc, RandomDuration_Binary)
    {
        using namespace std::chrono_literals;

        using ::testing::AllOf;
        using ::testing::Ge;
        using ::testing::Le;

        Duration const first = 10s;
        Duration const last = 20s;

        RandomDuration rd(first, last);
        EXPECT_EQ(rd.first(), first);
        EXPECT_EQ(rd.last(), last);
        EXPECT_EQ(rd.avg(), 15s);
        EXPECT_THAT(rd(), AllOf(Ge(first), Le(last)));
        EXPECT_THAT(rd(), AllOf(Ge(first), Le(last)));
        EXPECT_THAT(rd(), AllOf(Ge(first), Le(last)));
        EXPECT_THAT(rd(), AllOf(Ge(first), Le(last)));
        EXPECT_THAT(rd(), AllOf(Ge(first), Le(last)));
        EXPECT_THAT(rd(), AllOf(Ge(first), Le(last)));
    }

    TEST(Misc, RandomDuration_InvalidRange)
    {
        using namespace std::chrono_literals;
        EXPECT_THROW(RandomDuration(20s, 10s), Exception);
    }
}
