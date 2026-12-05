#include "hw/cli/export.hpp"

#include "hw/application/document_appearance.hpp"
#include "hw/domain/result.hpp"
#include "hw/engine/generator.hpp"
#include "hw/io/profile_loader.hpp"
#include "hw/render/renderer.hpp"

#include <QFile>
#include <QFileInfo>
#include <QString>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <ostream>
#include <optional>
#include <string>
#include <string_view>

namespace hw::cli {
namespace {

enum class ExportFormat { pdf, svg, png };

struct ExportArguments {
    std::filesystem::path profile_path;
    std::string_view text;
    std::uint64_t seed{};
    ExportFormat format{ExportFormat::pdf};
    std::filesystem::path output_path;
    std::optional<std::size_t> page;
    unsigned int dpi{300U};
    application::DocumentAppearance appearance;
    bool force{};
};

template <typename Integer>
[[nodiscard]] bool parse_unsigned(const std::string_view value, Integer& parsed) noexcept
{
    if (value.empty()) return false;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    return error == std::errc{} && end == value.data() + value.size();
}

[[nodiscard]] int usage(std::ostream& errors, const std::string_view detail = {})
{
    errors << "Usage: hwcli export <profile> --text <utf8> --seed <uint64> --format pdf|svg|png "
              "--output <path> [--page <1-based>] [--dpi <72..600>] "
              "[--background blank|ruled|grid] [--background-color #RRGGBBAA] [--force]\n";
    if (!detail.empty()) errors << "INVALID_ARGUMENT: " << detail << '\n';
    return 2;
}

[[nodiscard]] std::optional<ExportArguments> parse_arguments(
    const std::span<const std::string_view> arguments,
    std::ostream& errors,
    int& result_code)
{
    if (arguments.size() < 2U || arguments[0] != "export" || arguments[1].empty()) {
        result_code = usage(errors);
        return std::nullopt;
    }
    ExportArguments parsed;
    parsed.profile_path = std::filesystem::path{std::string{arguments[1]}};
    std::optional<std::string_view> text;
    std::optional<std::uint64_t> seed;
    std::optional<ExportFormat> format;
    std::optional<std::filesystem::path> output_path;
    std::optional<std::size_t> page;
    std::optional<unsigned int> dpi;
    std::optional<application::PageBackgroundStyle> background;
    std::optional<geometry::Color> background_color;

    const auto invalid = [&](const std::string_view detail) {
        result_code = usage(errors, detail);
        return std::optional<ExportArguments>{};
    };
    const auto duplicate = [&](const bool already_set, const std::string_view flag) {
        if (already_set) {
            result_code = usage(errors, std::string{flag} + " may be supplied only once");
            return true;
        }
        return false;
    };

    for (std::size_t index = 2U; index < arguments.size(); ++index) {
        const std::string_view flag = arguments[index];
        if (flag == "--force") {
            if (duplicate(parsed.force, flag)) return std::nullopt;
            parsed.force = true;
            continue;
        }
        if (index + 1U >= arguments.size()) return invalid("missing value for " + std::string{flag});
        const std::string_view value = arguments[++index];
        if (flag == "--text") {
            if (duplicate(text.has_value(), flag)) return std::nullopt;
            text = value;
        } else if (flag == "--seed") {
            if (duplicate(seed.has_value(), flag)) return std::nullopt;
            std::uint64_t parsed_seed{};
            if (!parse_unsigned(value, parsed_seed)) return invalid("seed must be an unsigned decimal uint64");
            seed = parsed_seed;
        } else if (flag == "--format") {
            if (duplicate(format.has_value(), flag)) return std::nullopt;
            if (value == "pdf") format = ExportFormat::pdf;
            else if (value == "svg") format = ExportFormat::svg;
            else if (value == "png") format = ExportFormat::png;
            else return invalid("format must be pdf, svg, or png");
        } else if (flag == "--output") {
            if (duplicate(output_path.has_value(), flag)) return std::nullopt;
            if (value.empty()) return invalid("output path must not be empty");
            output_path = std::filesystem::path{std::string{value}};
        } else if (flag == "--page") {
            if (duplicate(page.has_value(), flag)) return std::nullopt;
            std::size_t parsed_page{};
            if (!parse_unsigned(value, parsed_page) || parsed_page == 0U) {
                return invalid("page must be a positive 1-based integer");
            }
            page = parsed_page;
        } else if (flag == "--dpi") {
            if (duplicate(dpi.has_value(), flag)) return std::nullopt;
            unsigned int parsed_dpi{};
            if (!parse_unsigned(value, parsed_dpi) || parsed_dpi < 72U || parsed_dpi > 600U) {
                return invalid("DPI must be an integer from 72 through 600");
            }
            dpi = parsed_dpi;
        } else if (flag == "--background") {
            if (duplicate(background.has_value(), flag)) return std::nullopt;
            const auto style = application::parse_page_background_style(value);
            if (!style) return invalid(style.error().message);
            background = *style;
        } else if (flag == "--background-color") {
            if (duplicate(background_color.has_value(), flag)) return std::nullopt;
            const auto color = application::parse_page_color(value);
            if (!color) return invalid(color.error().message);
            background_color = *color;
        } else {
            return invalid("unknown option " + std::string{flag});
        }
    }

    if (!text || !seed || !format || !output_path) {
        return invalid("--text, --seed, --format, and --output are required");
    }
    if ((*format == ExportFormat::pdf && page) || (*format != ExportFormat::pdf && !page)) {
        return invalid("PDF exports every page and does not accept --page; SVG and PNG require --page");
    }
    if (dpi && *format != ExportFormat::png) return invalid("--dpi applies only to PNG output");

    parsed.text = *text;
    parsed.seed = *seed;
    parsed.format = *format;
    parsed.output_path = std::move(*output_path);
    parsed.page = page;
    if (dpi) parsed.dpi = *dpi;
    if (background) parsed.appearance.background_style = *background;
    if (background_color) parsed.appearance.page_color = *background_color;
    result_code = 0;
    return parsed;
}

[[nodiscard]] QString qt_path(const std::filesystem::path& path)
{
    const auto encoded = path.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(encoded.data()),
                             static_cast<qsizetype>(encoded.size()));
}

class OutputReservation final {
public:
    explicit OutputReservation(QString path) : path_{std::move(path)} {}
    OutputReservation(const OutputReservation&) = delete;
    OutputReservation& operator=(const OutputReservation&) = delete;
    ~OutputReservation()
    {
        if (active_) QFile::remove(path_);
    }
    void activate() noexcept { active_ = true; }
    void release() noexcept { active_ = false; }

private:
    QString path_;
    bool active_{};
};

[[nodiscard]] int report_error(std::ostream& errors, const domain::Error& error)
{
    errors << domain::error_code_name(error.code) << ": " << error.message << '\n';
    return error.code == domain::ErrorCode::operation_cancelled ? 130 : 1;
}

} // namespace

