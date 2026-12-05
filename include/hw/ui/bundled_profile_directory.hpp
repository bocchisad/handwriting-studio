#pragma once

#include <filesystem>

namespace hw::ui {

[[nodiscard]] std::filesystem::path bundled_profile_directory(
    const std::filesystem::path& application_directory);

} // namespace hw::ui
