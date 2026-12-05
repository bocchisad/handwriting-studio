#include "hw/application/scan_import_session.hpp"

#include "hw/unicode/text.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <set>
#include <string>
#include <string_view>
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

[[nodiscard]] bool valid_metrics(const profile::ProfileMetrics& metrics) noexcept
{
    return metrics.units_per_em > 0U && metrics.units_per_em <= 1'000'000U &&
           std::isfinite(metrics.baseline) && std::isfinite(metrics.x_height) &&
           std::isfinite(metrics.ascender) && std::isfinite(metrics.descender) &&
           metrics.baseline >= 0.0 && metrics.baseline <= metrics.units_per_em &&
           metrics.ascender > 0.0 && metrics.ascender <= metrics.baseline &&
           metrics.x_height > 0.0 && metrics.x_height <= metrics.ascender &&
           metrics.descender >= 0.0 &&
           metrics.descender <= static_cast<double>(metrics.units_per_em) - metrics.baseline;
}

[[nodiscard]] bool valid_template_id(const std::string_view value) noexcept
{
    if (value.size() != 36U) return false;
    for (std::size_t index = 0; index < value.size(); ++index) {
        const char character = value[index];
        if (index == 8U || index == 13U || index == 18U || index == 23U) {
            if (character != '-') return false;
        } else if (!((character >= '0' && character <= '9') ||
                     (character >= 'a' && character <= 'f'))) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool valid_cell_id(const std::string_view value) noexcept
{
    if (value.size() != 9U || value[0] != 'p' || value[4] != '-' || value[5] != 'c') return false;
    for (const std::size_t index : {1U, 2U, 3U, 6U, 7U, 8U}) {
        if (value[index] < '0' || value[index] > '9') return false;
    }
    unsigned page{};
    unsigned cell{};
    const auto page_result = std::from_chars(value.data() + 1, value.data() + 4, page);
    const auto cell_result = std::from_chars(value.data() + 6, value.data() + 9, cell);
    return page_result.ec == std::errc{} && page_result.ptr == value.data() + 4 && page < 512U &&
           cell_result.ec == std::errc{} && cell_result.ptr == value.data() + 9 && cell < 512U;
}

[[nodiscard]] Result<profile::GlyphVariant> map_variant(
    const import::CellCandidate& candidate, const profile::ProfileMetrics& source_metrics,
    const profile::ProfileMetrics& target_metrics, const std::string_view variant_id)
{
    if (candidate.status != import::CellCandidateStatus::ready || !candidate.variant ||
        (candidate.kind != profile::GlyphKind::stroke && candidate.kind != profile::GlyphKind::outline) ||
        candidate.variant->kind != candidate.kind || !std::isfinite(candidate.variant->advance) ||
        candidate.variant->advance <= 0.0 || candidate.variant->advance > 1'000'000.0 ||
        !std::isfinite(candidate.variant->baseline) || candidate.variant->baseline < 0.0 ||
        candidate.variant->baseline > source_metrics.units_per_em ||
        candidate.variant->paths.empty() || candidate.ink_pixel_count == 0U) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scan candidate is incomplete or has inconsistent vectorization mode")};
    }

    const double scale = static_cast<double>(target_metrics.units_per_em) /
                         static_cast<double>(source_metrics.units_per_em);
    const double target_baseline = target_metrics.baseline;
    const double baseline_delta = target_baseline - candidate.variant->baseline * scale;
    if (!std::isfinite(scale) || scale <= 0.0 || !std::isfinite(baseline_delta)) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "scan profile metric transform is invalid")};
    }
    const geometry::AffineTransform transform{scale, 0.0, 0.0, scale, 0.0, baseline_delta};
    profile::GlyphVariant mapped = *candidate.variant;
    mapped.id = std::string{variant_id};
    mapped.advance *= scale;
    mapped.baseline = target_baseline;
    mapped.paths.clear();
    mapped.paths.reserve(candidate.variant->paths.size());
    if (!std::isfinite(mapped.advance) || mapped.advance <= 0.0 || mapped.advance > 1'000'000.0) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "mapped scan advance exceeds the supported profile range")};
    }
    for (const auto& path : candidate.variant->paths) {
        const auto mapped_path = geometry::transform_styled_path(path, transform);
        if (!mapped_path) return std::unexpected{mapped_path.error()};
        mapped.paths.push_back(*mapped_path);
    }
    return mapped;
}

