#include "hw/engine/generator.hpp"

#include "hw/engine/random.hpp"
#include "hw/unicode/text.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace hw::engine {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

constexpr std::string_view kDisclosure =
    "Digitally generated artwork from authored profile glyphs; not a handwritten original.";
constexpr std::size_t kMaximumProfileGlyphs = 100'000;
constexpr std::size_t kMaximumProfileKeyBytes = 4096;
constexpr std::size_t kMaximumProfileVariants = 1'000'000;
constexpr std::size_t kMaximumProfilePathCommands = 5'000'000;
constexpr std::size_t kMaximumLigatureSequenceEntries = 1'000'000;
constexpr std::size_t kMaximumLigatureSequenceBytes = 64U * 1024U * 1024U;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] Result<void> check_cancelled(const std::stop_token stop_token)
{
    if (stop_token.stop_requested()) {
        return std::unexpected{make_error(ErrorCode::operation_cancelled, "generation was cancelled")};
    }
    return {};
}

struct TrieNode {
    std::map<char32_t, std::unique_ptr<TrieNode>> children;
    const profile::Glyph* glyph{};
    std::string normalized_key;
};

struct LigatureTrieNode {
    std::map<std::string, std::unique_ptr<LigatureTrieNode>> children;
    const profile::LigatureDefinition* ligature{};
};

enum class TokenKind {
    glyph,
    space,
    tab,
    line_break,
};

struct Token {
    TokenKind kind{TokenKind::glyph};
    std::string key;
    const profile::Glyph* glyph{};
    SourceRange source_range;
    std::size_t repeat_count{1U};
    profile::GlyphContext context{profile::GlyphContext::isolated};
};

struct PreparedGlyph {
    std::string key;
    const profile::GlyphVariant* variant{};
    SceneItemKind kind{SceneItemKind::glyph};
    std::optional<std::string> ligature_id;
    SourceRange source_range;
    std::size_t source_token_begin{};
    std::size_t source_token_count{1U};
    double scale{1.0};
    double shear{};
    double tracking_after{};
    double advance_mm{};
    bool missing{};
    double join_dx_mm{};
    double join_dy_mm{};
};

[[nodiscard]] bool finite(const double value) noexcept
{
    return std::isfinite(value);
}

[[nodiscard]] bool valid_settings(const GenerationSettings& settings) noexcept
{
    const double values[]{settings.page_width_mm, settings.page_height_mm,
                          settings.margin_left_mm, settings.margin_right_mm,
                          settings.margin_top_mm, settings.margin_bottom_mm,
                          settings.em_size_mm, settings.line_height_mm,
                          settings.space_width_em, settings.missing_glyph_advance_em,
                          settings.min_scale, settings.max_scale,
                          settings.min_shear, settings.max_shear,
                          settings.min_tracking_mm, settings.max_tracking_mm};
    if (!std::ranges::all_of(values, finite)) {
        return false;
    }
    return settings.page_width_mm > 0.0 && settings.page_width_mm <= 10'000.0 &&
           settings.page_height_mm > 0.0 && settings.page_height_mm <= 10'000.0 &&
           settings.margin_left_mm >= 0.0 && settings.margin_right_mm >= 0.0 &&
           settings.margin_top_mm >= 0.0 && settings.margin_bottom_mm >= 0.0 &&
           settings.margin_left_mm + settings.margin_right_mm < settings.page_width_mm &&
           settings.margin_top_mm + settings.margin_bottom_mm < settings.page_height_mm &&
           settings.em_size_mm > 0.0 && settings.em_size_mm <= 1000.0 &&
           settings.line_height_mm > 0.0 && settings.line_height_mm <= 1000.0 &&
           settings.space_width_em >= 0.0 && settings.space_width_em <= 10.0 &&
           settings.missing_glyph_advance_em > 0.0 && settings.missing_glyph_advance_em <= 4.0 &&
           settings.tab_columns > 0U && settings.tab_columns <= 32U &&
           settings.min_scale >= 0.8 && settings.max_scale <= 1.2 &&
           settings.min_scale <= settings.max_scale &&
           settings.min_shear >= -0.15 && settings.max_shear <= 0.15 &&
           settings.min_shear <= settings.max_shear &&
           settings.min_tracking_mm >= -0.1 * settings.em_size_mm &&
           settings.max_tracking_mm <= 0.2 * settings.em_size_mm &&
           settings.min_tracking_mm <= settings.max_tracking_mm &&
           settings.algorithm_version == kGenerationAlgorithmVersion &&
           settings.max_pages > 0U && settings.max_pages <= 10'000U &&
           settings.max_input_bytes > 0U && settings.max_input_bytes <= 64U * 1024U * 1024U &&
           settings.max_glyphs > 0U && settings.max_glyphs <= 5'000'000U &&
           settings.max_tokens > 0U && settings.max_tokens <= 5'000'000U;
}

