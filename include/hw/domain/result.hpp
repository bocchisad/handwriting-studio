#pragma once

#include <expected>
#include <string>
#include <string_view>

namespace hw::domain {

enum class ErrorCode {
    invalid_argument,
    io_error,
    unsupported_feature,
};

struct Error {
    ErrorCode code;
    std::string message;
};

template <typename T>
using Result = std::expected<T, Error>;

[[nodiscard]] std::string_view error_code_name(ErrorCode code) noexcept;

} // namespace hw::domain
