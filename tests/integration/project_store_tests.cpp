#include "hw/application/project_store.hpp"
#include "hw/application/scene_codec.hpp"
#include "hw/application/document_appearance.hpp"
#include "hw/engine/generator.hpp"
#include "hw/geometry/geometry.hpp"
#include "hw/io/archive.hpp"
#include "hw/io/profile_loader.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <zip.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using Json = nlohmann::json;
using hw::application::ProjectSnapshot;
using hw::domain::ErrorCode;
using hw::io::ArchiveEntry;

[[nodiscard]] std::string path_utf8(const std::filesystem::path& path)
{
    const auto encoded = path.u8string();
    return {reinterpret_cast<const char*>(encoded.data()), encoded.size()};
}

class TemporaryDirectory {
public:
    TemporaryDirectory()
    {
        static std::atomic<unsigned long long> serial{};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                ("hw-project-store-" + std::to_string(stamp) + "-" +
                 std::to_string(serial.fetch_add(1U)));
        std::filesystem::create_directories(path_);
    }

    ~TemporaryDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

[[nodiscard]] std::string text_of(const std::vector<std::byte>& bytes)
{
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

[[nodiscard]] std::vector<std::byte> bytes_of(const std::string_view text)
{
    const auto* begin = reinterpret_cast<const std::byte*>(text.data());
    return {begin, begin + static_cast<std::ptrdiff_t>(text.size())};
}

[[nodiscard]] std::string file_contents(const std::filesystem::path& path)
{
    std::ifstream input{path, std::ios::binary};
    if (!input) throw std::runtime_error("could not read project-store fixture bytes");
    return {std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] std::string sha256_hex(const std::vector<std::byte>& bytes)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int size = 0;
    if (EVP_Digest(bytes.data(), bytes.size(), digest.data(), &size, EVP_sha256(), nullptr) != 1 || size != 32U) {
        throw std::runtime_error("OpenSSL SHA-256 failed in test fixture");
    }
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    for (unsigned int index = 0; index < size; ++index) {
        result.push_back(digits[digest[index] >> 4U]);
        result.push_back(digits[digest[index] & 0x0fU]);
    }
    return result;
}

[[nodiscard]] hw::domain::Result<ProjectSnapshot> make_snapshot(
    const std::filesystem::path& profile_path =
        std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic-generation-profile",
    const std::optional<std::string> cursive_preset_id = std::nullopt)
{
    const auto loaded = hw::io::load_profile(profile_path);
    if (!loaded) {
        return std::unexpected{loaded.error()};
    }
    hw::engine::GenerationSettings settings;
    settings.page_width_mm = 205.0;
    settings.page_height_mm = 285.0;
    settings.margin_left_mm = 12.0;
    settings.margin_right_mm = 14.0;
    settings.margin_top_mm = 18.0;
    settings.margin_bottom_mm = 17.0;
    settings.em_size_mm = 13.0;
    settings.line_height_mm = 16.0;
    settings.space_width_em = 0.4;
    settings.missing_glyph_advance_em = 0.7;
    settings.tab_columns = 5;
    settings.min_scale = 0.9;
    settings.max_scale = 1.1;
    settings.min_shear = -0.08;
    settings.max_shear = 0.09;
    settings.min_tracking_mm = -0.15;
    settings.max_tracking_mm = 0.25;
    settings.seed = 0xA1B2C3D4U;
    settings.algorithm_version = 2U;
    settings.cursive_preset_id = cursive_preset_id;
    settings.max_pages = 20U;
    settings.max_input_bytes = 2U * 1024U * 1024U;
    settings.max_glyphs = 500'000U;
    settings.max_tokens = 500'000U;
    auto generated = hw::engine::generate("hello 😀", **loaded, settings);
    if (!generated) {
        return std::unexpected{generated.error()};
    }
    return ProjectSnapshot{
        "49b6297c-53cf-4e91-a950-63ba95860a24",
        7U,
        "draft text saved separately from the frozen scene",
        settings,
        *loaded,
        std::move(*generated),
        {},
        hw::application::DocumentAppearance{},
    };
}

[[nodiscard]] bool write_raw_zip(const std::filesystem::path& path,
                                 const std::vector<ArchiveEntry>& entries)
{
    int error{};
    const std::string encoded_path = path_utf8(path);
    zip_t* archive = zip_open(encoded_path.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &error);
    if (archive == nullptr) {
        return false;
    }
    bool ok = true;
    for (const auto& entry : entries) {
        zip_source_t* source = zip_source_buffer(archive, entry.bytes.data(), entry.bytes.size(), 0);
        if (source == nullptr) {
            ok = false;
            break;
        }
        if (zip_file_add(archive, entry.name.c_str(), source, ZIP_FL_ENC_UTF_8) < 0) {
            zip_source_free(source);
            ok = false;
            break;
        }
    }
    if (!ok) {
        zip_discard(archive);
        return false;
    }
    return zip_close(archive) == 0;
}

[[nodiscard]] bool refresh_project_hashes(std::vector<ArchiveEntry>& entries)
{
    auto manifest = std::ranges::find(entries, "manifest.json", &ArchiveEntry::name);
    if (manifest == entries.end()) {
        return false;
    }
    Json parsed = Json::parse(text_of(manifest->bytes));
    Json hashes = Json::object();
    for (const auto& entry : entries) {
        if (entry.name != "manifest.json") {
            hashes[entry.name] = sha256_hex(entry.bytes);
        }
    }
    parsed["entry_hashes"] = std::move(hashes);
    manifest->bytes = bytes_of(parsed.dump());
    return true;
}

[[nodiscard]] std::vector<ArchiveEntry> archive_with_mutation(
    const std::filesystem::path& source, const std::filesystem::path& destination,
    const std::string_view entry_name,
    const std::function<void(std::vector<ArchiveEntry>&, ArchiveEntry&)>& mutation,
    const bool refresh_hashes = true)
{
    auto entries = hw::io::read_zip_archive(source);
    if (!entries) {
        throw std::runtime_error(entries.error().message);
    }
    auto found = std::ranges::find(*entries, entry_name, &ArchiveEntry::name);
    if (found == entries->end()) {
        throw std::runtime_error("archive fixture is missing a required member");
    }
    mutation(*entries, *found);
    if (refresh_hashes && !refresh_project_hashes(*entries)) {
        throw std::runtime_error("could not refresh project manifest hashes");
    }
    if (!write_raw_zip(destination, *entries)) {
        throw std::runtime_error("could not write mutated ZIP fixture");
    }
    return std::move(*entries);
}

[[nodiscard]] std::string frozen_scene_json(const ProjectSnapshot& project)
{
    const auto encoded = hw::application::serialize_scene_json(project.generation);
    if (!encoded) {
        throw std::runtime_error(encoded.error().message);
    }
    return *encoded;
}

TEST(ProjectStoreTests, RoundTripsCompleteSettingsDiagnosticsAndFrozenScene)
{
    TemporaryDirectory temporary;
    const auto project = make_snapshot();
    ASSERT_TRUE(project) << project.error().message;
    const auto path = temporary.path() / "phrase.hwproject";

    const auto saved = hw::application::save_project(*project, path);
    ASSERT_TRUE(saved) << saved.error().message;
    const auto loaded = hw::application::load_project(path);
    ASSERT_TRUE(loaded) << loaded.error().message;

    EXPECT_EQ(loaded->project_id, project->project_id);
    EXPECT_EQ(loaded->revision, 7U);
    EXPECT_EQ(loaded->source_text, "draft text saved separately from the frozen scene");
    EXPECT_EQ(loaded->settings.page_width_mm, project->settings.page_width_mm);
    EXPECT_EQ(loaded->settings.page_height_mm, project->settings.page_height_mm);
    EXPECT_EQ(loaded->settings.margin_left_mm, project->settings.margin_left_mm);
    EXPECT_EQ(loaded->settings.margin_right_mm, project->settings.margin_right_mm);
    EXPECT_EQ(loaded->settings.margin_top_mm, project->settings.margin_top_mm);
    EXPECT_EQ(loaded->settings.margin_bottom_mm, project->settings.margin_bottom_mm);
    EXPECT_EQ(loaded->settings.em_size_mm, project->settings.em_size_mm);
    EXPECT_EQ(loaded->settings.line_height_mm, project->settings.line_height_mm);
    EXPECT_EQ(loaded->settings.space_width_em, project->settings.space_width_em);
    EXPECT_EQ(loaded->settings.missing_glyph_advance_em, project->settings.missing_glyph_advance_em);
    EXPECT_EQ(loaded->settings.tab_columns, project->settings.tab_columns);
    EXPECT_EQ(loaded->settings.min_scale, project->settings.min_scale);
    EXPECT_EQ(loaded->settings.max_scale, project->settings.max_scale);
    EXPECT_EQ(loaded->settings.min_shear, project->settings.min_shear);
    EXPECT_EQ(loaded->settings.max_shear, project->settings.max_shear);
    EXPECT_EQ(loaded->settings.min_tracking_mm, project->settings.min_tracking_mm);
    EXPECT_EQ(loaded->settings.max_tracking_mm, project->settings.max_tracking_mm);
    EXPECT_EQ(loaded->settings.seed, project->settings.seed);
    EXPECT_EQ(loaded->settings.algorithm_version, project->settings.algorithm_version);
    EXPECT_EQ(loaded->settings.max_pages, project->settings.max_pages);
    EXPECT_EQ(loaded->settings.max_input_bytes, project->settings.max_input_bytes);
    EXPECT_EQ(loaded->settings.max_glyphs, project->settings.max_glyphs);
    EXPECT_EQ(loaded->settings.max_tokens, project->settings.max_tokens);
    EXPECT_FALSE(loaded->generation.export_allowed);
    ASSERT_FALSE(loaded->generation.diagnostics.empty());
    EXPECT_EQ(loaded->generation.scene->disclosure_text, project->generation.scene->disclosure_text);
    EXPECT_EQ(frozen_scene_json(*loaded), frozen_scene_json(*project));
    ASSERT_TRUE(loaded->profile);
    EXPECT_EQ(loaded->profile->id, project->profile->id);
}

TEST(ProjectStoreTests, AppearanceRoundTripsInProjectV2)
{
    TemporaryDirectory temporary;
    auto project = make_snapshot();
    ASSERT_TRUE(project) << project.error().message;
    project->appearance = hw::application::DocumentAppearance{
        hw::application::PageBackgroundStyle::grid, hw::geometry::Color{0x20, 0x30, 0x40, 0xc0}};
    const auto path = temporary.path() / "appearance-v2.hwproject";

    ASSERT_TRUE(hw::application::save_project(*project, path));
    const auto archive = hw::io::read_zip_archive(path);
    ASSERT_TRUE(archive);
    const auto manifest = std::ranges::find(*archive, "manifest.json", &ArchiveEntry::name);
    ASSERT_NE(manifest, archive->end());
    EXPECT_EQ(Json::parse(text_of(manifest->bytes)).at("format_version"), 2);
    const auto loaded = hw::application::load_project(path);

    ASSERT_TRUE(loaded) << (loaded ? "" : loaded.error().message);
    EXPECT_EQ(loaded->appearance, project->appearance);
}

TEST(ProjectStoreTests, LegacyProjectV1DefaultsToWhiteBlankAppearance)
{
    TemporaryDirectory temporary;
    auto project = make_snapshot();
    ASSERT_TRUE(project);
    const auto source = temporary.path() / "v2.hwproject";
    ASSERT_TRUE(hw::application::save_project(*project, source));
    auto entries = hw::io::read_zip_archive(source);
    ASSERT_TRUE(entries);
    const auto metadata = std::ranges::find(*entries, "project.json", &ArchiveEntry::name);
    ASSERT_NE(metadata, entries->end());
    Json project_json = Json::parse(text_of(metadata->bytes));
    project_json.erase("appearance");
    metadata->bytes = bytes_of(project_json.dump());
    const auto manifest = std::ranges::find(*entries, "manifest.json", &ArchiveEntry::name);
    ASSERT_NE(manifest, entries->end());
    Json manifest_json = Json::parse(text_of(manifest->bytes));
    manifest_json["format_version"] = 1;
    manifest->bytes = bytes_of(manifest_json.dump());
    ASSERT_TRUE(refresh_project_hashes(*entries));
    const auto legacy = temporary.path() / "legacy-v1.hwproject";
    ASSERT_TRUE(write_raw_zip(legacy, *entries));

    const auto loaded = hw::application::load_project(legacy);

    ASSERT_TRUE(loaded) << (loaded ? "" : loaded.error().message);
    EXPECT_EQ(loaded->appearance, hw::application::DocumentAppearance{});
    EXPECT_EQ(loaded->appearance.background_style, hw::application::PageBackgroundStyle::blank);
    EXPECT_EQ(loaded->appearance.page_color, hw::geometry::Color(255, 255, 255, 255));
}

TEST(ProjectStoreTests, RejectsInvalidAndUnknownProjectAppearanceValues)
{
    TemporaryDirectory temporary;
    const auto project = make_snapshot();
    ASSERT_TRUE(project);
    const auto source = temporary.path() / "valid.hwproject";
    ASSERT_TRUE(hw::application::save_project(*project, source));
    const auto unknown_style_path = temporary.path() / "unknown-style.hwproject";
    ASSERT_NO_THROW((void)archive_with_mutation(source, unknown_style_path, "project.json",
        [](auto&, auto& entry) {
            Json value = Json::parse(text_of(entry.bytes));
            value["appearance"]["background_style"] = "dots";
            entry.bytes = bytes_of(value.dump());
        }));
    const auto malformed_color_path = temporary.path() / "malformed-color.hwproject";
    ASSERT_NO_THROW((void)archive_with_mutation(source, malformed_color_path, "project.json",
        [](auto&, auto& entry) {
            Json value = Json::parse(text_of(entry.bytes));
            value["appearance"]["page_color"] = "midnight-blue";
            entry.bytes = bytes_of(value.dump());
        }));
    const auto unknown_field_path = temporary.path() / "unknown-appearance-field.hwproject";
    ASSERT_NO_THROW((void)archive_with_mutation(source, unknown_field_path, "project.json",
        [](auto&, auto& entry) {
            Json value = Json::parse(text_of(entry.bytes));
            value["appearance"]["unexpected"] = 1;
            entry.bytes = bytes_of(value.dump());
        }));

    const auto unknown_style = hw::application::load_project(unknown_style_path);
    const auto malformed_color = hw::application::load_project(malformed_color_path);
    const auto unknown_field = hw::application::load_project(unknown_field_path);

    ASSERT_FALSE(unknown_style);
    EXPECT_EQ(unknown_style.error().code, ErrorCode::parse_error);
    ASSERT_FALSE(malformed_color);
    EXPECT_EQ(malformed_color.error().code, ErrorCode::parse_error);
    ASSERT_FALSE(unknown_field);
    EXPECT_EQ(unknown_field.error().code, ErrorCode::parse_error);
}

TEST(ProjectStoreTests, RoundTripsSelectedCursivePresetInEditableSettingsAndFrozenScene)
{
    TemporaryDirectory temporary;
    const auto project = make_snapshot(
        std::filesystem::path{HW_SOURCE_DIR} / "examples/m6-cursive-profile", "gentle");
    ASSERT_TRUE(project) << project.error().message;
    const auto path = temporary.path() / "cursive.hwproject";

    ASSERT_TRUE(hw::application::save_project(*project, path));
    const auto loaded = hw::application::load_project(path);

    ASSERT_TRUE(loaded) << loaded.error().message;
    EXPECT_EQ(loaded->settings.cursive_preset_id, std::optional<std::string>{"gentle"});
    EXPECT_EQ(loaded->generation.scene->cursive_preset_id, std::optional<std::string>{"gentle"});
}

TEST(ProjectStoreTests, PreservesEditedSceneGeometryAndPlacementIdsAcrossCanonicalRoundTrips)
{
    TemporaryDirectory temporary;
    const auto source_project = make_snapshot();
    ASSERT_TRUE(source_project) << source_project.error().message;
    ProjectSnapshot edited = *source_project;
    auto scene = std::make_shared<hw::engine::Scene>(*edited.generation.scene);
    ASSERT_FALSE(scene->pages.empty());
    auto& page = scene->pages.front();
    ASSERT_FALSE(page.items.empty());
    auto& item = page.items.front();
    ASSERT_FALSE(item.paths_mm.empty());
    const double delta_x = 0.25;
    const std::uint64_t placement_id = item.placement_id;
    for (auto& path : item.paths_mm) {
        auto moved = hw::geometry::transform_styled_path(
            path, hw::geometry::AffineTransform{1.0, 0.0, 0.0, 1.0, delta_x, 0.0});
        ASSERT_TRUE(moved) << moved.error().message;
        path = std::move(*moved);
    }
    item.baseline_mm.x += delta_x;
    if (!item.bounds_mm.empty) {
        item.bounds_mm.min_x += delta_x;
        item.bounds_mm.max_x += delta_x;
    }
    page.ink_bounds_mm = {};
    for (const auto& page_item : page.items) {
        if (page_item.bounds_mm.empty) {
            continue;
        }
        if (page.ink_bounds_mm.empty) {
            page.ink_bounds_mm = page_item.bounds_mm;
        } else {
            page.ink_bounds_mm.min_x = std::min(page.ink_bounds_mm.min_x, page_item.bounds_mm.min_x);
            page.ink_bounds_mm.min_y = std::min(page.ink_bounds_mm.min_y, page_item.bounds_mm.min_y);
            page.ink_bounds_mm.max_x = std::max(page.ink_bounds_mm.max_x, page_item.bounds_mm.max_x);
            page.ink_bounds_mm.max_y = std::max(page.ink_bounds_mm.max_y, page_item.bounds_mm.max_y);
        }
    }
    edited.generation.scene = scene;
    const std::string expected_scene = frozen_scene_json(edited);

    const auto first_path = temporary.path() / "edited.hwproject";
    ASSERT_TRUE(hw::application::save_project(edited, first_path));
    const auto first_open = hw::application::load_project(first_path);
    ASSERT_TRUE(first_open) << first_open.error().message;
    EXPECT_EQ(frozen_scene_json(*first_open), expected_scene);
    EXPECT_EQ(first_open->generation.scene->pages.front().items.front().placement_id, placement_id);

    const auto second_path = temporary.path() / "edited-reopened.hwproject";
    ASSERT_TRUE(hw::application::save_project(*first_open, second_path));
    const auto second_open = hw::application::load_project(second_path);
    ASSERT_TRUE(second_open) << second_open.error().message;
    EXPECT_EQ(frozen_scene_json(*second_open), expected_scene);
    EXPECT_EQ(second_open->generation.scene->pages.front().items.front().placement_id, placement_id);
}

TEST(ProjectStoreTests, MigratesV1SettingsWithoutRegeneratingFrozenSceneAndAssignsStableIds)
{
    TemporaryDirectory temporary;
    const auto project = make_snapshot();
    ASSERT_TRUE(project) << project.error().message;
    const auto source = temporary.path() / "current.hwproject";
    ASSERT_TRUE(hw::application::save_project(*project, source));
    auto entries = hw::io::read_zip_archive(source);
    ASSERT_TRUE(entries) << entries.error().message;
    const auto project_entry = std::ranges::find(*entries, "project.json", &ArchiveEntry::name);
    const auto scene_entry = std::ranges::find(*entries, "scene.json", &ArchiveEntry::name);
    ASSERT_NE(project_entry, entries->end());
    ASSERT_NE(scene_entry, entries->end());
    Json project_json = Json::parse(text_of(project_entry->bytes));
    project_json["settings"]["algorithm_version"] = 1U;
    project_json["settings"].erase("cursive_preset_id");
    project_entry->bytes = bytes_of(project_json.dump());
    Json scene_json = Json::parse(text_of(scene_entry->bytes));
    Json expected_scene_json = scene_json;
    expected_scene_json["engine_algorithm_version"] = 1U;
    scene_json["schema_version"] = 1U;
    scene_json["engine_algorithm_version"] = 1U;
    scene_json.erase("cursive_preset_id");
    for (auto& page : scene_json["pages"]) {
        for (auto& item : page["items"]) {
            item.erase("placement_id");
            item.erase("ligature_id");
        }
    }
    scene_entry->bytes = bytes_of(scene_json.dump());
    ASSERT_TRUE(refresh_project_hashes(*entries));
    const auto legacy = temporary.path() / "legacy.hwproject";
    ASSERT_TRUE(write_raw_zip(legacy, *entries));

    const auto loaded = hw::application::load_project(legacy);

    ASSERT_TRUE(loaded) << loaded.error().message;
    EXPECT_EQ(loaded->settings.algorithm_version, 2U);
    EXPECT_EQ(loaded->generation.scene->algorithm_version, 1U);
    EXPECT_EQ(loaded->source_text, project->source_text);
    EXPECT_EQ(loaded->generation.scene->source_text, project->generation.scene->source_text);
    EXPECT_EQ(loaded->generation.scene->disclosure_text, project->generation.scene->disclosure_text);
    EXPECT_EQ(loaded->generation.export_allowed, project->generation.export_allowed);
    const auto migrated_scene = hw::application::serialize_scene_json(loaded->generation);
    ASSERT_TRUE(migrated_scene) << migrated_scene.error().message;
    EXPECT_EQ(Json::parse(*migrated_scene), expected_scene_json);
    ASSERT_EQ(loaded->generation.scene->pages.size(), project->generation.scene->pages.size());
    ASSERT_EQ(loaded->generation.scene->pages.front().items.size(),
              project->generation.scene->pages.front().items.size());
    std::uint64_t expected_id = 1U;
    for (std::size_t page_index = 0; page_index < loaded->generation.scene->pages.size(); ++page_index) {
        const auto& actual_page = loaded->generation.scene->pages[page_index];
        const auto& expected_page = project->generation.scene->pages[page_index];
        EXPECT_EQ(actual_page.width_mm, expected_page.width_mm);
        EXPECT_EQ(actual_page.height_mm, expected_page.height_mm);
        ASSERT_EQ(actual_page.items.size(), expected_page.items.size());
        for (std::size_t item_index = 0; item_index < actual_page.items.size(); ++item_index) {
            EXPECT_EQ(actual_page.items[item_index].placement_id, expected_id++);
            EXPECT_EQ(actual_page.items[item_index].baseline_mm.x,
                      expected_page.items[item_index].baseline_mm.x);
            EXPECT_EQ(actual_page.items[item_index].baseline_mm.y,
                      expected_page.items[item_index].baseline_mm.y);
            EXPECT_EQ(actual_page.items[item_index].source_range,
                      expected_page.items[item_index].source_range);
        }
    }

    const auto resaved = temporary.path() / "migrated.hwproject";
    ASSERT_TRUE(hw::application::save_project(*loaded, resaved));
    const auto reopened = hw::application::load_project(resaved);
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->settings.algorithm_version, 2U);
    EXPECT_EQ(reopened->generation.scene->algorithm_version, 1U);
    EXPECT_EQ(frozen_scene_json(*reopened), frozen_scene_json(*loaded));
}

TEST(ProjectStoreTests, ReopensAfterTheOriginalProfileDirectoryIsRemoved)
{
    TemporaryDirectory temporary;
    const auto source = std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic-generation-profile";
    const auto local_profile = temporary.path() / "source-profile";
    std::filesystem::copy(source, local_profile, std::filesystem::copy_options::recursive);
    auto project = make_snapshot(local_profile);
    ASSERT_TRUE(project) << project.error().message;
    const auto path = temporary.path() / "offline.hwproject";
    ASSERT_TRUE(hw::application::save_project(*project, path));
    std::filesystem::remove_all(local_profile);

    const auto archive = hw::io::read_zip_archive(path);
    ASSERT_TRUE(archive);
    std::set<std::string> member_names;
    for (const auto& entry : *archive) {
        member_names.insert(entry.name);
    }
    EXPECT_TRUE(member_names.contains("manifest.json"));
    EXPECT_TRUE(member_names.contains("project.json"));
    EXPECT_TRUE(member_names.contains("scene.json"));
    EXPECT_TRUE(member_names.contains("profile/manifest.json"));
    const auto manifest_entry = std::ranges::find(*archive, "manifest.json", &ArchiveEntry::name);
    ASSERT_NE(manifest_entry, archive->end());
    const Json manifest = Json::parse(text_of(manifest_entry->bytes));
    const Json& entry_hashes = manifest["entry_hashes"];
    ASSERT_TRUE(entry_hashes.is_object());
    ASSERT_EQ(entry_hashes.size(), archive->size() - 1U);
    for (const auto& entry : *archive) {
        if (entry.name == "manifest.json") continue;
        ASSERT_TRUE(entry_hashes.contains(entry.name));
        EXPECT_EQ(entry_hashes[entry.name], sha256_hex(entry.bytes)) << entry.name;
    }

    const auto reopened = hw::application::load_project(path);

    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(frozen_scene_json(*reopened), frozen_scene_json(*project));
    EXPECT_EQ(reopened->settings.seed, project->settings.seed);
    const auto second_path = temporary.path() / "offline-resaved.hwproject";
    ASSERT_TRUE(hw::application::save_project(*reopened, second_path));
    const auto resaved = hw::application::load_project(second_path);
    ASSERT_TRUE(resaved) << resaved.error().message;
    EXPECT_EQ(frozen_scene_json(*resaved), frozen_scene_json(*project));
    EXPECT_EQ(resaved->generation_profile_content_hash, project->generation.scene->profile_content_hash);
    const auto regenerated = hw::engine::generate(
        reopened->generation.scene->source_text, *reopened->profile, reopened->settings);
    ASSERT_TRUE(regenerated) << regenerated.error().message;
    EXPECT_FALSE(regenerated->scene->pages.empty());
}

TEST(ProjectStoreTests, RejectsDuplicateJsonKeysAndUnknownNestedSettingsFields)
{
    TemporaryDirectory temporary;
    const auto project = make_snapshot();
    ASSERT_TRUE(project);
    const auto source = temporary.path() / "valid.hwproject";
    ASSERT_TRUE(hw::application::save_project(*project, source));
    const auto duplicate_path = temporary.path() / "duplicate-key.hwproject";
    ASSERT_NO_THROW((void)archive_with_mutation(source, duplicate_path, "manifest.json",
        [](auto&, auto& manifest) {
            manifest.bytes = bytes_of("{\"format\":\"hwproject\",\"format\":\"hwproject\"}");
        }, false));
    const auto unknown_settings_path = temporary.path() / "unknown-setting.hwproject";
    ASSERT_NO_THROW((void)archive_with_mutation(source, unknown_settings_path, "project.json",
        [](auto&, auto& entry) {
            Json document = Json::parse(text_of(entry.bytes));
            document["settings"]["future_setting"] = 1;
            entry.bytes = bytes_of(document.dump());
        }));

    const auto duplicate = hw::application::load_project(duplicate_path);
    const auto unknown = hw::application::load_project(unknown_settings_path);

    ASSERT_FALSE(duplicate);
    EXPECT_EQ(duplicate.error().code, ErrorCode::parse_error);
    ASSERT_FALSE(unknown);
    EXPECT_EQ(unknown.error().code, ErrorCode::parse_error);
}

TEST(ProjectStoreTests, RejectsUnsupportedManifestVersionAndUnknownManifestFields)
{
    TemporaryDirectory temporary;
    const auto project = make_snapshot();
    ASSERT_TRUE(project);
    const auto source = temporary.path() / "valid.hwproject";
    ASSERT_TRUE(hw::application::save_project(*project, source));
    const auto version_path = temporary.path() / "future.hwproject";
    ASSERT_NO_THROW((void)archive_with_mutation(source, version_path, "manifest.json",
        [](auto&, auto& manifest) { Json value = Json::parse(text_of(manifest.bytes)); value["format_version"] = 99; manifest.bytes = bytes_of(value.dump()); }, false));
    const auto unknown_path = temporary.path() / "unknown.hwproject";
    ASSERT_NO_THROW((void)archive_with_mutation(source, unknown_path, "manifest.json",
        [](auto&, auto& manifest) { Json value = Json::parse(text_of(manifest.bytes)); value["surprise"] = true; manifest.bytes = bytes_of(value.dump()); }, false));

    const auto future = hw::application::load_project(version_path);
    const auto unknown = hw::application::load_project(unknown_path);

    ASSERT_FALSE(future);
    EXPECT_EQ(future.error().code, ErrorCode::unsupported_feature);
    ASSERT_FALSE(unknown);
    EXPECT_EQ(unknown.error().code, ErrorCode::parse_error);
}

TEST(ProjectStoreTests, RejectsUnknownProjectFieldsMissingMembersAndBadDigests)
{
    TemporaryDirectory temporary;
    const auto project = make_snapshot();
    ASSERT_TRUE(project);
    const auto source = temporary.path() / "valid.hwproject";
    ASSERT_TRUE(hw::application::save_project(*project, source));
    const auto unknown_path = temporary.path() / "unknown-project-field.hwproject";
    ASSERT_NO_THROW((void)archive_with_mutation(source, unknown_path, "project.json",
        [](auto&, auto& value) { Json document = Json::parse(text_of(value.bytes)); document["unknown"] = 1; value.bytes = bytes_of(document.dump()); }));
    const auto missing_path = temporary.path() / "missing-scene.hwproject";
    auto entries = hw::io::read_zip_archive(source);
    ASSERT_TRUE(entries);
    std::erase_if(*entries, [](const ArchiveEntry& entry) { return entry.name == "scene.json"; });
    ASSERT_TRUE(refresh_project_hashes(*entries));
    ASSERT_TRUE(write_raw_zip(missing_path, *entries));
    const auto digest_path = temporary.path() / "bad-digest.hwproject";
    ASSERT_NO_THROW((void)archive_with_mutation(source, digest_path, "scene.json",
        [](auto&, auto& scene) { scene.bytes[scene.bytes.size() - 3U] ^= std::byte{1}; }, false));

    const auto unknown = hw::application::load_project(unknown_path);
    const auto missing = hw::application::load_project(missing_path);
    const auto digest = hw::application::load_project(digest_path);

    ASSERT_FALSE(unknown);
    EXPECT_EQ(unknown.error().code, ErrorCode::parse_error);
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code, ErrorCode::invalid_archive);
    ASSERT_FALSE(digest);
    EXPECT_EQ(digest.error().code, ErrorCode::hash_mismatch);
}

