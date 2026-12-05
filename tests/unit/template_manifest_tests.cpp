#include "hw/io/template_manifest.hpp"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace hw::io {
namespace {

class TemporaryDirectory final {
public:
    TemporaryDirectory()
    {
        static std::atomic<unsigned> serial{};
        path_ = std::filesystem::temp_directory_path() /
                ("handwriting-studio-template-test-" + std::to_string(serial.fetch_add(1U)));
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

[[nodiscard]] TemplateManifest valid_manifest()
{
    TemplateManifest value;
    value.template_id = "a1234567-b123-4cde-8fab-0123456789ab";
    value.source_profile_id = "synthetic-generation-profile";
    value.source_profile_hash = std::string(64U, 'a');
    value.source_metrics = profile::ProfileMetrics{1000U, 800.0, 500.0, 720.0, 180.0};

    TemplatePageManifest page;
    page.index = 0U;
    page.width_mm = 210.0;
    page.height_mm = 297.0;
    page.qr_center_mm = {105.0, 41.0};
    page.qr_size_mm = 26.0;
    page.markers = {{{0U, {10.0, 10.0}, 12.0},
                     {1U, {200.0, 10.0}, 12.0},
                     {2U, {200.0, 287.0}, 12.0},
                     {3U, {10.0, 287.0}, 12.0}}};
    page.cells = {
        TemplateCellManifest{"p000-c000", "a", {38.0, 52.0, 26.0, 28.0},
                             {44.0, 56.0, 14.0, 14.0}, 800.0, 640.0},
        TemplateCellManifest{"p000-c001", "é", {70.0, 90.0, 26.0, 28.0},
                             {76.0, 94.0, 14.0, 14.0}, 800.0, 640.0},
    };
    value.pages.push_back(std::move(page));
    return value;
}

[[nodiscard]] nlohmann::json read_json(const std::filesystem::path& path)
{
    std::ifstream input{path, std::ios::binary};
    return nlohmann::json::parse(input);
}

void write_json(const std::filesystem::path& path, const nlohmann::json& document)
{
    std::ofstream output{path, std::ios::binary | std::ios::trunc};
    output << document.dump(2);
}

TEST(TemplateManifestTests, RoundTripsVersionOnePageGeometryAndCellKeys)
{
    TemporaryDirectory temporary;
    const auto path = temporary.path() / "template.hwtemplate";
    const auto expected = valid_manifest();

    const auto saved = save_template_manifest_atomically(expected, path);
    ASSERT_TRUE(saved) << (saved ? "" : saved.error().message);
    const auto loaded = load_template_manifest(path);
    ASSERT_TRUE(loaded) << (loaded ? "" : loaded.error().message);

    EXPECT_EQ(loaded->schema_version, 1U);
    EXPECT_EQ(loaded->template_id, expected.template_id);
    EXPECT_EQ(loaded->source_profile_id, expected.source_profile_id);
    EXPECT_EQ(loaded->source_profile_hash, expected.source_profile_hash);
    EXPECT_EQ(loaded->source_metrics.units_per_em, 1000U);
    EXPECT_DOUBLE_EQ(loaded->source_metrics.baseline, 800.0);
    ASSERT_EQ(loaded->pages.size(), 1U);
    EXPECT_DOUBLE_EQ(loaded->pages[0].width_mm, 210.0);
    EXPECT_DOUBLE_EQ(loaded->pages[0].height_mm, 297.0);
    EXPECT_EQ(loaded->pages[0].qr_center_mm, (geometry::Point{105.0, 41.0}));
    EXPECT_DOUBLE_EQ(loaded->pages[0].qr_size_mm, 26.0);
    EXPECT_EQ(loaded->pages[0].markers, expected.pages[0].markers);
    ASSERT_EQ(loaded->pages[0].cells.size(), 2U);
    EXPECT_EQ(loaded->pages[0].cells[0], expected.pages[0].cells[0]);
    EXPECT_EQ(loaded->pages[0].cells[1].glyph_key, "é");
}

TEST(TemplateManifestTests, SavesAndLoadsUnicodeDestinationPath)
{
    TemporaryDirectory temporary;
    const auto path = temporary.path() / std::filesystem::path{u8"Шаблон.hwtemplate"};
    const auto expected = valid_manifest();

    const auto saved = save_template_manifest_atomically(expected, path);
    ASSERT_TRUE(saved) << (saved ? "" : saved.error().message);
    const auto loaded = load_template_manifest(path);
    ASSERT_TRUE(loaded) << (loaded ? "" : loaded.error().message);
    EXPECT_EQ(loaded->template_id, expected.template_id);
}

TEST(TemplateManifestTests, RejectsUnknownVersionDuplicateCellIdsAndOutOfPageGeometry)
{
    TemporaryDirectory temporary;
    const auto path = temporary.path() / "template.hwtemplate";
    ASSERT_TRUE(save_template_manifest_atomically(valid_manifest(), path));

    auto document = read_json(path);
    document["schema_version"] = 2;
    write_json(path, document);
    const auto unknown_version = load_template_manifest(path);
    ASSERT_FALSE(unknown_version);
    EXPECT_EQ(unknown_version.error().code, domain::ErrorCode::unsupported_feature);

    document = read_json(path);
    document["schema_version"] = 1;
    document["pages"][0]["cells"][1]["id"] = "p000-c000";
    write_json(path, document);
    const auto duplicate_id = load_template_manifest(path);
    ASSERT_FALSE(duplicate_id);
    EXPECT_EQ(duplicate_id.error().code, domain::ErrorCode::duplicate_id);

    document = read_json(path);
    document["pages"][0]["cells"][1]["id"] = "p000-c001";
    document["pages"][0]["cells"][0]["cell_rect_mm"]["x"] = 205.0;
    write_json(path, document);
    const auto outside_page = load_template_manifest(path);
    ASSERT_FALSE(outside_page);
    EXPECT_EQ(outside_page.error().code, domain::ErrorCode::invalid_argument);
}

TEST(TemplateManifestTests, RejectsUnknownFieldsAndNonNfcGlyphKeys)
{
    TemporaryDirectory temporary;
    const auto path = temporary.path() / "template.hwtemplate";
    ASSERT_TRUE(save_template_manifest_atomically(valid_manifest(), path));

    auto document = read_json(path);
    document["unexpected"] = true;
    write_json(path, document);
    const auto unknown_field = load_template_manifest(path);
    ASSERT_FALSE(unknown_field);
    EXPECT_EQ(unknown_field.error().code, domain::ErrorCode::parse_error);

    ASSERT_TRUE(save_template_manifest_atomically(valid_manifest(), path));
    document = read_json(path);
    document["pages"][0]["cells"][1]["glyph_key"] = "e\xCC\x81";
    write_json(path, document);
    const auto non_nfc = load_template_manifest(path);
    ASSERT_FALSE(non_nfc);
    EXPECT_EQ(non_nfc.error().code, domain::ErrorCode::invalid_argument);
}

TEST(TemplateManifestTests, RejectsOversizedOrMalformedJsonWithoutWriting)
{
    TemporaryDirectory temporary;
    const auto path = temporary.path() / "template.hwtemplate";
    const auto original = std::string{"preserve existing bytes"};
    {
        std::ofstream output{path, std::ios::binary};
        output << original;
    }

    TemplateManifestLimits limits;
    limits.max_file_bytes = 8U;
    const auto too_large = load_template_manifest(path, limits);
    ASSERT_FALSE(too_large);
    EXPECT_EQ(too_large.error().code, domain::ErrorCode::resource_limit);

    const auto failed_save = save_template_manifest_atomically(valid_manifest(), path, limits);
    ASSERT_FALSE(failed_save);
    std::ifstream input{path, std::ios::binary};
    const std::string after{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
    EXPECT_EQ(after, original);

    limits.max_file_bytes = 1024U * 1024U;
    {
        std::ofstream output{path, std::ios::binary | std::ios::trunc};
        output << "{ this is not JSON";
    }
    const auto malformed = load_template_manifest(path, limits);
    ASSERT_FALSE(malformed);
    EXPECT_EQ(malformed.error().code, domain::ErrorCode::parse_error);
}

} // namespace
} // namespace hw::io
