#include "hw/import/scan_import.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace {

using namespace hw;

[[nodiscard]] import::RasterImage make_raster(const std::uint32_t width,
                                               const std::uint32_t height,
                                               const std::uint8_t background = 255U)
{
    return import::RasterImage{width, height,
                               std::vector<std::uint8_t>(static_cast<std::size_t>(width) * height,
                                                         background)};
}

void set_pixel(import::RasterImage& image, const std::uint32_t x, const std::uint32_t y,
               const std::uint8_t value = 0U)
{
    image.grayscale[static_cast<std::size_t>(y) * image.width + x] = value;
}

[[nodiscard]] import::PixelRect full_rect(const import::RasterImage& image)
{
    return import::PixelRect{0U, 0U, image.width, image.height};
}

[[nodiscard]] profile::ProfileMetrics test_metrics()
{
    return profile::ProfileMetrics{1000U, 800.0, 500.0, 700.0, 200.0};
}

TEST(ScanVectorizerTests, StrokeModeProducesCenterlineAndBoundedWidth)
{
    auto raster = make_raster(40U, 40U);
    for (std::uint32_t y = 8U; y <= 31U; ++y) {
        for (std::uint32_t x = 18U; x <= 22U; ++x) set_pixel(raster, x, y);
    }

    const auto candidate = import::vectorize_cell(
        raster, full_rect(raster), profile::GlyphKind::stroke, {}, test_metrics());

    ASSERT_TRUE(candidate) << (candidate ? "" : candidate.error().message);
    ASSERT_EQ(candidate->status, import::CellCandidateStatus::ready);
    ASSERT_TRUE(candidate->variant.has_value());
    EXPECT_EQ(candidate->kind, profile::GlyphKind::stroke);
    EXPECT_EQ(candidate->variant->kind, profile::GlyphKind::stroke);
    ASSERT_EQ(candidate->variant->paths.size(), 1U);
    const auto& path = candidate->variant->paths.front();
    EXPECT_TRUE(path.paint.stroke.has_value());
    EXPECT_FALSE(path.paint.fill.has_value());
    ASSERT_GE(path.path.commands.size(), 2U);
    EXPECT_LE(path.path.commands.size(), 64U);
    ASSERT_TRUE(path.paint.stroke.has_value());
    EXPECT_GT(path.paint.stroke->width, 0.0);
    EXPECT_LT(path.paint.stroke->width, 150.0);
    EXPECT_DOUBLE_EQ(candidate->variant->baseline, test_metrics().baseline);
    EXPECT_GT(candidate->variant->advance, 0.0);
}

TEST(ScanVectorizerTests, OutlineModePreservesHoleContoursAndFillRule)
{
    auto raster = make_raster(48U, 48U);
    for (std::uint32_t y = 8U; y < 40U; ++y) {
        for (std::uint32_t x = 8U; x < 40U; ++x) {
            if (x < 16U || x >= 32U || y < 16U || y >= 32U) set_pixel(raster, x, y);
        }
    }

    const auto candidate = import::vectorize_cell(
        raster, full_rect(raster), profile::GlyphKind::outline, {}, test_metrics());

    ASSERT_TRUE(candidate) << (candidate ? "" : candidate.error().message);
    ASSERT_EQ(candidate->status, import::CellCandidateStatus::ready);
    ASSERT_TRUE(candidate->variant.has_value());
    EXPECT_EQ(candidate->kind, profile::GlyphKind::outline);
    EXPECT_EQ(candidate->variant->kind, profile::GlyphKind::outline);
    ASSERT_EQ(candidate->variant->paths.size(), 1U);
    const auto& path = candidate->variant->paths.front();
    EXPECT_TRUE(path.paint.fill.has_value());
    EXPECT_FALSE(path.paint.stroke.has_value());
    EXPECT_EQ(path.paint.fill_rule, geometry::FillRule::evenodd);
    EXPECT_GE(std::ranges::count_if(path.path.commands, [](const geometry::PathCommand& command) {
                  return std::holds_alternative<geometry::ClosePath>(command);
              }), 2);
}

TEST(ScanVectorizerTests, ModeChoiceIsStoredOnEachCandidate)
{
    auto raster = make_raster(32U, 32U);
    for (std::uint32_t y = 8U; y <= 23U; ++y) {
        for (std::uint32_t x = 14U; x <= 18U; ++x) set_pixel(raster, x, y);
    }

    const auto stroke = import::vectorize_cell(
        raster, full_rect(raster), profile::GlyphKind::stroke, {}, test_metrics());
    const auto outline = import::vectorize_cell(
        raster, full_rect(raster), profile::GlyphKind::outline, {}, test_metrics());

    ASSERT_TRUE(stroke) << stroke.error().message;
    ASSERT_TRUE(outline) << outline.error().message;
    EXPECT_EQ(stroke->kind, profile::GlyphKind::stroke);
    EXPECT_EQ(outline->kind, profile::GlyphKind::outline);
    ASSERT_TRUE(stroke->variant);
    ASSERT_TRUE(outline->variant);
    EXPECT_EQ(stroke->variant->kind, profile::GlyphKind::stroke);
    EXPECT_EQ(outline->variant->kind, profile::GlyphKind::outline);
}