TEST(ProjectStoreTests, RejectsTraversalAndMalformedSceneJson)
{
    TemporaryDirectory temporary;
    const auto project = make_snapshot();
    ASSERT_TRUE(project);
    const auto source = temporary.path() / "valid.hwproject";
    ASSERT_TRUE(hw::application::save_project(*project, source));
    const auto traversal_path = temporary.path() / "traversal.hwproject";
    auto entries = hw::io::read_zip_archive(source);
    ASSERT_TRUE(entries);
    entries->push_back(ArchiveEntry{"../escape", bytes_of("blocked")});
    ASSERT_TRUE(refresh_project_hashes(*entries));
    ASSERT_TRUE(write_raw_zip(traversal_path, *entries));
    const auto malformed_path = temporary.path() / "malformed-scene.hwproject";
    ASSERT_NO_THROW((void)archive_with_mutation(source, malformed_path, "scene.json",
        [](auto&, auto& scene) { scene.bytes = bytes_of("{"); }));

    const auto traversal = hw::application::load_project(traversal_path);
    const auto malformed = hw::application::load_project(malformed_path);

    ASSERT_FALSE(traversal);
    EXPECT_EQ(traversal.error().code, ErrorCode::invalid_archive);
    ASSERT_FALSE(malformed);
    EXPECT_EQ(malformed.error().code, ErrorCode::parse_error);
}

