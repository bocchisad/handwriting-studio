#include "hw/ui/scene_view.hpp"

#include <QGraphicsItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QBrush>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QResizeEvent>
#include <QUndoCommand>
#include <QUndoStack>
#include <QWheelEvent>

#include "hw/application/scene_edit_session.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <ranges>
#include <utility>

namespace hw::ui {
namespace {

class PageGraphicsItem final : public QGraphicsItem {
public:
    PageGraphicsItem(std::shared_ptr<const engine::Scene> scene,
                     const std::size_t page_index,
                     render::RenderOptions options)
        : scene_{std::move(scene)}, page_index_{page_index}, options_{std::move(options)}
    {
        const auto& page = scene_->pages[page_index_];
        bounds_ = QRectF{0.0, 0.0, page.width_mm, page.height_mm};
        setCacheMode(QGraphicsItem::DeviceCoordinateCache);
    }

    [[nodiscard]] QRectF boundingRect() const override
    {
        return bounds_;
    }

    void paint(QPainter* painter, const QStyleOptionGraphicsItem*, QWidget*) override
    {
        const auto result = render::paint_page(*painter, *scene_, page_index_, options_);
        if (!result) {
            painter->save();
            painter->setPen(QColor{180, 32, 32});
            painter->drawText(bounds_, Qt::AlignCenter | Qt::TextWordWrap,
                              QStringLiteral("Preview error: %1")
                                  .arg(QString::fromStdString(result.error().message)));
            painter->restore();
        }
    }

private:
    std::shared_ptr<const engine::Scene> scene_;
    std::size_t page_index_{};
    render::RenderOptions options_;
    QRectF bounds_;
};

class PlacementMoveCommand final : public QUndoCommand {
public:
    using ApplySnapshot = std::function<void(std::uint64_t, const engine::SceneItem&)>;

    PlacementMoveCommand(const std::uint64_t placement_id,
                         engine::SceneItem before,
                         engine::SceneItem after,
                         ApplySnapshot apply)
        : placement_id_{placement_id}, before_{std::move(before)}, after_{std::move(after)},
          apply_{std::move(apply)}
    {
        setText(QObject::tr("Move placement"));
    }

