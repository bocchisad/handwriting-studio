#include "hw/import/template_generator.hpp"

#include "hw/unicode/text.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace hw::import {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

constexpr std::size_t kMaxTemplateCells = 512U;
constexpr std::size_t kMaxTemplatePages = 512U;
constexpr double kMarkerClearanceMm = 4.0;
constexpr double kHeaderClearanceMm = 8.0;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] bool finite_positive(const double value) noexcept
{
    return std::isfinite(value) && value > 0.0;
}

struct PageDimensions {
    double width{};
    double height{};
};

[[nodiscard]] Result<PageDimensions> page_dimensions(const TemplateLayoutOptions& options)
{
    switch (options.page_size) {
    case TemplatePageSize::a4:
        return PageDimensions{210.0, 297.0};
    case TemplatePageSize::a5:
        return PageDimensions{148.0, 210.0};
    case TemplatePageSize::letter:
        return PageDimensions{215.9, 279.4};
    case TemplatePageSize::custom:
        if (!finite_positive(options.custom_page_width_mm) ||
            !finite_positive(options.custom_page_height_mm)) {
            return std::unexpected{make_error(ErrorCode::invalid_argument,
                                              "custom template page dimensions must be positive and finite")};
        }
        return PageDimensions{options.custom_page_width_mm, options.custom_page_height_mm};
    }
    return std::unexpected{make_error(ErrorCode::invalid_argument, "unknown template page size")};
}

[[nodiscard]] std::string stable_cell_id(const std::size_t page, const std::size_t cell)
{
    std::ostringstream output;
    output << 'p' << std::setw(3) << std::setfill('0') << page
           << "-c" << std::setw(3) << std::setfill('0') << cell;
    return output.str();
}

} // namespace

