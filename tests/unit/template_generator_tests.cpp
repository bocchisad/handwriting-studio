#include "hw/import/template_generator.hpp"
#include "hw/import/template_symbols.hpp"
#include "hw/io/profile_loader.hpp"

#include <gtest/gtest.h>

#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace hw::import {
namespace {

[[nodiscard]] std::shared_ptr<const profile::ProfileSnapshot> synthetic_profile()
{
    const auto path = std::filesystem::path{HW_SOURCE_DIR} / "examples" /
                      "synthetic-generation-profile";
    const auto loaded = io::load_profile(path);
    if (!loaded) {
        throw std::runtime_error("cannot load synthetic profile: " + loaded.error().message);
    }
    return *loaded;
}

[[nodiscard]] std::vector<std::string> profile_keys(const profile::ProfileSnapshot& value)
{
    std::vector<std::string> keys;
    keys.reserve(value.glyphs.size());
    for (const auto& glyph : value.glyphs) {
        keys.push_back(glyph.key);
    }
    return keys;
}

[[nodiscard]] cv::Mat render_pattern(const TemplateSymbolPattern& pattern, const int scale,
                                     const int quiet_zone = 0)
{
    cv::Mat result(static_cast<int>(pattern.rows) + quiet_zone * 2,
                   static_cast<int>(pattern.columns) + quiet_zone * 2, CV_8UC1, cv::Scalar{255});
    for (std::uint32_t row = 0; row < pattern.rows; ++row) {
        for (std::uint32_t column = 0; column < pattern.columns; ++column) {
            if (pattern.is_black(row, column)) {
                result.at<std::uint8_t>(static_cast<int>(row) + quiet_zone,
                                        static_cast<int>(column) + quiet_zone) = 0U;
            }
        }
    }
    cv::Mat scaled;
    cv::resize(result, scaled, cv::Size{result.cols * scale, result.rows * scale},
               0.0, 0.0, cv::INTER_NEAREST);
    return scaled;
}

TEST(TemplateGeneratorTests, PaginatesWithoutCellOrMarkerOverlapAndKeepsNfcKeys)
{
    const auto source = synthetic_profile();
    const auto keys = profile_keys(*source);
    ASSERT_GT(keys.size(), 20U);

    TemplateLayoutOptions options;
    options.cell_width_mm = 34.0;
    options.cell_height_mm = 34.0;
    options.em_size_mm = 20.0;
    options.cell_gap_mm = 4.0;
    options.row_gap_mm = 4.0;
    constexpr std::string_view template_id = "a1234567-b123-4cde-8fab-0123456789ab";
    const auto generated = make_template_manifest(*source, keys, options, template_id);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    const auto repeated = make_template_manifest(*source, keys, options, template_id);
    ASSERT_TRUE(repeated);

    EXPECT_GT(generated->pages.size(), 1U);
    ASSERT_EQ(generated->pages.size(), repeated->pages.size());
    std::size_t cell_count{};
    for (std::size_t page_index = 0; page_index < generated->pages.size(); ++page_index) {
        const auto& page = generated->pages[page_index];
        EXPECT_EQ(page.index, page_index);
        EXPECT_DOUBLE_EQ(page.width_mm, 210.0);
        EXPECT_DOUBLE_EQ(page.height_mm, 297.0);
        EXPECT_EQ(page.qr_center_mm, repeated->pages[page_index].qr_center_mm);
        EXPECT_DOUBLE_EQ(page.qr_size_mm, repeated->pages[page_index].qr_size_mm);
        EXPECT_EQ(page.cells, repeated->pages[page_index].cells);
        EXPECT_EQ(page.markers, repeated->pages[page_index].markers);
        ASSERT_EQ(page.markers.size(), 4U);
        std::vector<std::uint32_t> ids;
        for (const auto& marker : page.markers) {
            ids.push_back(marker.id);
            EXPECT_GE(marker.center_mm.x - marker.size_mm / 2.0, 0.0);
            EXPECT_GE(marker.center_mm.y - marker.size_mm / 2.0, 0.0);
            EXPECT_LE(marker.center_mm.x + marker.size_mm / 2.0, page.width_mm);
            EXPECT_LE(marker.center_mm.y + marker.size_mm / 2.0, page.height_mm);
        }
        EXPECT_EQ(ids, (std::vector<std::uint32_t>{0U, 1U, 2U, 3U}));

        for (std::size_t index = 0; index < page.cells.size(); ++index) {
            const auto& cell = page.cells[index];
            ++cell_count;
            EXPECT_EQ(cell.id.substr(0U, 1U), "p");
            EXPECT_EQ(cell.glyph_key, keys[cell_count - 1U]);
            EXPECT_GE(cell.cell_rect_mm.x, 0.0);
            EXPECT_GE(cell.cell_rect_mm.y, 0.0);
            EXPECT_LE(cell.cell_rect_mm.x + cell.cell_rect_mm.width, page.width_mm);
            EXPECT_LE(cell.cell_rect_mm.y + cell.cell_rect_mm.height, page.height_mm);
            EXPECT_GE(cell.em_rect_mm.x, cell.cell_rect_mm.x);
            EXPECT_GE(cell.em_rect_mm.y, cell.cell_rect_mm.y);
            EXPECT_LE(cell.em_rect_mm.x + cell.em_rect_mm.width,
                      cell.cell_rect_mm.x + cell.cell_rect_mm.width);
            EXPECT_LE(cell.em_rect_mm.y + cell.em_rect_mm.height,
                      cell.cell_rect_mm.y + cell.cell_rect_mm.height);
            for (const auto& marker : page.markers) {
                const double marker_left = marker.center_mm.x - marker.size_mm / 2.0;
                const double marker_right = marker.center_mm.x + marker.size_mm / 2.0;
                const double marker_top = marker.center_mm.y - marker.size_mm / 2.0;
                const double marker_bottom = marker.center_mm.y + marker.size_mm / 2.0;
                const bool overlaps = cell.cell_rect_mm.x < marker_right &&
                    marker_left < cell.cell_rect_mm.x + cell.cell_rect_mm.width &&
                    cell.cell_rect_mm.y < marker_bottom &&
                    marker_top < cell.cell_rect_mm.y + cell.cell_rect_mm.height;
                EXPECT_FALSE(overlaps);
            }
            for (std::size_t other = index + 1U; other < page.cells.size(); ++other) {
                const auto& right = page.cells[other].cell_rect_mm;
                const bool overlaps = cell.cell_rect_mm.x < right.x + right.width &&
                    right.x < cell.cell_rect_mm.x + cell.cell_rect_mm.width &&
                    cell.cell_rect_mm.y < right.y + right.height &&
                    right.y < cell.cell_rect_mm.y + cell.cell_rect_mm.height;
                EXPECT_FALSE(overlaps);
            }
        }
    }
    EXPECT_EQ(cell_count, keys.size());
}

TEST(TemplateGeneratorTests, RejectsUnprintableMarginAndMoreThan512Cells)
{
    const auto source = synthetic_profile();
    const std::vector<std::string> keys{"a"};
    constexpr std::string_view template_id = "a1234567-b123-4cde-8fab-0123456789ab";

    TemplateLayoutOptions options;
    options.margin_mm = 120.0;
    EXPECT_FALSE(make_template_manifest(*source, keys, options, template_id));

    options = TemplateLayoutOptions{};
    const std::vector<std::string> oversized(513U, "a");
    const auto rejected = make_template_manifest(*source, oversized, options, template_id);
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, domain::ErrorCode::resource_limit);
}

