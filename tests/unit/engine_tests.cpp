#include "hw/engine/generator.hpp"
#include "hw/engine/random.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <stop_token>
#include <stdexcept>
#include <vector>

namespace {

using namespace hw;

[[nodiscard]] geometry::StyledPath make_path(const double x_offset)
{
    geometry::Path path;
    path.commands.emplace_back(geometry::MoveTo{{100.0 + x_offset, 700.0}});
    path.commands.emplace_back(geometry::LineTo{{400.0 + x_offset, 700.0}});
    path.commands.emplace_back(geometry::LineTo{{350.0 + x_offset, 300.0}});
    path.commands.emplace_back(geometry::ClosePath{});
    geometry::Paint paint;
    paint.stroke = geometry::StrokeStyle{geometry::Color{0x22, 0x44, 0x88, 0xff}, 20.0};
    return geometry::StyledPath{std::move(path), std::move(paint)};
}

[[nodiscard]] profile::ProfileSnapshot make_profile(const std::initializer_list<std::string_view> keys)
{
    profile::ProfileSnapshot result{
        .id = "00000000-0000-4000-8000-000000000001",
        .name = "Synthetic generation profile",
        .revision = 1,
        .languages = {"en"},
        .metrics = {1000, 800.0, 500.0, 700.0, 200.0},
        .glyphs = {},
        .content_hash = std::string(64, 'a'),
    };
    for (const auto key : keys) {
        profile::Glyph glyph{.key = std::string{key}, .variants = {}};
        glyph.variants.push_back(profile::GlyphVariant{
            .id = "001", .kind = profile::GlyphKind::stroke, .advance = 500.0,
            .baseline = 800.0, .weight = 1.0, .contexts = {}, .paths = {make_path(0.0)}});
        if (key == "a") {
            glyph.variants.push_back(profile::GlyphVariant{
                .id = "002", .kind = profile::GlyphKind::stroke, .advance = 550.0,
                .baseline = 800.0, .weight = 1.0, .contexts = {}, .paths = {make_path(50.0)}});
        }
        result.glyphs.push_back(std::move(glyph));
    }
    return result;
}

[[nodiscard]] engine::GenerationSettings stable_settings()
{
    engine::GenerationSettings settings;
    settings.min_scale = settings.max_scale = 1.0;
    settings.min_shear = settings.max_shear = 0.0;
    settings.min_tracking_mm = settings.max_tracking_mm = 0.0;
    return settings;
}

[[nodiscard]] profile::GlyphVariant make_variant(
    std::string id, const std::vector<profile::GlyphContext> contexts = {},
    const double advance = 500.0,
    const std::optional<profile::JoinAnchors> anchors = std::nullopt,
    const double x_offset = 0.0)
{
    return profile::GlyphVariant{
        .id = std::move(id),
        .kind = profile::GlyphKind::stroke,
        .advance = advance,
        .baseline = 800.0,
        .weight = 1.0,
        .contexts = contexts,
        .paths = {make_path(x_offset)},
        .anchors = anchors,
    };
}

void replace_variants(profile::ProfileSnapshot& source, const std::string_view key,
                      std::vector<profile::GlyphVariant> variants)
{
    const auto glyph = std::ranges::find(source.glyphs, key, &profile::Glyph::key);
    if (glyph == source.glyphs.end()) throw std::runtime_error("test glyph is missing");
    glyph->variants = std::move(variants);
}

void add_ligature(profile::ProfileSnapshot& source, std::string id,
                  std::vector<std::string> sequence, const double advance = 500.0,
                  const std::optional<profile::JoinAnchors> anchors = std::nullopt)
{
    source.ligatures.push_back(profile::LigatureDefinition{
        .id = std::move(id),
        .sequence = std::move(sequence),
        .variants = {make_variant("joined", {}, advance, anchors)},
    });
}

[[nodiscard]] std::vector<engine::SceneItem> all_items(const engine::Scene& scene)
{
    std::vector<engine::SceneItem> result;
    for (const auto& page : scene.pages) {
        result.insert(result.end(), page.items.begin(), page.items.end());
    }
    return result;
}

[[nodiscard]] std::vector<std::string> variant_ids(const engine::Scene& scene)
{
    std::vector<std::string> result;
    for (const auto& page : scene.pages) {
        for (const auto& item : page.items) {
            if (item.kind == engine::SceneItemKind::glyph) {
                result.push_back(item.variant_id);
            }
        }
    }
    return result;
}

TEST(EngineTests, EmptyTextProducesOneBlankDisclosedPage)
{
    const auto profile = make_profile({"a"});
    engine::GenerationSettings settings;
    const auto generated = engine::generate("", profile, settings);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    ASSERT_EQ(generated->scene->pages.size(), 1U);
    EXPECT_TRUE(generated->scene->pages.front().items.empty());
    EXPECT_TRUE(generated->export_allowed);
    EXPECT_FALSE(generated->scene->disclosure_text.empty());
    EXPECT_EQ(generated->scene->source_text, "");
}

TEST(EngineTests, RejectsMalformedUtf8AndInvalidSettings)
{
    const auto profile = make_profile({"a"});
    engine::GenerationSettings settings;
    const std::string malformed{"\xc3\x28", 2};
    const auto invalid_text = engine::generate(malformed, profile, settings);
    ASSERT_FALSE(invalid_text);
    EXPECT_EQ(invalid_text.error().code, domain::ErrorCode::invalid_utf8);

    settings.page_width_mm = settings.margin_left_mm + settings.margin_right_mm;
    const auto invalid_layout = engine::generate("a", profile, settings);
    ASSERT_FALSE(invalid_layout);
    EXPECT_EQ(invalid_layout.error().code, domain::ErrorCode::invalid_argument);
}

TEST(EngineTests, SharedSettingsValidatorAcceptsDefaultsAndRejectsInvalidLimits)
{
    EXPECT_TRUE(engine::validate_generation_settings({}));

    auto invalid = engine::GenerationSettings{};
    invalid.max_pages = 0U;
    const auto result = engine::validate_generation_settings(invalid);

    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, domain::ErrorCode::invalid_argument);

