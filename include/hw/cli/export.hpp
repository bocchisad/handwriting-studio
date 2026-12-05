#pragma once

#include <cstddef>
#include <functional>
#include <iosfwd>
#include <span>
#include <stop_token>
#include <string_view>

namespace hw::cli {

using ExportProgressCallback = std::function<void(std::size_t completed_pages,
                                                  std::size_t total_pages)>;

[[nodiscard]] int run_export_command(
    std::span<const std::string_view> arguments,
    std::ostream& output,
    std::ostream& errors,
    std::stop_token stop_token = {},
    ExportProgressCallback progress = {});

} // namespace hw::cli
