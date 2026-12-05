#include "hw/cli/generate.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Json = nlohmann::json;

[[nodiscard]] std::map<std::string, std::string> read_profile_files(const std::filesystem::path& root)
{
    std::map<std::string, std::string> files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator{root}) {
        if (!entry.is_regular_file()) {
            continue;
        }
        std::ifstream stream{entry.path(), std::ios::binary};
        files.emplace(std::filesystem::relative(entry.path(), root).generic_string(),
                      std::string{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}});
    }
    return files;
}

TEST(GenerateCliTests, EmitsVersionedSceneJsonWithDisclosureAndSourceRanges)
{
    const auto root = std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic-generation-profile";
    const auto before = read_profile_files(root);
    const std::string profile = root.string();
    const std::string_view arguments[]{"generate", profile, "--text", "hello, world!", "--seed", "18446744073709551615"};
    std::ostringstream output;
    std::ostringstream errors;

    EXPECT_EQ(hw::cli::run_generate_command(arguments, output, errors), 0);
    EXPECT_TRUE(errors.str().empty()) << errors.str();
    const Json scene = Json::parse(output.str());
    EXPECT_EQ(scene.at("schema"), "hwscene");
    EXPECT_EQ(scene.at("schema_version"), 2);
    EXPECT_EQ(scene.at("engine_algorithm_version"), 2);
    EXPECT_TRUE(scene.at("cursive_preset_id").is_null());
    EXPECT_EQ(scene.at("seed"), "18446744073709551615");
    EXPECT_EQ(scene.at("source_text"), "hello, world!");
    EXPECT_TRUE(scene.at("export_allowed").get<bool>());
    EXPECT_FALSE(scene.at("disclosure").get<std::string>().empty());
    ASSERT_EQ(scene.at("pages").size(), 1U);
    ASSERT_EQ(scene.at("pages").front().at("items").size(), 12U);
    std::set<std::string> placement_ids;
    for (const auto& page : scene.at("pages")) {
        for (const auto& item : page.at("items")) {
            const auto placement_id = item.at("placement_id").get<std::string>();
            EXPECT_NE(placement_id, "0");
            EXPECT_TRUE(placement_ids.insert(placement_id).second);
        }
    }
    EXPECT_EQ(scene.at("pages").front().at("items").front().at("source_range").at("byte_offset"), 0U);
    EXPECT_EQ(scene.at("pages").front().at("items").front().at("source_range").at("byte_length"), 1U);
    EXPECT_EQ(scene.at("pages").front().at("items")[5].at("glyph_key"), ",");
    EXPECT_FALSE(scene.at("pages").front().at("items")[5].at("paths_mm").empty());
    std::ostringstream repeated_output;
    std::ostringstream repeated_errors;
    EXPECT_EQ(hw::cli::run_generate_command(arguments, repeated_output, repeated_errors), 0);
    EXPECT_EQ(repeated_output.str(), output.str());
    EXPECT_EQ(read_profile_files(root), before);
}

TEST(GenerateCliTests, ReportsMissingGlyphAsVisiblePlaceholderAndBlocksExport)
{
    const auto root = std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic-generation-profile";
    const std::string profile = root.string();
    const std::string_view arguments[]{"generate", profile, "--text", "Ω", "--seed", "7"};
    std::ostringstream output;
    std::ostringstream errors;

    EXPECT_EQ(hw::cli::run_generate_command(arguments, output, errors), 0);
    const Json scene = Json::parse(output.str());
    EXPECT_FALSE(scene.at("export_allowed").get<bool>());
    ASSERT_EQ(scene.at("pages").front().at("items").size(), 1U);
    EXPECT_EQ(scene.at("pages").front().at("items").front().at("kind").get<std::string>(), "missing_glyph");
    EXPECT_EQ(scene.at("pages").front().at("items").front().at("glyph_key").get<std::string>(), "Ω");
    ASSERT_EQ(scene.at("diagnostics").size(), 1U);
    EXPECT_EQ(scene.at("diagnostics").front().at("code"), "MISSING_GLYPH");
}

TEST(GenerateCliTests, RejectsMalformedArgumentsAndUnsignedSeedOverflow)
{
    std::ostringstream output;
    std::ostringstream errors;
    const std::string_view usage_args[]{"generate", "profile"};
    EXPECT_EQ(hw::cli::run_generate_command(usage_args, output, errors), 2);
    EXPECT_NE(errors.str().find("Usage:"), std::string::npos);

    errors.str({});
    errors.clear();
    const auto root = std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic-generation-profile";
    const std::string profile = root.string();
    const std::string_view overflow_args[]{"generate", profile, "--text", "a", "--seed", "18446744073709551616"};
    EXPECT_EQ(hw::cli::run_generate_command(overflow_args, output, errors), 2);
    EXPECT_NE(errors.str().find("INVALID_ARGUMENT"), std::string::npos);

    errors.str({});
    errors.clear();
    const std::string_view empty_seed_args[]{"generate", profile, "--text", "a", "--seed", ""};
    EXPECT_EQ(hw::cli::run_generate_command(empty_seed_args, output, errors), 2);
    EXPECT_NE(errors.str().find("INVALID_ARGUMENT"), std::string::npos);
}

TEST(GenerateCliTests, InvalidUtf8FailsWithoutWritingSceneJson)
{
    const auto root = std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic-generation-profile";
    const std::string profile = root.string();
    const std::string invalid_text{"\xc3\x28", 2};
    const std::string_view arguments[]{"generate", profile, "--text", invalid_text, "--seed", "3"};
    std::ostringstream output;
    std::ostringstream errors;

    EXPECT_EQ(hw::cli::run_generate_command(arguments, output, errors), 1);
    EXPECT_TRUE(output.str().empty());
    EXPECT_NE(errors.str().find("INVALID_UTF8"), std::string::npos);
}

} // namespace
