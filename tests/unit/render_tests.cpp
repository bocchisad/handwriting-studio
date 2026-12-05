#include "hw/render/renderer.hpp"
#include "hw/application/scene_edit_session.hpp"

#include <gtest/gtest.h>

#include <QGuiApplication>
#include <QImage>
#include <QTemporaryDir>
#include <QTextStream>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <regex>
#include <string>
#include <stop_token>
#include <vector>

namespace {

using namespace hw;

[[nodiscard]] engine::GenerationResult make_generation_result(const double width_mm = 210.0,
                                                              const double height_mm = 297.0)
{
    geometry::Path outline;
    outline.commands.emplace_back(geometry::MoveTo{{20.0, 30.0}});
    outline.commands.emplace_back(geometry::LineTo{{60.0, 30.0}});
    outline.commands.emplace_back(geometry::QuadraticTo{{70.0, 40.0}, {60.0, 50.0}});
    outline.commands.emplace_back(geometry::CubicTo{{50.0, 60.0}, {30.0, 60.0}, {20.0, 50.0}});
    outline.commands.emplace_back(geometry::ClosePath{});
    geometry::Paint paint;
    paint.fill = geometry::Color{0x20, 0x40, 0x80, 0xff};

    engine::SceneItem glyph;
    glyph.kind = engine::SceneItemKind::glyph;
    glyph.glyph_key = "a";
    glyph.variant_id = "variant-1";
    glyph.baseline_mm = {20.0, 50.0};
    glyph.advance_mm = 45.0;
    glyph.paths_mm.push_back(geometry::StyledPath{std::move(outline), std::move(paint)});
    glyph.placement_id = 1U;
    glyph.source_range = {0U, 1U};
    const auto item_bounds = geometry::styled_path_bounds(glyph.paths_mm.front());
    if (item_bounds) glyph.bounds_mm = *item_bounds;

    auto scene = std::make_shared<engine::Scene>();
    scene->source_text = "a";
    scene->profile_id = "00000000-0000-4000-8000-000000000001";
    scene->profile_content_hash = std::string(64, 'a');
    scene->seed = 42;
    auto page = engine::Page{1, width_mm, height_mm, glyph.bounds_mm, {std::move(glyph)}};
    scene->pages.push_back(std::move(page));
    scene->disclosure_text = "Digitally generated <artwork> & synthetic.";
    return {std::shared_ptr<const engine::Scene>{std::move(scene)}, {}, true};
}

[[nodiscard]] std::string read_file(const QString& path)
{
    std::ifstream stream{std::filesystem::path{path.toStdString()}, std::ios::binary};
    return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

TEST(RenderTests, SvgUsesPhysicalMillimetersAndContainsOnlySafePathContent)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath("page.svg");
    const auto generated = make_generation_result(100.0, 50.0);

    const auto result = render::export_svg(generated, 0, path);

    ASSERT_TRUE(result) << (result ? "" : result.error().message);
    const auto svg = read_file(path);
    EXPECT_NE(svg.find("width=\"100mm\""), std::string::npos);
    EXPECT_NE(svg.find("height=\"50mm\""), std::string::npos);
    EXPECT_NE(svg.find("<path"), std::string::npos);
    EXPECT_NE(svg.find("<text"), std::string::npos);
    EXPECT_NE(svg.find("Digitally generated &lt;artwork&gt; &amp; synthetic."), std::string::npos);
    EXPECT_EQ(svg.find("href="), std::string::npos);
    EXPECT_EQ(svg.find("<script"), std::string::npos);
    EXPECT_EQ(svg.find("<image"), std::string::npos);
}

TEST(RenderTests, PngUsesRequestedPhysicalResolutionAndRetainsDisclosure)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath("page.png");
    const auto generated = make_generation_result(210.0, 297.0);

    const auto result = render::export_png(generated, 0, path, 300);

    ASSERT_TRUE(result) << (result ? "" : result.error().message);
    const QImage image{path};
    ASSERT_FALSE(image.isNull());
    EXPECT_EQ(image.width(), 2480);
    EXPECT_EQ(image.height(), 3508);
    EXPECT_NEAR(image.dotsPerMeterX(), 11811, 1);
    EXPECT_NEAR(image.dotsPerMeterY(), 11811, 1);
    EXPECT_EQ(image.text("Description"),
              QStringLiteral("Digitally generated <artwork> & synthetic."));
}

