#include "hw/ui/glyph_canvas.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QResizeEvent>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <type_traits>
#include <utility>

namespace hw::ui {
namespace {

constexpr double kMinimumZoom = 0.08;
constexpr double kMaximumZoom = 32.0;
constexpr double kNodeHitRadius = 10.0;
constexpr double kNodeRadius = 4.0;
constexpr double kGestureSampleSpacing = 2.0;

[[nodiscard]] QPointF qpoint(const geometry::Point point)
{
    return QPointF{point.x, point.y};
}

[[nodiscard]] QColor qcolor(const geometry::Color color)
{
    return QColor{static_cast<int>(color.red), static_cast<int>(color.green),
                  static_cast<int>(color.blue), static_cast<int>(color.alpha)};
}

[[nodiscard]] double squared_distance(const geometry::Point left,
                                      const geometry::Point right) noexcept
{
    const double dx = left.x - right.x;
    const double dy = left.y - right.y;
    return dx * dx + dy * dy;
}

template <typename Event>
[[nodiscard]] geometry::Point event_position(const Event* event) noexcept
{
    const auto position = event->position();
    return geometry::Point{position.x(), position.y()};
}

[[nodiscard]] QPainterPath painter_path(const geometry::Path& path,
                                        const GlyphCanvasTransform& transform)
{
    QPainterPath result;
    for (const auto& command : path.commands) {
        std::visit([&](const auto& value) {
            using Command = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Command, geometry::MoveTo>) {
                result.moveTo(qpoint(transform.model_to_widget(value.point)));
            } else if constexpr (std::is_same_v<Command, geometry::LineTo>) {
                result.lineTo(qpoint(transform.model_to_widget(value.point)));
            } else if constexpr (std::is_same_v<Command, geometry::QuadraticTo>) {
                const auto control = transform.model_to_widget(value.control);
                const auto end = transform.model_to_widget(value.point);
                result.quadTo(qpoint(control), qpoint(end));
            } else if constexpr (std::is_same_v<Command, geometry::CubicTo>) {
                const auto first = transform.model_to_widget(value.control1);
                const auto second = transform.model_to_widget(value.control2);
                const auto end = transform.model_to_widget(value.point);
                result.cubicTo(qpoint(first), qpoint(second), qpoint(end));
            } else if constexpr (std::is_same_v<Command, geometry::ClosePath>) {
                result.closeSubpath();
            }
        }, command);
    }
    return result;
}

[[nodiscard]] Qt::PenCapStyle cap_style(const geometry::StrokeLineCap cap)
{
    switch (cap) {
    case geometry::StrokeLineCap::butt: return Qt::FlatCap;
    case geometry::StrokeLineCap::round: return Qt::RoundCap;
    case geometry::StrokeLineCap::square: return Qt::SquareCap;
    }
    return Qt::FlatCap;
}

[[nodiscard]] Qt::PenJoinStyle join_style(const geometry::StrokeLineJoin join)
{
    switch (join) {
    case geometry::StrokeLineJoin::miter: return Qt::MiterJoin;
    case geometry::StrokeLineJoin::round: return Qt::RoundJoin;
    case geometry::StrokeLineJoin::bevel: return Qt::BevelJoin;
    }
    return Qt::MiterJoin;
}

} // namespace

GlyphCanvasTransform::GlyphCanvasTransform(const double units_per_em, const double viewport_width,
                                           const double viewport_height) noexcept
    : units_per_em_{std::isfinite(units_per_em) && units_per_em > 0.0 ? units_per_em : 1000.0},
      viewport_width_{std::max(0.0, std::isfinite(viewport_width) ? viewport_width : 0.0)},
      viewport_height_{std::max(0.0, std::isfinite(viewport_height) ? viewport_height : 0.0)}
{
}

void GlyphCanvasTransform::set_viewport_size(const double width, const double height) noexcept
{
    viewport_width_ = std::max(0.0, std::isfinite(width) ? width : 0.0);
    viewport_height_ = std::max(0.0, std::isfinite(height) ? height : 0.0);
}

void GlyphCanvasTransform::pan_by(const geometry::Point widget_delta) noexcept
{
    if (!std::isfinite(widget_delta.x) || !std::isfinite(widget_delta.y)) return;
    pan_.x += widget_delta.x;
    pan_.y += widget_delta.y;
}

