#include "hw/geometry/geometry.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <string>
#include <type_traits>
#include <utility>

namespace hw::geometry {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

[[nodiscard]] Error invalid_geometry(std::string message)
{
    return Error{ErrorCode::invalid_geometry, std::move(message)};
}

[[nodiscard]] bool finite(Point point) noexcept
{
    return std::isfinite(point.x) && std::isfinite(point.y);
}

[[nodiscard]] bool within_limit(Point point, double limit) noexcept
{
    return std::abs(point.x) <= limit && std::abs(point.y) <= limit;
}

template <typename Visitor>
void visit_points(const PathCommand& command, Visitor&& visitor)
{
    std::visit([&](const auto& value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, MoveTo> || std::is_same_v<T, LineTo>) {
            visitor(value.point);
        } else if constexpr (std::is_same_v<T, QuadraticTo>) {
            visitor(value.control);
            visitor(value.point);
        } else if constexpr (std::is_same_v<T, CubicTo>) {
            visitor(value.control1);
            visitor(value.control2);
            visitor(value.point);
        }
    }, command);
}

class BoundsBuilder {
public:
    void add(const Point point) noexcept
    {
        if (bounds_.empty) {
            bounds_ = Bounds{point.x, point.y, point.x, point.y, false};
            return;
        }
        bounds_.min_x = std::min(bounds_.min_x, point.x);
        bounds_.min_y = std::min(bounds_.min_y, point.y);
        bounds_.max_x = std::max(bounds_.max_x, point.x);
        bounds_.max_y = std::max(bounds_.max_y, point.y);
    }

    [[nodiscard]] Bounds result() const noexcept { return bounds_; }

private:
    Bounds bounds_{};
};

[[nodiscard]] double quadratic_value(double p0, double p1, double p2, double t) noexcept
{
    const double one_minus_t = 1.0 - t;
    return one_minus_t * one_minus_t * p0 + 2.0 * one_minus_t * t * p1 + t * t * p2;
}

[[nodiscard]] double cubic_value(double p0, double p1, double p2, double p3, double t) noexcept
{
    const double one_minus_t = 1.0 - t;
    const double a = one_minus_t * p0 + t * p1;
    const double b = one_minus_t * p1 + t * p2;
    const double c = one_minus_t * p2 + t * p3;
    const double d = one_minus_t * a + t * b;
    const double e = one_minus_t * b + t * c;
    return one_minus_t * d + t * e;
}

template <typename ValueFunction>
void add_roots_in_unit_interval(BoundsBuilder& builder,
                                const Point start,
                                const Point control1,
                                const Point control2,
                                const Point end,
                                ValueFunction&& value_at)
{
    const auto add_axis_roots = [&](const double p0, const double p1, const double p2, const double p3) {
        const double a = -p0 + 3.0 * p1 - 3.0 * p2 + p3;
        const double b = 2.0 * (p0 - 2.0 * p1 + p2);
        const double c = p1 - p0;
        const double coefficient_scale = std::max({1.0, std::abs(a), std::abs(b), std::abs(c)});
        const double epsilon = std::numeric_limits<double>::epsilon() * coefficient_scale * 8.0;
        if (std::abs(a) <= epsilon) {
            if (std::abs(b) > epsilon) {
                const double root = -c / b;
                if (root > 0.0 && root < 1.0) {
                    builder.add(value_at(root));
                }
            }
            return;
        }

        const double discriminant = b * b - 4.0 * a * c;
        if (discriminant < 0.0) {
            return;
        }
        const double square_root = std::sqrt(discriminant);
        const double q = -0.5 * (b + std::copysign(square_root, b));
        if (q == 0.0) {
            const double root = -b / (2.0 * a);
            if (root > 0.0 && root < 1.0) {
                builder.add(value_at(root));
            }
            return;
        }
        const double root1 = q / a;
        const double root2 = c / q;
        if (root1 > 0.0 && root1 < 1.0) {
            builder.add(value_at(root1));
        }
        if (root2 > 0.0 && root2 < 1.0 && root2 != root1) {
            builder.add(value_at(root2));
        }
    };

    add_axis_roots(start.x, control1.x, control2.x, end.x);
    add_axis_roots(start.y, control1.y, control2.y, end.y);
}

