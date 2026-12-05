#include "hw/domain/result.hpp"

namespace hw::domain {

std::string_view error_code_name(const ErrorCode code) noexcept
{
    switch (code) {
    case ErrorCode::invalid_argument:
        return "INVALID_ARGUMENT";
    case ErrorCode::invalid_archive:
        return "INVALID_ARCHIVE";
    case ErrorCode::invalid_geometry:
        return "INVALID_GEOMETRY";
    case ErrorCode::invalid_profile:
        return "INVALID_PROFILE";
    case ErrorCode::invalid_utf8:
        return "INVALID_UTF8";
    case ErrorCode::io_error:
        return "IO_ERROR";
    case ErrorCode::duplicate_id:
        return "DUPLICATE_ID";
    case ErrorCode::hash_mismatch:
        return "HASH_MISMATCH";
    case ErrorCode::parse_error:
        return "PARSE_ERROR";
    case ErrorCode::resource_limit:
        return "RESOURCE_LIMIT";
    case ErrorCode::unsupported_feature:
        return "UNSUPPORTED_FEATURE";
    case ErrorCode::unsupported_svg:
        return "UNSUPPORTED_SVG";
    case ErrorCode::operation_cancelled:
        return "OPERATION_CANCELLED";
    }

    return "UNKNOWN_ERROR";
}

} // namespace hw::domain