[[nodiscard]] Result<std::string> normalize_key(const std::string_view key)
{
    if (key.empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scan import glyph mapping cannot be empty")};
    }
    const auto normalized = unicode::normalize_nfc(key);
    if (!normalized) return std::unexpected{normalized.error()};
    return *normalized;
}

[[nodiscard]] Result<std::string> append_variant_id(
    const profile::Glyph* existing_glyph, const std::string_view template_id,
    const std::string_view cell_id)
{
    const std::string base = "scan-" + std::string{template_id.substr(0U, 8U)} + "-" +
                             std::string{cell_id};
    const std::size_t existing_count = existing_glyph == nullptr ? 0U : existing_glyph->variants.size();
    for (std::size_t suffix = 1U; suffix <= existing_count + 1U; ++suffix) {
        std::string candidate = base;
        if (suffix > 1U) {
            candidate.push_back('-');
            candidate.append(std::to_string(suffix));
        }
        if (candidate.size() > 64U) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "scan variant identifier exceeds the profile limit")};
        }
        if (existing_glyph == nullptr || std::ranges::none_of(existing_glyph->variants,
                [&candidate](const profile::GlyphVariant& variant) { return variant.id == candidate; })) {
            return candidate;
        }
    }
    return std::unexpected{make_error(ErrorCode::resource_limit,
                                      "could not allocate a unique scan variant identifier")};
}

} // namespace

ScanImportSession::ScanImportSession(
    std::shared_ptr<const profile::ProfileSnapshot> target_profile,
    const profile::ProfileMetrics source_metrics)
    : target_profile_{std::move(target_profile)}, source_metrics_{source_metrics}
{
}

Result<ScanImportSession> ScanImportSession::begin(
    std::shared_ptr<const profile::ProfileSnapshot> target_profile,
    const profile::ProfileMetrics source_metrics)
{
    if (!target_profile) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          "scan import session requires a target profile")};
    }
    if (!valid_metrics(source_metrics)) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scan template source profile metrics are invalid")};
    }
    if (const auto valid = profile::validate_snapshot(*target_profile); !valid) {
        return std::unexpected{valid.error()};
    }
    return ScanImportSession{std::move(target_profile), source_metrics};
}

const profile::ProfileSnapshot& ScanImportSession::target() const noexcept
{
    return *target_profile_;
}

const profile::ProfileMetrics& ScanImportSession::source_metrics() const noexcept
{
    return source_metrics_;
}

