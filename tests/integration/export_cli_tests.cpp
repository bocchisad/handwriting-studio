#include "hw/cli/export.hpp"

#include <gtest/gtest.h>

#include <QGuiApplication>
#include <QImage>
#include <QTemporaryDir>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <sstream>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

[[nodiscard]] std::filesystem::path synthetic_profile()
{
    return std::filesystem::path{HW_SOURCE_DIR} / "examples" / "synthetic-generation-profile";
}

[[nodiscard]] std::string read_file(const std::filesystem::path& path)
{
    std::ifstream stream{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] int run_export(std::vector<std::string> owned_arguments,
                             std::ostream& output,
                             std::ostream& errors,
                             const std::stop_token stop_token = {},
                             hw::cli::ExportProgressCallback progress = {})
{
    std::vector<std::string_view> arguments;
    arguments.reserve(owned_arguments.size());
    for (const auto& argument : owned_arguments) arguments.emplace_back(argument);
    return hw::cli::run_export_command(arguments, output, errors, stop_token, std::move(progress));
}

[[nodiscard]] std::vector<std::string> svg_arguments(const std::filesystem::path& output,
                                                     const std::filesystem::path& profile = synthetic_profile())
{
    return {"export", profile.string(), "--text", "hello, world!", "--seed", "42",
            "--format", "svg", "--page", "1", "--output", output.string(),
            "--background", "grid", "--background-color", "#f8f7f3ff"};
}

TEST(ExportCliTests, SvgExportIsDeterministicIncludesAppearanceAndDisclosure)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto first_path = std::filesystem::path{directory.filePath("first.svg").toStdString()};
    const auto second_path = std::filesystem::path{directory.filePath("second.svg").toStdString()};
    std::ostringstream output;
    std::ostringstream errors;

    EXPECT_EQ(run_export(svg_arguments(first_path), output, errors), 0) << errors.str();
    EXPECT_EQ(run_export(svg_arguments(second_path), output, errors), 0) << errors.str();
    const std::string first = read_file(first_path);
    ASSERT_FALSE(first.empty());
    EXPECT_EQ(first, read_file(second_path));
    EXPECT_NE(first.find("fill=\"#f8f7f3\""), std::string::npos);
    EXPECT_NE(first.find("stroke=\"#"), std::string::npos);
    EXPECT_NE(first.find("Digitally generated artwork from authored profile glyphs"), std::string::npos);
}

TEST(ExportCliTests, PngExportsSelectedPhysicalPageAtRequestedDpi)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto output_path = std::filesystem::path{directory.filePath("page.png").toStdString()};
    std::ostringstream output;
    std::ostringstream errors;
    auto arguments = svg_arguments(output_path);
    const auto format = std::ranges::find(arguments, "svg");
    ASSERT_NE(format, arguments.end());
    *format = "png";
    arguments.insert(arguments.end(), {"--dpi", "72"});

    EXPECT_EQ(run_export(std::move(arguments), output, errors), 0) << errors.str();
    const QImage image{QString::fromStdString(output_path.string())};
    ASSERT_FALSE(image.isNull());
    EXPECT_EQ(image.size(), QSize(595, 842));
    EXPECT_NEAR(image.dotsPerMeterX(), 2835, 1);
    EXPECT_EQ(image.text("Description"),
              QStringLiteral("Digitally generated artwork from authored profile glyphs; not a handwritten original."));
}

TEST(ExportCliTests, PdfExportsOneHundredPagesWithProgressAndPhysicalMediaBoxes)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto output_path = std::filesystem::path{directory.filePath("hundred.pdf").toStdString()};
    std::string text;
    text.reserve(3600U);
    for (int line = 0; line < 1800; ++line) text += "a\n";
    std::vector<std::pair<std::size_t, std::size_t>> progress;
    std::ostringstream output;
    std::ostringstream errors;
    const auto profile = synthetic_profile().string();
    const auto destination = output_path.string();

    const int result = run_export(
        {"export", profile, "--text", text, "--seed", "42", "--format", "pdf",
         "--output", destination, "--background", "ruled"},
        output, errors, {}, [&](const std::size_t completed, const std::size_t total) {
            progress.emplace_back(completed, total);
        });

    ASSERT_EQ(result, 0) << errors.str();
    const std::string pdf = read_file(output_path);
    ASSERT_TRUE(pdf.starts_with("%PDF-"));
    EXPECT_NE(pdf.find("/Count 100"), std::string::npos);
    const std::regex media_box{R"(/MediaBox \[0 0 ([0-9]+(?:\.[0-9]+)?) ([0-9]+(?:\.[0-9]+)?)\])"};
    std::size_t media_box_count = 0U;
    for (std::sregex_iterator iterator{pdf.begin(), pdf.end(), media_box}, end;
         iterator != end; ++iterator) {
        ++media_box_count;
        EXPECT_NEAR(std::stod((*iterator)[1].str()), 210.0 * 72.0 / 25.4, 0.5);
        EXPECT_NEAR(std::stod((*iterator)[2].str()), 297.0 * 72.0 / 25.4, 0.5);
    }
    EXPECT_EQ(media_box_count, 100U);
    ASSERT_EQ(progress.size(), 100U);
    EXPECT_EQ(progress.front(), (std::pair<std::size_t, std::size_t>{1U, 100U}));
    EXPECT_EQ(progress.back(), (std::pair<std::size_t, std::size_t>{100U, 100U}));
}