[[nodiscard]] bool finite_transform(const AffineTransform& transform) noexcept
{
    return std::isfinite(transform.a) && std::isfinite(transform.b) &&
           std::isfinite(transform.c) && std::isfinite(transform.d) &&
           std::isfinite(transform.e) && std::isfinite(transform.f);
}

[[nodiscard]] Result<Bounds> calculate_path_bounds(const Path& path)
{
    if (const auto valid = validate_path(path); !valid) {
        return std::unexpected{valid.error()};
    }

    BoundsBuilder builder;
    std::optional<Point> current;
    std::optional<Point> subpath_start;

    for (const auto& command : path.commands) {
        if (const auto* move = std::get_if<MoveTo>(&command)) {
            current = move->point;
            subpath_start = move->point;
            builder.add(move->point);
        } else if (const auto* line = std::get_if<LineTo>(&command)) {
            builder.add(*current);
            builder.add(line->point);
            current = line->point;
        } else if (const auto* quadratic = std::get_if<QuadraticTo>(&command)) {
            const Point start = *current;
            const Point end = quadratic->point;
            builder.add(start);
            builder.add(end);
            const double denominator_x = start.x - 2.0 * quadratic->control.x + end.x;
            const double denominator_y = start.y - 2.0 * quadratic->control.y + end.y;
            if (denominator_x != 0.0) {
                const double root = (start.x - quadratic->control.x) / denominator_x;
                if (root > 0.0 && root < 1.0) {
                    builder.add(Point{quadratic_value(start.x, quadratic->control.x, end.x, root),
                                      quadratic_value(start.y, quadratic->control.y, end.y, root)});
                }
            }
            if (denominator_y != 0.0) {
                const double root = (start.y - quadratic->control.y) / denominator_y;
                if (root > 0.0 && root < 1.0) {
                    builder.add(Point{quadratic_value(start.x, quadratic->control.x, end.x, root),
                                      quadratic_value(start.y, quadratic->control.y, end.y, root)});
                }
            }
            current = end;
        } else if (const auto* cubic = std::get_if<CubicTo>(&command)) {
            const Point start = *current;
            const Point end = cubic->point;
            builder.add(start);
            builder.add(end);
            const auto value_at = [&](const double t) {
                return Point{cubic_value(start.x, cubic->control1.x, cubic->control2.x, end.x, t),
                             cubic_value(start.y, cubic->control1.y, cubic->control2.y, end.y, t)};
            };
            add_roots_in_unit_interval(builder, start, cubic->control1, cubic->control2, end, value_at);
            current = end;
        } else if (std::holds_alternative<ClosePath>(command)) {
            builder.add(*current);
            builder.add(*subpath_start);
            current = subpath_start;
        }
    }

    return builder.result();
}

} // namespace