TEST(RenderTests, PdfExportsEveryPageWithPhysicalDimensionsAndDisclosure)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath("document.pdf");
    auto generated = make_generation_result(100.0, 50.0);
    auto second_page = generated.scene->pages.front();
    second_page.number = 2;
    auto mutable_scene = std::make_shared<engine::Scene>(*generated.scene);
    mutable_scene->pages.push_back(std::move(second_page));
    generated.scene = std::shared_ptr<const engine::Scene>{std::move(mutable_scene)};

    const auto result = render::export_pdf(generated, path);

    ASSERT_TRUE(result) << (result ? "" : result.error().message);
    const auto pdf = read_file(path);
    EXPECT_NE(pdf.find("/Count 2"), std::string::npos);
    const std::regex media_box{R"(/MediaBox \[0 0 ([0-9]+(?:\.[0-9]+)?) ([0-9]+(?:\.[0-9]+)?)\])"};
    std::size_t page_boxes = 0U;
    for (std::sregex_iterator iterator{pdf.begin(), pdf.end(), media_box}, end; iterator != end; ++iterator) {
        ++page_boxes;
        EXPECT_NEAR(std::stod((*iterator)[1].str()), 100.0 * 72.0 / 25.4, 0.5);
        EXPECT_NEAR(std::stod((*iterator)[2].str()), 50.0 * 72.0 / 25.4, 0.5);
    }
    EXPECT_EQ(page_boxes, 2U);
}

TEST(RenderTests, PatternedBackgroundsMatchPageColorInSvgAndRaster)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto generated = make_generation_result(100.0, 50.0);
    render::RenderOptions options;
    options.appearance = application::DocumentAppearance{
        application::PageBackgroundStyle::grid, geometry::Color{0x10, 0x20, 0x30, 0xff}};
    const QString svg_path = directory.filePath("grid.svg");
    const QString png_path = directory.filePath("grid.png");

    ASSERT_TRUE(render::export_svg(generated, 0U, svg_path, options));
    ASSERT_TRUE(render::export_png(generated, 0U, png_path, 300U, options));

    const std::string svg = read_file(svg_path);
    EXPECT_NE(svg.find("fill=\"#102030\""), std::string::npos);
    EXPECT_NE(svg.find("stroke=\"#"), std::string::npos);
    const QImage image{png_path};
    ASSERT_FALSE(image.isNull());
    const QColor background_pixel = image.pixelColor(47, 47);
    const QColor grid_pixel = image.pixelColor(59, 47);
    EXPECT_EQ(background_pixel.red(), 0x10);
    EXPECT_EQ(background_pixel.green(), 0x20);
    EXPECT_EQ(background_pixel.blue(), 0x30);
    EXPECT_NE(grid_pixel, background_pixel);
}

TEST(RenderTests, PdfExportsHundredPagesAndReportsBoundedProgress)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    auto generated = make_generation_result(100.0, 50.0);
    auto mutable_scene = std::make_shared<engine::Scene>(*generated.scene);
    for (std::size_t index = 1U; index < 100U; ++index) {
        auto page = mutable_scene->pages.front();
        page.number = index + 1U;
        mutable_scene->pages.push_back(std::move(page));
    }
    generated.scene = std::shared_ptr<const engine::Scene>{std::move(mutable_scene)};
    std::vector<std::pair<std::size_t, std::size_t>> progress;
    render::RenderOptions options;
    options.appearance.background_style = application::PageBackgroundStyle::ruled;
    const auto path = directory.filePath("hundred-pages.pdf");

    const auto exported = render::export_pdf(generated, path, options, {},
        [&](const std::size_t completed, const std::size_t total) {
            progress.emplace_back(completed, total);
        });

    ASSERT_TRUE(exported) << (exported ? "" : exported.error().message);
    const std::string pdf = read_file(path);
    EXPECT_NE(pdf.find("/Count 100"), std::string::npos);
    ASSERT_EQ(progress.size(), 100U);
    EXPECT_EQ(progress.front(), (std::pair<std::size_t, std::size_t>{1U, 100U}));
    EXPECT_EQ(progress.back(), (std::pair<std::size_t, std::size_t>{100U, 100U}));
}