[[nodiscard]] Result<void> check_profile_resource_limits(const profile::ProfileSnapshot& source_profile,
                                                          const std::stop_token stop_token)
{
    if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
        return cancelled;
    }
    if (source_profile.glyphs.size() > kMaximumProfileGlyphs) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "profile glyph count exceeds engine limit")};
    }
    if (source_profile.ligatures.size() > kMaximumProfileGlyphs || source_profile.presets.size() > 256U) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "profile ligature or preset count exceeds engine limit")};
    }
    std::size_t variant_count = 0;
    std::size_t path_command_count = 0;
    std::size_t ligature_sequence_entries = 0;
    std::size_t ligature_sequence_bytes = 0;
    for (const auto& glyph : source_profile.glyphs) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return cancelled;
        }
        if (glyph.variants.size() > kMaximumProfileVariants - variant_count) {
            return std::unexpected{make_error(ErrorCode::resource_limit, "profile variant count exceeds engine limit")};
        }
        variant_count += glyph.variants.size();
        for (const auto& variant : glyph.variants) {
            for (const auto& path : variant.paths) {
                if (path.path.commands.size() > kMaximumProfilePathCommands - path_command_count) {
                    return std::unexpected{make_error(ErrorCode::resource_limit,
                                                      "profile path command count exceeds engine limit")};
                }
                path_command_count += path.path.commands.size();
            }
        }
    }
    for (const auto& ligature : source_profile.ligatures) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return cancelled;
        }
        if (ligature.sequence.size() > kMaximumLigatureSequenceEntries - ligature_sequence_entries) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "profile ligature sequence entry count exceeds engine limit")};
        }
        ligature_sequence_entries += ligature.sequence.size();
        for (const auto& key : ligature.sequence) {
            if (key.size() > kMaximumLigatureSequenceBytes - ligature_sequence_bytes) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "profile ligature sequence bytes exceed engine limit")};
            }
            ligature_sequence_bytes += key.size();
        }
        if (ligature.variants.size() > kMaximumProfileVariants - variant_count) {
            return std::unexpected{make_error(ErrorCode::resource_limit, "profile variant count exceeds engine limit")};
        }
        variant_count += ligature.variants.size();
        for (const auto& variant : ligature.variants) {
            for (const auto& path : variant.paths) {
                if (path.path.commands.size() > kMaximumProfilePathCommands - path_command_count) {
                    return std::unexpected{make_error(ErrorCode::resource_limit,
                                                      "profile path command count exceeds engine limit")};
                }
                path_command_count += path.path.commands.size();
            }
        }
    }
    return {};
}

[[nodiscard]] Result<TrieNode> make_glyph_trie(const profile::ProfileSnapshot& source_profile,
                                               const std::stop_token stop_token)
{
    if (source_profile.glyphs.size() > kMaximumProfileGlyphs) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "profile glyph count exceeds engine limit")};
    }

    TrieNode root;
    for (const auto& glyph : source_profile.glyphs) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return std::unexpected{cancelled.error()};
        }
        if (glyph.key.empty() || glyph.key.size() > kMaximumProfileKeyBytes) {
            return std::unexpected{make_error(ErrorCode::invalid_profile, "profile contains an empty or oversized glyph key")};
        }
        const auto normalized = unicode::normalize_nfc(glyph.key);
        if (!normalized) {
            return std::unexpected{make_error(ErrorCode::invalid_profile, "profile glyph key is not valid UTF-8")};
        }
        const auto decoded = unicode::decode_utf8(*normalized);
        if (!decoded || decoded->empty()) {
            return std::unexpected{make_error(ErrorCode::invalid_profile, "profile glyph key has no Unicode scalars")};
        }
        for (const auto& scalar : *decoded) {
            if (unicode::is_whitespace(scalar.value) || unicode::is_unicode_control(scalar.value) ||
                unicode::is_rtl(scalar.value)) {
                return std::unexpected{make_error(ErrorCode::invalid_profile,
                                                  "profile glyph keys must be LTR, non-control text without whitespace")};
            }
        }

        TrieNode* node = &root;
        for (const auto& scalar : *decoded) {
            if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
                return std::unexpected{cancelled.error()};
            }
            auto& child = node->children[scalar.value];
            if (!child) {
                child = std::make_unique<TrieNode>();
            }
            node = child.get();
        }
        if (node->glyph != nullptr) {
            return std::unexpected{make_error(ErrorCode::invalid_profile,
                                              "profile glyph keys collide after NFC normalization")};
        }
        node->glyph = &glyph;
        node->normalized_key = *normalized;
    }
    return root;
}

[[nodiscard]] Result<LigatureTrieNode> make_ligature_trie(
    const profile::ProfileSnapshot& source_profile, const std::stop_token stop_token)
{
    LigatureTrieNode root;
    for (const auto& ligature : source_profile.ligatures) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return std::unexpected{cancelled.error()};
        }
        LigatureTrieNode* node = &root;
        for (const auto& source_key : ligature.sequence) {
            const auto normalized = unicode::normalize_nfc(source_key);
            if (!normalized) {
                return std::unexpected{make_error(ErrorCode::invalid_profile,
                                                  "ligature sequence contains an invalid glyph key")};
            }
            auto& child = node->children[*normalized];
            if (!child) child = std::make_unique<LigatureTrieNode>();
            node = child.get();
        }
        if (node->ligature != nullptr) {
            return std::unexpected{make_error(ErrorCode::duplicate_id,
                                              "ligature sequences collide after NFC normalization")};
        }
        node->ligature = &ligature;
    }
    return root;
}

[[nodiscard]] SourceRange source_range_for(const unicode::NormalizedText& text,
                                           const std::size_t first,
                                           const std::size_t last_exclusive)
{
    const std::size_t begin = text.scalars[first].source_offset;
    std::size_t end = begin;
    for (std::size_t index = first; index < last_exclusive; ++index) {
        end = std::max(end, text.scalars[index].source_offset + text.scalars[index].source_length);
    }
    return SourceRange{begin, end - begin};
}

void add_diagnostic(std::vector<Diagnostic>& diagnostics, const DiagnosticCode code,
                    const DiagnosticSeverity severity, const SourceRange range,
                    std::string message)
{
    const auto duplicate = std::ranges::any_of(diagnostics, [&](const Diagnostic& existing) {
        return existing.code == code && existing.source_range == range;
    });
    if (!duplicate) {
        diagnostics.push_back(Diagnostic{code, severity, range, std::move(message)});
    }
}

[[nodiscard]] std::string normalized_substring(const unicode::NormalizedText& text,
                                               const std::size_t first,
                                               const std::size_t last_exclusive)
{
    const std::size_t begin = text.scalars[first].normalized_offset;
    const auto& last = text.scalars[last_exclusive - 1U];
    const std::size_t end = last.normalized_offset + last.normalized_length;
    return text.utf8.substr(begin, end - begin);
}

