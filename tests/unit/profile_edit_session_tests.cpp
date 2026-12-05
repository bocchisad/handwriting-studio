#include "hw/application/profile_edit_session.hpp"

#include "hw/io/profile_loader.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

using hw::application::ProfileEditSession;
using hw::domain::ErrorCode;
using hw::profile::GlyphVariant;
using hw::profile::ProfileSnapshot;

[[nodiscard]] std::shared_ptr<const ProfileSnapshot> load_profile_fixture()
{
    const auto path = std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic-generation-profile";
    const auto loaded = hw::io::load_profile(path);
    if (!loaded) {
        throw std::runtime_error(loaded.error().message);
    }
    return *loaded;
}

[[nodiscard]] const GlyphVariant& find_variant(const ProfileSnapshot& snapshot,
                                               const std::string& glyph_key,
                                               const std::string& variant_id)
{
    for (const auto& glyph : snapshot.glyphs) {
        if (glyph.key != glyph_key) continue;
        for (const auto& variant : glyph.variants) {
            if (variant.id == variant_id) return variant;
        }
    }
    throw std::runtime_error("fixture variant is missing");
}

[[nodiscard]] std::size_t variant_count(const ProfileSnapshot& snapshot, const std::string& glyph_key)
{
    for (const auto& glyph : snapshot.glyphs) {
        if (glyph.key == glyph_key) return glyph.variants.size();
    }
    throw std::runtime_error("fixture glyph is missing");
}

TEST(ProfileEditSessionTests, ReplacesAddsAndRemovesVariantsWithoutMutatingTheBase)
{
    const auto base = load_profile_fixture();
    auto session = ProfileEditSession::begin(base);
    ASSERT_TRUE(session) << session.error().message;
    const GlyphVariant original = find_variant(*base, "a", "001");

    GlyphVariant replacement = original;
    replacement.advance += 25.0;
    ASSERT_TRUE(session->replace_variant("a", "001", replacement));
    EXPECT_EQ(find_variant(session->draft(), "a", "001").advance, original.advance + 25.0);
    EXPECT_EQ(find_variant(*base, "a", "001").advance, original.advance);

    GlyphVariant added = original;
    added.id = "session-added";
    ASSERT_TRUE(session->add_variant("a", added));
    EXPECT_EQ(variant_count(session->draft(), "a"), variant_count(*base, "a") + 1U);
    EXPECT_EQ(find_variant(session->draft(), "a", "session-added").paths.size(), original.paths.size());

    ASSERT_TRUE(session->remove_variant("a", "session-added"));
    EXPECT_THROW((void)find_variant(session->draft(), "a", "session-added"), std::runtime_error);
    EXPECT_EQ(find_variant(*base, "a", "001").advance, original.advance);
}

TEST(ProfileEditSessionTests, ReplacesDraftAtomicallyOnlyForItsOriginalProfileRevision)
{
    const auto base = load_profile_fixture();
    auto session = ProfileEditSession::begin(base);
    ASSERT_TRUE(session);
    auto replacement = session->draft();
    replacement.glyphs.front().variants.front().advance += 17.0;

    ASSERT_TRUE(session->replace_draft(replacement));
    EXPECT_EQ(session->draft().glyphs.front().variants.front().advance,
              replacement.glyphs.front().variants.front().advance);
    EXPECT_EQ(base->glyphs.front().variants.front().advance,
              replacement.glyphs.front().variants.front().advance - 17.0);

    auto wrong_revision = replacement;
    ++wrong_revision.revision;
    const auto rejected = session->replace_draft(std::move(wrong_revision));
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, hw::domain::ErrorCode::invalid_argument);
    EXPECT_EQ(session->draft().glyphs.front().variants.front().advance,
              replacement.glyphs.front().variants.front().advance);
}

