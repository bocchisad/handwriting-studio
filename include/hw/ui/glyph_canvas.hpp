#pragma once

#include "hw/geometry/geometry.hpp"
#include "hw/profile/profile.hpp"

#include <QWidget>

#include <optional>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

class QKeyEvent;
class QMouseEvent;
class QPaintEvent;
class QPainter;
class QResizeEvent;
class QWheelEvent;

namespace hw::ui {

class GlyphCanvasTransform final {
public:
    GlyphCanvasTransform(double units_per_em, double viewport_width, double viewport_height) noexcept;

    void set_viewport_size(double width, double height) noexcept;
    void pan_by(geometry::Point widget_delta) noexcept;
    void zoom_at(geometry::Point widget_point, double factor) noexcept;
    void fit() noexcept;

    [[nodiscard]] geometry::Point model_to_widget(geometry::Point point) const noexcept;
    [[nodiscard]] geometry::Point widget_to_model(geometry::Point point) const noexcept;
    [[nodiscard]] geometry::Point square_origin() const noexcept;
    [[nodiscard]] double square_extent() const noexcept;
    [[nodiscard]] double scale() const noexcept;
    [[nodiscard]] double zoom() const noexcept;
    [[nodiscard]] double units_per_em() const noexcept;

private:
    double units_per_em_{};
    double viewport_width_{};
    double viewport_height_{};
    double zoom_{1.0};
    geometry::Point pan_{};
};

enum class GlyphCanvasTool {
    select,
    pen,
    pan,
};

struct GlyphDrawStyle {
    profile::GlyphKind kind{profile::GlyphKind::stroke};
    geometry::Color fill{32U, 32U, 32U, 255U};
    geometry::Color stroke{32U, 32U, 32U, 255U};
    geometry::FillRule fill_rule{geometry::FillRule::nonzero};
    geometry::StrokeLineCap line_cap{geometry::StrokeLineCap::round};
    geometry::StrokeLineJoin line_join{geometry::StrokeLineJoin::round};
    double miter_limit{4.0};
    double stroke_width{24.0};
};

class GlyphCanvas final : public QWidget {
    Q_OBJECT

public:
    explicit GlyphCanvas(QWidget* parent = nullptr);

    void set_glyph(profile::ProfileMetrics metrics, QString key,
                   std::optional<profile::GlyphVariant> variant);
    void set_draw_style(GlyphDrawStyle style);
    void set_tool(GlyphCanvasTool tool);
    void fit_to_contents();
    void zoom_by(double factor);
    [[nodiscard]] GlyphCanvasTransform transform() const noexcept;
    [[nodiscard]] const std::optional<profile::GlyphVariant>& active_variant() const noexcept;

signals:
    void variantEdited(QString glyph_key, hw::profile::GlyphVariant before,
                       hw::profile::GlyphVariant after);
    void validationMessage(QString message, bool error);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;

private:
    struct NodeReference {
        std::size_t path_index{};
        std::size_t command_index{};
        unsigned point_index{};
    };

    [[nodiscard]] bool inside_em_square(geometry::Point widget_point) const noexcept;
    [[nodiscard]] std::optional<std::pair<NodeReference, geometry::Point>> nearest_node(
        geometry::Point widget_point) const noexcept;
    [[nodiscard]] geometry::Point read_node(const NodeReference& reference) const noexcept;
    void write_node(const NodeReference& reference, geometry::Point point) noexcept;
    void paint_variant(QPainter& painter) const;
    void paint_guides(QPainter& painter) const;
    void paint_ink_bounds(QPainter& painter) const;
    void commit_pen_gesture();

    profile::ProfileMetrics metrics_{};
    QString glyph_key_;
    std::optional<profile::GlyphVariant> active_variant_;
    GlyphCanvasTransform transform_{1000.0, 1.0, 1.0};
    GlyphDrawStyle draw_style_{};
    GlyphCanvasTool tool_{GlyphCanvasTool::select};
    std::vector<geometry::Point> gesture_points_;
    std::optional<NodeReference> dragging_node_;
    std::optional<profile::GlyphVariant> edit_before_;
    geometry::Point last_widget_point_{};
    bool drawing_{};
    bool dragging_{};
    bool panning_{};
    bool space_down_{};
};

} // namespace hw::ui
