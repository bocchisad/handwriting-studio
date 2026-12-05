#include "hw/application/profile_edit_session.hpp"

#include <algorithm>
#include <limits>
#include <new>
#include <string>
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

[[nodiscard]] profile::Glyph* find_glyph(profile::ProfileSnapshot& snapshot,
                                         const std::string_view key) noexcept
{
    const auto found = std::ranges::find(snapshot.glyphs, key, &profile::Glyph::key);
    return found == snapshot.glyphs.end() ? nullptr : &*found;
}

[[nodiscard]] Result<void> validate_candidate(const profile::ProfileSnapshot& candidate)
{
    return profile::validate_snapshot(candidate);
}

} // namespace

ProfileEditSession::ProfileEditSession(
    std::shared_ptr<const profile::ProfileSnapshot> base_snapshot,
    profile::ProfileSnapshot draft)
    : base_snapshot_{std::move(base_snapshot)}, draft_{std::move(draft)}
{
}

Result<ProfileEditSession> ProfileEditSession::begin(
    std::shared_ptr<const profile::ProfileSnapshot> base_snapshot)
{
    if (!base_snapshot) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          "profile edit session requires a profile snapshot")};
    }
    if (const auto valid = profile::validate_snapshot(*base_snapshot); !valid) {
        return std::unexpected{valid.error()};
    }
    try {
        return ProfileEditSession{base_snapshot, *base_snapshot};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to copy profile into edit session")};
    }
}

const profile::ProfileSnapshot& ProfileEditSession::draft() const noexcept
{
    return draft_;
}

std::uint64_t ProfileEditSession::base_revision() const noexcept
{
    return base_snapshot_->revision;
}

Result<void> ProfileEditSession::replace_draft(profile::ProfileSnapshot candidate)
{
    if (candidate.id != base_snapshot_->id || candidate.revision != base_snapshot_->revision) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "replacement draft must preserve the profile ID and base revision")};
    }
    if (const auto valid = validate_candidate(candidate); !valid) {
        return std::unexpected{valid.error()};
    }
    draft_ = std::move(candidate);
    return {};
}

Result<void> ProfileEditSession::replace_variant(const std::string_view glyph_key,
                                                 const std::string_view variant_id,
                                                 profile::GlyphVariant value)
{
    auto* glyph = find_glyph(draft_, glyph_key);
    if (glyph == nullptr) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          "cannot edit a variant for a missing glyph key")};
    }
    const auto found = std::ranges::find(glyph->variants, variant_id, &profile::GlyphVariant::id);
    if (found == glyph->variants.end()) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          "cannot replace a missing glyph variant")};
    }
    if (value.id != variant_id) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "replacing a glyph variant cannot change its stable ID")};
    }

    try {
        profile::ProfileSnapshot candidate = draft_;
        auto* candidate_glyph = find_glyph(candidate, glyph_key);
        const auto candidate_variant = std::ranges::find(
            candidate_glyph->variants, variant_id, &profile::GlyphVariant::id);
        *candidate_variant = std::move(value);
        if (const auto valid = validate_candidate(candidate); !valid) {
            return std::unexpected{valid.error()};
        }
        draft_ = std::move(candidate);
        return {};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to apply profile variant edit")};
    }
}

Result<void> ProfileEditSession::add_variant(const std::string_view glyph_key,
                                             profile::GlyphVariant value)
{
    if (find_glyph(draft_, glyph_key) == nullptr) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          "cannot add a variant for a missing glyph key")};
    }
    try {
        profile::ProfileSnapshot candidate = draft_;
        auto* glyph = find_glyph(candidate, glyph_key);
        glyph->variants.push_back(std::move(value));
        if (const auto valid = validate_candidate(candidate); !valid) {
            return std::unexpected{valid.error()};
        }
        draft_ = std::move(candidate);
        return {};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to add profile variant")};
    }
}

Result<void> ProfileEditSession::remove_variant(const std::string_view glyph_key,
                                                const std::string_view variant_id)
{
    const auto* glyph = find_glyph(draft_, glyph_key);
    if (glyph == nullptr || std::ranges::find(glyph->variants, variant_id,
                                               &profile::GlyphVariant::id) == glyph->variants.end()) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          "cannot remove a missing glyph variant")};
    }
    try {
        profile::ProfileSnapshot candidate = draft_;
        auto* candidate_glyph = find_glyph(candidate, glyph_key);
        const auto found = std::ranges::find(candidate_glyph->variants, variant_id,
                                             &profile::GlyphVariant::id);
        candidate_glyph->variants.erase(found);
        if (const auto valid = validate_candidate(candidate); !valid) {
            return std::unexpected{valid.error()};
        }
        draft_ = std::move(candidate);
        return {};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to remove profile variant")};
    }
}

