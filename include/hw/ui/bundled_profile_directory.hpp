#pragma once

#include <filesystem>

namespace hw::ui {

struct BundledSampleProfilePaths {
    std::filesystem::path alphabet_and_punctuation;
    std::filesystem::path basic;
};

[[nodiscard]] std::filesystem::path bundled_profile_directory(
    const std::filesystem::path& application_directory);

[[nodiscard]] BundledSampleProfilePaths bundled_sample_profile_paths(
    const std::filesystem::path& application_directory);

} // namespace hw::ui
