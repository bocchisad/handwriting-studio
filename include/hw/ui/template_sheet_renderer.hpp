#pragma once

#include "hw/domain/result.hpp"
#include "hw/import/template_generator.hpp"
#include "hw/io/template_manifest.hpp"
#include "hw/profile/profile.hpp"

#include <filesystem>
#include <span>
#include <string>

namespace hw::ui {

// Writes a vector PDF and its adjacent .hwtemplate manifest as a pair of new files.
[[nodiscard]] domain::Result<void> export_template_sheet(
    const profile::ProfileSnapshot& source_profile,
    std::span<const std::string> glyph_keys,
    const import::TemplateLayoutOptions& layout,
    std::string_view template_id,
    const std::filesystem::path& pdf_path);

[[nodiscard]] domain::Result<void> write_template_pdf(
    const io::TemplateManifest& manifest,
    const std::filesystem::path& pdf_path);

} // namespace hw::ui