TEST(ExportCliTests, RejectsBadFlagsMissingGlyphsAndPageLimitWithoutCreatingOutput)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto output_path = std::filesystem::path{directory.filePath("invalid.svg").toStdString()};
    const auto profile = synthetic_profile().string();
    const auto destination = output_path.string();
    std::ostringstream output;
    std::ostringstream errors;

    EXPECT_EQ(run_export({"export", profile, "--text", "a", "--seed", "1", "--format", "svg",
                          "--output", destination}, output, errors), 2);
    EXPECT_NE(errors.str().find("--page"), std::string::npos);
    errors.str({});
    errors.clear();
    EXPECT_EQ(run_export({"export", profile, "--text", "a", "--seed", "1", "--format", "svg",
                          "--page", "0", "--output", destination}, output, errors), 2);
    errors.str({});
    errors.clear();
    EXPECT_EQ(run_export({"export", profile, "--text", "a", "--seed", "1", "--format", "svg",
                          "--page", "2", "--output", destination}, output, errors), 2);
    errors.str({});
    errors.clear();
    EXPECT_EQ(run_export({"export", profile, "--text", "a", "--seed", "1", "--format", "png",
                          "--page", "1", "--dpi", "601", "--output", destination}, output, errors), 2);
    errors.str({});
    errors.clear();
    EXPECT_EQ(run_export({"export", profile, "--text", "a", "--seed", "1", "--format", "svg",
                          "--page", "1", "--output", destination, "--unknown"}, output, errors), 2);
    errors.str({});
    errors.clear();
    EXPECT_EQ(run_export({"export", profile, "--text", "Ω", "--seed", "1", "--format", "svg",
                          "--page", "1", "--output", destination}, output, errors), 1);
    EXPECT_NE(errors.str().find("blocking diagnostics"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(output_path));

    std::string request_for_101_pages;
    request_for_101_pages.reserve(3636U);
    for (int line = 0; line < 1818; ++line) request_for_101_pages += "a\n";
    errors.str({});
    errors.clear();
    EXPECT_EQ(run_export({"export", profile, "--text", request_for_101_pages, "--seed", "1",
                          "--format", "pdf", "--output", destination}, output, errors), 1);
    EXPECT_NE(errors.str().find("RESOURCE_LIMIT"), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(output_path));
}

TEST(ExportCliTests, RequiresForceForExistingOutputAndForceReplacesAtomically)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto output_path = std::filesystem::path{directory.filePath("existing.svg").toStdString()};
    {
        std::ofstream existing{output_path, std::ios::binary};
        existing << "previous destination";
    }
    std::ostringstream output;
    std::ostringstream errors;
    const auto arguments = svg_arguments(output_path);

    EXPECT_EQ(run_export(arguments, output, errors), 1);
    EXPECT_EQ(read_file(output_path), "previous destination");
    EXPECT_NE(errors.str().find("OUTPUT_EXISTS"), std::string::npos);
    auto force_arguments = arguments;
    force_arguments.emplace_back("--force");
    errors.str({});
    errors.clear();
    EXPECT_EQ(run_export(std::move(force_arguments), output, errors), 0) << errors.str();
    EXPECT_TRUE(read_file(output_path).starts_with("<?xml"));
}

TEST(ExportCliTests, CancellationAfterCompletedPdfPagePreservesExistingBytes)
{
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto output_path = std::filesystem::path{directory.filePath("cancelled.pdf").toStdString()};
    {
        std::ofstream existing{output_path, std::ios::binary};
        existing << "previous PDF bytes";
    }
    std::string text;
    for (int line = 0; line < 1800; ++line) text += "a\n";
    const auto profile = synthetic_profile().string();
    const auto destination = output_path.string();
    std::stop_source cancellation;
    std::size_t callbacks = 0U;
    std::ostringstream output;
    std::ostringstream errors;

    const int result = run_export(
        {"export", profile, "--text", text, "--seed", "9", "--format", "pdf",
         "--output", destination, "--force"}, output, errors, cancellation.get_token(),
        [&](const std::size_t completed, const std::size_t total) {
            ++callbacks;
            EXPECT_EQ(completed, 1U);
            EXPECT_EQ(total, 100U);
            cancellation.request_stop();
        });

    EXPECT_EQ(result, 130);
    EXPECT_EQ(callbacks, 1U);
    EXPECT_EQ(read_file(output_path), "previous PDF bytes");
}

} // namespace

int main(int argc, char** argv)
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    }
    ::testing::InitGoogleTest(&argc, argv);
    QGuiApplication application{argc, argv};
    return RUN_ALL_TESTS();
}
