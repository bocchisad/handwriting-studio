#include "hw/engine/generator.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

#if defined(__APPLE__)
#include <sys/types.h>
#include <sys/sysctl.h>
#endif

namespace {

[[nodiscard]] hw::profile::ProfileSnapshot make_profile()
{
    hw::profile::ProfileSnapshot result{
        .id = "0d7d2a63-57d0-4ff8-a642-06784f98604a",
        .name = "Synthetic in-memory benchmark profile",
        .revision = 1,
        .languages = {"en"},
        .metrics = {1000U, 800.0, 500.0, 700.0, 200.0},
        .glyphs = {},
        .content_hash = std::string(64U, 'b'),
    };
    hw::geometry::Path path;
    constexpr std::array<hw::geometry::Point, 10> points{{
        {100.0, 700.0}, {150.0, 680.0}, {200.0, 690.0}, {250.0, 650.0},
        {300.0, 680.0}, {350.0, 600.0}, {400.0, 700.0}, {350.0, 300.0},
        {250.0, 400.0}, {150.0, 350.0},
    }};
    path.commands.emplace_back(hw::geometry::MoveTo{points.front()});
    for (std::size_t index = 1U; index < points.size(); ++index) {
        path.commands.emplace_back(hw::geometry::LineTo{points[index]});
    }
    path.commands.emplace_back(hw::geometry::ClosePath{});
    hw::geometry::Paint paint;
    paint.fill = hw::geometry::Color{0x20, 0x40, 0x80, 0xff};
    hw::profile::Glyph glyph{.key = "a", .variants = {}};
    for (std::uint32_t index = 0; index < 10U; ++index) {
        glyph.variants.push_back(hw::profile::GlyphVariant{
            .id = "variant-" + std::to_string(index),
            .kind = hw::profile::GlyphKind::outline,
            .advance = 500.0 + static_cast<double>(index),
            .baseline = 800.0,
            .weight = static_cast<double>(index + 1U),
            .contexts = {},
            .paths = {hw::geometry::StyledPath{path, paint}},
        });
    }
    result.glyphs.push_back(std::move(glyph));
    return result;
}

[[nodiscard]] std::string host_cpu()
{
#if defined(__APPLE__)
    std::array<char, 256> name{};
    std::size_t size = name.size();
    if (sysctlbyname("machdep.cpu.brand_string", name.data(), &size, nullptr, 0) == 0) {
        return std::string{name.data()};
    }
#endif
    return "unknown";
}

[[nodiscard]] const char* host_platform() noexcept
{
#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
    return "macOS arm64";
#elif defined(__APPLE__)
    return "macOS";
#elif defined(_WIN32)
    return "Windows";
#elif defined(__linux__) && defined(__aarch64__)
    return "Linux arm64";
#elif defined(__linux__)
    return "Linux";
#else
    return "unknown";
#endif
}

[[nodiscard]] const char* compiler_version() noexcept
{
#if defined(__clang__)
    return __clang_version__;
#elif defined(__GNUC__)
    return __VERSION__;
#elif defined(_MSC_VER)
    return "MSVC";
#else
    return "unknown";
#endif
}

[[nodiscard]] const char* target_architecture() noexcept
{
#if defined(__aarch64__) || defined(__arm64__)
    return "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#elif defined(__i386__) || defined(_M_IX86)
    return "x86";
#else
    return "unknown";
#endif
}

} // namespace

int main()
{
    constexpr std::size_t glyph_count = 2'000U;
    constexpr std::size_t warmups = 5U;
    constexpr std::size_t iterations = 30U;
    const auto profile = make_profile();
    const std::string input(glyph_count, 'a');
    hw::engine::GenerationSettings settings;
    settings.page_width_mm = 2'500.0;
    settings.page_height_mm = 40.0;
    settings.margin_left_mm = 5.0;
    settings.margin_right_mm = 5.0;
    settings.margin_top_mm = 5.0;
    settings.margin_bottom_mm = 5.0;
    settings.em_size_mm = 2.0;
    settings.line_height_mm = 3.0;
    settings.min_tracking_mm = 0.0;
    settings.max_tracking_mm = 0.0;
    settings.max_pages = 1U;
    settings.seed = 20261204U;

    std::size_t observed_pages = 0;
    for (std::size_t index = 0; index < warmups + iterations; ++index) {
        const auto start = std::chrono::steady_clock::now();
        const auto result = hw::engine::generate(input, profile, settings);
        const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        if (!result) {
            std::cerr << "generation failed: " << result.error().message << '\n';
            return 1;
        }
        observed_pages = result->scene->pages.size();
        if (index >= warmups) {
            // Keep elapsed values only for measured iterations; warmups are intentionally excluded.
            static std::vector<double> samples;
            samples.push_back(elapsed);
            if (samples.size() == iterations) {
                std::ranges::sort(samples);
                const double median = (samples[iterations / 2U - 1U] + samples[iterations / 2U]) / 2.0;
                const double p95 = samples[static_cast<std::size_t>(std::ceil(0.95 * static_cast<double>(iterations))) - 1U];
                std::cout << "benchmark=hw_engine_generate\n"
                          << "host=" << host_platform() << '\n'
                          << "cpu=" << host_cpu() << '\n'
                          << "compiler=" << compiler_version() << '\n'
                          << "target_architecture=" << target_architecture() << '\n'
                          << "build_type=" << HW_BENCH_BUILD_TYPE << '\n'
                          << "configured_flags=" << HW_BENCH_COMPILER_FLAGS << '\n'
                          << "input_glyphs=" << glyph_count << '\n'
                          << "input_bytes=" << input.size() << '\n'
                          << "variants_per_key=10\n"
                          << "path_commands_per_variant=11\n"
                          << "warmups=" << warmups << '\n'
                          << "iterations=" << iterations << '\n'
                          << "observed_pages=" << observed_pages << '\n'
                          << "median_ms=" << median << '\n'
                          << "p95_ms=" << p95 << '\n';
            }
        }
    }
    return observed_pages == 1U ? 0 : 2;
}
