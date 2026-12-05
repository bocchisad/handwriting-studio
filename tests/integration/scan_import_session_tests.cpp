#include "hw/application/scan_import_session.hpp"
#include "hw/application/profile_edit_session.hpp"

#include "hw/io/profile_loader.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace hw;

constexpr std::string_view kTemplateId = "123e4567-e89b-42d3-a456-426614174000";

[[nodiscard]] std::shared_ptr<const profile::ProfileSnapshot> load_profile_fixture()
{
    const auto path = std::filesystem::path{HW_SOURCE_DIR} / "examples/synthetic-generation-profile";
    const auto loaded = io::load_profile(path);
    if (!loaded) throw std::runtime_error(loaded.error().message);
    return *loaded;
}

[[nodiscard]] import::CellCandidate make_candidate(const profile::ProfileMetrics& metrics,
                                                  const profile::GlyphKind kind = profile::GlyphKind::stroke)
{
    geometry::Path path;
    path.commands.emplace_back(geometry::MoveTo{{120.0, metrics.baseline - 300.0}});
    path.commands.emplace_back(geometry::LineTo{{360.0, metrics.baseline - 180.0}});
    geometry::Paint paint;
    if (kind == profile::GlyphKind::stroke) {
        paint.stroke = geometry::StrokeStyle{geometry::Color{0U, 0U, 0U, 255U}, 18.0,
                                             geometry::StrokeLineCap::round,
                                             geometry::StrokeLineJoin::round};
    } else {
        paint.fill = geometry::Color{0U, 0U, 0U, 255U};
    }
    profile::GlyphVariant variant{
        .id = "scan-candidate",
        .kind = kind,
        .advance = 500.0,
        .baseline = metrics.baseline,
        .weight = 1.0,
        .contexts = {},
        .paths = {geometry::StyledPath{std::move(path), std::move(paint)}},
    };
    return import::CellCandidate{import::CellCandidateStatus::ready, kind, 32U, std::move(variant)};
}

[[nodiscard]] application::ScanImportDecision make_decision(
    std::string cell_id, std::string key, import::CellCandidate candidate,
    const application::ScanImportAction action = application::ScanImportAction::append)
{
    return application::ScanImportDecision{
        .template_id = std::string{kTemplateId},
        .cell_id = std::move(cell_id),
        .glyph_key = std::move(key),
        .action = action,
        .existing_variant_id = {},
        .replacement_confirmed = false,
        .candidate = std::move(candidate),
    };
}

[[nodiscard]] const profile::Glyph& find_glyph(const profile::ProfileSnapshot& snapshot,
                                               const std::string_view key)
{
    const auto found = std::ranges::find(snapshot.glyphs, key, &profile::Glyph::key);
    if (found == snapshot.glyphs.end()) throw std::runtime_error("glyph is missing");
    return *found;
}

[[nodiscard]] const profile::GlyphVariant& find_variant(const profile::ProfileSnapshot& snapshot,
                                                        const std::string_view key,
                                                        const std::string_view id)
{
    const auto& glyph = find_glyph(snapshot, key);
    const auto found = std::ranges::find(glyph.variants, id, &profile::GlyphVariant::id);
    if (found == glyph.variants.end()) throw std::runtime_error("variant is missing");
    return *found;
}

TEST(ScanImportSessionTests, AppendsUniqueVariantByDefault)
{
    const auto base = load_profile_fixture();
    const auto original_count = find_glyph(*base, "a").variants.size();
    auto session = application::ScanImportSession::begin(base, base->metrics);
    ASSERT_TRUE(session) << session.error().message;
    auto decision = make_decision("p000-c000", "a", make_candidate(base->metrics));

    const auto imported = session->apply_batch(std::span{&decision, 1U});

    ASSERT_TRUE(imported) << imported.error().message;
    EXPECT_EQ(imported->revision, base->revision);
    EXPECT_EQ(find_glyph(*imported, "a").variants.size(), original_count + 1U);
    EXPECT_EQ(find_variant(*imported, "a", "001").advance,
              find_variant(*base, "a", "001").advance);
    EXPECT_EQ(find_variant(*imported, "a", "scan-123e4567-p000-c000").kind,
              profile::GlyphKind::stroke);
    EXPECT_EQ(find_glyph(*base, "a").variants.size(), original_count);
}