[[nodiscard]] Result<std::vector<Token>> tokenize(const unicode::NormalizedText& text,
                                                  const TrieNode& trie,
                                                  std::vector<Diagnostic>& diagnostics,
                                                  const std::size_t max_glyphs,
                                                  const std::size_t max_tokens,
                                                  const std::stop_token stop_token)
{
    std::vector<Token> tokens;
    tokens.reserve(std::min(text.scalars.size(), std::size_t{4096}));
    std::size_t glyph_count = 0;
    const auto append_token = [&](Token token) -> Result<void> {
        if ((token.kind == TokenKind::space || token.kind == TokenKind::tab) && !tokens.empty() &&
            tokens.back().kind == token.kind) {
            auto& previous = tokens.back();
            previous.source_range.byte_length =
                token.source_range.byte_offset + token.source_range.byte_length - previous.source_range.byte_offset;
            ++previous.repeat_count;
            return {};
        }
        if (tokens.size() >= max_tokens) {
            return std::unexpected{make_error(ErrorCode::resource_limit, "text token count exceeds configured engine limit")};
        }
        tokens.push_back(std::move(token));
        return {};
    };
    for (std::size_t index = 0; index < text.scalars.size();) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return std::unexpected{cancelled.error()};
        }
        const char32_t value = text.scalars[index].value;
        const SourceRange scalar_range = source_range_for(text, index, index + 1U);
        if (value == U'\r' || value == U'\n') {
            std::size_t last = index + 1U;
            if (value == U'\r' && last < text.scalars.size() && text.scalars[last].value == U'\n') {
                ++last;
            }
            if (const auto appended = append_token(Token{TokenKind::line_break, {}, nullptr,
                                                         source_range_for(text, index, last)}); !appended) {
                return std::unexpected{appended.error()};
            }
            index = last;
            continue;
        }
        if (value == U'\t') {
            if (const auto appended = append_token(Token{TokenKind::tab, {}, nullptr, scalar_range}); !appended) {
                return std::unexpected{appended.error()};
            }
            ++index;
            continue;
        }
        if (unicode::is_unicode_control(value)) {
            const std::size_t cluster_start = index;
            std::size_t cluster_end = index + 1U;
            while (cluster_end < text.scalars.size() &&
                   text.scalars[cluster_end].source_offset == text.scalars[cluster_start].source_offset &&
                   text.scalars[cluster_end].source_length == text.scalars[cluster_start].source_length) {
                ++cluster_end;
            }
            const auto range = source_range_for(text, cluster_start, cluster_end);
            const auto key = normalized_substring(text, cluster_start, cluster_end);
            add_diagnostic(diagnostics, DiagnosticCode::unsupported_control, DiagnosticSeverity::error,
                           range, "Unsupported Unicode control character is represented by a missing-glyph placeholder.");
            if (std::ranges::any_of(text.scalars.begin() + static_cast<std::ptrdiff_t>(cluster_start),
                                    text.scalars.begin() + static_cast<std::ptrdiff_t>(cluster_end),
                                    [](const unicode::Scalar& scalar) { return unicode::is_rtl(scalar.value); })) {
                add_diagnostic(diagnostics, DiagnosticCode::unsupported_script, DiagnosticSeverity::error,
                               range, "Right-to-left scripts are not supported by generation algorithm version 1.");
            }
            add_diagnostic(diagnostics, DiagnosticCode::missing_glyph, DiagnosticSeverity::error,
                           range, "No profile glyph is available for this source grapheme.");
            if (const auto appended = append_token(Token{TokenKind::glyph, key, nullptr, range}); !appended) {
                return std::unexpected{appended.error()};
            }
            ++glyph_count;
            if (glyph_count > max_glyphs) {
                return std::unexpected{make_error(ErrorCode::resource_limit, "text glyph count exceeds configured engine limit")};
            }
            index = cluster_end;
            continue;
        }
        if (unicode::is_whitespace(value)) {
            if (const auto appended = append_token(Token{TokenKind::space, {}, nullptr, scalar_range}); !appended) {
                return std::unexpected{appended.error()};
            }
            ++index;
            continue;
        }

        const std::size_t cluster_start = index;
        std::size_t cluster_end = index + 1U;
        while (cluster_end < text.scalars.size() &&
               text.scalars[cluster_end].source_offset == text.scalars[cluster_start].source_offset &&
               text.scalars[cluster_end].source_length == text.scalars[cluster_start].source_length) {
            ++cluster_end;
        }

        const bool has_rtl = std::ranges::any_of(
            text.scalars.begin() + static_cast<std::ptrdiff_t>(cluster_start),
            text.scalars.begin() + static_cast<std::ptrdiff_t>(cluster_end),
            [](const unicode::Scalar& scalar) { return unicode::is_rtl(scalar.value); });
        const bool has_control = std::ranges::any_of(
            text.scalars.begin() + static_cast<std::ptrdiff_t>(cluster_start),
            text.scalars.begin() + static_cast<std::ptrdiff_t>(cluster_end),
            [](const unicode::Scalar& scalar) { return unicode::is_unicode_control(scalar.value); });
        if (has_rtl || has_control) {
            const auto range = source_range_for(text, cluster_start, cluster_end);
            const auto key = normalized_substring(text, cluster_start, cluster_end);
            if (has_rtl) {
                add_diagnostic(diagnostics, DiagnosticCode::unsupported_script, DiagnosticSeverity::error,
                               range, "Right-to-left scripts are not supported by generation algorithm version 1.");
            }
            if (has_control) {
                add_diagnostic(diagnostics, DiagnosticCode::unsupported_control, DiagnosticSeverity::error,
                               range, "Unsupported Unicode control character is represented by a missing-glyph placeholder.");
            }
            add_diagnostic(diagnostics, DiagnosticCode::missing_glyph, DiagnosticSeverity::error,
                           range, "No LTR profile glyph is available for this source grapheme.");
            if (const auto appended = append_token(Token{TokenKind::glyph, key, nullptr, range}); !appended) {
                return std::unexpected{appended.error()};
            }
            ++glyph_count;
            if (glyph_count > max_glyphs) {
                return std::unexpected{make_error(ErrorCode::resource_limit, "text glyph count exceeds configured engine limit")};
            }
            index = cluster_end;
            continue;
        }
        const TrieNode* node = &trie;
        const TrieNode* best = nullptr;
        std::size_t best_end = index;
        for (std::size_t candidate = index; candidate < text.scalars.size(); ++candidate) {
            if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
                return std::unexpected{cancelled.error()};
            }
            const char32_t candidate_value = text.scalars[candidate].value;
            if (unicode::is_whitespace(candidate_value) || unicode::is_unicode_control(candidate_value) ||
                unicode::is_rtl(candidate_value)) {
                break;
            }
            const auto found = node->children.find(candidate_value);
            if (found == node->children.end()) {
                break;
            }
            node = found->second.get();
            if (node->glyph != nullptr) {
                best = node;
                best_end = candidate + 1U;
            }
        }
        if (best != nullptr) {
            const auto range = source_range_for(text, index, best_end);
            if (const auto appended = append_token(Token{TokenKind::glyph, best->normalized_key, best->glyph, range}); !appended) {
                return std::unexpected{appended.error()};
            }
            index = best_end;
        } else {
            const auto range = source_range_for(text, cluster_start, cluster_end);
            const auto key = normalized_substring(text, cluster_start, cluster_end);
            add_diagnostic(diagnostics, DiagnosticCode::missing_glyph, DiagnosticSeverity::error,
                           range, "No authored profile glyph matches this source grapheme.");
            if (const auto appended = append_token(Token{TokenKind::glyph, key, nullptr, range}); !appended) {
                return std::unexpected{appended.error()};
            }
            index = cluster_end;
        }
        ++glyph_count;
        if (glyph_count > max_glyphs) {
            return std::unexpected{make_error(ErrorCode::resource_limit, "text glyph count exceeds configured engine limit")};
        }
    }
    return tokens;
}

