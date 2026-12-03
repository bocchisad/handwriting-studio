#include "hw/domain/result.hpp"

namespace hw::domain {

std::string_view error_code_name(const ErrorCode code) noexcept
{
    switch (code) {
    case ErrorCode::invalid_argument:
        return "INVALID_ARGUMENT";
    case ErrorCode::io_error:
        return "IO_ERROR";
    case ErrorCode::unsupported_feature:
        return "UNSUPPORTED_FEATURE";
    }

    return "UNKNOWN_ERROR";
}

} // namespace hw::domain