TEST(ProfileEditSessionTests, RejectsDuplicateAndMissingVariantOperations)
{
    auto session = ProfileEditSession::begin(load_profile_fixture());
    ASSERT_TRUE(session);
    const GlyphVariant original = find_variant(session->draft(), "a", "001");

    const auto duplicate = session->add_variant("a", original);
    const auto missing_replace = session->replace_variant("missing", "001", original);
    const auto missing_remove = session->remove_variant("a", "does-not-exist");

    ASSERT_FALSE(duplicate);
    EXPECT_EQ(duplicate.error().code, ErrorCode::duplicate_id);
    ASSERT_FALSE(missing_replace);
    EXPECT_EQ(missing_replace.error().code, ErrorCode::invalid_profile);
    ASSERT_FALSE(missing_remove);
    EXPECT_EQ(missing_remove.error().code, ErrorCode::invalid_profile);
    EXPECT_EQ(find_variant(session->draft(), "a", "001").advance, original.advance);
}

TEST(ProfileEditSessionTests, AddsAndRemovesANewGlyphTransactionally)
{
    const auto base = load_profile_fixture();
    auto session = ProfileEditSession::begin(base);
    ASSERT_TRUE(session);
    GlyphVariant variant = find_variant(session->draft(), "a", "001");
    variant.id = "new-glyph-variant";

    ASSERT_TRUE(session->add_glyph("Ж", variant));
    const auto added = std::ranges::find(session->draft().glyphs, "Ж", &hw::profile::Glyph::key);
    ASSERT_NE(added, session->draft().glyphs.end());
    ASSERT_EQ(added->variants.size(), 1U);
    EXPECT_EQ(added->variants.front().id, "new-glyph-variant");
    EXPECT_EQ(std::ranges::find(base->glyphs, "Ж", &hw::profile::Glyph::key), base->glyphs.end());

    ASSERT_TRUE(session->remove_glyph("Ж", "new-glyph-variant"));
    EXPECT_EQ(std::ranges::find(session->draft().glyphs, "Ж", &hw::profile::Glyph::key),
              session->draft().glyphs.end());
    EXPECT_EQ(base->glyphs.size(), session->draft().glyphs.size());
}

TEST(ProfileEditSessionTests, RejectsDuplicateGlyphAndUnsafeGlyphRemoval)
{
    auto session = ProfileEditSession::begin(load_profile_fixture());
    ASSERT_TRUE(session);
    GlyphVariant variant = find_variant(session->draft(), "a", "001");
    variant.id = "new-glyph-variant";

    const auto duplicate = session->add_glyph("a", variant);
    const auto remove_existing = session->remove_glyph("a", "001");
    ASSERT_FALSE(duplicate);
    EXPECT_EQ(duplicate.error().code, ErrorCode::duplicate_id);
    ASSERT_FALSE(remove_existing);
    EXPECT_EQ(remove_existing.error().code, ErrorCode::invalid_profile);
    EXPECT_EQ(variant_count(session->draft(), "a"), variant_count(*load_profile_fixture(), "a"));
}

TEST(ProfileEditSessionTests, EmptyVariantIsRejectedWithoutChangingTheDraft)
{
    auto session = ProfileEditSession::begin(load_profile_fixture());
    ASSERT_TRUE(session);
    const auto original_count = variant_count(session->draft(), "a");
    GlyphVariant empty;
    empty.id = "empty";
    empty.advance = 500.0;
    empty.baseline = 800.0;

    const auto added = session->add_variant("a", std::move(empty));

    ASSERT_FALSE(added);
    EXPECT_EQ(added.error().code, ErrorCode::invalid_profile);
    EXPECT_EQ(variant_count(session->draft(), "a"), original_count);
}

TEST(ProfileEditSessionTests, InvalidPathEditLeavesTheDraftUnchanged)
{
    auto session = ProfileEditSession::begin(load_profile_fixture());
    ASSERT_TRUE(session);
    const GlyphVariant original = find_variant(session->draft(), "a", "001");
    GlyphVariant invalid = original;
    invalid.paths.front().path.commands = {hw::geometry::LineTo{{2.0, 3.0}}};

    const auto replaced = session->replace_variant("a", "001", std::move(invalid));

    ASSERT_FALSE(replaced);
    EXPECT_EQ(replaced.error().code, ErrorCode::invalid_geometry);
    EXPECT_EQ(find_variant(session->draft(), "a", "001").paths.front().path.commands.size(),
              original.paths.front().path.commands.size());
}