    void undo() override { apply_(placement_id_, before_); }
    void redo() override { apply_(placement_id_, after_); }

private:
    std::uint64_t placement_id_{};
    engine::SceneItem before_;
    engine::SceneItem after_;
    ApplySnapshot apply_;
};

} // namespace

SceneView::SceneView(QWidget* parent)
    : QGraphicsView{parent}
{
    setObjectName(QStringLiteral("scenePreview"));
    setAccessibleName(tr("Document preview"));
    setBackgroundBrush(QColor{225, 228, 232});
    setRenderHint(QPainter::Antialiasing, true);
    setDragMode(QGraphicsView::ScrollHandDrag);
    setTransformationAnchor(QGraphicsView::AnchorUnderMouse);
    setResizeAnchor(QGraphicsView::AnchorViewCenter);
    setViewportUpdateMode(QGraphicsView::BoundingRectViewportUpdate);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setScene(new QGraphicsScene{this});
    placement_undo_stack_ = new QUndoStack{this};
    QObject::connect(placement_undo_stack_, &QUndoStack::canUndoChanged, this,
                     [this](bool) { notify_undo_state_changed(); });
    QObject::connect(placement_undo_stack_, &QUndoStack::canRedoChanged, this,
                     [this](bool) { notify_undo_state_changed(); });
}

void SceneView::display_scene(std::shared_ptr<const engine::Scene> scene,
                              const std::size_t page_index,
                              render::RenderOptions options)
{
    scene_snapshot_ = std::move(scene);
    current_page_ = page_index;
    render_options_ = std::move(options);
    placement_undo_stack_->clear();
    selected_placement_id_.reset();
    placement_adjust_mode_ = false;
    placement_drag_active_ = false;
    setDragMode(QGraphicsView::ScrollHandDrag);
    if (selection_changed_callback_) selection_changed_callback_(std::nullopt);
    zoom_factor_ = 1.0;
    rebuild_page_item();
    fit_page();
    notify_undo_state_changed();
}

void SceneView::display_page(const std::size_t page_index)
{
    if (!scene_snapshot_ || page_index >= scene_snapshot_->pages.size()) {
        return;
    }
    current_page_ = page_index;
    if (selected_placement_id_ && std::ranges::none_of(
            scene_snapshot_->pages[current_page_].items,
            [&](const engine::SceneItem& item) { return item.placement_id == *selected_placement_id_; })) {
        selected_placement_id_.reset();
        if (selection_changed_callback_) selection_changed_callback_(std::nullopt);
    }
    rebuild_page_item();
    fit_page();
}

void SceneView::set_render_options(render::RenderOptions options)
{
    render_options_ = std::move(options);
    rebuild_page_item();
}

void SceneView::set_placement_adjust_mode(const bool enabled)
{
    placement_adjust_mode_ = enabled;
    placement_drag_active_ = false;
    setDragMode(enabled ? QGraphicsView::NoDrag : QGraphicsView::ScrollHandDrag);
    viewport()->setCursor(enabled ? Qt::CrossCursor : Qt::ArrowCursor);
}

void SceneView::set_scene_edited_callback(
    std::function<void(std::shared_ptr<const engine::Scene>)> callback)
{
    scene_edited_callback_ = std::move(callback);
}

void SceneView::set_selection_changed_callback(
    std::function<void(std::optional<std::uint64_t>)> callback)
{
    selection_changed_callback_ = std::move(callback);
    if (selection_changed_callback_) selection_changed_callback_(selected_placement_id_);
}

void SceneView::set_undo_state_changed_callback(std::function<void(bool, bool)> callback)
{
    undo_state_changed_callback_ = std::move(callback);
    notify_undo_state_changed();
}

void SceneView::undo_placement()
{
    if (placement_undo_stack_->canUndo()) placement_undo_stack_->undo();
}

void SceneView::redo_placement()
{
    if (placement_undo_stack_->canRedo()) placement_undo_stack_->redo();
}

void SceneView::fit_page()
{
    if (scene_snapshot_ && current_page_ < scene_snapshot_->pages.size()) {
        fitInView(scene()->sceneRect(), Qt::KeepAspectRatio);
        fit_scale_ = std::max(transform().m11(), 0.0001);
        zoom_factor_ = 1.0;
    }
}

void SceneView::zoom_by(const double factor)
{
    if (!std::isfinite(factor) || factor <= 0.0 || !scene_snapshot_) {
        return;
    }
    zoom_factor_ = std::clamp(zoom_factor_ * factor, 0.2, 8.0);
    QTransform view_transform;
    view_transform.scale(fit_scale_ * zoom_factor_, fit_scale_ * zoom_factor_);
    setTransform(view_transform);
}

std::size_t SceneView::current_page() const noexcept
{
    return current_page_;
}

std::size_t SceneView::page_count() const noexcept
{
    return scene_snapshot_ ? scene_snapshot_->pages.size() : 0U;
}

double SceneView::zoom_factor() const noexcept
{
    return zoom_factor_;
}

bool SceneView::placement_adjust_mode() const noexcept
{
    return placement_adjust_mode_;
}

bool SceneView::can_undo_placement() const noexcept
{
    return placement_undo_stack_->canUndo();
}

bool SceneView::can_redo_placement() const noexcept
{
    return placement_undo_stack_->canRedo();
}

std::optional<std::uint64_t> SceneView::selected_placement_id() const noexcept
{
    return selected_placement_id_;
}

const std::shared_ptr<const engine::Scene>& SceneView::scene_snapshot() const noexcept
{
    return scene_snapshot_;
}

void SceneView::resizeEvent(QResizeEvent* event)
{
    QGraphicsView::resizeEvent(event);
    if (scene_snapshot_ && std::abs(zoom_factor_ - 1.0) < 0.0001) {
        fit_page();
    }
}

void SceneView::wheelEvent(QWheelEvent* event)
{
    if ((event->modifiers() & Qt::ControlModifier) != 0) {
        zoom_by(event->angleDelta().y() > 0 ? 1.15 : 1.0 / 1.15);
        event->accept();
        return;
    }
    QGraphicsView::wheelEvent(event);
}

void SceneView::mousePressEvent(QMouseEvent* event)
{
    if (!placement_adjust_mode_ || event->button() != Qt::LeftButton || !scene_snapshot_ ||
        current_page_ >= scene_snapshot_->pages.size()) {
        QGraphicsView::mousePressEvent(event);
        return;
    }

    const QPointF scene_position = mapToScene(event->position().toPoint());
    select_item_at(scene_position);
    if (selected_placement_id_) {
        const auto& items = scene_snapshot_->pages[current_page_].items;
        const auto found = std::ranges::find(items, *selected_placement_id_, &engine::SceneItem::placement_id);
        if (found != items.end()) {
            drag_start_item_ = *found;
            drag_start_scene_position_ = scene_position;
            placement_drag_active_ = true;
            viewport()->setCursor(Qt::ClosedHandCursor);
        }
    }
    event->accept();
}

void SceneView::mouseMoveEvent(QMouseEvent* event)
{
    if (placement_adjust_mode_ && placement_drag_active_) {
        event->accept();
        return;
    }
    QGraphicsView::mouseMoveEvent(event);
}

void SceneView::mouseReleaseEvent(QMouseEvent* event)
{
    if (!placement_adjust_mode_ || event->button() != Qt::LeftButton || !placement_drag_active_) {
        QGraphicsView::mouseReleaseEvent(event);
        return;
    }

    placement_drag_active_ = false;
    viewport()->setCursor(Qt::CrossCursor);
    const QPointF finish = mapToScene(event->position().toPoint());
    const geometry::Point delta{finish.x() - drag_start_scene_position_.x(),
                                finish.y() - drag_start_scene_position_.y()};
    event->accept();
    if (!std::isfinite(delta.x) || !std::isfinite(delta.y) ||
        (std::abs(delta.x) < 1e-9 && std::abs(delta.y) < 1e-9) || !scene_snapshot_) {
        return;
    }

    const auto session = application::SceneEditSession::begin(scene_snapshot_);
    if (!session) return;
    auto candidate = *session;
    if (!candidate.translate_item(drag_start_item_.placement_id, delta)) return;
    const auto& moved_items = candidate.scene().pages[current_page_].items;
    const auto moved = std::ranges::find(moved_items, drag_start_item_.placement_id,
                                         &engine::SceneItem::placement_id);
    if (moved == moved_items.end()) return;
    const engine::SceneItem after = *moved;
    placement_undo_stack_->push(new PlacementMoveCommand{
        drag_start_item_.placement_id, drag_start_item_, after,
        [this](const std::uint64_t placement_id, const engine::SceneItem& snapshot) {
            apply_item_snapshot(placement_id, snapshot);
        }});
}

void SceneView::select_item_at(const QPointF& scene_position)
{
    std::optional<std::uint64_t> match;
    if (scene_snapshot_ && current_page_ < scene_snapshot_->pages.size()) {
        const auto& items = scene_snapshot_->pages[current_page_].items;
        for (auto iterator = items.rbegin(); iterator != items.rend(); ++iterator) {
            const auto& bounds = iterator->bounds_mm;
            if (!bounds.empty && scene_position.x() >= bounds.min_x && scene_position.x() <= bounds.max_x &&
                scene_position.y() >= bounds.min_y && scene_position.y() <= bounds.max_y) {
                match = iterator->placement_id;
                break;
            }
        }
    }
    if (match == selected_placement_id_) return;
    selected_placement_id_ = match;
    if (selection_changed_callback_) selection_changed_callback_(selected_placement_id_);
    rebuild_page_item();
}

void SceneView::apply_item_snapshot(const std::uint64_t placement_id,
                                    const engine::SceneItem& snapshot)
{
    if (!scene_snapshot_) return;
    auto session = application::SceneEditSession::begin(scene_snapshot_);
    if (!session) return;
    if (!session->restore_item(placement_id, snapshot)) return;
    auto edited = std::make_shared<engine::Scene>(session->scene());
    scene_snapshot_ = std::shared_ptr<const engine::Scene>{std::move(edited)};
    rebuild_page_item();
    if (scene_edited_callback_) scene_edited_callback_(scene_snapshot_);
}

void SceneView::notify_undo_state_changed()
{
    if (undo_state_changed_callback_) {
        undo_state_changed_callback_(placement_undo_stack_->canUndo(), placement_undo_stack_->canRedo());
    }
}

void SceneView::rebuild_page_item()
{
    auto* graphics_scene = scene();
    graphics_scene->clear();
    if (!scene_snapshot_ || current_page_ >= scene_snapshot_->pages.size()) {
        graphics_scene->setSceneRect(QRectF{});
        return;
    }
    auto* page_item = new PageGraphicsItem{scene_snapshot_, current_page_, render_options_};
    graphics_scene->addItem(page_item);
    if (selected_placement_id_) {
        const auto& items = scene_snapshot_->pages[current_page_].items;
        const auto found = std::ranges::find(items, *selected_placement_id_, &engine::SceneItem::placement_id);
        if (found != items.end() && !found->bounds_mm.empty) {
            const auto& bounds = found->bounds_mm;
            auto* selection = graphics_scene->addRect(
                QRectF{bounds.min_x, bounds.min_y, bounds.max_x - bounds.min_x, bounds.max_y - bounds.min_y},
                QPen{QColor{34, 112, 200}, 0.35, Qt::DashLine}, QBrush{Qt::NoBrush});
            selection->setZValue(1.0);
        }
    }
    graphics_scene->setSceneRect(page_item->boundingRect());
}

} // namespace hw::ui
