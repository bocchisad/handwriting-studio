#pragma once

#include "hw/domain/result.hpp"
#include "hw/io/template_manifest.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace hw::import {

struct ScanImage {
    std::string source_name;
    std::vector<std::uint8_t> encoded_bytes;
};

struct ScanImportLimits {
    std::size_t max_encoded_bytes{32U * 1024U * 1024U};
    std::size_t max_batch_encoded_bytes{64U * 1024U * 1024U};
    std::uint64_t max_decoded_pixels{50'000'000U};
    std::uint64_t max_batch_raster_pixels{150'000'000U};
    std::uint32_t rectified_dpi{300U};
};

struct PixelRect {
    std::uint32_t x{};
    std::uint32_t y{};
    std::uint32_t width{};
    std::uint32_t height{};
    friend bool operator==(const PixelRect&, const PixelRect&) = default;
};

struct RasterImage {
    std::uint32_t width{};
    std::uint32_t height{};
    // One byte per pixel, row-major, with 0=black and 255=white.
    std::vector<std::uint8_t> grayscale;

    [[nodiscard]] bool valid() const noexcept;
    [[nodiscard]] std::uint8_t pixel(std::uint32_t x, std::uint32_t y) const noexcept;
};

struct RegisteredCell {
    std::string cell_id;
    std::string glyph_key;
    PixelRect crop;
};

struct RegisteredPage {
    std::uint32_t page_index{};
    RasterImage raster;
    std::vector<RegisteredCell> cells;
};

struct RegisteredScanBatch {
    std::vector<RegisteredPage> pages;
    std::vector<std::uint32_t> missing_page_indexes;
};

struct VectorizationOptions {
    // Pixels at or below this value are treated as ink; lighter guide marks are ignored.
    std::uint8_t threshold{150U};
    std::uint32_t minimum_component_area_pixels{4U};
    double simplification_tolerance_pixels{0.75};
    std::optional<double> baseline_units;
    std::optional<double> advance_units;
};

enum class CellCandidateStatus {
    blank,
    ready,
};

struct CellCandidate {
    CellCandidateStatus status{CellCandidateStatus::blank};
    profile::GlyphKind kind{profile::GlyphKind::stroke};
    std::uint64_t ink_pixel_count{};
    std::optional<profile::GlyphVariant> variant;
};

[[nodiscard]] domain::Result<RegisteredScanBatch> register_scan_pages(
    const io::TemplateManifest& manifest, std::span<const ScanImage> images,
    const ScanImportLimits& limits = {}, std::stop_token stop_token = {});

[[nodiscard]] domain::Result<CellCandidate> vectorize_cell(
    const RasterImage& raster, PixelRect crop, profile::GlyphKind kind,
    const VectorizationOptions& options, const profile::ProfileMetrics& target_metrics);

} // namespace hw::import