void GlyphCanvasTransform::zoom_at(const geometry::Point widget_point, const double factor) noexcept
{
    if (!std::isfinite(factor) || factor <= 0.0 || scale() <= 0.0) return;
    const auto model_anchor = widget_to_model(widget_point);
    zoom_ = std::clamp(zoom_ * factor, kMinimumZoom, kMaximumZoom);
    const double next_scale = scale();
    const double centered_x = (viewport_width_ - units_per_em_ * next_scale) / 2.0;
    const double centered_y = (viewport_height_ - units_per_em_ * next_scale) / 2.0;
    pan_.x = widget_point.x - centered_x - model_anchor.x * next_scale;
    pan_.y = widget_point.y - centered_y - model_anchor.y * next_scale;
}

void GlyphCanvasTransform::fit() noexcept
{
    zoom_ = 1.0;
    pan_ = {};
}

geometry::Point GlyphCanvasTransform::model_to_widget(const geometry::Point point) const noexcept
{
    const double current_scale = scale();
    const auto origin = square_origin();
    return geometry::Point{origin.x + point.x * current_scale, origin.y + point.y * current_scale};
}

geometry::Point GlyphCanvasTransform::widget_to_model(const geometry::Point point) const noexcept
{
    const double current_scale = scale();
    if (current_scale <= 0.0) return {};
    const auto origin = square_origin();
    return geometry::Point{(point.x - origin.x) / current_scale,
                           (point.y - origin.y) / current_scale};
}

geometry::Point GlyphCanvasTransform::square_origin() const noexcept
{
    const double extent = square_extent();
    return geometry::Point{(viewport_width_ - extent) / 2.0 + pan_.x,
                           (viewport_height_ - extent) / 2.0 + pan_.y};
}

double GlyphCanvasTransform::square_extent() const noexcept
{
    return units_per_em_ * scale();
}

double GlyphCanvasTransform::scale() const noexcept
{
    if (viewport_width_ <= 0.0 || viewport_height_ <= 0.0 || units_per_em_ <= 0.0) return 0.0;
    return std::min(viewport_width_, viewport_height_) / units_per_em_ * zoom_;
}

double GlyphCanvasTransform::zoom() const noexcept
{
    return zoom_;
}

double GlyphCanvasTransform::units_per_em() const noexcept
{
    return units_per_em_;
}

GlyphCanvas::GlyphCanvas(QWidget* parent) : QWidget{parent}
{
    setObjectName(QStringLiteral("glyphCanvas"));
    setMinimumSize(320, 280);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setAccessibleName(tr("Glyph drawing canvas"));
    setAccessibleDescription(tr("Draw vector paths with the pen tool. Drag path nodes in select mode."));
}

void GlyphCanvas::set_glyph(profile::ProfileMetrics metrics, QString key,
                            std::optional<profile::GlyphVariant> variant)
{
    metrics_ = metrics;
    glyph_key_ = std::move(key);
    active_variant_ = std::move(variant);
    if (metrics_.units_per_em > 0U) {
        if (transform_.units_per_em() != static_cast<double>(metrics_.units_per_em)) {
            transform_ = GlyphCanvasTransform{static_cast<double>(metrics_.units_per_em),
                                              static_cast<double>(width()),
                                              static_cast<double>(height())};
        } else {
            transform_.set_viewport_size(static_cast<double>(width()),
                                         static_cast<double>(height()));
        }
    }
    update();
}

void GlyphCanvas::set_draw_style(GlyphDrawStyle style)
{
    if (!std::isfinite(style.stroke_width) || style.stroke_width <= 0.0) return;
    draw_style_ = style;
}

void GlyphCanvas::set_tool(const GlyphCanvasTool tool)
{
    tool_ = tool;
    setCursor(tool == GlyphCanvasTool::pan ? Qt::OpenHandCursor
                                           : (tool == GlyphCanvasTool::pen ? Qt::CrossCursor : Qt::ArrowCursor));
}

void GlyphCanvas::fit_to_contents()
{
    transform_.fit();
    update();
}

void GlyphCanvas::zoom_by(const double factor)
{
    transform_.zoom_at(geometry::Point{width() / 2.0, height() / 2.0}, factor);
    update();
}

GlyphCanvasTransform GlyphCanvas::transform() const noexcept
{
    return transform_;
}

