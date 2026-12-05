#pragma once

#include "hw/domain/result.hpp"
#include "hw/profile/profile.hpp"

#include <cstdint>
#include <memory>
#include <string_view>

namespace hw::application {

class ProfileEditSession final {
public:
    [[nodiscard]] static domain::Result<ProfileEditSession> begin(
        std::shared_ptr<const profile::ProfileSnapshot> base_snapshot);

    [[nodiscard]] const profile::ProfileSnapshot& draft() const noexcept;
    [[nodiscard]] std::uint64_t base_revision() const noexcept;

    // Atomically adopts an externally validated transaction draft for the same base revision.
    [[nodiscard]] domain::Result<void> replace_draft(profile::ProfileSnapshot candidate);

    [[nodiscard]] domain::Result<void> replace_variant(
        std::string_view glyph_key, std::string_view variant_id, profile::GlyphVariant value);
    [[nodiscard]] domain::Result<void> add_variant(
        std::string_view glyph_key, profile::GlyphVariant value);
    [[nodiscard]] domain::Result<void> remove_variant(
        std::string_view glyph_key, std::string_view variant_id);
    [[nodiscard]] domain::Result<void> add_glyph(
        std::string glyph_key, profile::GlyphVariant first_variant);
    [[nodiscard]] domain::Result<void> remove_glyph(
        std::string_view glyph_key, std::string_view sole_variant_id);
    [[nodiscard]] domain::Result<void> add_ligature(profile::LigatureDefinition value);
    [[nodiscard]] domain::Result<void> replace_ligature(
        std::string_view ligature_id, profile::LigatureDefinition value);
    [[nodiscard]] domain::Result<void> remove_ligature(std::string_view ligature_id);

    [[nodiscard]] domain::Result<profile::ProfileSnapshot> next_revision() const;

private:
    ProfileEditSession(std::shared_ptr<const profile::ProfileSnapshot> base_snapshot,
                       profile::ProfileSnapshot draft);

    std::shared_ptr<const profile::ProfileSnapshot> base_snapshot_;
    profile::ProfileSnapshot draft_;
};

} // namespace hw::application
