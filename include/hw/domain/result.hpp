#pragma once

#include <expected>
#include <string>
#include <string_view>

namespace hw::domain {

enum class ErrorCode {
    invalid_argument,
    invalid_archive,
    invalid_geometry,
    invalid_profile,
    invalid_utf8,
    io_error,
    duplicate_id,
    hash_mismatch,
    parse_error,
    resource_limit,
    unsupported_feature,
    unsupported_svg,
    operation_cancelled,
};

struct Error {
    ErrorCode code;
    std::string message;
};

template <typename T>
using Result = std::expected<T, Error>;

[[nodiscard]] std::string_view error_code_name(ErrorCode code) noexcept;

} // namespace hw::domain