    invalid = engine::GenerationSettings{};
    invalid.max_scale = 1.21;
    EXPECT_FALSE(engine::validate_generation_settings(invalid));

    invalid = engine::GenerationSettings{};
    invalid.min_tracking_mm = -0.11 * invalid.em_size_mm;
    EXPECT_FALSE(engine::validate_generation_settings(invalid));
}

TEST(EngineTests, HonorsRequestedStopTokenWithoutPublishingAScene)
{
    const auto profile = make_profile({"a"});
    std::stop_source cancellation;
    cancellation.request_stop();

    const auto generated = engine::generate("a", profile, {}, cancellation.get_token());
    ASSERT_FALSE(generated);
    EXPECT_EQ(generated.error().code, domain::ErrorCode::operation_cancelled);
}

TEST(EngineTests, UsesLongestAuthoredSequenceAndKeepsOriginalSourceRanges)
{
    const auto profile = make_profile({"a", "b", "ab"});
    engine::GenerationSettings settings;
    settings.min_scale = settings.max_scale = 1.0;
    settings.min_shear = settings.max_shear = 0.0;
    settings.min_tracking_mm = settings.max_tracking_mm = 0.0;
    const auto generated = engine::generate("ab", profile, settings);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    const auto& items = generated->scene->pages.front().items;
    ASSERT_EQ(items.size(), 1U);
    EXPECT_EQ(items.front().glyph_key, "ab");
    EXPECT_EQ(items.front().source_range.byte_offset, 0U);
    EXPECT_EQ(items.front().source_range.byte_length, 2U);
}

TEST(EngineTests, NormalizesNfcWhileMappingBackToOriginalUtf8Bytes)
{
    const auto profile = make_profile({"á"});
    engine::GenerationSettings settings;
    const std::string text = "a\xcc\x81";
    const auto generated = engine::generate(text, profile, settings);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    const auto& item = generated->scene->pages.front().items.front();
    EXPECT_EQ(item.glyph_key, "á");
    EXPECT_EQ(item.source_range.byte_offset, 0U);
    EXPECT_EQ(item.source_range.byte_length, text.size());
}