Result<profile::ProfileSnapshot> ScanImportSession::apply_batch(
    const std::span<const ScanImportDecision> decisions) const
{
    if (decisions.empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scan import batch has no cell decisions")};
    }
    if (target_profile_->revision == std::numeric_limits<std::uint64_t>::max()) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "profile revision limit has been reached")};
    }
    try {
        profile::ProfileSnapshot candidate = *target_profile_;
        std::set<std::string> seen_cells;
        std::set<std::pair<std::string, std::string>> replaced_variants;
        std::string template_id;
        std::size_t applied_count{};
        std::size_t imported_path_commands{};

        for (const auto& decision : decisions) {
            if (!valid_template_id(decision.template_id) || !valid_cell_id(decision.cell_id)) {
                return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                  "scan import contains an invalid template or cell ID")};
            }
            if (template_id.empty()) {
                template_id = decision.template_id;
            } else if (decision.template_id != template_id) {
                return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                  "scan import batch contains multiple template IDs")};
            }
            if (!seen_cells.insert(decision.cell_id).second) {
                return std::unexpected{make_error(ErrorCode::duplicate_id,
                                                  "scan import batch contains a duplicate cell ID")};
            }
            if (decision.replacement_confirmed && decision.action != ScanImportAction::replace) {
                return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                  "replacement consent is only valid for a replace decision")};
            }
            if (decision.action != ScanImportAction::replace && !decision.existing_variant_id.empty()) {
                return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                  "variant selection is only valid for a replace decision")};
            }

            if (decision.action == ScanImportAction::skip) {
                if ((decision.candidate.status == import::CellCandidateStatus::blank &&
                     decision.candidate.variant.has_value()) ||
                    (decision.candidate.status == import::CellCandidateStatus::ready &&
                     (!decision.candidate.variant || decision.candidate.variant->kind !=
                                                         decision.candidate.kind))) {
                    return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                      "skipped scan candidate data is inconsistent")};
                }
                continue;
            }
            if (decision.action != ScanImportAction::append && decision.action != ScanImportAction::replace) {
                return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                  "scan import decision has an unsupported action")};
            }
            const auto normalized_key = normalize_key(decision.glyph_key);
            if (!normalized_key) return std::unexpected{normalized_key.error()};
            if (decision.candidate.variant) {
                for (const auto& path : decision.candidate.variant->paths) {
                    const auto command_count = path.path.commands.size();
                    if (command_count > max_batch_path_commands - imported_path_commands) {
                        return std::unexpected{make_error(
                            ErrorCode::resource_limit,
                            "scan import batch exceeds the aggregate path-command limit")};
                    }
                    imported_path_commands += command_count;
                }
            }
            const auto existing = std::ranges::find(candidate.glyphs, *normalized_key,
                                                     &profile::Glyph::key);
            std::string variant_id;
            if (decision.action == ScanImportAction::append) {
                const auto unique_id = append_variant_id(
                    existing == candidate.glyphs.end() ? nullptr : &*existing,
                    template_id, decision.cell_id);
                if (!unique_id) return std::unexpected{unique_id.error()};
                variant_id = *unique_id;
            } else {
                variant_id = decision.existing_variant_id;
            }
            auto mapped = map_variant(decision.candidate, source_metrics_, target_profile_->metrics,
                                      variant_id);
            if (!mapped) return std::unexpected{mapped.error()};

            if (decision.action == ScanImportAction::append) {
                if (existing == candidate.glyphs.end()) {
                    candidate.glyphs.push_back(profile::Glyph{*normalized_key, {std::move(*mapped)}});
                } else {
                    existing->variants.push_back(std::move(*mapped));
                }
            } else {
                if (!decision.replacement_confirmed || decision.existing_variant_id.empty()) {
                    return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                      "replacing a scan variant requires explicit confirmation and selection")};
                }
                if (!replaced_variants.emplace(*normalized_key, decision.existing_variant_id).second) {
                    return std::unexpected{make_error(ErrorCode::duplicate_id,
                                                      "scan import selects the same variant more than once")};
                }
                mapped->id = decision.existing_variant_id;
                if (existing == candidate.glyphs.end()) {
                    return std::unexpected{make_error(ErrorCode::invalid_profile,
                                                      "cannot edit a variant for a missing glyph key")};
                }
                const auto variant = std::ranges::find(existing->variants,
                    decision.existing_variant_id, &profile::GlyphVariant::id);
                if (variant == existing->variants.end()) {
                    return std::unexpected{make_error(ErrorCode::invalid_profile,
                                                      "cannot replace a missing glyph variant")};
                }
                *variant = std::move(*mapped);
            }
            ++applied_count;
        }
        if (applied_count == 0U) {
            return std::unexpected{make_error(ErrorCode::invalid_argument,
                                              "scan import has no accepted cells; no profile revision was created")};
        }
        if (const auto valid = profile::validate_snapshot(candidate); !valid) {
            return std::unexpected{valid.error()};
        }
        return candidate;
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to prepare scan import transaction")};
    }
}

} // namespace hw::application