[[nodiscard]] double random_between(Pcg32& random, const double minimum, const double maximum) noexcept
{
    return minimum + (maximum - minimum) * random.unit_interval();
}

[[nodiscard]] Result<const profile::GlyphVariant*> select_variant(
    const std::vector<const profile::GlyphVariant*>& candidates, Pcg32& random,
    const std::stop_token stop_token)
{
    if (candidates.empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          "matched profile item has no selectable variants")};
    }
    std::vector<const profile::GlyphVariant*> ordered = candidates;
    std::ranges::sort(ordered, {}, [](const profile::GlyphVariant* variant) -> const std::string& {
        return variant->id;
    });
    double total_weight = 0.0;
    for (const auto* variant : ordered) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return std::unexpected{cancelled.error()};
        }
        total_weight += variant->weight;
    }
    if (!finite(total_weight) || total_weight <= 0.0) {
        return std::unexpected{make_error(ErrorCode::invalid_profile, "profile variant weights are invalid")};
    }
    const double selection = random.unit_interval() * total_weight;
    double accumulated = 0.0;
    const profile::GlyphVariant* chosen = ordered.back();
    for (const auto* variant : ordered) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return std::unexpected{cancelled.error()};
        }
        accumulated += variant->weight;
        if (selection < accumulated) {
            chosen = variant;
            break;
        }
    }
    return chosen;
}

[[nodiscard]] Result<PreparedGlyph> prepare_selected_variant(
    std::string key, const profile::GlyphVariant* variant, const SourceRange range,
    const GenerationSettings& settings, const std::uint32_t units_per_em,
    Pcg32& random, const SceneItemKind kind,
    std::optional<std::string> ligature_id, const std::size_t source_token_begin,
    const std::size_t source_token_count)
{
    const double scale = random_between(random, settings.min_scale, settings.max_scale);
    const double shear = random_between(random, settings.min_shear, settings.max_shear);
    const double tracking = random_between(random, settings.min_tracking_mm, settings.max_tracking_mm);
    const double advance = variant->advance * settings.em_size_mm /
                           static_cast<double>(units_per_em) * scale;
    if (!finite(advance) || advance < 0.0) {
        return std::unexpected{make_error(ErrorCode::invalid_profile, "transformed glyph advance is invalid")};
    }
    PreparedGlyph result;
    result.key = std::move(key);
    result.variant = variant;
    result.kind = kind;
    result.ligature_id = std::move(ligature_id);
    result.source_range = range;
    result.source_token_begin = source_token_begin;
    result.source_token_count = source_token_count;
    result.scale = scale;
    result.shear = shear;
    result.tracking_after = tracking;
    result.advance_mm = advance;
    return result;
}