TEST(EngineTests, PreservesTheProfileAndPageYDownCoordinateConventionAroundBaseline)
{
    const auto profile = make_profile({"a"});
    engine::GenerationSettings settings;
    settings.min_scale = settings.max_scale = 1.0;
    settings.min_shear = settings.max_shear = 0.0;
    settings.min_tracking_mm = settings.max_tracking_mm = 0.0;
    const auto generated = engine::generate("a", profile, settings);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    const auto& item = generated->scene->pages.front().items.front();
    EXPECT_LT(item.bounds_mm.max_y, item.baseline_mm.y);
}

TEST(EngineTests, HandlesSpacesTabsAndCrLfAsLayoutNotGlyphs)
{
    const auto profile = make_profile({"a"});
    engine::GenerationSettings settings;
    settings.min_scale = settings.max_scale = 1.0;
    settings.min_shear = settings.max_shear = 0.0;
    settings.min_tracking_mm = settings.max_tracking_mm = 0.0;
    settings.em_size_mm = 10.0;
    settings.space_width_em = 0.5;
    settings.tab_columns = 4;
    const auto generated = engine::generate("a a\ta\r\na", profile, settings);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    ASSERT_EQ(generated->scene->pages.size(), 1U);
    const auto& items = generated->scene->pages.front().items;
    ASSERT_EQ(items.size(), 4U);
    EXPECT_EQ(items[0].source_range.byte_offset, 0U);
    EXPECT_EQ(items[1].source_range.byte_offset, 2U);
    EXPECT_EQ(items[2].source_range.byte_offset, 4U);
    EXPECT_EQ(items[3].source_range.byte_offset, 7U);
    EXPECT_DOUBLE_EQ(items[2].baseline_mm.x, 35.0);
    EXPECT_LT(items[2].baseline_mm.y, items[3].baseline_mm.y);
}

TEST(EngineTests, ReportsMissingGlyphRtlAndControlsWithoutDroppingSource)
{
    const auto profile = make_profile({"a"});
    engine::GenerationSettings settings;
    const auto generated = engine::generate("a?א\u200d", profile, settings);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    EXPECT_FALSE(generated->export_allowed);
    EXPECT_EQ(std::ranges::count_if(generated->scene->pages.front().items, [](const engine::SceneItem& item) {
                  return item.kind == engine::SceneItemKind::missing_glyph;
              }), 2);
    EXPECT_TRUE(std::ranges::any_of(generated->diagnostics, [](const engine::Diagnostic& diagnostic) {
        return diagnostic.code == engine::DiagnosticCode::missing_glyph;
    }));
    EXPECT_TRUE(std::ranges::any_of(generated->diagnostics, [](const engine::Diagnostic& diagnostic) {
        return diagnostic.code == engine::DiagnosticCode::unsupported_script;
    }));
    EXPECT_TRUE(std::ranges::any_of(generated->diagnostics, [](const engine::Diagnostic& diagnostic) {
        return diagnostic.code == engine::DiagnosticCode::unsupported_control;
    }));
}

TEST(EngineTests, DoesNotTreatVerticalTabAsOrdinaryWordSpacing)
{
    const auto profile = make_profile({"a"});
    const auto generated = engine::generate("a\va", profile);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    EXPECT_FALSE(generated->export_allowed);
    EXPECT_EQ(generated->scene->pages.front().items.size(), 3U);
    EXPECT_TRUE(std::ranges::any_of(generated->diagnostics, [](const engine::Diagnostic& diagnostic) {
        return diagnostic.code == engine::DiagnosticCode::unsupported_control;
    }));
}

TEST(EngineTests, SeedAndAlgorithmVersionMakeVariantSelectionRepeatable)
{
    const auto profile = make_profile({"a"});
    engine::GenerationSettings settings;
    settings.seed = 42;
    const auto first = engine::generate("aaaa", profile, settings);
    const auto repeated = engine::generate("aaaa", profile, settings);
    ASSERT_TRUE(first);
    ASSERT_TRUE(repeated);
    EXPECT_EQ(variant_ids(*first->scene), variant_ids(*repeated->scene));
    EXPECT_EQ(first->scene->pages.front().items.size(), repeated->scene->pages.front().items.size());

    settings.seed = 43;
    const auto other_seed = engine::generate("aaaa", profile, settings);
    ASSERT_TRUE(other_seed);
    EXPECT_NE(variant_ids(*first->scene), variant_ids(*other_seed->scene));
}

