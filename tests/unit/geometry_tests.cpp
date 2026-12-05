#include "hw/geometry/geometry.hpp"

#include <gtest/gtest.h>

#include <limits>
#include <variant>

namespace hw::geometry {
namespace {

TEST(GeometryTests, RejectsNonFiniteCoordinatesAndInvalidCommandOrder)
{
    Path non_finite{{MoveTo{{0.0, 0.0}}, LineTo{{std::numeric_limits<double>::infinity(), 1.0}}}};
    Path missing_move{{LineTo{{1.0, 1.0}}}};

    const auto non_finite_result = validate_path(non_finite);
    const auto missing_move_result = validate_path(missing_move);

    ASSERT_FALSE(non_finite_result.has_value());
    EXPECT_EQ(non_finite_result.error().code, domain::ErrorCode::invalid_geometry);
    ASSERT_FALSE(missing_move_result.has_value());
    EXPECT_EQ(missing_move_result.error().code, domain::ErrorCode::invalid_geometry);
}

TEST(GeometryTests, RejectsCoordinatesBeyondConfiguredLimit)
{
    const Path path{{MoveTo{{0.0, 0.0}}, LineTo{{6.0, 0.0}}}};
    GeometryLimits limits;
    limits.max_coordinate_abs = 5.0;

    const auto result = validate_path(path, limits);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::resource_limit);
}

TEST(GeometryTests, LineBoundsUseBothEndpoints)
{
    const Path path{{MoveTo{{-4.0, 12.0}}, LineTo{{8.0, -3.0}}}};

    const auto bounds = path_bounds(path);

    ASSERT_TRUE(bounds.has_value());
    EXPECT_DOUBLE_EQ(bounds->min_x, -4.0);
    EXPECT_DOUBLE_EQ(bounds->min_y, -3.0);
    EXPECT_DOUBLE_EQ(bounds->max_x, 8.0);
    EXPECT_DOUBLE_EQ(bounds->max_y, 12.0);
}

TEST(GeometryTests, QuadraticBoundsIncludeInteriorExtremum)
{
    const Path path{{MoveTo{{0.0, 0.0}}, QuadraticTo{{50.0, 100.0}, {100.0, 0.0}}}};

    const auto bounds = path_bounds(path);

    ASSERT_TRUE(bounds.has_value());
    EXPECT_DOUBLE_EQ(bounds->min_y, 0.0);
    EXPECT_DOUBLE_EQ(bounds->max_y, 50.0);
}

TEST(GeometryTests, CubicBoundsIncludeInteriorExtremum)
{
    const Path path{{MoveTo{{0.0, 0.0}}, CubicTo{{0.0, 100.0}, {100.0, 100.0}, {100.0, 0.0}}}};

    const auto bounds = path_bounds(path);

    ASSERT_TRUE(bounds.has_value());
    EXPECT_DOUBLE_EQ(bounds->min_x, 0.0);
    EXPECT_DOUBLE_EQ(bounds->max_x, 100.0);
    EXPECT_DOUBLE_EQ(bounds->max_y, 75.0);
}

TEST(GeometryTests, StyledBoundsIncludeRoundStrokeWidth)
{
    const StyledPath path{
        Path{{MoveTo{{0.0, 0.0}}, LineTo{{10.0, 0.0}}}},
        Paint{.stroke = StrokeStyle{.color = Color{0, 0, 0, 255}, .width = 4.0,
                                    .line_cap = StrokeLineCap::round, .line_join = StrokeLineJoin::round}}};

    const auto bounds = styled_path_bounds(path);

    ASSERT_TRUE(bounds.has_value());
    EXPECT_DOUBLE_EQ(bounds->min_x, -2.0);
    EXPECT_DOUBLE_EQ(bounds->min_y, -2.0);
    EXPECT_DOUBLE_EQ(bounds->max_x, 12.0);
    EXPECT_DOUBLE_EQ(bounds->max_y, 2.0);
}

TEST(GeometryTests, AffineCompositionAppliesInnerThenOuter)
{
    const AffineTransform scale{2.0, 0.0, 0.0, 2.0, 0.0, 0.0};
    const AffineTransform translation{1.0, 0.0, 0.0, 1.0, 10.0, 20.0};

    const auto result = apply(compose(translation, scale), Point{1.0, 1.0});

    EXPECT_DOUBLE_EQ(result.x, 12.0);
    EXPECT_DOUBLE_EQ(result.y, 22.0);
}

TEST(GeometryTests, StyledTransformScalesStrokeByAreaEquivalentScale)
{
    const StyledPath source{
        Path{{MoveTo{{1.0, 2.0}}, LineTo{{3.0, 4.0}}}},
        Paint{.stroke = StrokeStyle{.color = Color{0, 0, 0, 255}, .width = 5.0}}};
    const AffineTransform scale{2.0, 0.0, 0.0, 2.0, 0.0, 0.0};

    const auto result = transform_styled_path(source, scale);

    ASSERT_TRUE(result.has_value());
    ASSERT_TRUE(result->paint.stroke.has_value());
    EXPECT_DOUBLE_EQ(result->paint.stroke->width, 10.0);
    EXPECT_DOUBLE_EQ(std::get<MoveTo>(result->path.commands.front()).point.x, 2.0);
}

TEST(GeometryTests, BaselineMappingConvertsGlyphUnitsToMillimeters)
{
    const auto result = map_glyph_point(Point{250.0, 900.0}, 800.0, 1000, 12.0, Point{10.0, 20.0});

    ASSERT_TRUE(result.has_value());
    EXPECT_DOUBLE_EQ(result->x, 13.0);
    EXPECT_DOUBLE_EQ(result->y, 21.2);
}

TEST(GeometryTests, RejectsInvalidPhysicalScale)
{
    EXPECT_FALSE(glyph_units_to_mm(1.0, 0, 12.0).has_value());
    EXPECT_FALSE(glyph_units_to_mm(1.0, 1000, -1.0).has_value());
}

} // namespace
} // namespace hw::geometry