[[nodiscard]] Result<PreparedGlyph> prepare_glyph(
    const Token& token, const GenerationSettings& settings, const std::uint32_t units_per_em,
    Pcg32& random,
    const std::size_t source_token_index, const std::stop_token stop_token)
{
    if (token.glyph == nullptr) {
        PreparedGlyph result;
        result.key = token.key;
        result.kind = SceneItemKind::missing_glyph;
        result.source_range = token.source_range;
        result.source_token_begin = source_token_index;
        result.advance_mm = settings.em_size_mm * settings.missing_glyph_advance_em;
        result.missing = true;
        return result;
    }
    if (token.glyph->variants.empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_profile, "matched profile glyph has no variants")};
    }

    std::vector<const profile::GlyphVariant*> matching;
    std::vector<const profile::GlyphVariant*> unrestricted;
    std::vector<const profile::GlyphVariant*> all;
    all.reserve(token.glyph->variants.size());
    for (const auto& variant : token.glyph->variants) {
        const auto* candidate = &variant;
        all.push_back(candidate);
        if (variant.contexts.empty()) {
            unrestricted.push_back(candidate);
        } else if (std::ranges::find(variant.contexts, token.context) != variant.contexts.end()) {
            matching.push_back(candidate);
        }
    }
    const auto& candidates = matching.empty() ? (unrestricted.empty() ? all : unrestricted) : matching;
    const auto selected = select_variant(candidates, random, stop_token);
    if (!selected) return std::unexpected{selected.error()};
    return prepare_selected_variant(token.key, *selected, token.source_range, settings,
                                    units_per_em, random,
                                    SceneItemKind::glyph, std::nullopt, source_token_index, 1U);
}

[[nodiscard]] SourceRange source_range_for_tokens(const std::span<const Token> tokens,
                                                   const std::size_t begin,
                                                   const std::size_t count)
{
    const std::size_t first = tokens[begin].source_range.byte_offset;
    std::size_t last = first;
    for (std::size_t index = begin; index < begin + count; ++index) {
        const auto& range = tokens[index].source_range;
        last = std::max(last, range.byte_offset + range.byte_length);
    }
    return SourceRange{first, last - first};
}

[[nodiscard]] Result<PreparedGlyph> prepare_ligature(
    const profile::LigatureDefinition& ligature, const std::span<const Token> word_tokens,
    const std::size_t token_index, const GenerationSettings& settings,
    const std::uint32_t units_per_em, Pcg32& random,
    const std::stop_token stop_token)
{
    std::vector<const profile::GlyphVariant*> candidates;
    candidates.reserve(ligature.variants.size());
    for (const auto& variant : ligature.variants) candidates.push_back(&variant);
    const auto selected = select_variant(candidates, random, stop_token);
    if (!selected) return std::unexpected{selected.error()};
    std::string display_key;
    for (const auto& key : ligature.sequence) display_key += key;
    return prepare_selected_variant(std::move(display_key), *selected,
                                    source_range_for_tokens(word_tokens, token_index,
                                                            ligature.sequence.size()),
                                    settings, units_per_em, random, SceneItemKind::ligature,
                                    ligature.id, token_index, ligature.sequence.size());
}

[[nodiscard]] geometry::Point transformed_anchor(const profile::GlyphVariant& variant,
                                                  const geometry::Point anchor,
                                                  const PreparedGlyph& glyph,
                                                  const std::uint32_t units_per_em,
                                                  const double em_size_mm) noexcept
{
    const double scale = glyph.scale * em_size_mm / static_cast<double>(units_per_em);
    return geometry::Point{
        scale * (anchor.x + glyph.shear * (anchor.y - variant.baseline)),
        scale * (anchor.y - variant.baseline),
    };
}

void align_word_anchors(std::vector<PreparedGlyph>& word,
                        const std::uint32_t units_per_em,
                        const double em_size_mm,
                        const double max_join_correction_mm)
{
    for (auto& glyph : word) {
        glyph.join_dx_mm = 0.0;
        glyph.join_dy_mm = 0.0;
    }
    if (max_join_correction_mm <= 0.0) return;
    for (std::size_t index = 1U; index < word.size(); ++index) {
        const auto& left = word[index - 1U];
        auto& right = word[index];
        if (left.missing || right.missing || left.variant == nullptr || right.variant == nullptr ||
            !left.variant->anchors || !right.variant->anchors ||
            !left.variant->anchors->exit || !right.variant->anchors->entry) {
            continue;
        }
        const auto left_anchor = transformed_anchor(*left.variant, *left.variant->anchors->exit,
                                                    left, units_per_em, em_size_mm);
        const auto right_anchor = transformed_anchor(*right.variant, *right.variant->anchors->entry,
                                                     right, units_per_em, em_size_mm);
        const double correction_x = left_anchor.x - left.advance_mm - left.tracking_after - right_anchor.x;
        const double correction_y = left_anchor.y - right_anchor.y;
        const double correction_length = std::hypot(correction_x, correction_y);
        if (finite(correction_length) && correction_length <= max_join_correction_mm &&
            left.advance_mm + left.tracking_after + correction_x > 0.0) {
            right.join_dx_mm = correction_x;
            right.join_dy_mm = correction_y;
        }
    }
}

