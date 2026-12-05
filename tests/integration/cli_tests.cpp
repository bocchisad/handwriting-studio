#include "hw/cli/validate_profile.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <sstream>
#include <string_view>

namespace {

using hw::cli::run_validate_profile_command;

TEST(CliTests, ValidatesSampleDirectoryAndArchive)
{
    std::ostringstream output;
    std::ostringstream errors;
    const std::string directory = (std::filesystem::path{HW_SOURCE_DIR} / "examples/profile").string();
    const std::string_view directory_args[]{"validate-profile", directory};
    EXPECT_EQ(run_validate_profile_command(directory_args, output, errors), 0);
    EXPECT_TRUE(errors.str().empty());
    EXPECT_NE(output.str().find("eaa57f06-0580-4b48-953d-fc6d12ba0001"), std::string::npos);
    EXPECT_NE(output.str().find("Revision: 1"), std::string::npos);
    EXPECT_NE(output.str().find("Glyphs: 1"), std::string::npos);
    EXPECT_NE(output.str().find("Variants: 2"), std::string::npos);
    EXPECT_NE(output.str().find("SHA-256:"), std::string::npos);

    output.str({});
    output.clear();
    const std::string archive = (std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic.hwprofile").string();
    const std::string_view archive_args[]{"validate-profile", archive};
    EXPECT_EQ(run_validate_profile_command(archive_args, output, errors), 0);
}

TEST(CliTests, MissingArgumentReturnsUsageExitCode)
{
    std::ostringstream output;
    std::ostringstream errors;
    const std::string_view args[]{"validate-profile"};
    EXPECT_EQ(run_validate_profile_command(args, output, errors), 2);
    EXPECT_NE(errors.str().find("Usage:"), std::string::npos);
}

TEST(CliTests, InvalidProfileReturnsFailureAndStableCode)
{
    const auto invalid = std::filesystem::temp_directory_path() / "hwcli-invalid-profile";
    std::filesystem::remove_all(invalid);
    std::filesystem::create_directories(invalid);
    std::ostringstream output;
    std::ostringstream errors;
    const std::string path = invalid.string();
    const std::string_view args[]{"validate-profile", path};
    EXPECT_EQ(run_validate_profile_command(args, output, errors), 1);
    EXPECT_NE(errors.str().find("INVALID_PROFILE"), std::string::npos);
    EXPECT_TRUE(output.str().empty());
    std::filesystem::remove_all(invalid);
}

} // namespace