TEST(ScanImportSessionTests, RepeatedImportOfSameTemplateCellGetsUniqueVariantId)
{
    const auto base = load_profile_fixture();
    auto first_session = application::ScanImportSession::begin(base, base->metrics);
    ASSERT_TRUE(first_session) << first_session.error().message;
    auto first_decision = make_decision("p000-c000", "a", make_candidate(base->metrics));
    const auto first_import = first_session->apply_batch(std::span{&first_decision, 1U});
    ASSERT_TRUE(first_import) << first_import.error().message;

    auto repeat_target = std::make_shared<const profile::ProfileSnapshot>(*first_import);
    auto repeat_session = application::ScanImportSession::begin(repeat_target, repeat_target->metrics);
    ASSERT_TRUE(repeat_session) << repeat_session.error().message;
    auto repeated_decision = make_decision("p000-c000", "a", make_candidate(base->metrics));
    const auto repeated_import = repeat_session->apply_batch(std::span{&repeated_decision, 1U});

    ASSERT_TRUE(repeated_import) << repeated_import.error().message;
    const auto& variants = find_glyph(*repeated_import, "a").variants;
    EXPECT_EQ(variants.size(), find_glyph(*base, "a").variants.size() + 2U);
    EXPECT_EQ(find_variant(*first_import, "a", "scan-123e4567-p000-c000").id,
              "scan-123e4567-p000-c000");
    EXPECT_EQ(find_variant(*repeated_import, "a", "scan-123e4567-p000-c000-2").id,
              "scan-123e4567-p000-c000-2");
    EXPECT_EQ(find_glyph(*base, "a").variants.size() + 2U, variants.size());
}

TEST(ScanImportSessionTests, ReplacesOnlySelectedVariantAfterExplicitConsent)
{
    const auto base = load_profile_fixture();
    auto session = application::ScanImportSession::begin(base, base->metrics);
    ASSERT_TRUE(session);
    auto decision = make_decision("p000-c002", "a", make_candidate(base->metrics),
                                  application::ScanImportAction::replace);
    decision.existing_variant_id = "001";

    const auto rejected = session->apply_batch(std::span{&decision, 1U});
    ASSERT_FALSE(rejected);
    EXPECT_EQ(rejected.error().code, domain::ErrorCode::invalid_argument);
    EXPECT_EQ(find_variant(*base, "a", "001").advance, 500.0);

    decision.replacement_confirmed = true;
    const auto imported = session->apply_batch(std::span{&decision, 1U});

    ASSERT_TRUE(imported) << imported.error().message;
    EXPECT_EQ(find_glyph(*imported, "a").variants.size(), find_glyph(*base, "a").variants.size());
    EXPECT_EQ(find_variant(*imported, "a", "001").id, "001");
    EXPECT_EQ(find_variant(*imported, "a", "001").advance, 500.0);
    EXPECT_EQ(find_variant(*base, "a", "001").advance, 500.0);
}

TEST(ScanImportSessionTests, MapsSourceMetricsToCurrentTargetMetrics)
{
    const auto base = load_profile_fixture();
    profile::ProfileMetrics source_metrics{2000U, 1600.0, 1000.0, 1400.0, 400.0};
    auto session = application::ScanImportSession::begin(base, source_metrics);
    ASSERT_TRUE(session) << session.error().message;
    auto candidate = make_candidate(source_metrics);
    candidate.variant->advance = 700.0;
    auto decision = make_decision("p000-c004", "a", std::move(candidate));

    const auto imported = session->apply_batch(std::span{&decision, 1U});

    ASSERT_TRUE(imported) << imported.error().message;
    const auto& variant = find_variant(*imported, "a", "scan-123e4567-p000-c004");
    EXPECT_DOUBLE_EQ(variant.advance, 350.0);
    EXPECT_DOUBLE_EQ(variant.baseline, base->metrics.baseline);
    const auto& move = std::get<geometry::MoveTo>(variant.paths.front().path.commands.front());
    EXPECT_DOUBLE_EQ(move.point.x, 60.0);
    EXPECT_DOUBLE_EQ(move.point.y, base->metrics.baseline - 150.0);
    ASSERT_TRUE(variant.paths.front().paint.stroke);
    EXPECT_DOUBLE_EQ(variant.paths.front().paint.stroke->width, 9.0);
}