[[nodiscard]] Result<std::vector<PreparedGlyph>> prepare_word(
    const std::span<Token> source_tokens,
    const LigatureTrieNode& ligature_trie,
    const GenerationSettings& settings, const std::uint32_t units_per_em,
    Pcg32& random, const double available_width_mm,
    const double max_join_correction_mm, const std::stop_token stop_token)
{
    const auto contextual_tokens = source_tokens;
    for (std::size_t begin = 0U; begin < contextual_tokens.size();) {
        if (contextual_tokens[begin].glyph == nullptr) {
            ++begin;
            continue;
        }
        std::size_t end = begin + 1U;
        while (end < contextual_tokens.size() && contextual_tokens[end].glyph != nullptr) ++end;
        const std::size_t count = end - begin;
        for (std::size_t index = begin; index < end; ++index) {
            if (count == 1U) {
                contextual_tokens[index].context = profile::GlyphContext::isolated;
            } else if (index == begin) {
                contextual_tokens[index].context = profile::GlyphContext::initial;
            } else if (index + 1U == end) {
                contextual_tokens[index].context = profile::GlyphContext::final;
            } else {
                contextual_tokens[index].context = profile::GlyphContext::medial;
            }
        }
        begin = end;
    }

    std::vector<PreparedGlyph> prepared;
    prepared.reserve(contextual_tokens.size());
    for (std::size_t index = 0U; index < contextual_tokens.size();) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return std::unexpected{cancelled.error()};
        }
        const Token& token = contextual_tokens[index];
        const LigatureTrieNode* match = nullptr;
        std::size_t match_count = 0U;
        if (token.glyph != nullptr) {
            const LigatureTrieNode* node = &ligature_trie;
            for (std::size_t offset = 0U;
                 offset < 32U && index + offset < contextual_tokens.size(); ++offset) {
                const auto& candidate = contextual_tokens[index + offset];
                if (candidate.glyph == nullptr) break;
                const auto child = node->children.find(candidate.key);
                if (child == node->children.end()) break;
                node = child->second.get();
                if (node->ligature != nullptr) {
                    match = node;
                    match_count = offset + 1U;
                }
            }
        }
        if (match != nullptr) {
            const auto ligature = prepare_ligature(*match->ligature, contextual_tokens, index,
                                                   settings, units_per_em, random, stop_token);
            if (!ligature) return std::unexpected{ligature.error()};
            prepared.push_back(*ligature);
            index += match_count;
        } else {
            const auto glyph = prepare_glyph(token, settings, units_per_em, random, index, stop_token);
            if (!glyph) return std::unexpected{glyph.error()};
            prepared.push_back(*glyph);
            ++index;
        }
    }

    std::vector<PreparedGlyph> expanded;
    expanded.reserve(prepared.size());
    for (const auto& item : prepared) {
        if (item.kind != SceneItemKind::ligature || item.advance_mm <= available_width_mm) {
            expanded.push_back(item);
            continue;
        }
        for (std::size_t offset = 0U; offset < item.source_token_count; ++offset) {
            const std::size_t token_index = item.source_token_begin + offset;
            const auto glyph = prepare_glyph(contextual_tokens[token_index], settings,
                                             units_per_em, random, token_index, stop_token);
            if (!glyph) return std::unexpected{glyph.error()};
            expanded.push_back(*glyph);
        }
    }
    align_word_anchors(expanded, units_per_em, settings.em_size_mm, max_join_correction_mm);
    return expanded;
}

[[nodiscard]] geometry::Bounds combine_bounds(geometry::Bounds lhs, const geometry::Bounds rhs) noexcept
{
    if (rhs.empty) {
        return lhs;
    }
    if (lhs.empty) {
        return rhs;
    }
    lhs.min_x = std::min(lhs.min_x, rhs.min_x);
    lhs.min_y = std::min(lhs.min_y, rhs.min_y);
    lhs.max_x = std::max(lhs.max_x, rhs.max_x);
    lhs.max_y = std::max(lhs.max_y, rhs.max_y);
    return lhs;
}

[[nodiscard]] Result<SceneItem> materialize_glyph(const PreparedGlyph& glyph,
                                                  const profile::ProfileSnapshot& source_profile,
                                                  const GenerationSettings& settings,
                                                  const double x_mm,
                                                  const double baseline_y_mm,
                                                  const std::stop_token stop_token)
{
    SceneItem item;
    item.kind = glyph.kind;
    item.glyph_key = glyph.key;
    item.variant_id = glyph.variant == nullptr ? std::string{} : glyph.variant->id;
    item.ligature_id = glyph.ligature_id;
    item.placeholder_label = glyph.missing ? "Missing glyph: " + glyph.key : std::string{};
    item.source_range = glyph.source_range;
    item.baseline_mm = geometry::Point{x_mm, baseline_y_mm};
    item.advance_mm = glyph.advance_mm;
    if (glyph.missing) {
        return item;
    }

    const double units_scale = settings.em_size_mm * glyph.scale /
                               static_cast<double>(source_profile.metrics.units_per_em);
    const double baseline = glyph.variant->baseline;
    const geometry::AffineTransform transform{
        units_scale,
        0.0,
        units_scale * glyph.shear,
        units_scale,
        x_mm - units_scale * glyph.shear * baseline,
        baseline_y_mm - units_scale * baseline,
    };
    item.paths_mm.reserve(glyph.variant->paths.size());
    for (const auto& source_path : glyph.variant->paths) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return std::unexpected{cancelled.error()};
        }
        auto transformed = geometry::transform_styled_path(source_path, transform);
        if (!transformed) {
            return std::unexpected{transformed.error()};
        }
        auto bounds = geometry::styled_path_bounds(*transformed);
        if (!bounds) {
            return std::unexpected{bounds.error()};
        }
        item.bounds_mm = combine_bounds(item.bounds_mm, *bounds);
        item.paths_mm.push_back(std::move(*transformed));
    }
    return item;
}

[[nodiscard]] SourceRange range_for_word(const std::vector<PreparedGlyph>& word)
{
    if (word.empty()) {
        return {};
    }
    const std::size_t begin = word.front().source_range.byte_offset;
    std::size_t end = begin;
    for (const auto& glyph : word) {
        end = std::max(end, glyph.source_range.byte_offset + glyph.source_range.byte_length);
    }
    return SourceRange{begin, end - begin};
}

} // namespace

std::string_view diagnostic_code_name(const DiagnosticCode code) noexcept
{
    switch (code) {
    case DiagnosticCode::missing_glyph: return "MISSING_GLYPH";
    case DiagnosticCode::unsupported_script: return "UNSUPPORTED_SCRIPT";
    case DiagnosticCode::unsupported_control: return "UNSUPPORTED_CONTROL";
    case DiagnosticCode::word_split: return "WORD_SPLIT";
    case DiagnosticCode::page_overflow: return "PAGE_OVERFLOW";
    }
    return "UNKNOWN";
}