Result<void> validate_path(const Path& path, const GeometryLimits& limits)
{
    if (limits.max_commands == 0 || !std::isfinite(limits.max_coordinate_abs) ||
        limits.max_coordinate_abs <= 0.0 || path.commands.size() > limits.max_commands) {
        return std::unexpected{Error{ErrorCode::resource_limit, "path command or coordinate limit is invalid"}};
    }

    std::optional<Point> current;
    std::optional<Point> subpath_start;
    for (const auto& command : path.commands) {
        std::optional<Error> coordinate_error;
        visit_points(command, [&](const Point point) {
            if (coordinate_error) {
                return;
            }
            if (!finite(point)) {
                coordinate_error = invalid_geometry("path contains a non-finite coordinate");
            } else if (!within_limit(point, limits.max_coordinate_abs)) {
                coordinate_error = Error{ErrorCode::resource_limit, "path coordinate exceeds the configured limit"};
            }
        });
        if (coordinate_error) {
            return std::unexpected{std::move(*coordinate_error)};
        }

        if (const auto* move = std::get_if<MoveTo>(&command)) {
            current = move->point;
            subpath_start = move->point;
        } else if (const auto* line = std::get_if<LineTo>(&command)) {
            if (!current) {
                return std::unexpected{invalid_geometry("line command appears before a move command")};
            }
            current = line->point;
        } else if (const auto* quadratic = std::get_if<QuadraticTo>(&command)) {
            if (!current) {
                return std::unexpected{invalid_geometry("quadratic command appears before a move command")};
            }
            current = quadratic->point;
        } else if (const auto* cubic = std::get_if<CubicTo>(&command)) {
            if (!current) {
                return std::unexpected{invalid_geometry("cubic command appears before a move command")};
            }
            current = cubic->point;
        } else if (std::holds_alternative<ClosePath>(command)) {
            if (!current || !subpath_start) {
                return std::unexpected{invalid_geometry("close command appears before a move command")};
            }
            current = subpath_start;
        }
    }
    return {};
}

Result<void> validate_styled_path(const StyledPath& path, const GeometryLimits& limits)
{
    if (const auto valid = validate_path(path.path, limits); !valid) {
        return std::unexpected{valid.error()};
    }
    if (!path.paint.fill && !path.paint.stroke) {
        return std::unexpected{invalid_geometry("styled path has neither fill nor stroke")};
    }
    if (path.paint.stroke) {
        const auto& stroke = *path.paint.stroke;
        if (!std::isfinite(limits.max_stroke_width) || limits.max_stroke_width <= 0.0 ||
            !std::isfinite(limits.max_miter_limit) || limits.max_miter_limit < 1.0 ||
            !std::isfinite(stroke.width) || stroke.width <= 0.0 || stroke.width > limits.max_stroke_width ||
            !std::isfinite(stroke.miter_limit) || stroke.miter_limit < 1.0 ||
            stroke.miter_limit > limits.max_miter_limit) {
            return std::unexpected{invalid_geometry("stroke width or miter limit is outside the supported range")};
        }
    }
    return {};
}

Result<Bounds> path_bounds(const Path& path)
{
    return calculate_path_bounds(path);
}

Result<Bounds> styled_path_bounds(const StyledPath& path)
{
    if (const auto valid = validate_styled_path(path); !valid) {
        return std::unexpected{valid.error()};
    }
    auto bounds = calculate_path_bounds(path.path);
    if (!bounds || bounds->empty || !path.paint.stroke) {
        return bounds;
    }

    const auto& stroke = *path.paint.stroke;
    const double half_width = stroke.width / 2.0;
    double expansion = half_width;
    if (stroke.line_cap == StrokeLineCap::square) {
        expansion = std::max(expansion, half_width * std::numbers::sqrt2);
    }
    if (stroke.line_join == StrokeLineJoin::miter) {
        expansion = std::max(expansion, half_width * stroke.miter_limit);
    }
    bounds->min_x -= expansion;
    bounds->min_y -= expansion;
    bounds->max_x += expansion;
    bounds->max_y += expansion;
    if (!std::isfinite(bounds->min_x) || !std::isfinite(bounds->min_y) ||
        !std::isfinite(bounds->max_x) || !std::isfinite(bounds->max_y)) {
        return std::unexpected{invalid_geometry("stroke bounds are not finite")};
    }
    return bounds;
}

Point apply(const AffineTransform& transform, const Point point) noexcept
{
    return Point{transform.a * point.x + transform.c * point.y + transform.e,
                 transform.b * point.x + transform.d * point.y + transform.f};
}

AffineTransform compose(const AffineTransform& outer, const AffineTransform& inner) noexcept
{
    return AffineTransform{
        outer.a * inner.a + outer.c * inner.b,
        outer.b * inner.a + outer.d * inner.b,
        outer.a * inner.c + outer.c * inner.d,
        outer.b * inner.c + outer.d * inner.d,
        outer.a * inner.e + outer.c * inner.f + outer.e,
        outer.b * inner.e + outer.d * inner.f + outer.f,
    };
}

