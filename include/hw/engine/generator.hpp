#pragma once

#include "hw/domain/result.hpp"
#include "hw/geometry/geometry.hpp"
#include "hw/profile/profile.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace hw::engine {

inline constexpr std::uint32_t kGenerationAlgorithmVersion = 2;

struct SourceRange {
    std::size_t byte_offset{};
    std::size_t byte_length{};
    friend bool operator==(const SourceRange&, const SourceRange&) = default;
};

enum class DiagnosticCode {
    missing_glyph,
    unsupported_script,
    unsupported_control,
    word_split,
    page_overflow,
};

enum class DiagnosticSeverity {
    warning,
    error,
};

struct Diagnostic {
    DiagnosticCode code{};
    DiagnosticSeverity severity{};
    SourceRange source_range;
    std::string message;
};

[[nodiscard]] std::string_view diagnostic_code_name(DiagnosticCode code) noexcept;
[[nodiscard]] std::string_view diagnostic_severity_name(DiagnosticSeverity severity) noexcept;

enum class SceneItemKind {
    glyph,
    ligature,
    missing_glyph,
};

struct SceneItem {
    SceneItemKind kind{SceneItemKind::glyph};
    std::string glyph_key;
    std::string variant_id;
    std::string placeholder_label;
    SourceRange source_range;
    geometry::Point baseline_mm;
    double advance_mm{};
    geometry::Bounds bounds_mm;
    std::vector<geometry::StyledPath> paths_mm;
    std::uint64_t placement_id{};
    std::optional<std::string> ligature_id;
};

struct Page {
    std::size_t number{};
    double width_mm{};
    double height_mm{};
    geometry::Bounds ink_bounds_mm;
    std::vector<SceneItem> items;
};

struct Scene {
    std::string source_text;
    std::string profile_id;
    std::string profile_content_hash;
    std::uint64_t seed{};
    std::uint32_t algorithm_version{kGenerationAlgorithmVersion};
    std::vector<Page> pages;
    std::string disclosure_text;
    std::optional<std::string> cursive_preset_id;
};

struct GenerationSettings {
    double page_width_mm{210.0};
    double page_height_mm{297.0};
    double margin_left_mm{15.0};
    double margin_right_mm{15.0};
    double margin_top_mm{15.0};
    double margin_bottom_mm{15.0};
    double em_size_mm{12.0};
    double line_height_mm{15.0};
    double space_width_em{0.35};
    double missing_glyph_advance_em{0.65};
    std::uint32_t tab_columns{4};
    double min_scale{0.96};
    double max_scale{1.04};
    double min_shear{-0.04};
    double max_shear{0.04};
    double min_tracking_mm{-0.1};
    double max_tracking_mm{0.2};
    std::uint64_t seed{};
    std::uint32_t algorithm_version{kGenerationAlgorithmVersion};
    std::size_t max_pages{100};
    std::size_t max_input_bytes{4U * 1024U * 1024U};
    std::size_t max_glyphs{1'000'000};
    std::size_t max_tokens{1'000'000};
    std::optional<std::string> cursive_preset_id;
};

struct GenerationResult {
    std::shared_ptr<const Scene> scene;
    std::vector<Diagnostic> diagnostics;
    bool export_allowed{};
};

[[nodiscard]] domain::Result<void> validate_generation_settings(const GenerationSettings& settings);

[[nodiscard]] domain::Result<GenerationResult> generate(
    std::string_view source_text,
    const profile::ProfileSnapshot& profile,
    const GenerationSettings& settings = {},
    std::stop_token stop_token = {});

} // namespace hw::engine