std::string_view diagnostic_severity_name(const DiagnosticSeverity severity) noexcept
{
    switch (severity) {
    case DiagnosticSeverity::warning: return "warning";
    case DiagnosticSeverity::error: return "error";
    }
    return "unknown";
}

Result<void> validate_generation_settings(const GenerationSettings& settings)
{
    if (!valid_settings(settings)) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "generation settings are invalid or exceed engine limits")};
    }
    return {};
}

Result<GenerationResult> generate(const std::string_view source_text,
                                  const profile::ProfileSnapshot& source_profile,
                                  const GenerationSettings& settings,
                                  const std::stop_token stop_token)
{
    if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
        return std::unexpected{cancelled.error()};
    }
    if (const auto valid = validate_generation_settings(settings); !valid) {
        return std::unexpected{valid.error()};
    }
    if (source_text.size() > settings.max_input_bytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "UTF-8 input exceeds configured engine byte limit")};
    }
    if (const auto bounded = check_profile_resource_limits(source_profile, stop_token); !bounded) {
        return std::unexpected{bounded.error()};
    }
    if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
        return std::unexpected{cancelled.error()};
    }
    if (const auto valid = profile::validate_snapshot(source_profile); !valid) {
        return std::unexpected{valid.error()};
    }
    GenerationSettings composition_settings = settings;
    double max_join_correction_mm = 0.0;
    if (settings.cursive_preset_id) {
        const auto preset = std::ranges::find(source_profile.presets, *settings.cursive_preset_id,
                                              &profile::CursivePreset::id);
        if (preset == source_profile.presets.end()) {
            return std::unexpected{make_error(ErrorCode::invalid_argument,
                                              "selected cursive preset is missing from the profile")};
        }
        composition_settings.min_scale = preset->min_scale;
        composition_settings.max_scale = preset->max_scale;
        composition_settings.min_shear = preset->min_shear;
        composition_settings.max_shear = preset->max_shear;
        composition_settings.min_tracking_mm = preset->min_tracking_em * settings.em_size_mm;
        composition_settings.max_tracking_mm = preset->max_tracking_em * settings.em_size_mm;
        max_join_correction_mm = preset->max_join_correction_em * settings.em_size_mm;
    }
    auto trie = make_glyph_trie(source_profile, stop_token);
    if (!trie) {
        return std::unexpected{trie.error()};
    }
    auto ligature_trie = make_ligature_trie(source_profile, stop_token);
    if (!ligature_trie) return std::unexpected{ligature_trie.error()};
    const auto normalized = unicode::normalize_graphemes(source_text);
    if (!normalized) {
        return std::unexpected{normalized.error()};
    }
    if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
        return std::unexpected{cancelled.error()};
    }

    std::vector<Diagnostic> diagnostics;
    auto tokens = tokenize(*normalized, *trie, diagnostics, settings.max_glyphs,
                           settings.max_tokens, stop_token);
    if (!tokens) {
        return std::unexpected{tokens.error()};
    }

    auto scene = std::make_shared<Scene>();
    scene->source_text = std::string{source_text};
    scene->profile_id = source_profile.id;
    scene->profile_content_hash = source_profile.content_hash;
    scene->seed = settings.seed;
    scene->algorithm_version = settings.algorithm_version;
    scene->disclosure_text = std::string{kDisclosure};
    scene->cursive_preset_id = settings.cursive_preset_id;
    scene->pages.push_back(Page{1U, settings.page_width_mm, settings.page_height_mm, {}, {}});

    const double content_left = settings.margin_left_mm;
    const double content_right = settings.page_width_mm - settings.margin_right_mm;
    const double content_bottom = settings.page_height_mm - settings.margin_bottom_mm;
    const double units_per_em = static_cast<double>(source_profile.metrics.units_per_em);
    const double ascender_mm = source_profile.metrics.ascender * settings.em_size_mm / units_per_em;
    const double descender_mm = source_profile.metrics.descender * settings.em_size_mm / units_per_em;
    const double space_advance = settings.em_size_mm * settings.space_width_em;
    const double tab_width = space_advance * static_cast<double>(settings.tab_columns);
    double cursor_x = content_left;
    double baseline_y = settings.margin_top_mm + ascender_mm;
    bool line_has_content = false;
    Pcg32 random{settings.seed};
    std::uint64_t next_placement_id = 1U;

    const auto add_page = [&]() -> Result<void> {
        if (scene->pages.size() >= settings.max_pages) {
            return std::unexpected{make_error(ErrorCode::resource_limit, "generation exceeded the configured page limit")};
        }
        scene->pages.push_back(Page{scene->pages.size() + 1U, settings.page_width_mm,
                                    settings.page_height_mm, {}, {}});
        cursor_x = content_left;
        baseline_y = settings.margin_top_mm + ascender_mm;
        line_has_content = false;
        return {};
    };
    const auto next_line = [&]() -> Result<void> {
        const double next_baseline = baseline_y + settings.line_height_mm;
        if (next_baseline + descender_mm > content_bottom) {
            return add_page();
        }
        baseline_y = next_baseline;
        cursor_x = content_left;
        line_has_content = false;
        return {};
    };

    std::size_t token_index = 0;
    std::size_t placed_glyphs = 0;
    std::vector<Token> pending_spaces;
    while (token_index < tokens->size()) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return std::unexpected{cancelled.error()};
        }
        if ((*tokens)[token_index].kind == TokenKind::line_break) {
            pending_spaces.clear();
            ++token_index;
            // A final line break does not allocate an otherwise empty page.
            if (token_index < tokens->size()) {
                if (const auto moved = next_line(); !moved) {
                    return std::unexpected{moved.error()};
                }
            }
            continue;
        }
        if ((*tokens)[token_index].kind == TokenKind::space || (*tokens)[token_index].kind == TokenKind::tab) {
            pending_spaces.push_back((*tokens)[token_index]);
            ++token_index;
            continue;
        }

        const std::size_t word_token_begin = token_index;
        while (token_index < tokens->size() && (*tokens)[token_index].kind == TokenKind::glyph) {
            if (++placed_glyphs > settings.max_glyphs) {
                return std::unexpected{make_error(ErrorCode::resource_limit, "prepared glyph count exceeds configured engine limit")};
            }
            ++token_index;
        }
        if (word_token_begin == token_index) {
            continue;
        }
        const std::size_t source_word_token_count = token_index - word_token_begin;
        const std::span<Token> source_word_tokens{
            tokens->data() + static_cast<std::ptrdiff_t>(word_token_begin), source_word_token_count};
        const double available = content_right - content_left;
        auto prepared_word = prepare_word(source_word_tokens, *ligature_trie,
                                          composition_settings, source_profile.metrics.units_per_em,
                                          random, available, max_join_correction_mm, stop_token);
        if (!prepared_word) return std::unexpected{prepared_word.error()};
        std::vector<PreparedGlyph>& word = *prepared_word;

        double gap = 0.0;
        for (const auto& whitespace : pending_spaces) {
            if (whitespace.kind == TokenKind::space) {
                gap += space_advance * static_cast<double>(whitespace.repeat_count);
            } else if (tab_width > 0.0) {
                for (std::size_t repeat = 0; repeat < whitespace.repeat_count; ++repeat) {
                    const double relative = cursor_x + gap - content_left;
                    const double stop = (std::floor(relative / tab_width) + 1.0) * tab_width;
                    gap = content_left + stop - cursor_x;
                }
            }
        }
        pending_spaces.clear();

        double word_width = 0.0;
        for (std::size_t index = 0; index < word.size(); ++index) {
            word_width += word[index].advance_mm + word[index].join_dx_mm;
            if (index + 1U < word.size() && word[index].advance_mm > 0.0) {
                if (word[index].advance_mm + word[index].tracking_after <= 0.0) {
                    return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                      "tracking range collapses a positive glyph advance")};
                }
                word_width += word[index].tracking_after;
            }
        }
        if (line_has_content && cursor_x + gap + word_width > content_right) {
            if (const auto moved = next_line(); !moved) {
                return std::unexpected{moved.error()};
            }
            gap = 0.0;
        }

        const bool overlong = word_width > available;
        if (overlong) {
            if (line_has_content || cursor_x > content_left) {
                if (const auto moved = next_line(); !moved) {
                    return std::unexpected{moved.error()};
                }
            }
            add_diagnostic(diagnostics, DiagnosticCode::word_split, DiagnosticSeverity::warning,
                           range_for_word(word), "An overlong word was split at authored glyph boundaries.");
        } else {
            if (!line_has_content && cursor_x + gap + word_width > content_right) {
                if (const auto moved = next_line(); !moved) {
                    return std::unexpected{moved.error()};
                }
                gap = 0.0;
            }
            cursor_x += gap;
        }

        double baseline_offset_mm = 0.0;
        for (std::size_t glyph_index = 0; glyph_index < word.size(); ++glyph_index) {
            if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
                return std::unexpected{cancelled.error()};
            }
            auto& glyph = word[glyph_index];
            double join_dx_mm = glyph.join_dx_mm;
            double join_dy_mm = glyph.join_dy_mm;
            const bool wrapped_before_glyph = overlong && glyph.advance_mm <= available &&
                cursor_x + join_dx_mm + glyph.advance_mm > content_right && line_has_content;
            if (wrapped_before_glyph) {
                if (const auto moved = next_line(); !moved) {
                    return std::unexpected{moved.error()};
                }
                baseline_offset_mm = 0.0;
                join_dx_mm = 0.0;
                join_dy_mm = 0.0;
            }
            cursor_x += join_dx_mm;
            baseline_offset_mm += join_dy_mm;
            auto item = materialize_glyph(glyph, source_profile, composition_settings,
                                          cursor_x, baseline_y + baseline_offset_mm, stop_token);
            if (!item) {
                return std::unexpected{item.error()};
            }
            if (glyph.advance_mm > available || cursor_x < 0.0 || cursor_x + glyph.advance_mm > settings.page_width_mm) {
                add_diagnostic(diagnostics, DiagnosticCode::page_overflow, DiagnosticSeverity::error,
                               glyph.source_range, "Glyph advance extends beyond the usable page width.");
            }
            if (!item->bounds_mm.empty && (item->bounds_mm.min_x < 0.0 || item->bounds_mm.min_y < 0.0 ||
                                           item->bounds_mm.max_x > settings.page_width_mm ||
                                           item->bounds_mm.max_y > settings.page_height_mm)) {
                add_diagnostic(diagnostics, DiagnosticCode::page_overflow, DiagnosticSeverity::error,
                               glyph.source_range, "Transformed ink extends beyond the physical page bounds.");
            }
            if (next_placement_id == 0U) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "scene placement ID space is exhausted")};
            }
            item->placement_id = next_placement_id++;
            scene->pages.back().ink_bounds_mm = combine_bounds(scene->pages.back().ink_bounds_mm, item->bounds_mm);
            scene->pages.back().items.push_back(std::move(*item));
            line_has_content = true;
            cursor_x += glyph.advance_mm;
            if (glyph_index + 1U < word.size() && glyph.advance_mm > 0.0) {
                cursor_x += glyph.tracking_after;
            }
        }
    }

    if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
        return std::unexpected{cancelled.error()};
    }

    const bool export_allowed = std::ranges::none_of(diagnostics, [](const Diagnostic& diagnostic) {
        return diagnostic.severity == DiagnosticSeverity::error;
    });
    return GenerationResult{std::shared_ptr<const Scene>{std::move(scene)}, std::move(diagnostics), export_allowed};
}

} // namespace hw::engine