TEST(ProjectStoreTests, RejectsAStoredSceneRangeInsideAnUtf8Sequence)
{
    TemporaryDirectory temporary;
    const auto project = make_snapshot();
    ASSERT_TRUE(project);
    const auto source = temporary.path() / "valid.hwproject";
    ASSERT_TRUE(hw::application::save_project(*project, source));
    const auto corrupted_path = temporary.path() / "bad-range.hwproject";
    ASSERT_NO_THROW((void)archive_with_mutation(source, corrupted_path, "scene.json",
        [](auto&, auto& scene) {
            Json document = Json::parse(text_of(scene.bytes));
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
            if (!changed) {
                throw std::runtime_error("fixture has no missing-glyph range");
            }
            scene.bytes = bytes_of(document.dump());
        }));

    const auto loaded = hw::application::load_project(corrupted_path);

    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::invalid_utf8);
}

TEST(ProjectStoreTests, FailedStagingWriteLeavesThePreviousProjectReadable)
{
    TemporaryDirectory temporary;
    const auto project = make_snapshot();
    ASSERT_TRUE(project);
    const auto path = temporary.path() / "preserve.hwproject";
    ASSERT_TRUE(hw::application::save_project(*project, path));
    const auto before = hw::application::load_project(path);
    ASSERT_TRUE(before);
    auto replacement = *project;
    replacement.revision = 8U;
    replacement.source_text = "replacement draft";
    hw::application::ProjectSaveLimits limits;
    limits.archive.max_compressed_bytes = 1U;

    const auto saved = hw::application::save_project(replacement, path, limits);
    const auto after = hw::application::load_project(path);

    ASSERT_FALSE(saved);
    ASSERT_TRUE(after) << after.error().message;
    EXPECT_EQ(after->revision, before->revision);
    EXPECT_EQ(after->source_text, before->source_text);
    EXPECT_EQ(frozen_scene_json(*after), frozen_scene_json(*before));
}