TEST(TemplateGeneratorTests, SupportsA5LetterAndCustomPhysicalPageSizes)
{
    const auto source = synthetic_profile();
    const std::vector<std::string> keys{"a"};
    constexpr std::string_view template_id = "a1234567-b123-4cde-8fab-0123456789ab";
    TemplateLayoutOptions options;

    const auto a4 = make_template_manifest(*source, keys, options, template_id);
    ASSERT_TRUE(a4);
    EXPECT_DOUBLE_EQ(a4->pages.front().width_mm, 210.0);
    EXPECT_DOUBLE_EQ(a4->pages.front().height_mm, 297.0);
    options.page_size = TemplatePageSize::a5;
    const auto smaller = make_template_manifest(*source, keys, options, template_id);
    ASSERT_TRUE(smaller);
    EXPECT_DOUBLE_EQ(smaller->pages.front().width_mm, 148.0);
    EXPECT_DOUBLE_EQ(smaller->pages.front().height_mm, 210.0);

    options.page_size = TemplatePageSize::letter;
    const auto letter = make_template_manifest(*source, keys, options, template_id);
    ASSERT_TRUE(letter);
    EXPECT_DOUBLE_EQ(letter->pages.front().width_mm, 215.9);
    EXPECT_DOUBLE_EQ(letter->pages.front().height_mm, 279.4);

    options.page_size = TemplatePageSize::custom;
    options.custom_page_width_mm = 180.0;
    options.custom_page_height_mm = 250.0;
    const auto custom = make_template_manifest(*source, keys, options, template_id);
    ASSERT_TRUE(custom);
    EXPECT_DOUBLE_EQ(custom->pages.front().width_mm, 180.0);
    EXPECT_DOUBLE_EQ(custom->pages.front().height_mm, 250.0);

    options.custom_page_width_mm = 0.0;
    EXPECT_FALSE(make_template_manifest(*source, keys, options, template_id));
}

