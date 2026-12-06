#include "hw/ui/bundled_profile_directory.hpp"

namespace hw::ui {

std::filesystem::path bundled_profile_directory(
    const std::filesystem::path& application_directory)
{
    const auto adjacent_directory = application_directory / "profiles";
    std::error_code error;
    if (std::filesystem::is_directory(adjacent_directory, error) && !error) {
        return adjacent_directory;
    }

    return application_directory.parent_path() / "Resources" / "profiles";
}

BundledSampleProfilePaths bundled_sample_profile_paths(
    const std::filesystem::path& application_directory)
{
    const auto profile_directory = bundled_profile_directory(application_directory);
    return {
        profile_directory / "synthetic-generation-profile",
        profile_directory / "profile",
    };
}

} // namespace hw::ui