const std::optional<profile::GlyphVariant>& GlyphCanvas::active_variant() const noexcept
{
    return active_variant_;
}

void GlyphCanvas::paintEvent(QPaintEvent*)
{
    QPainter painter{this};
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(rect(), palette().color(QPalette::Base));
    paint_guides(painter);
    paint_variant(painter);
    paint_ink_bounds(painter);
    if (drawing_ && gesture_points_.size() > 1U) {
        QPainterPath preview;
        preview.moveTo(qpoint(transform_.model_to_widget(gesture_points_.front())));
        for (std::size_t index = 1; index < gesture_points_.size(); ++index) {
            preview.lineTo(qpoint(transform_.model_to_widget(gesture_points_[index])));
        }
        QPen pen{qcolor(draw_style_.kind == profile::GlyphKind::stroke ? draw_style_.stroke : draw_style_.fill)};
        pen.setWidthF(std::max(1.0, draw_style_.stroke_width * transform_.scale()));
        pen.setCapStyle(Qt::RoundCap);
        pen.setJoinStyle(Qt::RoundJoin);
        painter.setPen(pen);
        painter.drawPath(preview);
    }
}

void GlyphCanvas::resizeEvent(QResizeEvent* event)
{
    transform_.set_viewport_size(event->size().width(), event->size().height());
    QWidget::resizeEvent(event);
}