TEST(EngineTests, WrapsMeasuredWordsAndStartsAdditionalPagesWithoutClippingSilently)
{
    const auto profile = make_profile({"a"});
    engine::GenerationSettings settings;
    settings.page_width_mm = 35.0;
    settings.page_height_mm = 18.0;
    settings.margin_left_mm = 5.0;
    settings.margin_right_mm = 5.0;
    settings.margin_top_mm = 3.0;
    settings.margin_bottom_mm = 3.0;
    settings.em_size_mm = 8.0;
    settings.line_height_mm = 6.0;
    settings.space_width_em = 0.4;
    settings.min_scale = settings.max_scale = 1.0;
    settings.min_shear = settings.max_shear = 0.0;
    settings.min_tracking_mm = settings.max_tracking_mm = 0.0;
    const auto generated = engine::generate("aaaaaaaa aaaaaaaa aaaaaaaa aaaaaaaa", profile, settings);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    EXPECT_GT(generated->scene->pages.size(), 1U);
    EXPECT_TRUE(std::ranges::any_of(generated->diagnostics, [](const engine::Diagnostic& diagnostic) {
        return diagnostic.code == engine::DiagnosticCode::word_split;
    }));
}

TEST(EngineTests, WrapsAWholeMeasuredWordBeforeStartingTheNextLine)
{
    const auto profile = make_profile({"a"});
    engine::GenerationSettings settings;
    settings.page_width_mm = 30.0;
    settings.page_height_mm = 60.0;
    settings.margin_left_mm = 5.0;
    settings.margin_right_mm = 5.0;
    settings.em_size_mm = 4.0;
    settings.line_height_mm = 6.0;
    settings.min_scale = settings.max_scale = 1.0;
    settings.min_shear = settings.max_shear = 0.0;
    settings.min_tracking_mm = settings.max_tracking_mm = 0.0;
    const auto generated = engine::generate("aaaaa aaaaa", profile, settings);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    const auto& items = generated->scene->pages.front().items;
    ASSERT_EQ(items.size(), 10U);
    EXPECT_EQ(items[0].baseline_mm.y, items[4].baseline_mm.y);
    EXPECT_GT(items[5].baseline_mm.y, items[4].baseline_mm.y);
    EXPECT_TRUE(std::ranges::none_of(generated->diagnostics, [](const engine::Diagnostic& diagnostic) {
        return diagnostic.code == engine::DiagnosticCode::word_split;
    }));
}

TEST(EngineTests, ReportsOutOfPageInkAndBlocksExport)
{
    const auto profile = make_profile({"a"});
    engine::GenerationSettings settings;
    settings.page_width_mm = 3.5;
    settings.page_height_mm = 20.0;
    settings.margin_left_mm = 1.0;
    settings.margin_right_mm = 1.0;
    settings.margin_top_mm = 2.0;
    settings.margin_bottom_mm = 2.0;
    settings.em_size_mm = 8.0;
    settings.line_height_mm = 10.0;
    settings.min_scale = settings.max_scale = 1.0;
    settings.min_shear = settings.max_shear = 0.0;
    settings.min_tracking_mm = settings.max_tracking_mm = 0.0;
    const auto generated = engine::generate("a", profile, settings);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    EXPECT_FALSE(generated->export_allowed);
    EXPECT_TRUE(std::ranges::any_of(generated->diagnostics, [](const engine::Diagnostic& diagnostic) {
        return diagnostic.code == engine::DiagnosticCode::page_overflow &&
               diagnostic.severity == engine::DiagnosticSeverity::error;
    }));
}