Result<io::TemplateManifest> make_template_manifest(
    const profile::ProfileSnapshot& source_profile, const std::span<const std::string> glyph_keys,
    const TemplateLayoutOptions& options, const std::string_view template_id)
{
    if (glyph_keys.empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "template generation requires at least one glyph key")};
    }
    if (glyph_keys.size() > kMaxTemplateCells) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "template cannot contain more than 512 glyph cells")};
    }
    if (const auto valid = profile::validate_snapshot(source_profile); !valid) {
        return std::unexpected{valid.error()};
    }
    const auto dimensions = page_dimensions(options);
    if (!dimensions) {
        return std::unexpected{dimensions.error()};
    }
    if (dimensions->width > 5000.0 || dimensions->height > 5000.0 ||
        !finite_positive(options.margin_mm) || !finite_positive(options.cell_width_mm) ||
        !finite_positive(options.cell_height_mm) || !finite_positive(options.em_size_mm) ||
        !finite_positive(options.registration_marker_size_mm) ||
        !finite_positive(options.qr_size_mm) || !std::isfinite(options.cell_gap_mm) ||
        !std::isfinite(options.row_gap_mm) || options.cell_gap_mm < 0.0 || options.row_gap_mm < 0.0 ||
        options.margin_mm > 1000.0 || options.cell_width_mm < 10.0 || options.cell_height_mm < 10.0 ||
        options.cell_width_mm > 500.0 || options.cell_height_mm > 500.0 ||
        options.cell_gap_mm > 100.0 || options.row_gap_mm > 100.0 ||
        options.em_size_mm > options.cell_width_mm || options.em_size_mm > options.cell_height_mm ||
        options.registration_marker_size_mm < 6.0 || options.registration_marker_size_mm > 30.0 ||
        options.qr_size_mm < 14.0 || options.qr_size_mm > 50.0) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "template dimensions, margins, or cell sizes are invalid")};
    }

    const double left = options.margin_mm + options.registration_marker_size_mm + kMarkerClearanceMm;
    const double top = options.margin_mm + options.registration_marker_size_mm +
                       kMarkerClearanceMm + options.qr_size_mm + kHeaderClearanceMm;
    const double right = dimensions->width - options.margin_mm -
                         options.registration_marker_size_mm - kMarkerClearanceMm;
    const double bottom = dimensions->height - options.margin_mm -
                          options.registration_marker_size_mm - kMarkerClearanceMm;
    const double available_width = right - left;
    const double available_height = bottom - top;
    if (available_width <= 0.0 || available_height <= 0.0) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "margins and registration header leave no printable cell area")};
    }
    const auto columns = static_cast<std::size_t>(std::floor(
        (available_width + options.cell_gap_mm) / (options.cell_width_mm + options.cell_gap_mm)));
    const auto rows = static_cast<std::size_t>(std::floor(
        (available_height + options.row_gap_mm) / (options.cell_height_mm + options.row_gap_mm)));
    if (columns == 0U || rows == 0U || columns > kMaxTemplateCells ||
        rows > kMaxTemplateCells || columns > kMaxTemplateCells / rows) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "configured cells do not fit inside the printable page area")};
    }
    const std::size_t capacity = columns * rows;
    const std::size_t page_count = (glyph_keys.size() + capacity - 1U) / capacity;
    if (page_count == 0U || page_count > kMaxTemplatePages) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "template page count exceeds the configured limit")};
    }

    std::map<std::string, const profile::Glyph*> profile_glyphs;
    for (const auto& glyph : source_profile.glyphs) {
        profile_glyphs.emplace(glyph.key, &glyph);
    }
    std::set<std::string> seen_keys;
    for (const auto& key : glyph_keys) {
        const auto normalized = unicode::normalize_nfc(key);
        if (!normalized || *normalized != key || key.empty() || !seen_keys.insert(key).second) {
            return std::unexpected{make_error(ErrorCode::invalid_argument,
                                              "template glyph keys must be unique, valid NFC text")};
        }
        if (!profile_glyphs.contains(key)) {
            return std::unexpected{make_error(ErrorCode::invalid_argument,
                                              "template glyph key is missing from the source profile: " + key)};
        }
    }

    io::TemplateManifest manifest;
    manifest.template_id = std::string{template_id};
    manifest.source_profile_id = source_profile.id;
    manifest.source_profile_hash = source_profile.content_hash;
    manifest.source_metrics = source_profile.metrics;
    manifest.pages.reserve(page_count);

    for (std::size_t page_index = 0; page_index < page_count; ++page_index) {
        io::TemplatePageManifest page;
        page.index = static_cast<std::uint32_t>(page_index);
        page.width_mm = dimensions->width;
        page.height_mm = dimensions->height;
        page.qr_center_mm = {dimensions->width / 2.0,
                             options.margin_mm + options.registration_marker_size_mm +
                                 kMarkerClearanceMm + options.qr_size_mm / 2.0};
        page.qr_size_mm = options.qr_size_mm;
        const double half_marker = options.registration_marker_size_mm / 2.0;
        page.markers = {{
            {0U, {options.margin_mm + half_marker, options.margin_mm + half_marker},
             options.registration_marker_size_mm},
            {1U, {dimensions->width - options.margin_mm - half_marker,
                  options.margin_mm + half_marker}, options.registration_marker_size_mm},
            {2U, {dimensions->width - options.margin_mm - half_marker,
                  dimensions->height - options.margin_mm - half_marker}, options.registration_marker_size_mm},
            {3U, {options.margin_mm + half_marker,
                  dimensions->height - options.margin_mm - half_marker}, options.registration_marker_size_mm},
        }};
        const std::size_t begin = page_index * capacity;
        const std::size_t end = std::min(glyph_keys.size(), begin + capacity);
        page.cells.reserve(end - begin);
        for (std::size_t source_index = begin; source_index < end; ++source_index) {
            const std::size_t local_index = source_index - begin;
            const std::size_t row = local_index / columns;
            const std::size_t column = local_index % columns;
            const double x = left + static_cast<double>(column) *
                                       (options.cell_width_mm + options.cell_gap_mm);
            const double y = top + static_cast<double>(row) *
                                      (options.cell_height_mm + options.row_gap_mm);
            const double em_x = x + (options.cell_width_mm - options.em_size_mm) / 2.0;
            const double em_y = y + (options.cell_height_mm - options.em_size_mm) / 2.0;
            const auto* glyph = profile_glyphs.at(glyph_keys[source_index]);
            if (glyph->variants.empty()) {
                return std::unexpected{make_error(ErrorCode::invalid_profile,
                                                  "template glyph has no variant metrics")};
            }
            const auto& variant = glyph->variants.front();
            page.cells.push_back(io::TemplateCellManifest{
                stable_cell_id(page_index, local_index), glyph_keys[source_index],
                {x, y, options.cell_width_mm, options.cell_height_mm},
                {em_x, em_y, options.em_size_mm, options.em_size_mm},
                variant.baseline, variant.advance,
            });
        }
        manifest.pages.push_back(std::move(page));
    }

    if (const auto valid = io::validate_template_manifest(manifest); !valid) {
        return std::unexpected{valid.error()};
    }
    return manifest;
}

} // namespace hw::import