TEST(ProjectStoreTests, RejectsAnOverLimitSceneBeforePublishingSnapshot)
{
    TemporaryDirectory temporary;
    const auto project = make_snapshot();
    ASSERT_TRUE(project);
    const auto path = temporary.path() / "bounded.hwproject";
    ASSERT_TRUE(hw::application::save_project(*project, path));
    hw::application::ProjectLoadLimits limits;
    limits.max_scene_items = 1U;

    const auto loaded = hw::application::load_project(path, limits);

    ASSERT_FALSE(loaded);
    EXPECT_EQ(loaded.error().code, ErrorCode::resource_limit);
}

TEST(ProjectStoreTests, FirstExplicitSaveHasNoBackupAndOverwriteCopiesPreviousProjectBytes)
{
    TemporaryDirectory temporary;
    auto project = make_snapshot();
    ASSERT_TRUE(project) << project.error().message;
    const auto path = temporary.path() / "explicit-save.hwproject";
    const auto backup_path = std::filesystem::path{path.string() + ".bak"};

    const auto first_save = hw::application::save_project_with_backup(*project, path);

    ASSERT_TRUE(first_save) << first_save.error().message;
    ASSERT_TRUE(std::filesystem::exists(path));
    EXPECT_FALSE(std::filesystem::exists(backup_path));
    const std::string prior_project_bytes = file_contents(path);
    auto replacement = *project;
    replacement.revision += 1U;
    replacement.source_text = "replacement draft";

    const auto overwritten = hw::application::save_project_with_backup(replacement, path);

    ASSERT_TRUE(overwritten) << overwritten.error().message;
    EXPECT_EQ(file_contents(backup_path), prior_project_bytes);
    const auto loaded = hw::application::load_project(path);
    ASSERT_TRUE(loaded) << loaded.error().message;
    EXPECT_EQ(loaded->revision, replacement.revision);
    EXPECT_EQ(loaded->source_text, replacement.source_text);
}

