#pragma once

#include "hw/domain/result.hpp"
#include "hw/io/template_manifest.hpp"
#include "hw/profile/profile.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace hw::import {

enum class TemplatePageSize {
    a4,
    a5,
    letter,
    custom,
};

struct TemplateLayoutOptions {
    TemplatePageSize page_size{TemplatePageSize::a4};
    double custom_page_width_mm{210.0};
    double custom_page_height_mm{297.0};
    double margin_mm{12.0};
    double cell_width_mm{26.0};
    double cell_height_mm{28.0};
    double cell_gap_mm{4.0};
    double row_gap_mm{4.0};
    double em_size_mm{16.0};
    double registration_marker_size_mm{12.0};
    double qr_size_mm{26.0};
};

[[nodiscard]] domain::Result<io::TemplateManifest> make_template_manifest(
    const profile::ProfileSnapshot& source_profile, std::span<const std::string> glyph_keys,
    const TemplateLayoutOptions& options, std::string_view template_id);

} // namespace hw::import