TEST(TemplateSymbolsTests, DecodesTemplateUuidAndDistinctPageNumberAndFindsAllMarkerIds)
{
    const auto source = synthetic_profile();
    const auto keys = profile_keys(*source);
    TemplateLayoutOptions options;
    options.cell_width_mm = 34.0;
    options.cell_height_mm = 34.0;
    options.em_size_mm = 20.0;
    constexpr std::string_view template_id = "a1234567-b123-4cde-8fab-0123456789ab";
    const auto manifest = make_template_manifest(*source, keys, options, template_id);
    ASSERT_TRUE(manifest);
    ASSERT_GT(manifest->pages.size(), 1U);

    const auto first = make_template_symbols(*manifest, 0U);
    const auto second = make_template_symbols(*manifest, 1U);
    ASSERT_TRUE(first) << (first ? "" : first.error().message);
    ASSERT_TRUE(second);
    EXPECT_NE(first->qr_payload, second->qr_payload);
    EXPECT_NE(first->qr, second->qr);
    EXPECT_EQ(first->qr_payload,
              "HWT/1|a1234567-b123-4cde-8fab-0123456789ab|0|" +
                  std::to_string(manifest->pages.size()));
    EXPECT_EQ(second->qr_payload,
              "HWT/1|a1234567-b123-4cde-8fab-0123456789ab|1|" +
                  std::to_string(manifest->pages.size()));

    cv::QRCodeDetector qr_detector;
    const auto decoded = qr_detector.detectAndDecode(render_pattern(first->qr, 8, 4));
    EXPECT_EQ(decoded, first->qr_payload);
    const auto decoded_second = qr_detector.detectAndDecode(render_pattern(second->qr, 8, 4));
    EXPECT_EQ(decoded_second, second->qr_payload);
    EXPECT_NE(decoded, decoded_second);

    cv::aruco::ArucoDetector aruco_detector{
        cv::aruco::getPredefinedDictionary(cv::aruco::DICT_4X4_50)};
    for (std::uint32_t marker_id = 0; marker_id < 4U; ++marker_id) {
        const auto image = render_pattern(first->aruco[marker_id], 12, 2);
        std::vector<std::vector<cv::Point2f>> corners;
        std::vector<int> detected_ids;
        aruco_detector.detectMarkers(image, corners, detected_ids);
        ASSERT_EQ(detected_ids.size(), 1U);
        EXPECT_EQ(detected_ids.front(), static_cast<int>(marker_id));
    }
}

} // namespace
} // namespace hw::import