TEST(ProjectStoreTests, SuccessfulOverwriteReplacesAnExistingBackupWithTheCurrentProject)
{
    TemporaryDirectory temporary;
    auto current = make_snapshot();
    ASSERT_TRUE(current) << current.error().message;
    auto old_backup = *current;
    old_backup.revision -= 1U;
    const auto path = temporary.path() / "existing-backup.hwproject";
    const auto backup_path = std::filesystem::path{path.string() + ".bak"};
    const auto old_backup_source = temporary.path() / "old-backup.hwproject";
    ASSERT_TRUE(hw::application::save_project(*current, path));
    ASSERT_TRUE(hw::application::save_project(old_backup, old_backup_source));
    std::filesystem::copy_file(old_backup_source, backup_path);
    const std::string prior_project_bytes = file_contents(path);
    const std::string superseded_backup_bytes = file_contents(backup_path);
    ASSERT_NE(prior_project_bytes, superseded_backup_bytes);
    auto replacement = *current;
    replacement.revision += 1U;

    const auto saved = hw::application::save_project_with_backup(replacement, path);

    ASSERT_TRUE(saved) << saved.error().message;
    EXPECT_EQ(file_contents(backup_path), prior_project_bytes);
    EXPECT_NE(file_contents(backup_path), superseded_backup_bytes);
    const auto loaded_backup = hw::application::load_project(backup_path);
    ASSERT_TRUE(loaded_backup) << loaded_backup.error().message;
    EXPECT_EQ(loaded_backup->revision, current->revision);
}

