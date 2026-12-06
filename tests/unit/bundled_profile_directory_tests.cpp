#include "hw/ui/bundled_profile_directory.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>

namespace {

class TemporaryDirectory final {
public:
    TemporaryDirectory()
    {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                ("hw-profile-path-test-" + std::to_string(stamp));
        std::filesystem::create_directories(path_);
    }

    ~TemporaryDirectory()
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

TEST(BundledProfileDirectoryTests, PrefersAdjacentProfilesForDevelopmentBuilds)
{
    TemporaryDirectory temporary;
    const auto application_directory = temporary.path() / "build";
    const auto adjacent = application_directory / "profiles";
    const auto packaged = application_directory.parent_path() / "Resources" / "profiles";
    std::filesystem::create_directories(adjacent);
    std::filesystem::create_directories(packaged);

    EXPECT_EQ(hw::ui::bundled_profile_directory(application_directory), adjacent);
}

TEST(BundledProfileDirectoryTests, ResolvesSampleProfilesInsideTheProfilesDirectory)
{
    TemporaryDirectory temporary;
    const auto application_directory = temporary.path() / "build";
    const auto profiles_directory = application_directory / "profiles";
    std::filesystem::create_directories(profiles_directory);

    const auto profiles = hw::ui::bundled_sample_profile_paths(application_directory);

    EXPECT_EQ(profiles.alphabet_and_punctuation,
              profiles_directory / "synthetic-generation-profile");
    EXPECT_EQ(profiles.basic, profiles_directory / "profile");
}

TEST(BundledProfileDirectoryTests, ResolvesResourcesForMacOSApplicationBundles)
{
    TemporaryDirectory temporary;
    const auto application_directory = temporary.path() / "Handwriting Studio.app" /
                                       "Contents" / "MacOS";
    const auto packaged = application_directory.parent_path() / "Resources" / "profiles";
    std::filesystem::create_directories(packaged);

    EXPECT_EQ(hw::ui::bundled_profile_directory(application_directory), packaged);

    const auto profiles = hw::ui::bundled_sample_profile_paths(application_directory);
    EXPECT_EQ(profiles.alphabet_and_punctuation,
              packaged / "synthetic-generation-profile");
    EXPECT_EQ(profiles.basic, packaged / "profile");
}

} // namespace