TEST(EngineTests, MaterializedSceneGeometryAndMetricsRemainFiniteAndValid)
{
    const auto profile = make_profile({"a"});
    const auto generated = engine::generate("aaaa aaaa", profile);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    for (const auto& page : generated->scene->pages) {
        EXPECT_TRUE(std::isfinite(page.width_mm));
        EXPECT_TRUE(std::isfinite(page.height_mm));
        for (const auto& item : page.items) {
            EXPECT_TRUE(std::isfinite(item.baseline_mm.x));
            EXPECT_TRUE(std::isfinite(item.baseline_mm.y));
            EXPECT_TRUE(std::isfinite(item.advance_mm));
            for (const auto& path : item.paths_mm) {
                EXPECT_TRUE(geometry::validate_styled_path(path));
                const auto bounds = geometry::styled_path_bounds(path);
                ASSERT_TRUE(bounds);
                EXPECT_TRUE(std::isfinite(bounds->min_x));
                EXPECT_TRUE(std::isfinite(bounds->min_y));
                EXPECT_TRUE(std::isfinite(bounds->max_x));
                EXPECT_TRUE(std::isfinite(bounds->max_y));
            }
        }
    }
}

TEST(EngineTests, PageLimitIsEnforced)
{
    const auto profile = make_profile({"a"});
    engine::GenerationSettings settings;
    settings.page_width_mm = 30.0;
    settings.page_height_mm = 30.0;
    settings.margin_left_mm = 5.0;
    settings.margin_right_mm = 5.0;
    settings.margin_top_mm = 5.0;
    settings.margin_bottom_mm = 5.0;
    settings.em_size_mm = 2.0;
    settings.line_height_mm = 3.0;
    settings.max_pages = 1;
    const auto generated = engine::generate("a\na\na\na\na\na\na\na\na\na", profile, settings);
    ASSERT_FALSE(generated);
    EXPECT_EQ(generated.error().code, domain::ErrorCode::resource_limit);
}

TEST(EngineTests, Pcg32MatchesTheDocumentedReferenceVector)
{
    engine::Pcg32 random{42};
    EXPECT_EQ(random.next_u32(), 0xa15c02b7U);
    EXPECT_EQ(random.next_u32(), 0x7b47f409U);
    EXPECT_EQ(random.next_u32(), 0xba1d3330U);
    EXPECT_EQ(random.next_u32(), 0x83d2f293U);
}

TEST(EngineTests, ChoosesVariantsForOriginalWordContext)
{
    auto source = make_profile({"a", "b"});
    auto a_final = make_variant("a-final", {profile::GlyphContext::final});
    auto a_initial = make_variant("a-initial", {profile::GlyphContext::initial});
    auto b_initial = make_variant("b-initial", {profile::GlyphContext::initial});
    auto b_final = make_variant("b-final", {profile::GlyphContext::final});
    a_final.weight = 1000.0;
    b_initial.weight = 1000.0;
    replace_variants(source, "a", {std::move(a_final), std::move(a_initial)});
    replace_variants(source, "b", {std::move(b_initial), std::move(b_final)});
    auto settings = stable_settings();
    settings.seed = 42U;

    const auto generated = engine::generate("ab", source, settings);

    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    const auto items = all_items(*generated->scene);
    ASSERT_EQ(items.size(), 2U);
    EXPECT_EQ(items[0].variant_id, "a-initial");
    EXPECT_EQ(items[1].variant_id, "b-final");
}

TEST(EngineTests, PrefersUnrestrictedVariantsThenFallsBackToAllVariants)
{
    auto source = make_profile({"a"});
    replace_variants(source, "a", {
        make_variant("context-mismatch", {profile::GlyphContext::initial}),
        make_variant("unrestricted"),
    });
    auto generated = engine::generate("a", source, stable_settings());
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    EXPECT_EQ(generated->scene->pages.front().items.front().variant_id, "unrestricted");

    replace_variants(source, "a", {
        make_variant("context-mismatch", {profile::GlyphContext::initial}),
    });
    generated = engine::generate("a", source, stable_settings());
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    EXPECT_EQ(generated->scene->pages.front().items.front().variant_id, "context-mismatch");
}

