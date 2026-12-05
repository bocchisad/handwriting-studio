#include "hw/application/scene_codec.hpp"
#include "hw/io/profile_loader.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>

namespace {

[[nodiscard]] hw::domain::Result<hw::engine::GenerationResult> make_generation(
    const std::string& text)
{
    const auto profile = hw::io::load_profile(
        std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic-generation-profile");
    if (!profile) {
        return std::unexpected{profile.error()};
    }
    hw::engine::GenerationSettings settings;
    settings.seed = 123456U;
    return hw::engine::generate(text, **profile, settings);
}

[[nodiscard]] hw::domain::Result<hw::engine::GenerationResult> make_cursive_generation(
    const std::string& text)
{
    const auto profile = hw::io::load_profile(
        std::filesystem::path{HW_SOURCE_DIR} / "examples/m6-cursive-profile");
    if (!profile) return std::unexpected{profile.error()};
    hw::engine::GenerationSettings settings;
    settings.seed = 42U;
    settings.cursive_preset_id = "gentle";
    return hw::engine::generate(text, **profile, settings);
}

TEST(SceneCodecTests, HwsceneEncodingRoundTripsTheFrozenSceneAndDiagnostics)
{
    const auto generated = make_generation("hello 😀");
    ASSERT_TRUE(generated) << generated.error().message;
    ASSERT_FALSE(generated->export_allowed);
    ASSERT_FALSE(generated->diagnostics.empty());

    const auto encoded = hw::application::serialize_scene_json(*generated);
    ASSERT_TRUE(encoded) << encoded.error().message;
    const auto decoded = hw::application::parse_scene_json(*encoded);
    ASSERT_TRUE(decoded) << decoded.error().message;
    const auto encoded_again = hw::application::serialize_scene_json(*decoded);
    ASSERT_TRUE(encoded_again) << encoded_again.error().message;

    EXPECT_EQ(*encoded_again, *encoded);
    EXPECT_FALSE(decoded->export_allowed);
    EXPECT_EQ(decoded->scene->disclosure_text, generated->scene->disclosure_text);
    EXPECT_EQ(decoded->scene->pages.size(), generated->scene->pages.size());
}

TEST(SceneCodecTests, RejectsUnknownV1FieldsInsteadOfDiscardingThem)
{
    const auto generated = make_generation("hello");
    ASSERT_TRUE(generated) << generated.error().message;
    auto encoded = hw::application::serialize_scene_json(*generated);
    ASSERT_TRUE(encoded) << encoded.error().message;
    auto document = nlohmann::json::parse(*encoded);
    document["unrecognized"] = true;

    const auto decoded = hw::application::parse_scene_json(document.dump());

    ASSERT_FALSE(decoded);
    EXPECT_EQ(decoded.error().code, hw::domain::ErrorCode::parse_error);
}

TEST(SceneCodecTests, RejectsSceneRangesThatPointIntoUtf8CodeUnits)
{
    const auto generated = make_generation("hello 😀");
    ASSERT_TRUE(generated) << generated.error().message;
    const auto encoded = hw::application::serialize_scene_json(*generated);
    ASSERT_TRUE(encoded) << encoded.error().message;
    auto document = nlohmann::json::parse(*encoded);
    bool changed = false;
    for (auto& page : document["pages"]) {
        for (auto& item : page["items"]) {
            if (item["kind"] == "missing_glyph") {
                item["source_range"]["byte_offset"] =
                    item["source_range"]["byte_offset"].get<std::uint64_t>() + 1U;
                changed = true;
            }
        }
    }
    ASSERT_TRUE(changed);

    const auto decoded = hw::application::parse_scene_json(document.dump());

    ASSERT_FALSE(decoded);
    EXPECT_EQ(decoded.error().code, hw::domain::ErrorCode::invalid_utf8);
}

TEST(SceneCodecTests, RejectsStoredItemBoundsThatDoNotMatchPathGeometry)
{
    const auto generated = make_generation("a");
    ASSERT_TRUE(generated) << generated.error().message;
    const auto encoded = hw::application::serialize_scene_json(*generated);
    ASSERT_TRUE(encoded) << encoded.error().message;
    auto document = nlohmann::json::parse(*encoded);
    auto& item = document["pages"][0]["items"][0];
    ASSERT_FALSE(item["paths_mm"].empty());
    auto& point = item["paths_mm"][0]["commands"][0]["point"];
    point["x"] = point["x"].get<double>() + 0.25;

    const auto decoded = hw::application::parse_scene_json(document.dump());

    ASSERT_FALSE(decoded);
    EXPECT_EQ(decoded.error().code, hw::domain::ErrorCode::invalid_geometry);
}

TEST(SceneCodecTests, RejectsStoredPageBoundsThatDoNotMatchItemGeometry)
{
    const auto generated = make_generation("a");
    ASSERT_TRUE(generated) << generated.error().message;
    const auto encoded = hw::application::serialize_scene_json(*generated);
    ASSERT_TRUE(encoded) << encoded.error().message;
    auto document = nlohmann::json::parse(*encoded);
    auto& page_bounds = document["pages"][0]["ink_bounds_mm"];
    ASSERT_FALSE(page_bounds.is_null());
    page_bounds["max_x"] = page_bounds["max_x"].get<double>() + 0.25;

    const auto decoded = hw::application::parse_scene_json(document.dump());

    ASSERT_FALSE(decoded);
    EXPECT_EQ(decoded.error().code, hw::domain::ErrorCode::invalid_geometry);
}

TEST(SceneCodecTests, RejectsExportableSceneWhoseInkExceedsPhysicalPage)
{
    const auto generated = make_generation("a");
    ASSERT_TRUE(generated) << generated.error().message;
    ASSERT_TRUE(generated->export_allowed);
    const auto encoded = hw::application::serialize_scene_json(*generated);
    ASSERT_TRUE(encoded) << encoded.error().message;
    auto document = nlohmann::json::parse(*encoded);
    auto& page = document["pages"][0];
    auto& item = page["items"][0];
    const double delta = page["width_mm"].get<double>();
    item["baseline_mm"]["x"] = item["baseline_mm"]["x"].get<double>() + delta;
    for (auto& path : item["paths_mm"]) {
        for (auto& command : path["commands"]) {
            for (const auto key : {"point", "control", "control1", "control2"}) {
                if (command.contains(key)) {
                    command[key]["x"] = command[key]["x"].get<double>() + delta;
                }
            }
        }
    }
    for (const auto key : {"min_x", "max_x"}) {
        item["bounds_mm"][key] = item["bounds_mm"][key].get<double>() + delta;
        page["ink_bounds_mm"][key] = page["ink_bounds_mm"][key].get<double>() + delta;
    }

    const auto decoded = hw::application::parse_scene_json(document.dump());

    ASSERT_FALSE(decoded);
    EXPECT_EQ(decoded.error().code, hw::domain::ErrorCode::invalid_geometry);
}

TEST(SceneCodecTests, WritesV2PlacementIdsKindsLigatureMetadataAndPreset)
{
    const auto generated = make_cursive_generation("ab");
    ASSERT_TRUE(generated) << generated.error().message;
    const auto encoded = hw::application::serialize_scene_json(*generated);
    ASSERT_TRUE(encoded) << encoded.error().message;
    const auto document = nlohmann::json::parse(*encoded);

    EXPECT_EQ(document.at("schema_version"), 2U);
    EXPECT_EQ(document.at("cursive_preset_id"), "gentle");
    ASSERT_EQ(document.at("pages").front().at("items").size(), 1U);
    const auto& item = document.at("pages").front().at("items").front();
    EXPECT_EQ(item.at("placement_id"), "1");
    EXPECT_EQ(item.at("kind"), "ligature");
    EXPECT_EQ(item.at("ligature_id"), "ab");

    const auto decoded = hw::application::parse_scene_json(*encoded);
    ASSERT_TRUE(decoded) << decoded.error().message;
    ASSERT_EQ(decoded->scene->pages.front().items.front().kind,
              hw::engine::SceneItemKind::ligature);
    EXPECT_EQ(decoded->scene->pages.front().items.front().placement_id, 1U);
    ASSERT_TRUE(decoded->scene->pages.front().items.front().ligature_id.has_value());
    EXPECT_EQ(*decoded->scene->pages.front().items.front().ligature_id, "ab");
    EXPECT_EQ(decoded->scene->cursive_preset_id, std::optional<std::string>{"gentle"});
}

TEST(SceneCodecTests, DecodesV1ScenesAndAssignsDeterministicPlacementIds)
{
    const auto generated = make_generation("a?");
    ASSERT_TRUE(generated) << generated.error().message;
    const auto encoded = hw::application::serialize_scene_json(*generated);
    ASSERT_TRUE(encoded) << encoded.error().message;
    auto document = nlohmann::json::parse(*encoded);
    document["schema_version"] = 1U;
    document["engine_algorithm_version"] = 1U;
    document.erase("cursive_preset_id");
    for (auto& page : document["pages"]) {
        for (auto& item : page["items"]) {
            item.erase("placement_id");
            item.erase("ligature_id");
        }
    }

    const auto decoded = hw::application::parse_scene_json(document.dump());
    ASSERT_TRUE(decoded) << decoded.error().message;
    const auto& items = decoded->scene->pages.front().items;
    ASSERT_EQ(items.size(), 2U);
    EXPECT_EQ(items[0].placement_id, 1U);
    EXPECT_EQ(items[1].placement_id, 2U);
    EXPECT_EQ(decoded->scene->algorithm_version, 1U);

    const auto canonical = hw::application::serialize_scene_json(*decoded);
    ASSERT_TRUE(canonical) << canonical.error().message;
    const auto canonical_json = nlohmann::json::parse(*canonical);
    EXPECT_EQ(canonical_json.at("schema_version"), 2U);
    EXPECT_EQ(canonical_json.at("engine_algorithm_version"), 1U);
    EXPECT_EQ(canonical_json.at("pages").front().at("items")[0].at("placement_id"), "1");
}

TEST(SceneCodecTests, RejectsDuplicateAndOutOfRangePlacementIds)
{
    const auto generated = make_generation("ab");
    ASSERT_TRUE(generated) << generated.error().message;
    const auto encoded = hw::application::serialize_scene_json(*generated);
    ASSERT_TRUE(encoded) << encoded.error().message;
    const auto original = nlohmann::json::parse(*encoded);
    ASSERT_GE(original["pages"].front()["items"].size(), 2U);

    auto duplicate = original;
    duplicate["pages"].front()["items"][1]["placement_id"] =
        duplicate["pages"].front()["items"][0]["placement_id"];
    const auto duplicate_result = hw::application::parse_scene_json(duplicate.dump());
    ASSERT_FALSE(duplicate_result);
    EXPECT_EQ(duplicate_result.error().code, hw::domain::ErrorCode::duplicate_id);

    auto overflow = original;
    overflow["pages"].front()["items"][0]["placement_id"] = "18446744073709551616";
    const auto overflow_result = hw::application::parse_scene_json(overflow.dump());
    ASSERT_FALSE(overflow_result);
    EXPECT_EQ(overflow_result.error().code, hw::domain::ErrorCode::parse_error);

    auto zero = original;
    zero["pages"].front()["items"][0]["placement_id"] = "0";
    const auto zero_result = hw::application::parse_scene_json(zero.dump());
    ASSERT_FALSE(zero_result);
    EXPECT_EQ(zero_result.error().code, hw::domain::ErrorCode::parse_error);

    auto unknown = original;
    unknown["pages"].front()["items"][0]["future_item_field"] = true;
    const auto unknown_result = hw::application::parse_scene_json(unknown.dump());
    ASSERT_FALSE(unknown_result);
    EXPECT_EQ(unknown_result.error().code, hw::domain::ErrorCode::parse_error);
}

TEST(SceneCodecTests, RequiresPlacementIdsInV2AndRejectsV1WithCurrentAlgorithm)
{
    const auto generated = make_generation("a");
    ASSERT_TRUE(generated) << generated.error().message;
    const auto encoded = hw::application::serialize_scene_json(*generated);
    ASSERT_TRUE(encoded) << encoded.error().message;
    const auto original = nlohmann::json::parse(*encoded);

    auto missing_id = original;
    missing_id["pages"].front()["items"].front().erase("placement_id");
    const auto missing_id_result = hw::application::parse_scene_json(missing_id.dump());
    ASSERT_FALSE(missing_id_result);
    EXPECT_EQ(missing_id_result.error().code, hw::domain::ErrorCode::parse_error);

    auto invalid_v1 = original;
    invalid_v1["schema_version"] = 1U;
    const auto invalid_v1_result = hw::application::parse_scene_json(invalid_v1.dump());
    ASSERT_FALSE(invalid_v1_result);
    EXPECT_EQ(invalid_v1_result.error().code, hw::domain::ErrorCode::unsupported_feature);
}

} // namespace