TEST(RenderTests, CancelledHundredPagePdfPreservesExistingDestination)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    auto generated = make_generation_result(100.0, 50.0);
    auto mutable_scene = std::make_shared<engine::Scene>(*generated.scene);
    for (std::size_t index = 1U; index < 100U; ++index) {
        auto page = mutable_scene->pages.front();
        page.number = index + 1U;
        mutable_scene->pages.push_back(std::move(page));
    }
    generated.scene = std::shared_ptr<const engine::Scene>{std::move(mutable_scene)};
    const QString path = directory.filePath("existing.pdf");
    {
        std::ofstream stream{std::filesystem::path{path.toStdString()}, std::ios::binary};
        stream << "previous-pdf";
    }
    std::stop_source cancellation;
    std::size_t completed_pages{};

    const auto result = render::export_pdf(generated, path, {}, cancellation.get_token(),
        [&](const std::size_t completed, const std::size_t) {
            completed_pages = completed;
            if (completed == 5U) cancellation.request_stop();
        });

    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, domain::ErrorCode::operation_cancelled);
    EXPECT_EQ(completed_pages, 5U);
    EXPECT_EQ(read_file(path), "previous-pdf");
}

TEST(RenderTests, EditedSceneRetainsDisclosureAcrossSvgPngAndPdfExports)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    auto generated = make_generation_result(100.0, 100.0);
    auto edit = application::SceneEditSession::begin(generated.scene);
    ASSERT_TRUE(edit) << edit.error().message;
    ASSERT_TRUE(edit->translate_item(1U, geometry::Point{0.25, 0.5}));
    generated.scene = std::shared_ptr<const engine::Scene>{
        std::make_shared<engine::Scene>(edit->scene())};

    const QString svg_path = directory.filePath("edited.svg");
    const QString png_path = directory.filePath("edited.png");
    const QString pdf_path = directory.filePath("edited.pdf");
    ASSERT_TRUE(render::export_svg(generated, 0U, svg_path));
    ASSERT_TRUE(render::export_png(generated, 0U, png_path, 72U));
    ASSERT_TRUE(render::export_pdf(generated, pdf_path));

    const std::string svg = read_file(svg_path);
    EXPECT_NE(svg.find("Digitally generated &lt;artwork&gt; &amp; synthetic."), std::string::npos);
    const QImage png{png_path};
    ASSERT_FALSE(png.isNull());
    EXPECT_EQ(png.text("Description"),
              QStringLiteral("Digitally generated <artwork> & synthetic."));
    const std::string pdf = read_file(pdf_path);
    EXPECT_NE(pdf.find("Digitally generated"), std::string::npos);
}

TEST(RenderTests, ExportRefusesIncompleteSceneAndPreservesExistingFile)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath("existing.svg");
    {
        std::ofstream stream{std::filesystem::path{path.toStdString()}, std::ios::binary};
        stream << "previous-output";
    }
    auto generated = make_generation_result(100.0, 50.0);
    generated.export_allowed = false;

    const auto result = render::export_svg(generated, 0, path);

    ASSERT_FALSE(result);
    EXPECT_EQ(read_file(path), "previous-output");
}

TEST(RenderTests, CancellationAndRasterResourceLimitsPreserveExistingDestinations)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString path = directory.filePath("existing.svg");
    {
        std::ofstream stream{std::filesystem::path{path.toStdString()}, std::ios::binary};
        stream << "previous-output";
    }
    const auto generated = make_generation_result(210.0, 297.0);
    std::stop_source cancellation;
    cancellation.request_stop();

    const auto cancelled = render::export_svg(generated, 0, path, {}, cancellation.get_token());

    ASSERT_FALSE(cancelled);
    EXPECT_EQ(cancelled.error().code, domain::ErrorCode::operation_cancelled);
    EXPECT_EQ(read_file(path), "previous-output");
    const auto oversized = render::export_png(generated, 0, directory.filePath("large.png"), 1200);
    ASSERT_FALSE(oversized);
    EXPECT_EQ(oversized.error().code, domain::ErrorCode::resource_limit);
}

} // namespace

int main(int argc, char** argv)
{
    QGuiApplication app{argc, argv};
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
