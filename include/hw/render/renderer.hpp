#pragma once

#include "hw/application/document_appearance.hpp"
#include "hw/domain/result.hpp"
#include "hw/engine/generator.hpp"
#include "hw/geometry/geometry.hpp"

#include <cstddef>
#include <functional>
#include <optional>
#include <stop_token>

#include <QString>

class QPainter;

namespace hw::render {

struct RenderOptions {
    application::DocumentAppearance appearance;
    std::optional<geometry::Color> ink_override;
    bool draw_disclosure{true};
};

using ExportProgressCallback = std::function<void(std::size_t completed_pages, std::size_t total_pages)>;

// Paints one validated page in millimeter coordinates. The caller owns painter
// scaling and clipping; preview and raster/vector exports all use this function.
[[nodiscard]] domain::Result<void> paint_page(
    QPainter& painter,
    const engine::Scene& scene,
    std::size_t page_index,
    const RenderOptions& options = {},
    std::stop_token stop_token = {});

// SVG is a single physical page; PNG is a single page at a bounded DPI.
[[nodiscard]] domain::Result<void> export_svg(
    const engine::GenerationResult& generated,
    std::size_t page_index,
    const QString& destination,
    const RenderOptions& options = {},
    std::stop_token stop_token = {});
[[nodiscard]] domain::Result<void> export_png(
    const engine::GenerationResult& generated,
    std::size_t page_index,
    const QString& destination,
    unsigned int dpi = 300U,
    const RenderOptions& options = {},
    std::stop_token stop_token = {});
// PDF contains every page in the scene, with exact physical page dimensions.
[[nodiscard]] domain::Result<void> export_pdf(
    const engine::GenerationResult& generated,
    const QString& destination,
    const RenderOptions& options = {},
    std::stop_token stop_token = {},
    ExportProgressCallback progress = {});

} // namespace hw::render
