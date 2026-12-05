#include "hw/engine/generator.hpp"
#include "hw/io/profile_loader.hpp"
#include "hw/render/renderer.hpp"

#include <QFont>
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPen>

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

struct ComparisonCase {
    QString title;
    hw::engine::GenerationResult result;
};

[[nodiscard]] hw::engine::GenerationSettings comparison_settings()
{
    hw::engine::GenerationSettings settings;
    settings.page_width_mm = 150.0;
    settings.page_height_mm = 72.0;
    settings.margin_left_mm = 8.0;
    settings.margin_right_mm = 8.0;
    settings.margin_top_mm = 12.0;
    settings.margin_bottom_mm = 8.0;
    settings.em_size_mm = 28.0;
    settings.line_height_mm = 25.0;
    settings.min_scale = 1.0;
    settings.max_scale = 1.0;
    settings.min_shear = 0.0;
    settings.max_shear = 0.0;
    settings.min_tracking_mm = 0.0;
    settings.max_tracking_mm = 0.0;
    settings.seed = 42U;
    return settings;
}

[[nodiscard]] int fail(const std::string& message)
{
    std::cerr << "m6 visual QA failed: " << message << '\n';
    return 1;
}

[[nodiscard]] bool has_item_kinds(const hw::engine::Scene& scene,
                                  const std::vector<hw::engine::SceneItemKind>& kinds)
{
    std::vector<hw::engine::SceneItemKind> actual;
    for (const auto& page : scene.pages) {
        for (const auto& item : page.items) actual.push_back(item.kind);
    }
    return actual == kinds;
}

} // namespace

int main(int argc, char** argv)
{
    QGuiApplication application{argc, argv};
    if (argc != 3) {
        return fail("usage: hw_m6_visual_qa PROFILE_DIRECTORY OUTPUT_PNG");
    }
    const std::filesystem::path profile_path{argv[1]};
    const std::filesystem::path output_path{argv[2]};
    const auto loaded = hw::io::load_profile(profile_path);
    if (!loaded) return fail(loaded.error().message);

    auto discrete_profile = **loaded;
    discrete_profile.ligatures.clear();
    auto anchor_profile = discrete_profile;
    const auto lively = std::ranges::find(anchor_profile.presets, std::string{"lively"},
                                          &hw::profile::CursivePreset::id);
    if (lively == anchor_profile.presets.end()) return fail("fixture is missing the lively preset");
    lively->min_scale = 1.0;
    lively->max_scale = 1.0;
    lively->min_shear = 0.0;
    lively->max_shear = 0.0;
    lively->min_tracking_em = 0.0;
    lively->max_tracking_em = 0.0;
    lively->max_join_correction_em = 0.12;

    const auto settings = comparison_settings();
    const auto discrete = hw::engine::generate("ab", discrete_profile, settings);
    if (!discrete) return fail(discrete.error().message);
    auto ligature_profile = **loaded;
    const auto ligature = hw::engine::generate("ab", ligature_profile, settings);
    if (!ligature) return fail(ligature.error().message);
    auto anchor_settings = settings;
    anchor_settings.cursive_preset_id = "lively";
    const auto anchored = hw::engine::generate("ab", anchor_profile, anchor_settings);
    if (!anchored) return fail(anchored.error().message);

    if (!has_item_kinds(*discrete->scene, {hw::engine::SceneItemKind::glyph,
                                           hw::engine::SceneItemKind::glyph})) {
        return fail("discrete case did not produce two glyph placements");
    }
    if (!has_item_kinds(*ligature->scene, {hw::engine::SceneItemKind::ligature}) ||
        !ligature->scene->pages.front().items.front().ligature_id) {
        return fail("ligature case did not produce one authored ligature placement");
    }
    if (!has_item_kinds(*anchored->scene, {hw::engine::SceneItemKind::glyph,
                                            hw::engine::SceneItemKind::glyph})) {
        return fail("anchor case did not remain two discrete glyph placements");
    }
    const auto& discrete_items = discrete->scene->pages.front().items;
    const auto& anchor_items = anchored->scene->pages.front().items;
    const double discrete_gap = discrete_items[1].baseline_mm.x - discrete_items[0].baseline_mm.x;
    const double anchor_gap = anchor_items[1].baseline_mm.x - anchor_items[0].baseline_mm.x;
    if (!(anchor_gap < discrete_gap - 0.1)) {
        return fail("bounded entry/exit anchors did not move the second placement toward the first");
    }

    const std::vector<ComparisonCase> cases{
        {QStringLiteral("Discrete fallback · two glyphs"), *discrete},
        {QStringLiteral("Authored ligature · one placement"), *ligature},
        {QStringLiteral("Bounded anchor join · two glyphs"), *anchored},
    };
    constexpr int panel_width = 616;
    constexpr int panel_height = 336;
    constexpr int title_height = 36;
    constexpr double scale = 4.0;
    QImage image{panel_width * static_cast<int>(cases.size()), panel_height,
                 QImage::Format_ARGB32_Premultiplied};
    image.fill(QColor{238, 241, 245});
    QPainter painter{&image};
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setFont(QFont{QStringLiteral("Sans Serif"), 13, QFont::DemiBold});
    for (std::size_t index = 0; index < cases.size(); ++index) {
        const int left = static_cast<int>(index) * panel_width;
        painter.setPen(QColor{28, 36, 52});
        painter.drawText(left + 12, 25, cases[index].title);
        painter.save();
        painter.translate(left + 8, title_height);
        painter.scale(scale, scale);
        const auto painted = hw::render::paint_page(painter, *cases[index].result.scene, 0U);
        painter.restore();
        if (!painted) {
            painter.end();
            return fail(painted.error().message);
        }
        painter.setPen(QPen{QColor{156, 165, 178}, 1.0});
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(left + 7, title_height - 1, 150 * static_cast<int>(scale) + 1,
                         72 * static_cast<int>(scale) + 1);
    }
    painter.end();

    std::error_code error;
    std::filesystem::create_directories(output_path.parent_path(), error);
    if (error) return fail("cannot create output directory: " + error.message());
    const auto output_qstring = QString::fromStdString(output_path.string());
    if (!image.save(output_qstring, "PNG")) return fail("cannot write the comparison PNG");

    std::cout << "Wrote " << output_path.string() << '\n'
              << "Discrete items: 2; ligature items: 1; anchored second-placement shift: "
              << (anchor_gap - discrete_gap) << " mm\n";
    return 0;
}
