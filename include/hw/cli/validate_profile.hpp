#pragma once

#include <span>
#include <string_view>
#include <iosfwd>

namespace hw::cli {

[[nodiscard]] int run_validate_profile_command(
    std::span<const std::string_view> arguments,
    std::ostream& output,
    std::ostream& errors);

} // namespace hw::cli