TEST(ScanImportSessionTests, CommitsMultiPageBatchInOneDraftAndOneSaveRevision)
{
    const auto base = load_profile_fixture();
    auto session = application::ScanImportSession::begin(base, base->metrics);
    ASSERT_TRUE(session);
    std::vector<application::ScanImportDecision> decisions;
    decisions.push_back(make_decision("p000-c000", "a", make_candidate(base->metrics)));
    decisions.push_back(make_decision("p001-c000", "b", make_candidate(base->metrics,
                                                                       profile::GlyphKind::outline)));

    const auto imported = session->apply_batch(decisions);

    ASSERT_TRUE(imported) << imported.error().message;
    EXPECT_EQ(imported->revision, base->revision);
    EXPECT_EQ(find_glyph(*imported, "a").variants.size(), find_glyph(*base, "a").variants.size() + 1U);
    ASSERT_EQ(find_glyph(*imported, "b").variants.size(), find_glyph(*base, "b").variants.size() + 1U);
    EXPECT_EQ(find_glyph(*base, "a").variants.size(), find_glyph(*load_profile_fixture(), "a").variants.size());
    auto save_session = application::ProfileEditSession::begin(
        std::make_shared<const profile::ProfileSnapshot>(*imported));
    ASSERT_TRUE(save_session);
    const auto saved_revision = save_session->next_revision();
    ASSERT_TRUE(saved_revision);
    EXPECT_EQ(saved_revision->revision, base->revision + 1U);
}

TEST(ScanImportSessionTests, AnyInvalidCellLeavesSourceHashRevisionAndVariantsUnchanged)
{
    const auto base = load_profile_fixture();
    const auto original_hash = base->content_hash;
    const auto original_revision = base->revision;
    const auto original_variant_count = find_glyph(*base, "a").variants.size();
    auto session = application::ScanImportSession::begin(base, base->metrics);
    ASSERT_TRUE(session);
    auto valid = make_decision("p000-c000", "a", make_candidate(base->metrics));
    auto invalid_candidate = make_candidate(base->metrics);
    invalid_candidate.kind = profile::GlyphKind::outline;
    auto invalid = make_decision("p000-c001", "a", std::move(invalid_candidate));
    std::vector<application::ScanImportDecision> decisions{std::move(valid), std::move(invalid)};

    const auto imported = session->apply_batch(decisions);

    ASSERT_FALSE(imported);
    EXPECT_EQ(imported.error().code, domain::ErrorCode::invalid_argument);
    EXPECT_EQ(base->content_hash, original_hash);
    EXPECT_EQ(base->revision, original_revision);
    EXPECT_EQ(find_glyph(*base, "a").variants.size(), original_variant_count);
}

TEST(ScanImportSessionTests, ExplicitSkipDoesNotCreateAnEmptyGlyph)
{
    const auto base = load_profile_fixture();
    auto session = application::ScanImportSession::begin(base, base->metrics);
    ASSERT_TRUE(session);
    import::CellCandidate blank{import::CellCandidateStatus::blank, profile::GlyphKind::stroke,
                                0U, std::nullopt};
    auto decision = make_decision("p000-c000", "new-key", std::move(blank),
                                  application::ScanImportAction::skip);

    const auto imported = session->apply_batch(std::span{&decision, 1U});

    ASSERT_FALSE(imported);
    EXPECT_EQ(imported.error().code, domain::ErrorCode::invalid_argument);
    EXPECT_EQ(find_glyph(*base, "a").variants.size(), find_glyph(*load_profile_fixture(), "a").variants.size());
}

TEST(ScanImportSessionTests, RejectsAggregatePathCommandLimitWithoutChangingSource)
{
    const auto base = load_profile_fixture();
    const auto original_hash = base->content_hash;
    const auto original_revision = base->revision;
    auto session = application::ScanImportSession::begin(base, base->metrics);
    ASSERT_TRUE(session);

    std::vector<application::ScanImportDecision> decisions;
    decisions.reserve(6U);
    for (std::uint32_t index = 0; index < 6U; ++index) {
        auto candidate = make_candidate(base->metrics);
        auto& commands = candidate.variant->paths.front().path.commands;
        commands.clear();
        commands.reserve(50'000U);
        commands.emplace_back(geometry::MoveTo{{100.0, base->metrics.baseline - 300.0}});
        for (std::uint32_t command = 1U; command < 50'000U; ++command) {
            commands.emplace_back(geometry::LineTo{{100.0 + static_cast<double>(command % 500U),
                                                    base->metrics.baseline - 300.0}});
        }
        decisions.push_back(make_decision("p000-c00" + std::to_string(index),
                                          "batch-key-" + std::to_string(index),
                                          std::move(candidate)));
    }

    const auto imported = session->apply_batch(decisions);

    ASSERT_FALSE(imported);
    EXPECT_EQ(imported.error().code, domain::ErrorCode::resource_limit);
    EXPECT_EQ(base->content_hash, original_hash);
    EXPECT_EQ(base->revision, original_revision);
    EXPECT_TRUE(std::ranges::none_of(base->glyphs, [](const profile::Glyph& glyph) {
        return glyph.key.starts_with("batch-key-");
    }));
}

} // namespace