int run_export_command(const std::span<const std::string_view> arguments,
                       std::ostream& output,
                       std::ostream& errors,
                       const std::stop_token stop_token,
                       ExportProgressCallback progress)
{
    int parse_result{};
    auto parsed = parse_arguments(arguments, errors, parse_result);
    if (!parsed) return parse_result;

    std::error_code filesystem_error;
    const bool output_exists = std::filesystem::exists(parsed->output_path, filesystem_error);
    if (filesystem_error) {
        errors << "IO_ERROR: cannot inspect output path: " << filesystem_error.message() << '\n';
        return 1;
    }
    if (output_exists && !parsed->force) {
        errors << "OUTPUT_EXISTS: destination already exists; pass --force to replace it\n";
        return 1;
    }

    const auto profile = io::load_profile(parsed->profile_path);
    if (!profile) return report_error(errors, profile.error());

    engine::GenerationSettings settings;
    settings.seed = parsed->seed;
    const auto generated = engine::generate(parsed->text, **profile, settings, stop_token);
    if (!generated) return report_error(errors, generated.error());

    const QString destination = qt_path(parsed->output_path);
    OutputReservation reservation{destination};
    if (!parsed->force) {
        QFile reservation_file{destination};
        if (!reservation_file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            if (QFileInfo::exists(destination)) {
                errors << "OUTPUT_EXISTS: destination already exists; pass --force to replace it\n";
            } else {
                errors << "IO_ERROR: cannot reserve output path: "
                       << reservation_file.errorString().toStdString() << '\n';
            }
            return 1;
        }
        reservation_file.close();
        reservation.activate();
    }

    const auto report_progress = [&](const std::size_t completed, const std::size_t total) {
        errors << "Progress: " << completed << '/' << total << '\n';
        if (progress) progress(completed, total);
    };
    domain::Result<void> exported;
    if (parsed->format == ExportFormat::pdf) {
        exported = render::export_pdf(*generated, destination,
            render::RenderOptions{parsed->appearance, std::nullopt, true}, stop_token, report_progress);
    } else {
        const std::size_t page_index = *parsed->page - 1U;
        if (page_index >= generated->scene->pages.size()) {
            return usage(errors, "requested page does not exist in the generated document");
        }
        if (parsed->format == ExportFormat::svg) {
            exported = render::export_svg(*generated, page_index, destination,
                render::RenderOptions{parsed->appearance, std::nullopt, true}, stop_token);
        } else {
            exported = render::export_png(*generated, page_index, destination, parsed->dpi,
                render::RenderOptions{parsed->appearance, std::nullopt, true}, stop_token);
        }
        if (exported) report_progress(1U, 1U);
    }
    if (!exported) return report_error(errors, exported.error());

    reservation.release();
    output << "Exported " << (parsed->format == ExportFormat::pdf
        ? generated->scene->pages.size() : 1U) << " page(s) to " << parsed->output_path.string() << '\n';
    return 0;
}

} // namespace hw::cli