Result<void> ProfileEditSession::add_glyph(std::string glyph_key,
                                           profile::GlyphVariant first_variant)
{
    if (glyph_key.empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "new glyph key cannot be empty")};
    }
    if (find_glyph(draft_, glyph_key) != nullptr) {
        return std::unexpected{make_error(ErrorCode::duplicate_id,
                                          "glyph key already exists in the profile")};
    }
    try {
        profile::ProfileSnapshot candidate = draft_;
        candidate.glyphs.push_back(profile::Glyph{std::move(glyph_key),
                                                   {std::move(first_variant)}});
        if (const auto valid = validate_candidate(candidate); !valid) {
            return std::unexpected{valid.error()};
        }
        draft_ = std::move(candidate);
        return {};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to add a glyph to the profile")};
    }
}

Result<void> ProfileEditSession::remove_glyph(const std::string_view glyph_key,
                                              const std::string_view sole_variant_id)
{
    const auto* glyph = find_glyph(draft_, glyph_key);
    if (glyph == nullptr || glyph->variants.size() != 1U ||
        glyph->variants.front().id != sole_variant_id) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          "only a newly added glyph with its sole variant can be removed")};
    }
    try {
        profile::ProfileSnapshot candidate = draft_;
        const auto found = std::ranges::find(candidate.glyphs, glyph_key, &profile::Glyph::key);
        candidate.glyphs.erase(found);
        if (const auto valid = validate_candidate(candidate); !valid) {
            return std::unexpected{valid.error()};
        }
        draft_ = std::move(candidate);
        return {};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to remove a newly added glyph")};
    }
}

Result<void> ProfileEditSession::add_ligature(profile::LigatureDefinition value)
{
    try {
        profile::ProfileSnapshot candidate = draft_;
        candidate.ligatures.push_back(std::move(value));
        if (const auto valid = validate_candidate(candidate); !valid) {
            return std::unexpected{valid.error()};
        }
        draft_ = std::move(candidate);
        return {};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to add a profile ligature")};
    }
}

Result<void> ProfileEditSession::replace_ligature(const std::string_view ligature_id,
                                                   profile::LigatureDefinition value)
{
    const auto existing = std::ranges::find(draft_.ligatures, ligature_id,
                                              &profile::LigatureDefinition::id);
    if (existing == draft_.ligatures.end()) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          "cannot replace a missing profile ligature")};
    }
    if (value.id != ligature_id) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "replacing a ligature cannot change its stable ID")};
    }
    try {
        profile::ProfileSnapshot candidate = draft_;
        const auto candidate_ligature = std::ranges::find(candidate.ligatures, ligature_id,
                                                           &profile::LigatureDefinition::id);
        *candidate_ligature = std::move(value);
        if (const auto valid = validate_candidate(candidate); !valid) {
            return std::unexpected{valid.error()};
        }
        draft_ = std::move(candidate);
        return {};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to replace a profile ligature")};
    }
}

Result<void> ProfileEditSession::remove_ligature(const std::string_view ligature_id)
{
    const auto existing = std::ranges::find(draft_.ligatures, ligature_id,
                                             &profile::LigatureDefinition::id);
    if (existing == draft_.ligatures.end()) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          "cannot remove a missing profile ligature")};
    }
    try {
        profile::ProfileSnapshot candidate = draft_;
        const auto candidate_ligature = std::ranges::find(candidate.ligatures, ligature_id,
                                                           &profile::LigatureDefinition::id);
        candidate.ligatures.erase(candidate_ligature);
        if (const auto valid = validate_candidate(candidate); !valid) {
            return std::unexpected{valid.error()};
        }
        draft_ = std::move(candidate);
        return {};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to remove a profile ligature")};
    }
}

Result<profile::ProfileSnapshot> ProfileEditSession::next_revision() const
{
    if (base_snapshot_->revision == std::numeric_limits<std::uint64_t>::max()) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "profile revision limit has been reached")};
    }
    try {
        profile::ProfileSnapshot candidate = draft_;
        candidate.revision = base_snapshot_->revision + 1U;
        if (const auto valid = validate_candidate(candidate); !valid) {
            return std::unexpected{valid.error()};
        }
        return candidate;
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to prepare profile revision")};
    }
}

} // namespace hw::application