TEST(ProfileEditSessionTests, RejectsAggregatePerGlyphPathCommandLimitWithoutChangingTheDraft)
{
    auto session = ProfileEditSession::begin(load_profile_fixture());
    ASSERT_TRUE(session);
    const auto glyph = std::ranges::find(session->draft().glyphs, std::string{"a"},
                                         &hw::profile::Glyph::key);
    ASSERT_NE(glyph, session->draft().glyphs.end());
    ASSERT_FALSE(glyph->variants.empty());
    const auto original = glyph->variants.front();
    const auto count_commands = [](const GlyphVariant& variant) {
        std::size_t count{};
        for (const auto& path : variant.paths) count += path.path.commands.size();
        return count;
    };
    std::size_t glyph_commands{};
    for (const auto& variant : glyph->variants) glyph_commands += count_commands(variant);
    const std::size_t replaced_commands = count_commands(original);
    const std::size_t max_commands = hw::geometry::GeometryLimits{}.max_commands;
    ASSERT_LE(glyph_commands, max_commands);
    ASSERT_GT(replaced_commands, 0U);
    const std::size_t other_commands = glyph_commands - replaced_commands;
    ASSERT_LT(other_commands, max_commands);

    const std::size_t replacement_commands = max_commands - other_commands + 1U;
    ASSERT_LE(replacement_commands, max_commands);
    hw::geometry::StyledPath oversized_glyph_path;
    oversized_glyph_path.paint = original.paths.front().paint;
    oversized_glyph_path.path.commands.reserve(replacement_commands);
    oversized_glyph_path.path.commands.emplace_back(hw::geometry::MoveTo{{0.0, 0.0}});
    for (std::size_t index = 1; index < replacement_commands; ++index) {
        const bool odd = index % 2U != 0U;
        oversized_glyph_path.path.commands.emplace_back(
            hw::geometry::LineTo{{odd ? 100.0 : 0.0, odd ? 100.0 : 0.0}});
    }
    auto replacement = original;
    replacement.paths = {std::move(oversized_glyph_path)};

    const auto rejected = session->replace_variant("a", original.id, std::move(replacement));

    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, ErrorCode::resource_limit);
    const auto unchanged = std::ranges::find(session->draft().glyphs, std::string{"a"},
                                             &hw::profile::Glyph::key);
    ASSERT_NE(unchanged, session->draft().glyphs.end());
    const auto unchanged_variant = std::ranges::find(unchanged->variants, original.id,
                                                      &GlyphVariant::id);
    ASSERT_NE(unchanged_variant, unchanged->variants.end());
    EXPECT_EQ(count_commands(*unchanged_variant), replaced_commands);
}

TEST(ProfileEditSessionTests, AddsReplacesAndRemovesLigaturesTransactionally)
{
    auto session = ProfileEditSession::begin(load_profile_fixture());
    ASSERT_TRUE(session);
    const auto glyph = std::ranges::find(session->draft().glyphs, std::string{"a"},
                                         &hw::profile::Glyph::key);
    ASSERT_NE(glyph, session->draft().glyphs.end());
    ASSERT_FALSE(glyph->variants.empty());
    auto variant = glyph->variants.front();
    variant.id = "ab-001";
    variant.contexts.clear();
    hw::profile::LigatureDefinition ligature{
        .id = "ab",
        .sequence = {"a", "b"},
        .variants = {variant},
    };

    ASSERT_TRUE(session->add_ligature(ligature));
    ASSERT_EQ(session->draft().ligatures.size(), 1U);
    EXPECT_EQ(session->draft().ligatures.front().id, "ab");

    auto replacement = ligature;
    replacement.variants.front().advance += 25.0;
    ASSERT_TRUE(session->replace_ligature("ab", replacement));
    EXPECT_EQ(session->draft().ligatures.front().variants.front().advance,
              variant.advance + 25.0);

    ASSERT_TRUE(session->remove_ligature("ab"));
    EXPECT_TRUE(session->draft().ligatures.empty());
}

