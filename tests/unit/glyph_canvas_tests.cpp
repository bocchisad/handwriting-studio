#include "hw/ui/glyph_canvas.hpp"

#include <gtest/gtest.h>

#include <cmath>

namespace hw::ui {
namespace {

TEST(GlyphCanvasTransformTests, CentersEmSquareInViewport)
{
    const GlyphCanvasTransform transform{1000.0, 500.0, 400.0};
    const auto center = transform.model_to_widget(geometry::Point{500.0, 500.0});
    EXPECT_DOUBLE_EQ(center.x, 250.0);
    EXPECT_DOUBLE_EQ(center.y, 200.0);
}

TEST(GlyphCanvasTransformTests, ScalesCoordinatesUniformly)
{
    const GlyphCanvasTransform transform{1000.0, 500.0, 400.0};
    const auto mapped = transform.model_to_widget(geometry::Point{1000.0, 250.0});
    EXPECT_DOUBLE_EQ(mapped.x, 450.0);
    EXPECT_DOUBLE_EQ(mapped.y, 100.0);
}

TEST(GlyphCanvasTransformTests, RoundTripsFractionalModelPoints)
{
    const GlyphCanvasTransform transform{1000.0, 712.0, 480.0};
    const geometry::Point source{183.25, 817.75};
    const auto restored = transform.widget_to_model(transform.model_to_widget(source));
    EXPECT_NEAR(restored.x, source.x, 1e-10);
    EXPECT_NEAR(restored.y, source.y, 1e-10);
}

TEST(GlyphCanvasTransformTests, PanMovesTheModelWithoutChangingScale)
{
    GlyphCanvasTransform transform{1000.0, 500.0, 400.0};
    transform.pan_by(geometry::Point{15.0, -12.0});
    const auto center = transform.model_to_widget(geometry::Point{500.0, 500.0});
    EXPECT_DOUBLE_EQ(center.x, 265.0);
    EXPECT_DOUBLE_EQ(center.y, 188.0);
    EXPECT_DOUBLE_EQ(transform.scale(), 0.4);
}

TEST(GlyphCanvasTransformTests, ZoomAtCursorKeepsThePointUnderTheCursorStable)
{
    GlyphCanvasTransform transform{1000.0, 500.0, 400.0};
    const geometry::Point cursor{133.0, 87.0};
    const auto model_point = transform.widget_to_model(cursor);
    transform.zoom_at(cursor, 2.0);
    const auto restored = transform.model_to_widget(model_point);
    EXPECT_NEAR(restored.x, cursor.x, 1e-10);
    EXPECT_NEAR(restored.y, cursor.y, 1e-10);
    EXPECT_DOUBLE_EQ(transform.zoom(), 2.0);
}

TEST(GlyphCanvasTransformTests, UsesTheProfileYDownConventionForBaseline)
{
    const GlyphCanvasTransform transform{1000.0, 500.0, 400.0};
    const auto baseline = transform.model_to_widget(geometry::Point{250.0, 800.0});
    EXPECT_DOUBLE_EQ(baseline.x, 150.0);
    EXPECT_DOUBLE_EQ(baseline.y, 320.0);
}

} // namespace
} // namespace hw::ui
