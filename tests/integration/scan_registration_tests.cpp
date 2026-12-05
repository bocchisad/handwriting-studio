#include "hw/import/scan_import.hpp"
#include "hw/import/template_generator.hpp"
#include "hw/import/template_symbols.hpp"
#include "hw/io/profile_loader.hpp"

#include <gtest/gtest.h>

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace hw::import {
namespace {

constexpr std::string_view kTemplateId = "a1234567-b123-4cde-8fab-0123456789ab";
constexpr std::string_view kOtherTemplateId = "b1234567-b123-4cde-8fab-0123456789ab";
constexpr std::uint32_t kSourceDpi = 240U;
constexpr double kMillimetersPerInch = 25.4;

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

[[nodiscard]] io::TemplateManifest make_manifest()
{
    const auto source = synthetic_profile();
    const auto keys = profile_keys(*source);
    TemplateLayoutOptions options;
    options.cell_width_mm = 34.0;
    options.cell_height_mm = 34.0;
    options.em_size_mm = 20.0;
    options.cell_gap_mm = 4.0;
    options.row_gap_mm = 4.0;
    const auto manifest = make_template_manifest(*source, keys, options, kTemplateId);
    if (!manifest) {
        throw std::runtime_error("cannot create synthetic manifest: " + manifest.error().message);
    }
    return *manifest;
}

void draw_pattern(cv::Mat& page, const TemplateSymbolPattern& pattern,
                  const geometry::Point center_mm, const double side_mm,
                  const double pixels_per_mm)
{
    cv::Mat modules(static_cast<int>(pattern.rows), static_cast<int>(pattern.columns), CV_8UC1,
                    cv::Scalar{255});
    for (std::uint32_t row = 0; row < pattern.rows; ++row) {
        for (std::uint32_t column = 0; column < pattern.columns; ++column) {
            if (pattern.is_black(row, column)) {
                modules.at<std::uint8_t>(static_cast<int>(row), static_cast<int>(column)) = 0U;
            }
        }
    }
    const int side_px = std::max(1, static_cast<int>(std::lround(side_mm * pixels_per_mm)));
    cv::Mat scaled;
    cv::resize(modules, scaled, cv::Size{side_px, side_px}, 0.0, 0.0, cv::INTER_NEAREST);
    const int left = static_cast<int>(std::lround(center_mm.x * pixels_per_mm)) - side_px / 2;
    const int top = static_cast<int>(std::lround(center_mm.y * pixels_per_mm)) - side_px / 2;
    const cv::Rect bounds{left, top, side_px, side_px};
    scaled.copyTo(page(bounds));
}

[[nodiscard]] cv::Mat render_page(const io::TemplateManifest& manifest, const std::uint32_t page_index,
                                  const TemplateSymbols& symbols, const std::uint32_t dpi = kSourceDpi,
                                  const int missing_marker = -1, const bool include_qr = true)
{
    const auto& page_data = manifest.pages.at(page_index);
    const double pixels_per_mm = static_cast<double>(dpi) / kMillimetersPerInch;
    const int width = static_cast<int>(std::lround(page_data.width_mm * pixels_per_mm));
    const int height = static_cast<int>(std::lround(page_data.height_mm * pixels_per_mm));
    cv::Mat page(height, width, CV_8UC1, cv::Scalar{255});

    for (const auto& cell : page_data.cells) {
        const int left = static_cast<int>(std::lround(cell.cell_rect_mm.x * pixels_per_mm));
        const int top = static_cast<int>(std::lround(cell.cell_rect_mm.y * pixels_per_mm));
        const int cell_width = static_cast<int>(std::lround(cell.cell_rect_mm.width * pixels_per_mm));
        const int cell_height = static_cast<int>(std::lround(cell.cell_rect_mm.height * pixels_per_mm));
        cv::rectangle(page, cv::Rect{left, top, cell_width, cell_height}, cv::Scalar{205}, 2);
    }
    if (!page_data.cells.empty()) {
        const auto& first = page_data.cells.front().cell_rect_mm;
        const auto x0 = static_cast<int>(std::lround((first.x + first.width * 0.2) * pixels_per_mm));
        const auto y0 = static_cast<int>(std::lround((first.y + first.height * 0.55) * pixels_per_mm));
        const auto x1 = static_cast<int>(std::lround((first.x + first.width * 0.8) * pixels_per_mm));
        const auto y1 = static_cast<int>(std::lround((first.y + first.height * 0.48) * pixels_per_mm));
        cv::line(page, cv::Point{x0, y0}, cv::Point{x1, y1}, cv::Scalar{0}, 5, cv::LINE_AA);
    }

    if (include_qr) {
        draw_pattern(page, symbols.qr, page_data.qr_center_mm, page_data.qr_size_mm, pixels_per_mm);
    }
    for (std::size_t marker = 0; marker < page_data.markers.size(); ++marker) {
        if (static_cast<int>(marker) == missing_marker) {
            continue;
        }
        draw_pattern(page, symbols.aruco[marker], page_data.markers[marker].center_mm,
                     page_data.markers[marker].size_mm, pixels_per_mm);
    }
    return page;
}

[[nodiscard]] ScanImage encode_image(const cv::Mat& image, const std::string_view extension,
                                     std::string name, const std::vector<int>& parameters = {})
{
    std::vector<std::uint8_t> encoded;
    if (!cv::imencode(std::string{extension}, image, encoded, parameters)) {
        throw std::runtime_error("cannot encode synthetic scan image");
    }
    return ScanImage{std::move(name), std::move(encoded)};
}

[[nodiscard]] ScanImage encode_png(const cv::Mat& image, std::string name = "synthetic.png")
{
    return encode_image(image, ".png", std::move(name));
}

[[nodiscard]] ScanImage render_scan(const io::TemplateManifest& manifest, const std::uint32_t page_index,
                                    const int missing_marker = -1, const bool include_qr = true)
{
    const auto symbols = make_template_symbols(manifest, page_index);
    if (!symbols) {
        throw std::runtime_error("cannot encode synthetic registration symbols: " + symbols.error().message);
    }
    return encode_png(render_page(manifest, page_index, *symbols, kSourceDpi, missing_marker, include_qr),
                      "page-" + std::to_string(page_index) + ".png");
}

[[nodiscard]] cv::Mat decode_png(const ScanImage& image)
{
    const cv::Mat encoded{1, static_cast<int>(image.encoded_bytes.size()), CV_8UC1,
                          const_cast<std::uint8_t*>(image.encoded_bytes.data())};
    return cv::imdecode(encoded, cv::IMREAD_GRAYSCALE);
}

[[nodiscard]] ScanImage encode_transformed(const ScanImage& original, const cv::Mat& image,
                                           std::string name)
{
    static_cast<void>(original);
    return encode_png(image, std::move(name));
}

TEST(ScanRegistrationTests, RectifiesRotatedAndPerspectiveWarpedPagesAndKeepsCellIndexes)
{
    const auto manifest = make_manifest();
    ASSERT_EQ(manifest.pages.size(), 2U);
    const auto source0 = decode_png(render_scan(manifest, 0U));
    const auto source1 = decode_png(render_scan(manifest, 1U));
    ASSERT_FALSE(source0.empty());
    ASSERT_FALSE(source1.empty());

    cv::Mat rotated;
    cv::rotate(source0, rotated, cv::ROTATE_90_CLOCKWISE);

    const std::vector<cv::Point2f> page_corners{
        {0.0F, 0.0F}, {static_cast<float>(source1.cols - 1), 0.0F},
        {static_cast<float>(source1.cols - 1), static_cast<float>(source1.rows - 1)},
        {0.0F, static_cast<float>(source1.rows - 1)},
    };
    const std::vector<cv::Point2f> warped_corners{
        {65.0F, 95.0F}, {static_cast<float>(source1.cols - 40), 42.0F},
        {static_cast<float>(source1.cols - 70), static_cast<float>(source1.rows - 50)},
        {38.0F, static_cast<float>(source1.rows - 28)},
    };
    cv::Mat perspective = cv::getPerspectiveTransform(page_corners, warped_corners);
    cv::Mat warped;
    cv::warpPerspective(source1, warped, perspective,
                        cv::Size{source1.cols + 100, source1.rows + 130}, cv::INTER_LINEAR,
                        cv::BORDER_CONSTANT, cv::Scalar{255});

    const std::vector<ScanImage> scans{
        encode_transformed(encode_png(source1), warped, "page-1-perspective.png"),
        encode_transformed(encode_png(source0), rotated, "page-0-rotated.png"),
    };
    ScanImportLimits limits;
    limits.rectified_dpi = 120U;
    const auto batch = register_scan_pages(manifest, scans, limits);
    ASSERT_TRUE(batch) << (batch ? "" : batch.error().message);
    EXPECT_TRUE(batch->missing_page_indexes.empty());
    ASSERT_EQ(batch->pages.size(), 2U);

    for (std::size_t page_index = 0; page_index < batch->pages.size(); ++page_index) {
        const auto& page = batch->pages[page_index];
        ASSERT_EQ(page.page_index, page_index);
        EXPECT_EQ(page.raster.width,
                  static_cast<std::uint32_t>(std::lround(manifest.pages[page_index].width_mm *
                                                         120.0 / kMillimetersPerInch)));
        EXPECT_EQ(page.raster.height,
                  static_cast<std::uint32_t>(std::lround(manifest.pages[page_index].height_mm *
                                                         120.0 / kMillimetersPerInch)));
        ASSERT_EQ(page.cells.size(), manifest.pages[page_index].cells.size());
        for (std::size_t cell_index = 0; cell_index < page.cells.size(); ++cell_index) {
            EXPECT_EQ(page.cells[cell_index].cell_id, manifest.pages[page_index].cells[cell_index].id);
            EXPECT_EQ(page.cells[cell_index].glyph_key, manifest.pages[page_index].cells[cell_index].glyph_key);
            const auto& crop = page.cells[cell_index].crop;
            EXPECT_GT(crop.width, 0U);
            EXPECT_GT(crop.height, 0U);
            EXPECT_LE(static_cast<std::uint64_t>(crop.x) + crop.width, page.raster.width);
            EXPECT_LE(static_cast<std::uint64_t>(crop.y) + crop.height, page.raster.height);
            const auto& em_rect = manifest.pages[page_index].cells[cell_index].em_rect_mm;
            const double pixels_per_mm = 120.0 / kMillimetersPerInch;
            EXPECT_EQ(crop.x, static_cast<std::uint32_t>(std::floor(em_rect.x * pixels_per_mm)));
            EXPECT_EQ(crop.y, static_cast<std::uint32_t>(std::floor(em_rect.y * pixels_per_mm)));
            EXPECT_EQ(crop.width, static_cast<std::uint32_t>(
                std::ceil((em_rect.x + em_rect.width) * pixels_per_mm) -
                std::floor(em_rect.x * pixels_per_mm)));
            EXPECT_EQ(crop.height, static_cast<std::uint32_t>(
                std::ceil((em_rect.y + em_rect.height) * pixels_per_mm) -
                std::floor(em_rect.y * pixels_per_mm)));
        }
    }
}

TEST(ScanRegistrationTests, RejectsMissingOrMismatchedQrAndUnknownTemplate)
{
    const auto manifest = make_manifest();
    const auto no_qr = render_scan(manifest, 0U, -1, false);
    const auto missing_qr = register_scan_pages(manifest, std::span<const ScanImage>{&no_qr, 1U});
    ASSERT_FALSE(missing_qr);

    auto other_manifest = manifest;
    other_manifest.template_id = std::string{kOtherTemplateId};
    const auto wrong_symbols = make_template_symbols(other_manifest, 0U);
    ASSERT_TRUE(wrong_symbols);
    const auto wrong_page = encode_png(render_page(manifest, 0U, *wrong_symbols));
    const auto unknown_template = register_scan_pages(manifest, std::span<const ScanImage>{&wrong_page, 1U});
    ASSERT_FALSE(unknown_template);
}

TEST(ScanRegistrationTests, RejectsDuplicatePageIndexButReportsMissingPages)
{
    const auto manifest = make_manifest();
    const auto page0 = render_scan(manifest, 0U);
    const std::vector<ScanImage> duplicate{page0, page0};
    const auto rejected = register_scan_pages(manifest, duplicate);
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, domain::ErrorCode::duplicate_id);

    const auto partial = register_scan_pages(manifest, std::span<const ScanImage>{&page0, 1U});
    ASSERT_TRUE(partial) << (partial ? "" : partial.error().message);
    EXPECT_EQ(partial->missing_page_indexes, (std::vector<std::uint32_t>{1U}));
}

TEST(ScanRegistrationTests, RejectsCroppedOrMissingArUcoMarkers)
{
    const auto manifest = make_manifest();
    const auto missing_marker = render_scan(manifest, 0U, 0);
    const auto missing = register_scan_pages(manifest, std::span<const ScanImage>{&missing_marker, 1U});
    ASSERT_FALSE(missing);

    const auto page = render_scan(manifest, 0U);
    auto decoded = decode_png(page);
    ASSERT_FALSE(decoded.empty());
    cv::Mat cropped = decoded(cv::Rect{0, 0, decoded.cols - 20, decoded.rows - 20}).clone();
    const auto clipped = encode_png(cropped, "cropped.png");
    const auto rejected = register_scan_pages(manifest, std::span<const ScanImage>{&clipped, 1U});
    ASSERT_FALSE(rejected);
}

TEST(ScanRegistrationTests, RectifiesMirroredPageUsingMarkerIdentity)
{
    const auto manifest = make_manifest();
    cv::Mat source = decode_png(render_scan(manifest, 0U));
    ASSERT_FALSE(source.empty());
    cv::Mat mirrored;
    cv::flip(source, mirrored, 1);
    const auto scan = encode_png(mirrored, "mirrored.png");
    ScanImportLimits limits;
    limits.rectified_dpi = 120U;
    const auto batch = register_scan_pages(manifest, std::span<const ScanImage>{&scan, 1U}, limits);
    ASSERT_TRUE(batch) << (batch ? "" : batch.error().message);
    ASSERT_EQ(batch->pages.size(), 1U);
    EXPECT_EQ(batch->pages.front().page_index, 0U);
    ASSERT_EQ(batch->pages.front().cells.size(), manifest.pages.front().cells.size());
    EXPECT_EQ(batch->pages.front().cells.front().glyph_key, manifest.pages.front().cells.front().glyph_key);
}

TEST(ScanRegistrationTests, DecodesPngJpegAndSinglePageTiff)
{
    const auto manifest = make_manifest();
    const auto png_source = render_scan(manifest, 0U);
    const auto pixels = decode_png(png_source);
    ASSERT_FALSE(pixels.empty());
    const std::vector<ScanImage> supported{
        png_source,
        encode_image(pixels, ".jpg", "synthetic.jpg", {cv::IMWRITE_JPEG_QUALITY, 100}),
        encode_image(pixels, ".tiff", "synthetic.tiff"),
    };
    ScanImportLimits limits;
    limits.rectified_dpi = 120U;
    for (const auto& scan : supported) {
        const auto batch = register_scan_pages(manifest, std::span<const ScanImage>{&scan, 1U}, limits);
        ASSERT_TRUE(batch) << scan.source_name << ": " << (batch ? "" : batch.error().message);
        ASSERT_EQ(batch->pages.size(), 1U);
        EXPECT_EQ(batch->pages.front().page_index, 0U);
        EXPECT_EQ(batch->missing_page_indexes, (std::vector<std::uint32_t>{1U}));
    }
}

TEST(ScanRegistrationTests, RejectsOversizedMalformedAndUnsupportedImagesBeforeDecodeAllocation)
{
    const auto manifest = make_manifest();

    ScanImage oversized{"oversized.png", std::vector<std::uint8_t>(5U, 0U)};
    ScanImportLimits small_byte_limit;
    small_byte_limit.max_encoded_bytes = 4U;
    const auto over_limit = register_scan_pages(manifest,
        std::span<const ScanImage>{&oversized, 1U}, small_byte_limit);
    ASSERT_FALSE(over_limit);
    EXPECT_EQ(over_limit.error().code, domain::ErrorCode::resource_limit);

    ScanImage huge_header;
    huge_header.source_name = "pixel-bomb.png";
    huge_header.encoded_bytes = {
        137U, 80U, 78U, 71U, 13U, 10U, 26U, 10U,
        0U, 0U, 0U, 13U, 'I', 'H', 'D', 'R',
        0U, 0U, 0x27U, 0x10U, 0U, 0U, 0x27U, 0x10U,
    };
    const auto too_many_pixels = register_scan_pages(manifest,
        std::span<const ScanImage>{&huge_header, 1U});
    ASSERT_FALSE(too_many_pixels);
    EXPECT_EQ(too_many_pixels.error().code, domain::ErrorCode::resource_limit);

    ScanImage malformed{"broken.bin", {1U, 2U, 3U}};
    const auto malformed_result = register_scan_pages(manifest,
        std::span<const ScanImage>{&malformed, 1U});
    ASSERT_FALSE(malformed_result);
    EXPECT_EQ(malformed_result.error().code, domain::ErrorCode::parse_error);

    ScanImage unsupported{"animated.gif", {'G', 'I', 'F', '8', '9', 'a'}};
    const auto unsupported_result = register_scan_pages(manifest,
        std::span<const ScanImage>{&unsupported, 1U});
    ASSERT_FALSE(unsupported_result);
    EXPECT_EQ(unsupported_result.error().code, domain::ErrorCode::unsupported_feature);
}

TEST(ScanRegistrationTests, HonorsCancellationBeforeReadingTheFirstImage)
{
    const auto manifest = make_manifest();
    ScanImage malformed{"cancelled.png", {0U, 1U, 2U}};
    std::stop_source stop_source;
    stop_source.request_stop();

    const auto result = register_scan_pages(manifest,
        std::span<const ScanImage>{&malformed, 1U}, {}, stop_source.get_token());

    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, domain::ErrorCode::operation_cancelled);
}

TEST(ScanRegistrationTests, RejectsAggregateEncodedBytesBeforeParsingImages)
{
    const auto manifest = make_manifest();
    const auto scan = render_scan(manifest, 0U);
    ASSERT_GT(scan.encoded_bytes.size(), 1U);
    ScanImportLimits limits;
    limits.max_batch_encoded_bytes = scan.encoded_bytes.size() - 1U;

    const auto result = register_scan_pages(manifest, std::span<const ScanImage>{&scan, 1U}, limits);

    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, domain::ErrorCode::resource_limit);
}

} // namespace
} // namespace hw::import
