#include "hw/profile/profile.hpp"

#include <gtest/gtest.h>

#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace hw::profile {
namespace {

[[nodiscard]] ProfileSnapshot valid_snapshot()
{
    const geometry::StyledPath path{
        geometry::Path{{geometry::MoveTo{{10.0, 20.0}}, geometry::LineTo{{30.0, 40.0}}}},
        geometry::Paint{.stroke = geometry::StrokeStyle{
                            .color = geometry::Color{0x23, 0x45, 0x8e, 0xff},
                            .width = 3.0,
                            .line_cap = geometry::StrokeLineCap::round,
                            .line_join = geometry::StrokeLineJoin::round}}};
    const GlyphVariant variant{"001", GlyphKind::stroke, 530.0, 800.0, 1.0,
                               {GlyphContext::isolated, GlyphContext::initial}, {path}};
    return ProfileSnapshot{
        "eaa57f06-0580-4b48-953d-fc6d12ba0001",
        "Synthetic example",
        1,
        {"ru"},
        ProfileMetrics{1000, 800.0, 500.0, 700.0, 200.0},
        {Glyph{"а", {variant}}},
        std::string(64, 'a'),
    };
}

TEST(ProfileTests, AcceptsValidSyntheticProfileSnapshot)
{
    const auto result = validate_snapshot(valid_snapshot());

    EXPECT_TRUE(result.has_value());
}

TEST(ProfileTests, RejectsMetricValuesOutsideUnitsPerEm)
{
    auto snapshot = valid_snapshot();
    snapshot.metrics.baseline = 1001.0;

    const auto result = validate_snapshot(snapshot);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::invalid_profile);
}

TEST(ProfileTests, RejectsAscenderAndXHeightInconsistentWithBaseline)
{
    auto snapshot = valid_snapshot();
    snapshot.metrics.ascender = 801.0;

    const auto result = validate_snapshot(snapshot);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::invalid_profile);
}

TEST(ProfileTests, RejectsDuplicateGlyphKeys)
{
    auto snapshot = valid_snapshot();
    snapshot.glyphs.push_back(snapshot.glyphs.front());

    const auto result = validate_snapshot(snapshot);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::duplicate_id);
}

TEST(ProfileTests, RejectsDuplicateVariantIdsWithinOneGlyph)
{
    auto snapshot = valid_snapshot();
    snapshot.glyphs.front().variants.push_back(snapshot.glyphs.front().variants.front());

    const auto result = validate_snapshot(snapshot);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::duplicate_id);
}

TEST(ProfileTests, RejectsNegativeAdvanceAndZeroWeight)
{
    auto snapshot = valid_snapshot();
    snapshot.glyphs.front().variants.front().advance = -1.0;
    EXPECT_FALSE(validate_snapshot(snapshot).has_value());

    snapshot = valid_snapshot();
    snapshot.glyphs.front().variants.front().weight = 0.0;
    EXPECT_FALSE(validate_snapshot(snapshot).has_value());
}

TEST(ProfileTests, AllowsEmptyProfileForProgressiveCoverage)
{
    auto snapshot = valid_snapshot();
    snapshot.glyphs.clear();

    EXPECT_TRUE(validate_snapshot(snapshot).has_value());
}

[[nodiscard]] Glyph second_glyph(const ProfileSnapshot& snapshot, std::string key)
{
    Glyph result = snapshot.glyphs.front();
    result.key = std::move(key);
    for (auto& variant : result.variants) {
        variant.id += "-second";
    }
    return result;
}

[[nodiscard]] LigatureDefinition valid_ligature(const ProfileSnapshot& snapshot)
{
    GlyphVariant variant = snapshot.glyphs.front().variants.front();
    variant.id = "ligature-variant-001";
    variant.contexts.clear();
    variant.anchors = JoinAnchors{
        .entry = geometry::Point{40.0, 700.0},
        .exit = geometry::Point{700.0, 650.0},
    };
    return LigatureDefinition{
        .id = "ab",
        .sequence = {snapshot.glyphs.front().key, "b"},
        .variants = {std::move(variant)},
    };
}

[[nodiscard]] CursivePreset valid_preset()
{
    return CursivePreset{
        .id = "gentle",
        .name = "Gentle",
        .min_scale = 0.96,
        .max_scale = 1.04,
        .min_shear = -0.04,
        .max_shear = 0.04,
        .min_tracking_em = -0.01,
        .max_tracking_em = 0.02,
        .max_join_correction_em = 0.08,
    };
}

TEST(ProfileTests, AcceptsAuthoredLigatureAnchorsAndBoundedPreset)
{
    auto snapshot = valid_snapshot();
    snapshot.glyphs.front().key = "a";
    snapshot.glyphs.push_back(second_glyph(snapshot, "b"));
    snapshot.ligatures.push_back(valid_ligature(snapshot));
    snapshot.presets.push_back(valid_preset());

    const auto result = validate_snapshot(snapshot);

    EXPECT_TRUE(result.has_value()) << (result ? "" : result.error().message);
}

TEST(ProfileTests, RejectsDuplicateLigatureSequences)
{
    auto snapshot = valid_snapshot();
    snapshot.glyphs.front().key = "a";
    snapshot.glyphs.push_back(second_glyph(snapshot, "b"));
    auto ligature = valid_ligature(snapshot);
    snapshot.ligatures = {ligature, ligature};
    snapshot.ligatures.back().id = "ab-second";

    const auto result = validate_snapshot(snapshot);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::duplicate_id);
}

TEST(ProfileTests, RejectsLigatureSequenceWithUnknownGlyphKey)
{
    auto snapshot = valid_snapshot();
    snapshot.glyphs.front().key = "a";
    snapshot.glyphs.push_back(second_glyph(snapshot, "b"));
    auto ligature = valid_ligature(snapshot);
    ligature.sequence.back() = "missing";
    snapshot.ligatures.push_back(std::move(ligature));

    const auto result = validate_snapshot(snapshot);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::invalid_profile);
}

TEST(ProfileTests, RejectsNonFiniteAndOutOfRangeJoinAnchors)
{
    auto snapshot = valid_snapshot();
    auto& anchors = snapshot.glyphs.front().variants.front().anchors;
    anchors = JoinAnchors{.entry = geometry::Point{0.0, 0.0}, .exit = geometry::Point{2001.0, 0.0}};

    auto result = validate_snapshot(snapshot);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::invalid_profile);

    anchors = JoinAnchors{.entry = geometry::Point{std::numeric_limits<double>::infinity(), 0.0}};
    result = validate_snapshot(snapshot);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::invalid_profile);
}

TEST(ProfileTests, RejectsCursivePresetOutsideHardBounds)
{
    auto snapshot = valid_snapshot();
    auto preset = valid_preset();
    preset.max_join_correction_em = 0.121;
    snapshot.presets.push_back(std::move(preset));

    const auto result = validate_snapshot(snapshot);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::invalid_profile);
}

TEST(ProfileTests, RejectsDuplicateCursivePresetIds)
{
    auto snapshot = valid_snapshot();
    snapshot.presets = {valid_preset(), valid_preset()};

    const auto result = validate_snapshot(snapshot);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::duplicate_id);
}

} // namespace
} // namespace hw::profile
