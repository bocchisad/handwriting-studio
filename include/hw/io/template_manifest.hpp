#pragma once

#include "hw/domain/result.hpp"
#include "hw/geometry/geometry.hpp"
#include "hw/profile/profile.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace hw::io {

struct TemplateRectMm {
    double x{};
    double y{};
    double width{};
    double height{};
    friend bool operator==(const TemplateRectMm&, const TemplateRectMm&) = default;
};

struct TemplateMarkerManifest {
    std::uint32_t id{};
    geometry::Point center_mm{};
    double size_mm{};
    friend bool operator==(const TemplateMarkerManifest&, const TemplateMarkerManifest&) = default;
};

struct TemplateCellManifest {
    std::string id;
    std::string glyph_key;
    TemplateRectMm cell_rect_mm;
    TemplateRectMm em_rect_mm;
    double baseline_units{};
    double advance_units{};
    friend bool operator==(const TemplateCellManifest&, const TemplateCellManifest&) = default;
};

struct TemplatePageManifest {
    std::uint32_t index{};
    double width_mm{};
    double height_mm{};
    geometry::Point qr_center_mm{};
    double qr_size_mm{};
    std::array<TemplateMarkerManifest, 4> markers{};
    std::vector<TemplateCellManifest> cells;
};

struct TemplateManifest {
    std::uint32_t schema_version{1};
    std::string template_id;
    std::string source_profile_id;
    std::string source_profile_hash;
    profile::ProfileMetrics source_metrics;
    std::vector<TemplatePageManifest> pages;
};

struct TemplateManifestLimits {
    std::size_t max_file_bytes{2U * 1024U * 1024U};
    std::size_t max_pages{512U};
    std::size_t max_cells{512U};
    std::size_t max_json_depth{16U};
};

[[nodiscard]] domain::Result<void> validate_template_manifest(
    const TemplateManifest& manifest, const TemplateManifestLimits& limits = {});

[[nodiscard]] domain::Result<TemplateManifest> load_template_manifest(
    const std::filesystem::path& path, const TemplateManifestLimits& limits = {});

[[nodiscard]] domain::Result<void> save_template_manifest_atomically(
    const TemplateManifest& manifest, const std::filesystem::path& path,
    const TemplateManifestLimits& limits = {});

} // namespace hw::io