TEST(ProjectStoreTests, BackupDestinationFailureLeavesNamedProjectUnchanged)
{
    TemporaryDirectory temporary;
    auto current = make_snapshot();
    ASSERT_TRUE(current) << current.error().message;
    const auto path = temporary.path() / "backup-failure.hwproject";
    ASSERT_TRUE(hw::application::save_project(*current, path));
    const std::string prior_project_bytes = file_contents(path);
    const auto backup_path = std::filesystem::path{path.string() + ".bak"};
    std::filesystem::create_directory(backup_path);
    const auto marker_path = backup_path / "marker.txt";
    {
        std::ofstream marker{marker_path, std::ios::binary};
        ASSERT_TRUE(marker.good());
        marker << "preserve backup destination";
    }
    auto replacement = *current;
    replacement.revision += 1U;

    const auto saved = hw::application::save_project_with_backup(replacement, path);

    ASSERT_FALSE(saved);
    EXPECT_EQ(file_contents(path), prior_project_bytes);
    EXPECT_EQ(file_contents(marker_path), "preserve backup destination");
    const auto loaded = hw::application::load_project(path);
    ASSERT_TRUE(loaded) << loaded.error().message;
    EXPECT_EQ(loaded->revision, current->revision);
}

TEST(ProjectStoreTests, StagingFailurePreservesNamedProjectAndPreviousBackupBytes)
{
    TemporaryDirectory temporary;
    auto current = make_snapshot();
    ASSERT_TRUE(current) << current.error().message;
    auto prior_backup = *current;
    prior_backup.revision -= 1U;
    const auto path = temporary.path() / "staging-failure.hwproject";
    const auto backup_path = std::filesystem::path{path.string() + ".bak"};
    const auto old_backup_source = temporary.path() / "prior-backup.hwproject";
    ASSERT_TRUE(hw::application::save_project(*current, path));
    ASSERT_TRUE(hw::application::save_project(prior_backup, old_backup_source));
    std::filesystem::copy_file(old_backup_source, backup_path);
    const std::string prior_project_bytes = file_contents(path);
    const std::string prior_backup_bytes = file_contents(backup_path);
    auto replacement = *current;
    replacement.revision += 1U;
    hw::application::ProjectSaveLimits limits;
    limits.archive.max_compressed_bytes = 1U;

    const auto saved = hw::application::save_project_with_backup(replacement, path, limits);

    ASSERT_FALSE(saved);
    EXPECT_EQ(file_contents(path), prior_project_bytes);
    EXPECT_EQ(file_contents(backup_path), prior_backup_bytes);
    const auto loaded = hw::application::load_project(path);
    ASSERT_TRUE(loaded) << loaded.error().message;
    EXPECT_EQ(loaded->revision, current->revision);
    const auto loaded_backup = hw::application::load_project(backup_path);
    ASSERT_TRUE(loaded_backup) << loaded_backup.error().message;
    EXPECT_EQ(loaded_backup->revision, prior_backup.revision);
}

