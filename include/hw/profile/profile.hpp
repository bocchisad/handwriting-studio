#pragma once

#include "hw/geometry/geometry.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace hw::profile {

enum class GlyphKind {
    stroke,
    outline,
};

enum class GlyphContext {
    isolated,
    initial,
    medial,
    final,
};

struct ProfileMetrics {
    std::uint32_t units_per_em{};
    double baseline{};
    double x_height{};
    double ascender{};
    double descender{};
};

struct JoinAnchors {
    std::optional<geometry::Point> entry;
    std::optional<geometry::Point> exit;
};

struct GlyphVariant {
    std::string id;
    GlyphKind kind{GlyphKind::stroke};
    double advance{};
    double baseline{};
    double weight{1.0};
    std::vector<GlyphContext> contexts;
    std::vector<geometry::StyledPath> paths;
    std::optional<JoinAnchors> anchors{};
};

struct Glyph {
    std::string key;
    std::vector<GlyphVariant> variants;
};

struct LigatureDefinition {
    std::string id;
    std::vector<std::string> sequence;
    std::vector<GlyphVariant> variants;
};

struct CursivePreset {
    std::string id;
    std::string name;
    double min_scale{0.96};
    double max_scale{1.04};
    double min_shear{-0.04};
    double max_shear{0.04};
    double min_tracking_em{-0.01};
    double max_tracking_em{0.02};
    double max_join_correction_em{};
};

struct ProfileSnapshot {
    std::string id;
    std::string name;
    std::uint64_t revision{};
    std::vector<std::string> languages;
    ProfileMetrics metrics;
    std::vector<Glyph> glyphs;
    std::string content_hash;
    std::vector<CursivePreset> presets{};
    std::vector<LigatureDefinition> ligatures{};
};

[[nodiscard]] domain::Result<void> validate_snapshot(const ProfileSnapshot& snapshot);

} // namespace hw::profile