TEST(ProfileEditSessionTests, RejectedLigatureEditsLeaveTheDraftUnchanged)
{
    auto session = ProfileEditSession::begin(load_profile_fixture());
    ASSERT_TRUE(session);
    const auto glyph = std::ranges::find(session->draft().glyphs, std::string{"a"},
                                         &hw::profile::Glyph::key);
    ASSERT_NE(glyph, session->draft().glyphs.end());
    ASSERT_FALSE(glyph->variants.empty());
    auto variant = glyph->variants.front();
    variant.id = "aa-001";
    variant.contexts.clear();
    const hw::profile::LigatureDefinition ligature{
        .id = "aa",
        .sequence = {"a", "a"},
        .variants = {variant},
    };
    ASSERT_TRUE(session->add_ligature(ligature));
    const auto original = session->draft().ligatures.front();

    auto duplicate = ligature;
    duplicate.id = "another-aa";
    const auto rejected_add = session->add_ligature(std::move(duplicate));
    ASSERT_FALSE(rejected_add);
    EXPECT_EQ(rejected_add.error().code, ErrorCode::duplicate_id);
    EXPECT_EQ(session->draft().ligatures.size(), 1U);

    auto invalid = original;
    invalid.variants.front().paths.front().path.commands = {hw::geometry::LineTo{{2.0, 3.0}}};
    const auto rejected_replace = session->replace_ligature("aa", std::move(invalid));
    ASSERT_FALSE(rejected_replace);
    EXPECT_EQ(rejected_replace.error().code, ErrorCode::invalid_geometry);
    EXPECT_EQ(session->draft().ligatures.front().variants.front().paths.front().path.commands.size(),
              original.variants.front().paths.front().path.commands.size());

    auto changed_id = original;
    changed_id.id = "renamed";
    const auto rejected_id_change = session->replace_ligature("aa", std::move(changed_id));
    ASSERT_FALSE(rejected_id_change);
    EXPECT_EQ(rejected_id_change.error().code, ErrorCode::invalid_argument);

    const auto missing_remove = session->remove_ligature("missing");
    ASSERT_FALSE(missing_remove);
    EXPECT_EQ(missing_remove.error().code, ErrorCode::invalid_profile);
    EXPECT_EQ(session->draft().ligatures.front().id, "aa");
}

TEST(ProfileEditSessionTests, PreparesOneNewRevisionAndRetainsImmutableBaseSnapshot)
{
    const auto base = load_profile_fixture();
    auto session = ProfileEditSession::begin(base);
    ASSERT_TRUE(session);
    GlyphVariant edited = find_variant(session->draft(), "a", "001");
    edited.baseline -= 10.0;
    ASSERT_TRUE(session->replace_variant("a", "001", edited));

    const auto next = session->next_revision();

    ASSERT_TRUE(next) << next.error().message;
    EXPECT_EQ(next->revision, base->revision + 1U);
    EXPECT_EQ(next->id, base->id);
    EXPECT_EQ(next->metrics.baseline, base->metrics.baseline);
    EXPECT_EQ(find_variant(*next, "a", "001").baseline, edited.baseline);
    EXPECT_EQ(find_variant(*base, "a", "001").baseline,
              find_variant(session->draft(), "a", "001").baseline + 10.0);
    EXPECT_EQ(base->revision, 1U);
}

TEST(ProfileEditSessionTests, RejectsRevisionOverflow)
{
    auto mutable_base = std::make_shared<ProfileSnapshot>(*load_profile_fixture());
    mutable_base->revision = std::numeric_limits<std::uint64_t>::max();
    auto session = ProfileEditSession::begin(mutable_base);
    ASSERT_TRUE(session);

    const auto next = session->next_revision();

    ASSERT_FALSE(next);
    EXPECT_EQ(next.error().code, ErrorCode::resource_limit);
    EXPECT_EQ(mutable_base->revision, std::numeric_limits<std::uint64_t>::max());
}

} // namespace
