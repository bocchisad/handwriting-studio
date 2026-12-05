#include "hw/profile/profile.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <set>
#include <string_view>

namespace hw::profile {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

[[nodiscard]] Result<void> invalid_profile(std::string message)
{
    return std::unexpected{Error{ErrorCode::invalid_profile, std::move(message)}};
}

[[nodiscard]] bool is_hex(const char value) noexcept
{
    return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
}

[[nodiscard]] bool is_uuid(const std::string_view value) noexcept
{
    if (value.size() != 36) {
        return false;
    }
    for (std::size_t index = 0; index < value.size(); ++index) {
        if (index == 8 || index == 13 || index == 18 || index == 23) {
            if (value[index] != '-') {
                return false;
            }
        } else if (!is_hex(value[index]) && !(value[index] >= 'A' && value[index] <= 'F')) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool is_sha256_hex(const std::string_view value) noexcept
{
    return value.size() == 64 && std::ranges::all_of(value, is_hex);
}

[[nodiscard]] bool valid_kind(const GlyphKind kind) noexcept
{
    return kind == GlyphKind::stroke || kind == GlyphKind::outline;
}

[[nodiscard]] bool valid_context(const GlyphContext context) noexcept
{
    switch (context) {
    case GlyphContext::isolated:
    case GlyphContext::initial:
    case GlyphContext::medial:
    case GlyphContext::final:
        return true;
    }
    return false;
}

[[nodiscard]] bool valid_stable_id(const std::string_view value) noexcept
{
    return !value.empty() && value.size() <= 64U && std::ranges::all_of(value, [](const char character) {
        return (character >= 'a' && character <= 'z') ||
               (character >= 'A' && character <= 'Z') ||
               (character >= '0' && character <= '9') || character == '-' || character == '_';
    });
}

[[nodiscard]] bool valid_anchor(const geometry::Point& point, const double max_abs) noexcept
{
    return std::isfinite(point.x) && std::isfinite(point.y) &&
           std::abs(point.x) <= max_abs && std::abs(point.y) <= max_abs;
}

[[nodiscard]] Result<void> validate_variant(const GlyphVariant& variant,
                                             std::set<std::string>& variant_ids,
                                             std::size_t& path_command_count,
                                             const double units_per_em,
                                             const bool contexts_supported)
{
    if (variant.id.empty()) {
        return invalid_profile("glyph or ligature variant id must not be empty");
    }
    if (!variant_ids.insert(variant.id).second) {
        return std::unexpected{Error{ErrorCode::duplicate_id,
                                     "duplicate variant id within glyph or ligature"}};
    }
    if (!valid_kind(variant.kind) || !std::isfinite(variant.advance) ||
        variant.advance < 0.0 || variant.advance > 1'000'000.0 ||
        !std::isfinite(variant.baseline) || variant.baseline < 0.0 ||
        variant.baseline > units_per_em || !std::isfinite(variant.weight) ||
        variant.weight <= 0.0 || variant.weight > 1'000'000.0) {
        return invalid_profile("glyph or ligature variant kind, advance, baseline, or weight is invalid");
    }
    if (!contexts_supported && !variant.contexts.empty()) {
        return invalid_profile("ligature variants cannot declare single-glyph context categories");
    }
    std::set<GlyphContext> contexts;
    for (const auto context : variant.contexts) {
        if (!valid_context(context) || !contexts.insert(context).second) {
            return invalid_profile("variant contexts must be supported and unique");
        }
    }
    if (variant.anchors) {
        const double anchor_limit = units_per_em * 2.0;
        if (!variant.anchors->entry && !variant.anchors->exit) {
            return invalid_profile("join anchors must define an entry or exit point");
        }
        if ((variant.anchors->entry && !valid_anchor(*variant.anchors->entry, anchor_limit)) ||
            (variant.anchors->exit && !valid_anchor(*variant.anchors->exit, anchor_limit))) {
            return invalid_profile("join anchors must be finite and within two em units");
        }
    }

    for (const auto& path : variant.paths) {
        const auto maximum_path_commands = geometry::GeometryLimits{}.max_commands;
        if (path_command_count > maximum_path_commands ||
            path.path.commands.size() > maximum_path_commands - path_command_count) {
            return std::unexpected{Error{ErrorCode::resource_limit,
                                         "total glyph or ligature path command limit exceeded"}};
        }
        path_command_count += path.path.commands.size();
        if (const auto valid = geometry::validate_styled_path(path); !valid) {
            return std::unexpected{valid.error()};
        }
    }
    if (variant.paths.empty()) {
        return invalid_profile("a glyph or ligature variant must contain at least one styled path");
    }
    return {};
}

[[nodiscard]] bool valid_cursive_preset(const CursivePreset& preset) noexcept
{
    const double values[]{preset.min_scale, preset.max_scale, preset.min_shear,
                          preset.max_shear, preset.min_tracking_em, preset.max_tracking_em,
                          preset.max_join_correction_em};
    return valid_stable_id(preset.id) && !preset.name.empty() && preset.name.size() <= 256U &&
           std::ranges::all_of(values, [](const double value) { return std::isfinite(value); }) &&
           preset.min_scale >= 0.8 && preset.max_scale <= 1.2 && preset.min_scale <= preset.max_scale &&
           preset.min_shear >= -0.15 && preset.max_shear <= 0.15 && preset.min_shear <= preset.max_shear &&
           preset.min_tracking_em >= -0.1 && preset.max_tracking_em <= 0.2 &&
           preset.min_tracking_em <= preset.max_tracking_em &&
           preset.max_join_correction_em >= 0.0 && preset.max_join_correction_em <= 0.12;
}

} // namespace

Result<void> validate_snapshot(const ProfileSnapshot& snapshot)
{
    if (!is_uuid(snapshot.id)) {
        return invalid_profile("profile id must be a 36-character UUID");
    }
    if (snapshot.name.empty()) {
        return invalid_profile("profile name must not be empty");
    }
    if (snapshot.revision == 0) {
        return invalid_profile("profile revision must be positive");
    }
    if (!is_sha256_hex(snapshot.content_hash)) {
        return invalid_profile("profile content hash must be a lowercase SHA-256 hex digest");
    }

    const auto& metrics = snapshot.metrics;
    if (metrics.units_per_em == 0 || metrics.units_per_em > 1'000'000 ||
        !std::isfinite(metrics.baseline) || !std::isfinite(metrics.x_height) ||
        !std::isfinite(metrics.ascender) || !std::isfinite(metrics.descender)) {
        return invalid_profile("profile metrics must be finite and units_per_em must be in 1..1000000");
    }
    const double units_per_em = static_cast<double>(metrics.units_per_em);
    if (metrics.baseline < 0.0 || metrics.baseline > units_per_em ||
        metrics.ascender <= 0.0 || metrics.ascender > metrics.baseline ||
        metrics.x_height <= 0.0 || metrics.x_height > metrics.ascender ||
        metrics.descender < 0.0 || metrics.descender > units_per_em - metrics.baseline) {
        return invalid_profile("profile baseline, x-height, ascender, or descender is outside its metric range");
    }

    std::set<std::string> languages;
    for (const auto& language : snapshot.languages) {
        if (language.empty() || !languages.insert(language).second) {
            return invalid_profile("profile languages must be nonempty and unique");
        }
    }

    std::set<std::string> glyph_keys;
    for (const auto& glyph : snapshot.glyphs) {
        if (glyph.key.empty()) {
            return invalid_profile("glyph key must not be empty");
        }
        if (!glyph_keys.insert(glyph.key).second) {
            return std::unexpected{Error{ErrorCode::duplicate_id, "duplicate glyph key in profile"}};
        }

        std::set<std::string> variant_ids;
        std::size_t glyph_path_commands{};
        for (const auto& variant : glyph.variants) {
            if (const auto valid = validate_variant(variant, variant_ids, glyph_path_commands,
                                                   units_per_em, true); !valid) {
                return valid;
            }
        }
    }

    std::set<std::string> preset_ids;
    for (const auto& preset : snapshot.presets) {
        if (!valid_cursive_preset(preset)) {
            return invalid_profile("cursive preset id, name, or bounded style values are invalid");
        }
        if (!preset_ids.insert(preset.id).second) {
            return std::unexpected{Error{ErrorCode::duplicate_id, "duplicate cursive preset id"}};
        }
    }

    std::set<std::string> ligature_ids;
    std::set<std::vector<std::string>> ligature_sequences;
    for (const auto& ligature : snapshot.ligatures) {
        if (!valid_stable_id(ligature.id)) {
            return invalid_profile("ligature id must be a safe stable identifier of at most 64 ASCII characters");
        }
        if (!ligature_ids.insert(ligature.id).second) {
            return std::unexpected{Error{ErrorCode::duplicate_id, "duplicate ligature id"}};
        }
        if (ligature.sequence.size() < 2U || ligature.sequence.size() > 32U) {
            return invalid_profile("ligature sequence must contain between two and 32 glyph keys");
        }
        if (!ligature_sequences.insert(ligature.sequence).second) {
            return std::unexpected{Error{ErrorCode::duplicate_id, "duplicate ligature sequence"}};
        }
        for (const auto& key : ligature.sequence) {
            if (!glyph_keys.contains(key)) {
                return invalid_profile("ligature sequence references an unknown glyph key");
            }
        }
        if (ligature.variants.empty()) {
            return invalid_profile("ligature definition must contain at least one variant");
        }
        std::set<std::string> variant_ids;
        std::size_t path_command_count{};
        for (const auto& variant : ligature.variants) {
            if (const auto valid = validate_variant(variant, variant_ids, path_command_count,
                                                   units_per_em, false); !valid) {
                return valid;
            }
        }
    }
    return {};
}

} // namespace hw::profile
