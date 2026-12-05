#include "hw/application/document_service.hpp"
#include "hw/application/scene_codec.hpp"
#include "hw/application/scene_edit_session.hpp"

#include "hw/io/profile_loader.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <limits>
#include <memory>
#include <stop_token>
#include <string>

namespace {

using namespace hw;

[[nodiscard]] std::shared_ptr<const profile::ProfileSnapshot> load_sample_profile()
{
    const auto loaded = io::load_profile(
        std::filesystem::path{HW_SOURCE_DIR} / "examples" / "synthetic-generation-profile");
    if (!loaded) {
        ADD_FAILURE() << loaded.error().message;
        return {};
    }
    return *loaded;
}

[[nodiscard]] std::shared_ptr<const engine::Scene> make_sample_scene()
{
    auto profile = load_sample_profile();
    if (!profile) return {};
    const auto generated = engine::generate("hello", *profile);
    if (!generated) {
        ADD_FAILURE() << generated.error().message;
        return {};
    }
    return generated->scene;
}

[[nodiscard]] std::string canonical_scene(const engine::Scene& scene)
{
    auto snapshot = std::make_shared<const engine::Scene>(scene);
    const auto encoded = application::serialize_scene_json(engine::GenerationResult{snapshot, {}, true});
    if (!encoded) {
        ADD_FAILURE() << encoded.error().message;
        return {};
    }
    return *encoded;
}

[[nodiscard]] geometry::Bounds union_item_bounds(const engine::Page& page)
{
    geometry::Bounds result;
    for (const auto& item : page.items) {
        if (item.bounds_mm.empty) continue;
        if (result.empty) {
            result = item.bounds_mm;
        } else {
            result.min_x = std::min(result.min_x, item.bounds_mm.min_x);
            result.min_y = std::min(result.min_y, item.bounds_mm.min_y);
            result.max_x = std::max(result.max_x, item.bounds_mm.max_x);
            result.max_y = std::max(result.max_y, item.bounds_mm.max_y);
        }
    }
    return result;
}

TEST(ApplicationTests, GenerationUseCaseKeepsTheRequestRevision)
{
    application::GenerateDocumentRequest request;
    request.revision = 23U;
    request.profile = load_sample_profile();
    request.source_text = "hello";
    ASSERT_TRUE(request.profile);

    const auto response = application::generate_document(std::move(request));

    ASSERT_TRUE(response) << (response ? "" : response.error().message);
    EXPECT_EQ(response->revision, 23U);
    ASSERT_TRUE(response->generated.scene);
    EXPECT_EQ(response->generated.scene->source_text, "hello");
    EXPECT_TRUE(response->generated.export_allowed);
}

TEST(ApplicationTests, GenerationUseCaseHonorsCancellationAndRejectsNullProfile)
{
    application::GenerateDocumentRequest request;
    request.revision = 1U;
    request.source_text = "hello";
    const auto no_profile = application::generate_document(request);
    ASSERT_FALSE(no_profile);
    EXPECT_EQ(no_profile.error().code, domain::ErrorCode::invalid_argument);

    request.profile = load_sample_profile();
    ASSERT_TRUE(request.profile);
    std::stop_source cancellation;
    cancellation.request_stop();

    const auto cancelled = application::generate_document(std::move(request), cancellation.get_token());
    ASSERT_FALSE(cancelled);
    EXPECT_EQ(cancelled.error().code, domain::ErrorCode::operation_cancelled);
}

TEST(ApplicationTests, SceneEditSessionBeginsOnlyWithAValidScene)
{
    const auto scene = make_sample_scene();
    ASSERT_TRUE(scene);

    const auto valid = application::SceneEditSession::begin(scene);
    ASSERT_TRUE(valid);
    EXPECT_EQ(valid->scene().pages.size(), scene->pages.size());

    auto invalid_scene = std::make_shared<engine::Scene>(*scene);
    invalid_scene->pages.front().width_mm = 0.0;
    const auto invalid = application::SceneEditSession::begin(invalid_scene);
    ASSERT_FALSE(invalid);
    EXPECT_EQ(invalid.error().code, domain::ErrorCode::invalid_geometry);
}

TEST(ApplicationTests, SceneEditSessionTranslatesByPersistentIdAndRecomputesBounds)
{
    const auto scene = make_sample_scene();
    ASSERT_TRUE(scene);
    auto session = application::SceneEditSession::begin(scene);
    ASSERT_TRUE(session) << session.error().message;
    const auto& original_page = scene->pages.front();
    ASSERT_FALSE(original_page.items.empty());
    const auto original_item = original_page.items.front();
    ASSERT_FALSE(original_item.bounds_mm.empty);
    const auto delta = geometry::Point{0.5, 0.25};

    const auto translated = session->translate_item(original_item.placement_id, delta);

    ASSERT_TRUE(translated) << translated.error().message;
    const auto& edited_page = session->scene().pages.front();
    const auto& edited_item = edited_page.items.front();
    EXPECT_EQ(edited_item.placement_id, original_item.placement_id);
    EXPECT_EQ(edited_item.source_range, original_item.source_range);
    EXPECT_EQ(edited_item.kind, original_item.kind);
    EXPECT_EQ(edited_item.glyph_key, original_item.glyph_key);
    EXPECT_EQ(edited_item.variant_id, original_item.variant_id);
    EXPECT_EQ(edited_item.baseline_mm.x, original_item.baseline_mm.x + delta.x);
    EXPECT_EQ(edited_item.baseline_mm.y, original_item.baseline_mm.y + delta.y);
    EXPECT_EQ(edited_item.bounds_mm.min_x, original_item.bounds_mm.min_x + delta.x);
    EXPECT_EQ(edited_item.bounds_mm.min_y, original_item.bounds_mm.min_y + delta.y);
    EXPECT_EQ(edited_page.ink_bounds_mm, union_item_bounds(edited_page));
}

TEST(ApplicationTests, SceneEditSessionRestoresExactItemSnapshot)
{
    const auto scene = make_sample_scene();
    ASSERT_TRUE(scene);
    auto session = application::SceneEditSession::begin(scene);
    ASSERT_TRUE(session);
    const auto original_item = scene->pages.front().items.front();
    const std::string original_scene = canonical_scene(session->scene());
    ASSERT_TRUE(session->translate_item(original_item.placement_id, {0.75, 0.0}));

    const auto restored = session->restore_item(original_item.placement_id, original_item);

    ASSERT_TRUE(restored) << restored.error().message;
    EXPECT_EQ(canonical_scene(session->scene()), original_scene);
}

TEST(ApplicationTests, SceneEditSessionRejectsInvalidEditsWithoutChangingTheDraft)
{
    const auto scene = make_sample_scene();
    ASSERT_TRUE(scene);
    auto session = application::SceneEditSession::begin(scene);
    ASSERT_TRUE(session);
    const std::string original_scene = canonical_scene(session->scene());
    const auto id = scene->pages.front().items.front().placement_id;

    EXPECT_FALSE(session->translate_item(0U, {1.0, 0.0}));
    EXPECT_EQ(canonical_scene(session->scene()), original_scene);
    EXPECT_FALSE(session->translate_item(std::numeric_limits<std::uint64_t>::max(), {1.0, 0.0}));
    EXPECT_EQ(canonical_scene(session->scene()), original_scene);
    EXPECT_FALSE(session->translate_item(id, {std::numeric_limits<double>::infinity(), 0.0}));
    EXPECT_EQ(canonical_scene(session->scene()), original_scene);
    EXPECT_FALSE(session->translate_item(id, {scene->pages.front().width_mm, 0.0}));
    EXPECT_EQ(canonical_scene(session->scene()), original_scene);
    EXPECT_FALSE(session->translate_item(id, {std::numeric_limits<double>::max(), 0.0}));
    EXPECT_EQ(canonical_scene(session->scene()), original_scene);

    auto wrong_identity = scene->pages.front().items.front();
    wrong_identity.variant_id = "different-variant";
    EXPECT_FALSE(session->restore_item(id, wrong_identity));
    EXPECT_EQ(canonical_scene(session->scene()), original_scene);
}

} // namespace