TEST(EngineTests, ChoosesTheLongestLigatureAndMapsItsOriginalSourceRange)
{
    auto source = make_profile({"a", "b", "c"});
    add_ligature(source, "short", {"a", "b"});
    add_ligature(source, "long", {"a", "b", "c"});

    const auto generated = engine::generate("abc", source, stable_settings());

    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    const auto items = all_items(*generated->scene);
    ASSERT_EQ(items.size(), 1U);
    EXPECT_EQ(items.front().kind, engine::SceneItemKind::ligature);
    ASSERT_TRUE(items.front().ligature_id.has_value());
    EXPECT_EQ(*items.front().ligature_id, "long");
    EXPECT_EQ(items.front().source_range.byte_offset, 0U);
    EXPECT_EQ(items.front().source_range.byte_length, 3U);
    EXPECT_EQ(items.front().placement_id, 1U);
    ASSERT_EQ(items.front().paths_mm.size(), 1U);
    EXPECT_EQ(items.front().paths_mm.front().paint.fill_rule,
              source.ligatures.back().variants.front().paths.front().paint.fill_rule);
    EXPECT_TRUE(std::ranges::any_of(items.front().paths_mm.front().path.commands,
                                    [](const geometry::PathCommand& command) {
        return std::holds_alternative<geometry::ClosePath>(command);
    }));
}

TEST(EngineTests, MapsNfcLigatureBackToOriginalUtf8ByteRange)
{
    auto source = make_profile({"á", "b"});
    add_ligature(source, "accented-ab", {"á", "b"});
    const std::string decomposed{"a\xcc\x81" "b"};

    const auto generated = engine::generate(decomposed, source, stable_settings());

    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    const auto items = all_items(*generated->scene);
    ASSERT_EQ(items.size(), 1U);
    EXPECT_EQ(items.front().kind, engine::SceneItemKind::ligature);
    EXPECT_EQ(items.front().source_range.byte_offset, 0U);
    EXPECT_EQ(items.front().source_range.byte_length, decomposed.size());
}

TEST(EngineTests, NeverMatchesLigaturesAcrossWhitespaceTabsHardBreaksOrMissingGlyphs)
{
    auto source = make_profile({"a", "b"});
    add_ligature(source, "ab", {"a", "b"});
    const std::vector<std::string> separators{" ", "\t", "\r\n"};
    for (const auto& separator : separators) {
        const auto generated = engine::generate("a" + separator + "b", source, stable_settings());
        ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
        const auto items = all_items(*generated->scene);
        EXPECT_EQ(items.size(), 2U) << separator;
        EXPECT_TRUE(std::ranges::none_of(items, [](const engine::SceneItem& item) {
            return item.kind == engine::SceneItemKind::ligature;
        }));
    }

    const auto missing = engine::generate("a?b", source, stable_settings());
    ASSERT_TRUE(missing) << (missing ? "" : missing.error().message);
    const auto missing_items = all_items(*missing->scene);
    ASSERT_EQ(missing_items.size(), 3U);
    EXPECT_EQ(missing_items[0].kind, engine::SceneItemKind::glyph);
    EXPECT_EQ(missing_items[1].kind, engine::SceneItemKind::missing_glyph);
    EXPECT_EQ(missing_items[2].kind, engine::SceneItemKind::glyph);
    EXPECT_TRUE(std::ranges::none_of(missing_items, [](const engine::SceneItem& item) {
        return item.kind == engine::SceneItemKind::ligature;
    }));
}

TEST(EngineTests, ExpandsAnOverwideLigatureIntoDiscreteWrapUnits)
{
    auto source = make_profile({"a", "b"});
    add_ligature(source, "ab", {"a", "b"}, 1000.0);
    auto settings = stable_settings();
    settings.page_width_mm = 28.0;
    settings.margin_left_mm = 10.0;
    settings.margin_right_mm = 10.0;

    const auto generated = engine::generate("ab", source, settings);

    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    const auto items = all_items(*generated->scene);
    ASSERT_EQ(items.size(), 2U);
    EXPECT_EQ(items[0].kind, engine::SceneItemKind::glyph);
    EXPECT_EQ(items[1].kind, engine::SceneItemKind::glyph);
    EXPECT_NE(items[0].baseline_mm.y, items[1].baseline_mm.y);
    EXPECT_EQ(items[0].placement_id, 1U);
    EXPECT_EQ(items[1].placement_id, 2U);
}

