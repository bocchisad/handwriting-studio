#include "hw/application/scene_codec.hpp"
#include "hw/engine/generator.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

using namespace hw;

[[nodiscard]] geometry::StyledPath synthetic_glyph_path(const double offset)
{
    geometry::Path path;
    path.commands.emplace_back(geometry::MoveTo{{offset, 0.0}});
    path.commands.emplace_back(geometry::CubicTo{
        {offset + 100.0, 800.0}, {offset + 400.0, 800.0}, {offset + 500.0, 0.0}});
    geometry::Paint paint;
    paint.stroke = geometry::StrokeStyle{
        .color = geometry::Color{20, 40, 80, 255}, .width = 16.0,
        .line_cap = geometry::StrokeLineCap::round,
        .line_join = geometry::StrokeLineJoin::round};
    return geometry::StyledPath{std::move(path), std::move(paint)};
}

[[nodiscard]] profile::ProfileSnapshot synthetic_profile()
{
    profile::ProfileSnapshot result{
        .id = "00000000-0000-4000-8000-000000000009",
        .name = "Release property fixture",
        .revision = 1,
        .languages = {"en"},
        .metrics = {1000, 800.0, 500.0, 700.0, 200.0},
        .glyphs = {},
        .content_hash = std::string(64, '9'),
    };
    constexpr std::array<std::string_view, 3> keys{"a", "b", "c"};
    for (std::size_t index = 0; index < keys.size(); ++index) {
        profile::Glyph glyph{.key = std::string{keys[index]}, .variants = {}};
        glyph.variants.push_back(profile::GlyphVariant{
            .id = "synthetic-" + std::to_string(index),
            .kind = profile::GlyphKind::stroke,
            .advance = 600.0,
            .baseline = 800.0,
            .weight = 1.0,
            .contexts = {},
            .paths = {synthetic_glyph_path(static_cast<double>(index) * 20.0)},
        });
        result.glyphs.push_back(std::move(glyph));
    }
    return result;
}

[[nodiscard]] geometry::Point cubic_point(
    const geometry::Point start, const geometry::Point control1,
    const geometry::Point control2, const geometry::Point end, const double t)
{
    const double inverse = 1.0 - t;
    const double start_weight = inverse * inverse * inverse;
    const double control1_weight = 3.0 * inverse * inverse * t;
    const double control2_weight = 3.0 * inverse * t * t;
    const double end_weight = t * t * t;
    return {
        start_weight * start.x + control1_weight * control1.x +
            control2_weight * control2.x + end_weight * end.x,
        start_weight * start.y + control1_weight * control1.y +
            control2_weight * control2.y + end_weight * end.y,
    };
}

[[nodiscard]] bool is_finite(const geometry::Bounds& bounds)
{
    return bounds.empty || (std::isfinite(bounds.min_x) && std::isfinite(bounds.min_y) &&
                            std::isfinite(bounds.max_x) && std::isfinite(bounds.max_y) &&
                            bounds.min_x <= bounds.max_x && bounds.min_y <= bounds.max_y);
}

void expect_contains(const geometry::Bounds& bounds, const geometry::Point point,
                     const double tolerance)
{
    EXPECT_LE(bounds.min_x - tolerance, point.x);
    EXPECT_GE(bounds.max_x + tolerance, point.x);
    EXPECT_LE(bounds.min_y - tolerance, point.y);
    EXPECT_GE(bounds.max_y + tolerance, point.y);
}

TEST(ReleasePropertyTests, FixedSeedCubicBoundsContainDenseCurveSamples)
{
    constexpr std::uint64_t seed = 0x5a17d3c4ULL;
    constexpr std::size_t case_count = 500U;
    constexpr std::size_t samples_per_curve = 101U;
    constexpr double coordinate_limit = 1000.0;
    constexpr double tolerance = 1.0e-8;
    std::mt19937_64 random{seed};
    std::uniform_real_distribution<double> coordinate{-coordinate_limit, coordinate_limit};

    for (std::size_t case_index = 0; case_index < case_count; ++case_index) {
        const geometry::Point start{coordinate(random), coordinate(random)};
        const geometry::Point control1{coordinate(random), coordinate(random)};
        const geometry::Point control2{coordinate(random), coordinate(random)};
        const geometry::Point end{coordinate(random), coordinate(random)};
        const geometry::Path path{{geometry::MoveTo{start},
                                   geometry::CubicTo{control1, control2, end}}};

        const auto result = geometry::path_bounds(path);

        ASSERT_TRUE(result.has_value()) << "case " << case_index;
        ASSERT_FALSE(result->empty) << "case " << case_index;
        ASSERT_TRUE(is_finite(*result)) << "case " << case_index;
        for (std::size_t sample_index = 0; sample_index < samples_per_curve; ++sample_index) {
            const double t = static_cast<double>(sample_index) /
                             static_cast<double>(samples_per_curve - 1U);
            expect_contains(*result, cubic_point(start, control1, control2, end, t), tolerance);
        }
    }
}

