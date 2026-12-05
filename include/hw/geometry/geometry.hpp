#pragma once

#include "hw/domain/result.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <variant>
#include <vector>

namespace hw::geometry {

struct Point {
    double x{};
    double y{};
    friend bool operator==(const Point&, const Point&) = default;
};

struct Bounds {
    double min_x{};
    double min_y{};
    double max_x{};
    double max_y{};
    bool empty{true};
    friend bool operator==(const Bounds&, const Bounds&) = default;
};

struct MoveTo {
    Point point;
};
struct LineTo {
    Point point;
};
struct QuadraticTo {
    Point control;
    Point point;
};
struct CubicTo {
    Point control1;
    Point control2;
    Point point;
};
struct ClosePath {};

using PathCommand = std::variant<MoveTo, LineTo, QuadraticTo, CubicTo, ClosePath>;

struct Path {
    std::vector<PathCommand> commands;
};

enum class FillRule {
    nonzero,
    evenodd,
};

struct Color {
    std::uint8_t red{};
    std::uint8_t green{};
    std::uint8_t blue{};
    std::uint8_t alpha{255};
    friend bool operator==(const Color&, const Color&) = default;
};

enum class StrokeLineCap {
    butt,
    round,
    square,
};

enum class StrokeLineJoin {
    miter,
    round,
    bevel,
};

struct StrokeStyle {
    Color color;
    double width{};
    StrokeLineCap line_cap{StrokeLineCap::butt};
    StrokeLineJoin line_join{StrokeLineJoin::miter};
    double miter_limit{4.0};
};

struct Paint {
    std::optional<Color> fill;
    std::optional<StrokeStyle> stroke;
    FillRule fill_rule{FillRule::nonzero};
};

struct StyledPath {
    Path path;
    Paint paint;
};

struct GeometryLimits {
    std::size_t max_commands{50'000};
    double max_coordinate_abs{1'000'000.0};
    double max_stroke_width{1'000'000.0};
    double max_miter_limit{4.0};
};

struct AffineTransform {
    double a{1.0};
    double b{};
    double c{};
    double d{1.0};
    double e{};
    double f{};
};

[[nodiscard]] domain::Result<void> validate_path(
    const Path& path, const GeometryLimits& limits = {});
[[nodiscard]] domain::Result<void> validate_styled_path(
    const StyledPath& path, const GeometryLimits& limits = {});
[[nodiscard]] domain::Result<Bounds> path_bounds(const Path& path);
[[nodiscard]] domain::Result<Bounds> styled_path_bounds(const StyledPath& path);
[[nodiscard]] Point apply(const AffineTransform& transform, Point point) noexcept;
[[nodiscard]] AffineTransform compose(
    const AffineTransform& outer, const AffineTransform& inner) noexcept;
[[nodiscard]] domain::Result<Path> transform_path(
    const Path& path, const AffineTransform& transform, const GeometryLimits& limits = {});
[[nodiscard]] domain::Result<StyledPath> transform_styled_path(
    const StyledPath& path, const AffineTransform& transform, const GeometryLimits& limits = {});
[[nodiscard]] domain::Result<double> glyph_units_to_mm(
    double units, std::uint32_t units_per_em, double em_size_mm);
[[nodiscard]] domain::Result<Point> map_glyph_point(
    Point point, double baseline, std::uint32_t units_per_em, double em_size_mm, Point origin_mm);

} // namespace hw::geometry