TEST(ProjectStoreTests, RejectsSymlinkedPrimaryAndBackupDestinations)
{
    TemporaryDirectory temporary;
    auto current = make_snapshot();
    ASSERT_TRUE(current) << current.error().message;
    const auto target = temporary.path() / "symlink-target.hwproject";
    ASSERT_TRUE(hw::application::save_project(*current, target));
    const std::string target_bytes = file_contents(target);
    const auto alias = temporary.path() / "symlink-alias.hwproject";
    std::error_code symlink_error;
    std::filesystem::create_symlink(target, alias, symlink_error);
    if (symlink_error) GTEST_SKIP() << "symlink creation is unavailable: " << symlink_error.message();
    auto replacement = *current;
    replacement.revision += 1U;

    const auto primary_symlink_save = hw::application::save_project_with_backup(replacement, alias);

    ASSERT_FALSE(primary_symlink_save);
    EXPECT_EQ(file_contents(target), target_bytes);
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::path{alias.string() + ".bak"}));

    const auto ordinary_path = temporary.path() / "backup-symlink.hwproject";
    ASSERT_TRUE(hw::application::save_project(*current, ordinary_path));
    const auto backup_target = temporary.path() / "backup-target.hwproject";
    ASSERT_TRUE(hw::application::save_project(*current, backup_target));
    const auto backup_symlink = std::filesystem::path{ordinary_path.string() + ".bak"};
    std::filesystem::create_symlink(backup_target, backup_symlink, symlink_error);
    ASSERT_FALSE(symlink_error) << symlink_error.message();
    const std::string backup_target_bytes = file_contents(backup_target);
    const std::string ordinary_bytes = file_contents(ordinary_path);

    const auto backup_symlink_save = hw::application::save_project_with_backup(replacement, ordinary_path);

    ASSERT_FALSE(backup_symlink_save);
    EXPECT_EQ(file_contents(ordinary_path), ordinary_bytes);
    EXPECT_EQ(file_contents(backup_target), backup_target_bytes);
}

} // namespace
