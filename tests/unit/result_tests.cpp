#include "hw/domain/result.hpp"

#include <gtest/gtest.h>

#include <string>

namespace hw::domain {

TEST(ResultTests, SuccessContainsValue)
{
    const Result<int> result{42};

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), 42);
}

TEST(ResultTests, FailurePreservesStructuredError)
{
    const Error error{ErrorCode::invalid_argument, "invalid page size"};
    const Result<int> result{std::unexpected{error}};

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::invalid_argument);
    EXPECT_EQ(result.error().message, "invalid page size");
}

TEST(ResultTests, VoidResultRepresentsSuccessAndFailure)
{
    const Result<void> success;
    const Result<void> failure{
        std::unexpected{Error{ErrorCode::io_error, "cannot read file"}}};

    EXPECT_TRUE(success.has_value());
    ASSERT_FALSE(failure.has_value());
    EXPECT_EQ(failure.error().code, ErrorCode::io_error);
}

TEST(ResultTests, ErrorCodesHaveStableNames)
{
    EXPECT_EQ(error_code_name(ErrorCode::invalid_argument), "INVALID_ARGUMENT");
    EXPECT_EQ(error_code_name(ErrorCode::io_error), "IO_ERROR");
    EXPECT_EQ(error_code_name(ErrorCode::unsupported_feature), "UNSUPPORTED_FEATURE");
    EXPECT_EQ(error_code_name(static_cast<ErrorCode>(255)), "UNKNOWN_ERROR");
}

} // namespace hw::domain