Result<Path> transform_path(const Path& path, const AffineTransform& transform, const GeometryLimits& limits)
{
    if (!finite_transform(transform)) {
        return std::unexpected{invalid_geometry("affine transform contains a non-finite coefficient")};
    }
    if (const auto valid = validate_path(path, limits); !valid) {
        return std::unexpected{valid.error()};
    }

    Path result;
    result.commands.reserve(path.commands.size());
    for (const auto& command : path.commands) {
        result.commands.emplace_back(std::visit([&](const auto& value) -> PathCommand {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, MoveTo>) {
                return MoveTo{apply(transform, value.point)};
            } else if constexpr (std::is_same_v<T, LineTo>) {
                return LineTo{apply(transform, value.point)};
            } else if constexpr (std::is_same_v<T, QuadraticTo>) {
                return QuadraticTo{apply(transform, value.control), apply(transform, value.point)};
            } else if constexpr (std::is_same_v<T, CubicTo>) {
                return CubicTo{apply(transform, value.control1), apply(transform, value.control2), apply(transform, value.point)};
            } else {
                return ClosePath{};
            }
        }, command));
    }
    if (const auto valid = validate_path(result, limits); !valid) {
        return std::unexpected{valid.error()};
    }
    return result;
}

Result<StyledPath> transform_styled_path(
    const StyledPath& path, const AffineTransform& transform, const GeometryLimits& limits)
{
    if (const auto valid = validate_styled_path(path, limits); !valid) {
        return std::unexpected{valid.error()};
    }
    auto transformed = transform_path(path.path, transform, limits);
    if (!transformed) {
        return std::unexpected{transformed.error()};
    }

    StyledPath result{std::move(*transformed), path.paint};
    if (result.paint.stroke) {
        const double determinant = transform.a * transform.d - transform.b * transform.c;
        if (!std::isfinite(determinant) || determinant == 0.0) {
            return std::unexpected{invalid_geometry("a stroke cannot be transformed by a singular affine matrix")};
        }
        const double stroke_scale = std::sqrt(std::abs(determinant));
        result.paint.stroke->width *= stroke_scale;
        if (!std::isfinite(result.paint.stroke->width) || result.paint.stroke->width > limits.max_stroke_width) {
            return std::unexpected{Error{ErrorCode::resource_limit, "transformed stroke width exceeds the configured limit"}};
        }
    }
    return result;
}

Result<double> glyph_units_to_mm(const double units, const std::uint32_t units_per_em, const double em_size_mm)
{
    if (!std::isfinite(units) || units_per_em == 0 || !std::isfinite(em_size_mm) || em_size_mm <= 0.0) {
        return std::unexpected{Error{ErrorCode::invalid_argument, "invalid glyph unit conversion input"}};
    }
    const double result = units * em_size_mm / static_cast<double>(units_per_em);
    if (!std::isfinite(result)) {
        return std::unexpected{Error{ErrorCode::invalid_argument, "glyph unit conversion overflowed"}};
    }
    return result;
}

Result<Point> map_glyph_point(
    const Point point, const double baseline, const std::uint32_t units_per_em,
    const double em_size_mm, const Point origin_mm)
{
    if (!finite(point) || !finite(origin_mm) || !std::isfinite(baseline) || units_per_em == 0 ||
        !std::isfinite(em_size_mm) || em_size_mm <= 0.0) {
        return std::unexpected{Error{ErrorCode::invalid_argument, "invalid glyph baseline mapping input"}};
    }
    const double scale = em_size_mm / static_cast<double>(units_per_em);
    const Point result{origin_mm.x + scale * point.x, origin_mm.y + scale * (point.y - baseline)};
    if (!finite(result)) {
        return std::unexpected{Error{ErrorCode::invalid_argument, "glyph baseline mapping overflowed"}};
    }
    return result;
}

} // namespace hw::geometry
