#include "hw/application/scene_edit_session.hpp"

#include "hw/application/scene_codec.hpp"
#include "hw/geometry/geometry.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>

namespace hw::application {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

struct ItemLocation {
    std::size_t page_index{};
    std::size_t item_index{};
};

[[nodiscard]] std::optional<ItemLocation> locate_item(
    const engine::Scene& scene, const std::uint64_t placement_id)
{
    for (std::size_t page_index = 0; page_index < scene.pages.size(); ++page_index) {
        const auto& items = scene.pages[page_index].items;
        const auto found = std::ranges::find(items, placement_id, &engine::SceneItem::placement_id);
        if (found != items.end()) {
            return ItemLocation{page_index, static_cast<std::size_t>(found - items.begin())};
        }
    }
    return std::nullopt;
}

void include_bounds(geometry::Bounds& total, const geometry::Bounds& bounds)
{
    if (bounds.empty) return;
    if (total.empty) {
        total = bounds;
        return;
    }
    total.min_x = std::min(total.min_x, bounds.min_x);
    total.min_y = std::min(total.min_y, bounds.min_y);
    total.max_x = std::max(total.max_x, bounds.max_x);
    total.max_y = std::max(total.max_y, bounds.max_y);
}

[[nodiscard]] Result<geometry::Bounds> calculate_item_bounds(const engine::SceneItem& item)
{
    geometry::Bounds result;
    for (const auto& path : item.paths_mm) {
        const auto bounds = geometry::styled_path_bounds(path);
        if (!bounds) return std::unexpected{bounds.error()};
        include_bounds(result, *bounds);
    }
    return result;
}

[[nodiscard]] geometry::Bounds calculate_page_bounds(const engine::Page& page)
{
    geometry::Bounds result;
    for (const auto& item : page.items) {
        include_bounds(result, item.bounds_mm);
    }
    return result;
}

[[nodiscard]] Result<void> validate_scene(const engine::Scene& scene)
{
    auto immutable_scene = std::make_shared<const engine::Scene>(scene);
    const auto encoded = serialize_scene_json(engine::GenerationResult{std::move(immutable_scene), {}, true});
    if (!encoded) return std::unexpected{encoded.error()};
    return {};
}

[[nodiscard]] bool inside_page(const geometry::Bounds& bounds, const engine::Page& page) noexcept
{
    return bounds.empty || (bounds.min_x >= 0.0 && bounds.min_y >= 0.0 &&
        bounds.max_x <= page.width_mm && bounds.max_y <= page.height_mm);
}

[[nodiscard]] bool same_item_identity(const engine::SceneItem& target,
                                      const engine::SceneItem& snapshot) noexcept
{
    return target.placement_id == snapshot.placement_id && target.kind == snapshot.kind &&
        target.glyph_key == snapshot.glyph_key && target.variant_id == snapshot.variant_id &&
        target.placeholder_label == snapshot.placeholder_label &&
        target.source_range == snapshot.source_range && target.ligature_id == snapshot.ligature_id;
}

} // namespace

SceneEditSession::SceneEditSession(engine::Scene scene)
    : draft_(std::move(scene))
{
}

Result<SceneEditSession> SceneEditSession::begin(std::shared_ptr<const engine::Scene> scene)
{
    if (!scene) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scene edit session requires a scene")};
    }
    if (const auto valid = validate_scene(*scene); !valid) {
        return std::unexpected{valid.error()};
    }
    return SceneEditSession{*scene};
}

const engine::Scene& SceneEditSession::scene() const noexcept
{
    return draft_;
}

Result<void> SceneEditSession::translate_item(const std::uint64_t placement_id,
                                              const geometry::Point delta_mm)
{
    if (placement_id == 0U) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "placement ID must be nonzero")};
    }
    if (!std::isfinite(delta_mm.x) || !std::isfinite(delta_mm.y)) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scene translation delta must be finite")};
    }
    const auto location = locate_item(draft_, placement_id);
    if (!location) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scene item placement ID was not found")};
    }

    engine::Scene candidate = draft_;
    auto& page = candidate.pages[location->page_index];
    auto& item = page.items[location->item_index];
    const geometry::AffineTransform transform{1.0, 0.0, 0.0, 1.0, delta_mm.x, delta_mm.y};
    for (auto& path : item.paths_mm) {
        auto moved = geometry::transform_styled_path(path, transform);
        if (!moved) return std::unexpected{moved.error()};
        path = std::move(*moved);
    }

    item.baseline_mm.x += delta_mm.x;
    item.baseline_mm.y += delta_mm.y;
    constexpr double max_coordinate_abs = 1'000'000.0;
    if (!std::isfinite(item.baseline_mm.x) || !std::isfinite(item.baseline_mm.y) ||
        std::abs(item.baseline_mm.x) > max_coordinate_abs ||
        std::abs(item.baseline_mm.y) > max_coordinate_abs) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "translated item baseline exceeds the scene coordinate limit")};
    }

    const auto item_bounds = calculate_item_bounds(item);
    if (!item_bounds) return std::unexpected{item_bounds.error()};
    item.bounds_mm = *item_bounds;
    if (!inside_page(item.bounds_mm, page)) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "translated item ink would leave the physical page")};
    }
    page.ink_bounds_mm = calculate_page_bounds(page);
    if (const auto valid = validate_scene(candidate); !valid) {
        return std::unexpected{valid.error()};
    }
    draft_ = std::move(candidate);
    return {};
}

Result<void> SceneEditSession::restore_item(const std::uint64_t placement_id,
                                             const engine::SceneItem& snapshot)
{
    if (placement_id == 0U || snapshot.placement_id != placement_id) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "restore snapshot must match a nonzero placement ID")};
    }
    const auto location = locate_item(draft_, placement_id);
    if (!location) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scene item placement ID was not found")};
    }
    const auto& target = draft_.pages[location->page_index].items[location->item_index];
    if (!same_item_identity(target, snapshot)) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "restore snapshot identity or source mapping does not match")};
    }

    const auto calculated_bounds = calculate_item_bounds(snapshot);
    if (!calculated_bounds) return std::unexpected{calculated_bounds.error()};
    if (*calculated_bounds != snapshot.bounds_mm) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "restore snapshot bounds do not match its path geometry")};
    }

    engine::Scene candidate = draft_;
    auto& page = candidate.pages[location->page_index];
    page.items[location->item_index] = snapshot;
    if (!inside_page(snapshot.bounds_mm, page)) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "restore snapshot ink lies outside the physical page")};
    }
    page.ink_bounds_mm = calculate_page_bounds(page);
    if (const auto valid = validate_scene(candidate); !valid) {
        return std::unexpected{valid.error()};
    }
    draft_ = std::move(candidate);
    return {};
}

} // namespace hw::application
