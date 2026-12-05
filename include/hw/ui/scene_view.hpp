#pragma once

#include "hw/engine/generator.hpp"
#include "hw/render/renderer.hpp"

#include <QGraphicsView>
#include <QPointF>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

class QMouseEvent;
class QUndoStack;

namespace hw::ui {

class SceneView final : public QGraphicsView {
public:
    explicit SceneView(QWidget* parent = nullptr);

    void display_scene(std::shared_ptr<const engine::Scene> scene,
                       std::size_t page_index,
                       render::RenderOptions options);
    void display_page(std::size_t page_index);
    void set_render_options(render::RenderOptions options);
    void set_placement_adjust_mode(bool enabled);
    void set_scene_edited_callback(std::function<void(std::shared_ptr<const engine::Scene>)> callback);
    void set_selection_changed_callback(std::function<void(std::optional<std::uint64_t>)> callback);
    void set_undo_state_changed_callback(std::function<void(bool, bool)> callback);
    void undo_placement();
    void redo_placement();
    void fit_page();
    void zoom_by(double factor);

    [[nodiscard]] std::size_t current_page() const noexcept;
    [[nodiscard]] std::size_t page_count() const noexcept;
    [[nodiscard]] double zoom_factor() const noexcept;
    [[nodiscard]] bool placement_adjust_mode() const noexcept;
    [[nodiscard]] bool can_undo_placement() const noexcept;
    [[nodiscard]] bool can_redo_placement() const noexcept;
    [[nodiscard]] std::optional<std::uint64_t> selected_placement_id() const noexcept;
    [[nodiscard]] const std::shared_ptr<const engine::Scene>& scene_snapshot() const noexcept;

protected:
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void rebuild_page_item();
    void select_item_at(const QPointF& scene_position);
    void apply_item_snapshot(std::uint64_t placement_id, const engine::SceneItem& snapshot);
    void notify_undo_state_changed();

    std::shared_ptr<const engine::Scene> scene_snapshot_;
    render::RenderOptions render_options_;
    QUndoStack* placement_undo_stack_{};
    std::function<void(std::shared_ptr<const engine::Scene>)> scene_edited_callback_;
    std::function<void(std::optional<std::uint64_t>)> selection_changed_callback_;
    std::function<void(bool, bool)> undo_state_changed_callback_;
    std::optional<std::uint64_t> selected_placement_id_;
    QPointF drag_start_scene_position_;
    engine::SceneItem drag_start_item_;
    bool placement_adjust_mode_{};
    bool placement_drag_active_{};
    std::size_t current_page_{};
    double zoom_factor_{1.0};
    double fit_scale_{1.0};
};

} // namespace hw::ui