TEST(ReleasePropertyTests, FixedSeedGenerationIsDeterministicAndProducesFiniteBounds)
{
    constexpr std::uint64_t seed = 0x2ce48f19ULL;
    constexpr std::size_t case_count = 500U;
    constexpr std::size_t maximum_text_length = 32U;
    constexpr std::array<char, 5> alphabet{'a', 'b', 'c', ' ', '\t',};
    constexpr std::array<char, 1> newline{ '\n' };
    std::mt19937_64 random{seed};
    std::uniform_int_distribution<std::size_t> text_length{0U, maximum_text_length};
    std::uniform_int_distribution<std::size_t> character_index{0U, alphabet.size() - 1U};
    std::uniform_int_distribution<unsigned int> newline_choice{0U, 7U};
    const auto profile = synthetic_profile();
    const std::string original_profile_hash = profile.content_hash;

    for (std::size_t case_index = 0; case_index < case_count; ++case_index) {
        std::string source_text;
        const auto length = text_length(random);
        source_text.reserve(length);
        for (std::size_t char_index = 0; char_index < length; ++char_index) {
            if (newline_choice(random) == 0U) {
                source_text.push_back(newline.front());
            } else {
                source_text.push_back(alphabet[character_index(random)]);
            }
        }

        engine::GenerationSettings settings;
        settings.seed = static_cast<std::uint64_t>(case_index) * 7919ULL + seed;
        settings.max_pages = 8U;
        const auto first = engine::generate(source_text, profile, settings);
        const auto second = engine::generate(source_text, profile, settings);

        ASSERT_TRUE(first.has_value()) << "first generation in case " << case_index << ": "
                                       << (first ? "" : first.error().message);
        ASSERT_TRUE(second.has_value()) << "second generation in case " << case_index << ": "
                                        << (second ? "" : second.error().message);
        ASSERT_TRUE(first->scene);
        ASSERT_TRUE(second->scene);
        ASSERT_LE(first->scene->pages.size(), settings.max_pages);
        ASSERT_EQ(first->scene->pages.size(), second->scene->pages.size());

        const auto first_json = application::serialize_scene_json(*first);
        const auto second_json = application::serialize_scene_json(*second);
        ASSERT_TRUE(first_json.has_value()) << "case " << case_index;
        ASSERT_TRUE(second_json.has_value()) << "case " << case_index;
        EXPECT_EQ(*first_json, *second_json) << "case " << case_index;

        for (const auto& page : first->scene->pages) {
            EXPECT_TRUE(std::isfinite(page.width_mm));
            EXPECT_TRUE(std::isfinite(page.height_mm));
            EXPECT_TRUE(is_finite(page.ink_bounds_mm));
            for (const auto& item : page.items) {
                EXPECT_TRUE(std::isfinite(item.baseline_mm.x));
                EXPECT_TRUE(std::isfinite(item.baseline_mm.y));
                EXPECT_TRUE(std::isfinite(item.advance_mm));
                EXPECT_TRUE(is_finite(item.bounds_mm));
                for (const auto& path : item.paths_mm) {
                    const auto path_bounds = geometry::styled_path_bounds(path);
                    ASSERT_TRUE(path_bounds.has_value()) << "case " << case_index;
                    EXPECT_TRUE(is_finite(*path_bounds)) << "case " << case_index;
                    if (!path_bounds->empty && !item.bounds_mm.empty) {
                        EXPECT_LE(item.bounds_mm.min_x - 1.0e-8, path_bounds->min_x);
                        EXPECT_LE(item.bounds_mm.min_y - 1.0e-8, path_bounds->min_y);
                        EXPECT_GE(item.bounds_mm.max_x + 1.0e-8, path_bounds->max_x);
                        EXPECT_GE(item.bounds_mm.max_y + 1.0e-8, path_bounds->max_y);
                    }
                }
            }
        }
        EXPECT_EQ(profile.content_hash, original_profile_hash);
    }
}

} // namespace