TEST(ScanVectorizerTests, BlankAndTinyNoiseCellsDoNotBecomeGlyphs)
{
    auto raster = make_raster(40U, 40U);
    set_pixel(raster, 4U, 5U);
    set_pixel(raster, 26U, 34U);
    for (std::uint32_t x = 0U; x < raster.width; ++x) set_pixel(raster, x, 20U, 220U);

    const auto candidate = import::vectorize_cell(
        raster, full_rect(raster), profile::GlyphKind::stroke, {}, test_metrics());

    ASSERT_TRUE(candidate) << (candidate ? "" : candidate.error().message);
    EXPECT_EQ(candidate->status, import::CellCandidateStatus::blank);
    EXPECT_FALSE(candidate->variant.has_value());
}

TEST(ScanVectorizerTests, RejectsInvalidCropAndOversizedCellBeforeOpenCvAllocation)
{
    auto raster = make_raster(16U, 16U);
    auto invalid_metrics = test_metrics();
    invalid_metrics.units_per_em = 0U;

    const auto out_of_bounds = import::vectorize_cell(
        raster, import::PixelRect{15U, 15U, 2U, 2U}, profile::GlyphKind::stroke, {}, test_metrics());
    const auto invalid_target = import::vectorize_cell(
        raster, full_rect(raster), profile::GlyphKind::stroke, {}, invalid_metrics);
    auto large_raster = make_raster(1001U, 1000U);
    const auto oversized = import::vectorize_cell(
        large_raster, full_rect(large_raster), profile::GlyphKind::outline, {}, test_metrics());

    ASSERT_FALSE(out_of_bounds);
    EXPECT_EQ(out_of_bounds.error().code, domain::ErrorCode::invalid_argument);
    ASSERT_FALSE(invalid_target);
    EXPECT_EQ(invalid_target.error().code, domain::ErrorCode::invalid_argument);
    ASSERT_FALSE(oversized);
    EXPECT_EQ(oversized.error().code, domain::ErrorCode::resource_limit);
}

TEST(ScanVectorizerTests, FixedInputAndOptionsProduceIdenticalPaths)
{
    auto raster = make_raster(40U, 40U);
    for (std::uint32_t y = 10U; y < 30U; ++y) {
        for (std::uint32_t x = 12U; x < 28U; ++x) {
            if (x < 17U || x >= 23U || y < 17U || y >= 23U) set_pixel(raster, x, y);
        }
    }
    import::VectorizationOptions options;
    options.threshold = 127U;
    options.simplification_tolerance_pixels = 0.75;

    const auto first = import::vectorize_cell(
        raster, full_rect(raster), profile::GlyphKind::outline, options, test_metrics());
    const auto second = import::vectorize_cell(
        raster, full_rect(raster), profile::GlyphKind::outline, options, test_metrics());

    ASSERT_TRUE(first);
    ASSERT_TRUE(second);
    ASSERT_TRUE(first->variant);
    ASSERT_TRUE(second->variant);
    ASSERT_EQ(first->variant->paths.size(), second->variant->paths.size());
    ASSERT_EQ(first->variant->paths.front().path.commands.size(),
              second->variant->paths.front().path.commands.size());
    for (std::size_t index = 0; index < first->variant->paths.front().path.commands.size(); ++index) {
        EXPECT_EQ(first->variant->paths.front().path.commands[index].index(),
                  second->variant->paths.front().path.commands[index].index());
        const auto& lhs = first->variant->paths.front().path.commands[index];
        const auto& rhs = second->variant->paths.front().path.commands[index];
        if (const auto* point = std::get_if<geometry::MoveTo>(&lhs)) {
            const auto& other = std::get<geometry::MoveTo>(rhs);
            EXPECT_DOUBLE_EQ(point->point.x, other.point.x);
            EXPECT_DOUBLE_EQ(point->point.y, other.point.y);
        } else if (const auto* point = std::get_if<geometry::LineTo>(&lhs)) {
            const auto& other = std::get<geometry::LineTo>(rhs);
            EXPECT_DOUBLE_EQ(point->point.x, other.point.x);
            EXPECT_DOUBLE_EQ(point->point.y, other.point.y);
        }
    }
}

} // namespace