void GlyphCanvas::mousePressEvent(QMouseEvent* event)
{
    setFocus(Qt::MouseFocusReason);
    last_widget_point_ = event_position(event);
    if (event->button() == Qt::MiddleButton ||
        (event->button() == Qt::LeftButton && (tool_ == GlyphCanvasTool::pan || space_down_))) {
        panning_ = true;
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    if (event->button() != Qt::LeftButton || !inside_em_square(last_widget_point_)) {
        QWidget::mousePressEvent(event);
        return;
    }
    if (tool_ == GlyphCanvasTool::pen && active_variant_) {
        drawing_ = true;
        gesture_points_.clear();
        gesture_points_.push_back(transform_.widget_to_model(last_widget_point_));
        event->accept();
        update();
        return;
    }
    if (tool_ == GlyphCanvasTool::select && active_variant_) {
        if (const auto nearest = nearest_node(last_widget_point_)) {
            dragging_node_ = nearest->first;
            edit_before_ = active_variant_;
            dragging_ = true;
            event->accept();
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

void GlyphCanvas::mouseMoveEvent(QMouseEvent* event)
{
    const auto position = event_position(event);
    if (panning_) {
        transform_.pan_by(geometry::Point{position.x - last_widget_point_.x,
                                          position.y - last_widget_point_.y});
        last_widget_point_ = position;
        update();
        event->accept();
        return;
    }
    if (drawing_) {
        if (inside_em_square(position)) {
            const auto model = transform_.widget_to_model(position);
            if (squared_distance(transform_.model_to_widget(gesture_points_.back()), position) >=
                kGestureSampleSpacing * kGestureSampleSpacing) {
                gesture_points_.push_back(model);
            }
        }
        last_widget_point_ = position;
        update();
        event->accept();
        return;
    }
    if (dragging_ && dragging_node_ && active_variant_) {
        write_node(*dragging_node_, transform_.widget_to_model(position));
        last_widget_point_ = position;
        update();
        event->accept();
        return;
    }
    last_widget_point_ = position;
    QWidget::mouseMoveEvent(event);
}

void GlyphCanvas::mouseReleaseEvent(QMouseEvent* event)
{
    if (panning_ && (event->button() == Qt::MiddleButton || event->button() == Qt::LeftButton)) {
        panning_ = false;
        set_tool(tool_);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && drawing_) {
        drawing_ = false;
        if (inside_em_square(event_position(event))) {
            const auto model = transform_.widget_to_model(event_position(event));
            if (gesture_points_.empty() ||
                squared_distance(transform_.model_to_widget(gesture_points_.back()), event_position(event)) >=
                    kGestureSampleSpacing * kGestureSampleSpacing) {
                gesture_points_.push_back(model);
            }
        }
        commit_pen_gesture();
        gesture_points_.clear();
        update();
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton && dragging_ && dragging_node_ && edit_before_) {
        dragging_ = false;
        const auto before = *edit_before_;
        const auto after = *active_variant_;
        const auto before_point = [&]() {
            const auto saved = active_variant_;
            active_variant_ = before;
            const auto result = read_node(*dragging_node_);
            active_variant_ = saved;
            return result;
        }();
        const auto after_point = read_node(*dragging_node_);
        if (squared_distance(before_point, after_point) > 1e-12) {
            emit variantEdited(glyph_key_, before, after);
        } else {
            active_variant_ = before;
        }
        dragging_node_.reset();
        edit_before_.reset();
        update();
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void GlyphCanvas::wheelEvent(QWheelEvent* event)
{
    const double steps = static_cast<double>(event->angleDelta().y()) / 120.0;
    if (steps == 0.0) return;
    const double factor = std::pow(1.2, steps);
    transform_.zoom_at(event_position(event), factor);
    update();
    event->accept();
}

void GlyphCanvas::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        space_down_ = true;
        setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }
    QWidget::keyPressEvent(event);
}

void GlyphCanvas::keyReleaseEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        space_down_ = false;
        set_tool(tool_);
        event->accept();
        return;
    }
    QWidget::keyReleaseEvent(event);
}

bool GlyphCanvas::inside_em_square(const geometry::Point widget_point) const noexcept
{
    const auto origin = transform_.square_origin();
    const double extent = transform_.square_extent();
    return widget_point.x >= origin.x && widget_point.y >= origin.y &&
           widget_point.x <= origin.x + extent && widget_point.y <= origin.y + extent;
}

std::optional<std::pair<GlyphCanvas::NodeReference, geometry::Point>>
GlyphCanvas::nearest_node(const geometry::Point widget_point) const noexcept
{
    if (!active_variant_) return std::nullopt;
    std::optional<std::pair<NodeReference, geometry::Point>> nearest;
    double best_distance = kNodeHitRadius * kNodeHitRadius;
    for (std::size_t path_index = 0; path_index < active_variant_->paths.size(); ++path_index) {
        const auto& commands = active_variant_->paths[path_index].path.commands;
        for (std::size_t command_index = 0; command_index < commands.size(); ++command_index) {
            const auto add = [&](const unsigned point_index, const geometry::Point model) {
                const auto widget = transform_.model_to_widget(model);
                const double distance = squared_distance(widget, widget_point);
                if (distance <= best_distance) {
                    best_distance = distance;
                    nearest = std::pair{NodeReference{path_index, command_index, point_index}, model};
                }
            };
            std::visit([&](const auto& command) {
                using Command = std::decay_t<decltype(command)>;
                if constexpr (std::is_same_v<Command, geometry::MoveTo> ||
                              std::is_same_v<Command, geometry::LineTo>) {
                    add(0U, command.point);
                } else if constexpr (std::is_same_v<Command, geometry::QuadraticTo>) {
                    add(0U, command.control);
                    add(1U, command.point);
                } else if constexpr (std::is_same_v<Command, geometry::CubicTo>) {
                    add(0U, command.control1);
                    add(1U, command.control2);
                    add(2U, command.point);
                }
            }, commands[command_index]);
        }
    }
    return nearest;
}

geometry::Point GlyphCanvas::read_node(const NodeReference& reference) const noexcept
{
    if (!active_variant_ || reference.path_index >= active_variant_->paths.size()) return {};
    const auto& commands = active_variant_->paths[reference.path_index].path.commands;
    if (reference.command_index >= commands.size()) return {};
    return std::visit([&](const auto& command) -> geometry::Point {
        using Command = std::decay_t<decltype(command)>;
        if constexpr (std::is_same_v<Command, geometry::MoveTo> ||
                      std::is_same_v<Command, geometry::LineTo>) {
            return command.point;
        } else if constexpr (std::is_same_v<Command, geometry::QuadraticTo>) {
            return reference.point_index == 0U ? command.control : command.point;
        } else if constexpr (std::is_same_v<Command, geometry::CubicTo>) {
            if (reference.point_index == 0U) return command.control1;
            if (reference.point_index == 1U) return command.control2;
            return command.point;
        }
        return {};
    }, commands[reference.command_index]);
}

void GlyphCanvas::write_node(const NodeReference& reference, const geometry::Point point) noexcept
{
    if (!active_variant_ || reference.path_index >= active_variant_->paths.size()) return;
    auto& commands = active_variant_->paths[reference.path_index].path.commands;
    if (reference.command_index >= commands.size()) return;
    std::visit([&](auto& command) {
        using Command = std::decay_t<decltype(command)>;
        if constexpr (std::is_same_v<Command, geometry::MoveTo> ||
                      std::is_same_v<Command, geometry::LineTo>) {
            command.point = point;
        } else if constexpr (std::is_same_v<Command, geometry::QuadraticTo>) {
            if (reference.point_index == 0U) command.control = point;
            else command.point = point;
        } else if constexpr (std::is_same_v<Command, geometry::CubicTo>) {
            if (reference.point_index == 0U) command.control1 = point;
            else if (reference.point_index == 1U) command.control2 = point;
            else command.point = point;
        }
    }, commands[reference.command_index]);
}

void GlyphCanvas::paint_variant(QPainter& painter) const
{
    if (!active_variant_) return;
    for (const auto& styled : active_variant_->paths) {
        auto path = painter_path(styled.path, transform_);
        path.setFillRule(styled.paint.fill_rule == geometry::FillRule::evenodd
                             ? Qt::OddEvenFill : Qt::WindingFill);
        if (styled.paint.fill) painter.fillPath(path, qcolor(*styled.paint.fill));
        if (styled.paint.stroke) {
            QPen pen{qcolor(styled.paint.stroke->color)};
            pen.setWidthF(std::max(0.5, styled.paint.stroke->width * transform_.scale()));
            pen.setCapStyle(cap_style(styled.paint.stroke->line_cap));
            pen.setJoinStyle(join_style(styled.paint.stroke->line_join));
            pen.setMiterLimit(styled.paint.stroke->miter_limit);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(path);
        }
    }
    if (tool_ != GlyphCanvasTool::select) return;
    painter.setPen(QPen{QColor{35, 115, 225}, 1.0});
    painter.setBrush(QColor{255, 255, 255, 220});
    for (const auto& styled : active_variant_->paths) {
        for (const auto& command : styled.path.commands) {
            const auto draw = [&](const geometry::Point point) {
                const auto mapped = transform_.model_to_widget(point);
                painter.drawEllipse(qpoint(mapped), kNodeRadius, kNodeRadius);
            };
            std::visit([&](const auto& value) {
                using Command = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<Command, geometry::MoveTo> ||
                              std::is_same_v<Command, geometry::LineTo>) {
                    draw(value.point);
                } else if constexpr (std::is_same_v<Command, geometry::QuadraticTo>) {
                    draw(value.control);
                    draw(value.point);
                } else if constexpr (std::is_same_v<Command, geometry::CubicTo>) {
                    draw(value.control1);
                    draw(value.control2);
                    draw(value.point);
                }
            }, command);
        }
    }
}

void GlyphCanvas::paint_guides(QPainter& painter) const
{
    const auto origin = transform_.square_origin();
    const double extent = transform_.square_extent();
    const QRectF square{origin.x, origin.y, extent, extent};
    painter.fillRect(square, QColor{255, 255, 255});
    painter.setPen(QPen{QColor{180, 180, 180}, 1.0});
    painter.drawRect(square);
    if (metrics_.units_per_em == 0U) return;

    struct Guide { double value; QColor color; QString label; Qt::PenStyle style; };
    const double active_baseline = active_variant_ ? active_variant_->baseline : metrics_.baseline;
    const std::array guides{
        Guide{metrics_.ascender, QColor{100, 145, 205}, tr("Ascender"), Qt::DashLine},
        Guide{metrics_.x_height, QColor{125, 170, 125}, tr("X-height"), Qt::DashLine},
        Guide{active_baseline, QColor{190, 85, 85}, tr("Baseline"), Qt::SolidLine},
        Guide{metrics_.baseline + metrics_.descender, QColor{150, 125, 185}, tr("Descender"), Qt::DashLine},
    };
    const auto draw_guide = [&](const Guide& guide) {
        if (!std::isfinite(guide.value) || guide.value < 0.0 || guide.value > metrics_.units_per_em) return;
        const auto left = transform_.model_to_widget(geometry::Point{0.0, guide.value});
        const auto right = transform_.model_to_widget(
            geometry::Point{static_cast<double>(metrics_.units_per_em), guide.value});
        QPen pen{guide.color, 1.0, guide.style};
        painter.setPen(pen);
        painter.drawLine(qpoint(left), qpoint(right));
        painter.drawText(QPointF{left.x + 4.0, left.y - 3.0}, guide.label);
    };
    for (const auto& guide : guides) {
        draw_guide(guide);
    }
    if (active_variant_ && std::isfinite(metrics_.baseline) &&
        std::abs(active_baseline - metrics_.baseline) > 1e-9) {
        draw_guide(Guide{metrics_.baseline, QColor{125, 125, 125}, tr("Profile baseline"),
                         Qt::DashLine});
    }
    if (active_variant_ && std::isfinite(active_variant_->advance) &&
        active_variant_->advance >= 0.0 && active_variant_->advance <= metrics_.units_per_em * 2.0) {
        const auto top = transform_.model_to_widget(geometry::Point{active_variant_->advance, 0.0});
        const auto bottom = transform_.model_to_widget(
            geometry::Point{active_variant_->advance, static_cast<double>(metrics_.units_per_em)});
        painter.setPen(QPen{QColor{220, 150, 45}, 1.0, Qt::DashDotLine});
        painter.drawLine(qpoint(top), qpoint(bottom));
        painter.drawText(QPointF{top.x + 3.0, top.y + 14.0}, tr("Advance"));
    }
}

void GlyphCanvas::paint_ink_bounds(QPainter& painter) const
{
    if (!active_variant_ || active_variant_->paths.empty()) return;
    geometry::Bounds ink_bounds{};
    bool has_ink_bounds = false;
    for (const auto& path : active_variant_->paths) {
        const auto bounds = geometry::styled_path_bounds(path);
        if (!bounds || bounds->empty) continue;
        if (!has_ink_bounds) {
            ink_bounds = *bounds;
            has_ink_bounds = true;
            continue;
        }
        ink_bounds.min_x = std::min(ink_bounds.min_x, bounds->min_x);
        ink_bounds.min_y = std::min(ink_bounds.min_y, bounds->min_y);
        ink_bounds.max_x = std::max(ink_bounds.max_x, bounds->max_x);
        ink_bounds.max_y = std::max(ink_bounds.max_y, bounds->max_y);
    }
    if (!has_ink_bounds) return;

    const auto top_left = transform_.model_to_widget(
        geometry::Point{ink_bounds.min_x, ink_bounds.min_y});
    const auto bottom_right = transform_.model_to_widget(
        geometry::Point{ink_bounds.max_x, ink_bounds.max_y});
    const QRectF rectangle{top_left.x, top_left.y,
                           bottom_right.x - top_left.x, bottom_right.y - top_left.y};
    painter.save();
    painter.setPen(QPen{QColor{35, 155, 185}, 1.0, Qt::DashLine});
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(rectangle);
    painter.drawText(QPointF{rectangle.left() + 3.0, rectangle.top() - 3.0}, tr("Ink bounds"));
    painter.restore();
}

void GlyphCanvas::commit_pen_gesture()
{
    if (!active_variant_ || gesture_points_.size() < 2U) return;
    if (draw_style_.kind == profile::GlyphKind::outline && gesture_points_.size() < 3U) {
        emit validationMessage(tr("An outline needs at least three points."), true);
        return;
    }
    profile::GlyphVariant after = *active_variant_;
    geometry::StyledPath styled;
    styled.path.commands.reserve(gesture_points_.size() +
                                 (draw_style_.kind == profile::GlyphKind::outline ? 1U : 0U));
    styled.path.commands.emplace_back(geometry::MoveTo{gesture_points_.front()});
    for (std::size_t index = 1; index < gesture_points_.size(); ++index) {
        styled.path.commands.emplace_back(geometry::LineTo{gesture_points_[index]});
    }
    if (draw_style_.kind == profile::GlyphKind::outline) {
        styled.path.commands.emplace_back(geometry::ClosePath{});
        styled.paint.fill = draw_style_.fill;
        styled.paint.fill_rule = draw_style_.fill_rule;
    } else {
        styled.paint.stroke = geometry::StrokeStyle{draw_style_.stroke,
            draw_style_.stroke_width, draw_style_.line_cap,
            draw_style_.line_join, draw_style_.miter_limit};
    }
    after.kind = draw_style_.kind;
    after.paths.push_back(std::move(styled));
    const auto before = *active_variant_;
    active_variant_ = after;
    emit variantEdited(glyph_key_, before, after);
}

} // namespace hw::ui