TEST(EngineTests, KeepsAWidthFeasibleLigatureAtomicWhenTheWordWraps)
{
    auto source = make_profile({"a", "b"});
    add_ligature(source, "ab", {"a", "b"});
    auto settings = stable_settings();
    settings.page_width_mm = 28.0;
    settings.margin_left_mm = 10.0;
    settings.margin_right_mm = 10.0;

    const auto generated = engine::generate("aab", source, settings);

    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    const auto items = all_items(*generated->scene);
    ASSERT_EQ(items.size(), 2U);
    EXPECT_EQ(items[0].kind, engine::SceneItemKind::glyph);
    EXPECT_EQ(items[1].kind, engine::SceneItemKind::ligature);
    EXPECT_NE(items[0].baseline_mm.y, items[1].baseline_mm.y);
    EXPECT_EQ(items[0].placement_id, 1U);
    EXPECT_EQ(items[1].placement_id, 2U);
}

TEST(EngineTests, AlignsAnchorsWithinPresetLimitAndKeepsOversizedJoinsDiscrete)
{
    auto source = make_profile({"a", "b"});
    replace_variants(source, "a", {make_variant("a", {}, 500.0,
        profile::JoinAnchors{.exit = geometry::Point{520.0, 800.0}})});
    replace_variants(source, "b", {make_variant("b", {}, 500.0,
        profile::JoinAnchors{.entry = geometry::Point{0.0, 800.0}})});
    source.presets.push_back(profile::CursivePreset{
        .id = "bounded", .name = "Bounded", .min_scale = 1.0, .max_scale = 1.0,
        .min_shear = 0.0, .max_shear = 0.0, .min_tracking_em = 0.0,
        .max_tracking_em = 0.0, .max_join_correction_em = 0.08,
    });
    auto settings = stable_settings();
    settings.cursive_preset_id = "bounded";
    const auto within_limit = engine::generate("ab", source, settings);
    ASSERT_TRUE(within_limit) << (within_limit ? "" : within_limit.error().message);
    const auto aligned = all_items(*within_limit->scene);
    ASSERT_EQ(aligned.size(), 2U);
    EXPECT_NEAR(aligned[1].baseline_mm.x, aligned[0].baseline_mm.x + 6.24, 1.0e-9);

    replace_variants(source, "a", {make_variant("a", {}, 500.0,
        profile::JoinAnchors{.exit = geometry::Point{600.0, 800.0}})});
    const auto over_limit = engine::generate("ab", source, settings);
    ASSERT_TRUE(over_limit) << (over_limit ? "" : over_limit.error().message);
    const auto discrete = all_items(*over_limit->scene);
    ASSERT_EQ(discrete.size(), 2U);
    EXPECT_NEAR(discrete[1].baseline_mm.x, discrete[0].baseline_mm.x + 6.0, 1.0e-9);
}

TEST(EngineTests, SelectedPresetIsPersistedAndUnknownPresetIsRejected)
{
    auto source = make_profile({"a"});
    source.presets.push_back(profile::CursivePreset{
        .id = "gentle", .name = "Gentle", .min_scale = 1.0, .max_scale = 1.0,
        .min_shear = 0.0, .max_shear = 0.0, .min_tracking_em = 0.0,
        .max_tracking_em = 0.0, .max_join_correction_em = 0.0,
    });
    auto settings = stable_settings();
    settings.cursive_preset_id = "gentle";
    const auto generated = engine::generate("a", source, settings);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    ASSERT_TRUE(generated->scene->cursive_preset_id.has_value());
    EXPECT_EQ(*generated->scene->cursive_preset_id, "gentle");

    settings.cursive_preset_id = "unknown";
    const auto unknown = engine::generate("a", source, settings);
    ASSERT_FALSE(unknown);
    EXPECT_EQ(unknown.error().code, domain::ErrorCode::invalid_argument);
}

TEST(EngineTests, WeightedAuthoredVariantsRespectTheirConfiguredWeights)
{
    auto profile = make_profile({"a"});
    profile.glyphs.front().variants[0].weight = 1000.0;
    profile.glyphs.front().variants[1].weight = 1.0;
    engine::GenerationSettings settings;
    settings.seed = 991;
    const auto generated = engine::generate(std::string(500, 'a'), profile, settings);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    std::size_t rare_count = 0;
    for (const auto& id : variant_ids(*generated->scene)) {
        rare_count += id == "002" ? 1U : 0U;
    }
    EXPECT_LT(rare_count, 20U);
}

} // namespace
