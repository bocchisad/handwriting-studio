#include "hw/render/renderer.hpp"

#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QImage>
#include <QImageWriter>
#include <QIODevice>
#include <QMarginsF>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPainterPath>
#include <QPdfWriter>
#include <QPen>
#include <QSaveFile>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <variant>

namespace hw::render {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

[[nodiscard]] std::string number(double value);
[[nodiscard]] std::string color_hex(geometry::Color color);

constexpr std::size_t kMaximumPages = 10'000U;
constexpr std::size_t kMaximumItemsPerPage = 1'000'000U;
constexpr std::size_t kMaximumPathCommands = 500'000U;
constexpr std::size_t kMaximumSvgBytes = 64U * 1024U * 1024U;
constexpr std::uint64_t kMaximumRasterPixels = 50'000'000U;
constexpr unsigned int kMaximumRasterDpi = 1200U;
constexpr double kMaximumPageDimensionMm = 10'000.0;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] Result<void> check_cancelled(const std::stop_token stop_token)
{
    if (stop_token.stop_requested()) {
        return std::unexpected{make_error(ErrorCode::operation_cancelled, "export was cancelled")};
    }
    return {};
}

[[nodiscard]] QColor to_qcolor(const geometry::Color color) noexcept
{
    return QColor{static_cast<int>(color.red), static_cast<int>(color.green),
                  static_cast<int>(color.blue), static_cast<int>(color.alpha)};
}

[[nodiscard]] geometry::Color selected_color(const geometry::Color original,
                                              const RenderOptions& options) noexcept
{
    if (!options.ink_override) {
        return original;
    }
    return geometry::Color{options.ink_override->red, options.ink_override->green,
                           options.ink_override->blue,
                           static_cast<std::uint8_t>((static_cast<unsigned int>(original.alpha) *
                                                      static_cast<unsigned int>(options.ink_override->alpha)) /
                                                     255U)};
}

[[nodiscard]] geometry::Color background_line_color(const geometry::Color background) noexcept
{
    const double luminance = 0.2126 * static_cast<double>(background.red) +
                             0.7152 * static_cast<double>(background.green) +
                             0.0722 * static_cast<double>(background.blue);
    return luminance >= 140.0 ? geometry::Color{55, 76, 104, 112}
                              : geometry::Color{205, 220, 239, 128};
}

[[nodiscard]] double background_grid_step(const engine::Page& page) noexcept
{
    return std::max(5.0, std::max(page.width_mm, page.height_mm) / 2000.0);
}

void append_svg_background_pattern(std::string& output,
                                   const engine::Page& page,
                                   const application::DocumentAppearance& appearance)
{
    if (appearance.background_style == application::PageBackgroundStyle::blank) return;
    const bool grid = appearance.background_style == application::PageBackgroundStyle::grid;
    const double step = grid ? background_grid_step(page) : 8.0;
    output += "  <path d=\"";
    if (grid) {
        for (double x = step; x < page.width_mm; x += step) {
            output += "M" + number(x) + " 0 V" + number(page.height_mm) + " ";
        }
    }
    for (double y = step; y < page.height_mm; y += step) {
        output += "M0 " + number(y) + " H" + number(page.width_mm) + " ";
    }
    const geometry::Color line_color = background_line_color(appearance.page_color);
    output += "\" fill=\"none\" stroke=\"" + color_hex(line_color) +
              "\" stroke-opacity=\"" + number(static_cast<double>(line_color.alpha) / 255.0) +
              "\" stroke-width=\"0.15\"/>\n";
}

void paint_background_pattern(QPainter& painter,
                              const engine::Page& page,
                              const application::DocumentAppearance& appearance)
{
    if (appearance.background_style == application::PageBackgroundStyle::blank) return;
    const bool grid = appearance.background_style == application::PageBackgroundStyle::grid;
    const double step = grid ? background_grid_step(page) : 8.0;
    painter.save();
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen{to_qcolor(background_line_color(appearance.page_color)), 0.15});
    if (grid) {
        for (double x = step; x < page.width_mm; x += step) {
            painter.drawLine(QPointF{x, 0.0}, QPointF{x, page.height_mm});
        }
    }
    for (double y = step; y < page.height_mm; y += step) {
        painter.drawLine(QPointF{0.0, y}, QPointF{page.width_mm, y});
    }
    painter.restore();
}

[[nodiscard]] bool finite(const double value) noexcept
{
    return std::isfinite(value);
}

[[nodiscard]] Result<void> validate_page(const engine::Page& page,
                                         const std::stop_token stop_token = {})
{
    if (!finite(page.width_mm) || !finite(page.height_mm) || page.width_mm <= 0.0 ||
        page.height_mm <= 0.0 || page.width_mm > kMaximumPageDimensionMm ||
        page.height_mm > kMaximumPageDimensionMm) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "scene page has invalid physical dimensions")};
    }
    if (page.items.size() > kMaximumItemsPerPage) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "scene page item count exceeds the render limit")};
    }

    std::size_t command_count = 0U;
    for (const auto& item : page.items) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return cancelled;
        }
        if (!finite(item.baseline_mm.x) || !finite(item.baseline_mm.y) || !finite(item.advance_mm) ||
            item.advance_mm < 0.0) {
            return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                              "scene contains invalid glyph geometry")};
        }
        for (const auto& path : item.paths_mm) {
            if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
                return cancelled;
            }
            if (path.path.commands.size() > kMaximumPathCommands - command_count) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "scene path command count exceeds the render limit")};
            }
            command_count += path.path.commands.size();
            if (const auto valid = geometry::validate_styled_path(path); !valid) {
                return std::unexpected{valid.error()};
            }
        }
    }
    return {};
}

[[nodiscard]] Result<void> validate_export(const engine::GenerationResult& generated,
                                           const std::stop_token stop_token = {})
{
    if (!generated.scene || generated.scene->pages.empty() ||
        generated.scene->pages.size() > kMaximumPages) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "generation result has no pages or exceeds the export page limit")};
    }
    if (!generated.export_allowed) {
        return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                          "scene has blocking diagnostics and cannot be exported")};
    }
    for (const auto& page : generated.scene->pages) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return cancelled;
        }
        if (const auto valid = validate_page(page, stop_token); !valid) {
            return valid;
        }
        for (const auto& item : page.items) {
            if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
                return cancelled;
            }
            if (item.kind == engine::SceneItemKind::missing_glyph) {
                return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                                  "scene with missing glyphs cannot be exported")};
            }
        }
    }
    return {};
}

[[nodiscard]] Result<QPainterPath> to_qpainter_path(const geometry::Path& path,
                                                    const std::stop_token stop_token)
{
    QPainterPath result;
    for (const auto& command : path.commands) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return std::unexpected{cancelled.error()};
        }
        std::visit([&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, geometry::MoveTo>) {
                result.moveTo(value.point.x, value.point.y);
            } else if constexpr (std::is_same_v<T, geometry::LineTo>) {
                result.lineTo(value.point.x, value.point.y);
            } else if constexpr (std::is_same_v<T, geometry::QuadraticTo>) {
                result.quadTo(value.control.x, value.control.y, value.point.x, value.point.y);
            } else if constexpr (std::is_same_v<T, geometry::CubicTo>) {
                result.cubicTo(value.control1.x, value.control1.y, value.control2.x,
                               value.control2.y, value.point.x, value.point.y);
            } else {
                result.closeSubpath();
            }
        }, command);
    }
    return result;
}

[[nodiscard]] Qt::PenCapStyle to_qt_cap(const geometry::StrokeLineCap cap) noexcept
{
    switch (cap) {
    case geometry::StrokeLineCap::butt: return Qt::FlatCap;
    case geometry::StrokeLineCap::round: return Qt::RoundCap;
    case geometry::StrokeLineCap::square: return Qt::SquareCap;
    }
    return Qt::FlatCap;
}

[[nodiscard]] Qt::PenJoinStyle to_qt_join(const geometry::StrokeLineJoin join) noexcept
{
    switch (join) {
    case geometry::StrokeLineJoin::miter: return Qt::MiterJoin;
    case geometry::StrokeLineJoin::round: return Qt::RoundJoin;
    case geometry::StrokeLineJoin::bevel: return Qt::BevelJoin;
    }
    return Qt::MiterJoin;
}

[[nodiscard]] Result<void> paint_path(QPainter& painter, const geometry::StyledPath& styled_path,
                                      const RenderOptions& options,
                                      const std::stop_token stop_token)
{
    auto path = to_qpainter_path(styled_path.path, stop_token);
    if (!path) {
        return std::unexpected{path.error()};
    }
    path->setFillRule(styled_path.paint.fill_rule == geometry::FillRule::evenodd
                         ? Qt::OddEvenFill
                         : Qt::WindingFill);

    QBrush brush = Qt::NoBrush;
    if (styled_path.paint.fill) {
        brush = QBrush{to_qcolor(selected_color(*styled_path.paint.fill, options))};
    }
    QPen pen = Qt::NoPen;
    if (styled_path.paint.stroke) {
        const auto& stroke = *styled_path.paint.stroke;
        pen = QPen{to_qcolor(selected_color(stroke.color, options))};
        pen.setWidthF(stroke.width);
        pen.setCapStyle(to_qt_cap(stroke.line_cap));
        pen.setJoinStyle(to_qt_join(stroke.line_join));
        pen.setMiterLimit(stroke.miter_limit);
    }
    painter.setBrush(brush);
    painter.setPen(pen);
    painter.drawPath(*path);
    return {};
}

[[nodiscard]] std::string number(const double value)
{
    std::array<char, 64> buffer{};
    const auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(),
                                            value, std::chars_format::general, 17);
    if (error != std::errc{}) {
        return {};
    }
    return {buffer.data(), end};
}

[[nodiscard]] std::string xml_escape(const std::string_view value)
{
    std::string escaped;
    escaped.reserve(value.size());
    for (const char character : value) {
        switch (character) {
        case '&': escaped += "&amp;"; break;
        case '<': escaped += "&lt;"; break;
        case '>': escaped += "&gt;"; break;
        case '\"': escaped += "&quot;"; break;
        case '\'': escaped += "&apos;"; break;
        default: escaped.push_back(character); break;
        }
    }
    return escaped;
}

[[nodiscard]] std::string color_hex(const geometry::Color color)
{
    constexpr char kHex[] = "0123456789abcdef";
    std::string result{"#000000"};
    const std::array<std::uint8_t, 3> channels{color.red, color.green, color.blue};
    for (std::size_t index = 0U; index < channels.size(); ++index) {
        result[1U + index * 2U] = kHex[channels[index] >> 4U];
        result[2U + index * 2U] = kHex[channels[index] & 0x0fU];
    }
    return result;
}

[[nodiscard]] const char* fill_rule_name(const geometry::FillRule rule) noexcept
{
    return rule == geometry::FillRule::evenodd ? "evenodd" : "nonzero";
}

[[nodiscard]] const char* line_cap_name(const geometry::StrokeLineCap cap) noexcept
{
    switch (cap) {
    case geometry::StrokeLineCap::butt: return "butt";
    case geometry::StrokeLineCap::round: return "round";
    case geometry::StrokeLineCap::square: return "square";
    }
    return "butt";
}

[[nodiscard]] const char* line_join_name(const geometry::StrokeLineJoin join) noexcept
{
    switch (join) {
    case geometry::StrokeLineJoin::miter: return "miter";
    case geometry::StrokeLineJoin::round: return "round";
    case geometry::StrokeLineJoin::bevel: return "bevel";
    }
    return "miter";
}

[[nodiscard]] Result<void> append_svg_path(std::string& output,
                                           const geometry::StyledPath& styled_path,
                                           const RenderOptions& options,
                                           const std::stop_token stop_token)
{
    output += "  <path fill-rule=\"";
    output += fill_rule_name(styled_path.paint.fill_rule);
    output += "\" d=\"";
    for (const auto& command : styled_path.path.commands) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return cancelled;
        }
        std::visit([&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, geometry::MoveTo>) {
                output += "M" + number(value.point.x) + " " + number(value.point.y) + " ";
            } else if constexpr (std::is_same_v<T, geometry::LineTo>) {
                output += "L" + number(value.point.x) + " " + number(value.point.y) + " ";
            } else if constexpr (std::is_same_v<T, geometry::QuadraticTo>) {
                output += "Q" + number(value.control.x) + " " + number(value.control.y) + " " +
                          number(value.point.x) + " " + number(value.point.y) + " ";
            } else if constexpr (std::is_same_v<T, geometry::CubicTo>) {
                output += "C" + number(value.control1.x) + " " + number(value.control1.y) + " " +
                          number(value.control2.x) + " " + number(value.control2.y) + " " +
                          number(value.point.x) + " " + number(value.point.y) + " ";
            } else {
                output += "Z ";
            }
        }, command);
    }
    if (!output.empty() && output.back() == ' ') {
        output.pop_back();
    }
    output += "\"";
    if (styled_path.paint.fill) {
        const auto fill = selected_color(*styled_path.paint.fill, options);
        output += " fill=\"" + color_hex(fill) + "\"";
        if (fill.alpha < 255U) {
            output += " fill-opacity=\"" + number(static_cast<double>(fill.alpha) / 255.0) + "\"";
        }
    } else {
        output += " fill=\"none\"";
    }
    if (styled_path.paint.stroke) {
        const auto& stroke = *styled_path.paint.stroke;
        const auto color = selected_color(stroke.color, options);
        output += " stroke=\"" + color_hex(color) + "\" stroke-width=\"" +
                  number(stroke.width) + "\" stroke-linecap=\"" + line_cap_name(stroke.line_cap) +
                  "\" stroke-linejoin=\"" + line_join_name(stroke.line_join) +
                  "\" stroke-miterlimit=\"" + number(stroke.miter_limit) + "\"";
        if (color.alpha < 255U) {
            output += " stroke-opacity=\"" + number(static_cast<double>(color.alpha) / 255.0) + "\"";
        }
    } else {
        output += " stroke=\"none\"";
    }
    output += "/>\n";
    if (output.size() > kMaximumSvgBytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "SVG output exceeds the 64-MiB render limit")};
    }
    return {};
}

[[nodiscard]] Result<std::string> make_svg(const engine::GenerationResult& generated,
                                           const std::size_t page_index,
                                           const RenderOptions& options,
                                           const std::stop_token stop_token)
{
    if (const auto valid = validate_export(generated, stop_token); !valid) {
        return std::unexpected{valid.error()};
    }
    if (page_index >= generated.scene->pages.size()) {
        return std::unexpected{make_error(ErrorCode::invalid_argument, "SVG page index is outside the scene")};
    }
    const auto& page = generated.scene->pages[page_index];
    std::string output;
    output.reserve(512U);
    output += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
    output += "<svg xmlns=\"http://www.w3.org/2000/svg\" version=\"1.1\" width=\"" +
              number(page.width_mm) + "mm\" height=\"" + number(page.height_mm) +
              "mm\" viewBox=\"0 0 " + number(page.width_mm) + " " + number(page.height_mm) + "\">\n";
    output += "  <title>" + xml_escape(generated.scene->disclosure_text) + "</title>\n";
    output += "  <path d=\"M0 0 H" + number(page.width_mm) + " V" + number(page.height_mm) +
              " H0 Z\" fill=\"" + color_hex(options.appearance.page_color) + "\"";
    if (options.appearance.page_color.alpha < 255U) {
        output += " fill-opacity=\"" + number(static_cast<double>(options.appearance.page_color.alpha) / 255.0) + "\"";
    }
    output += "/>\n";
    append_svg_background_pattern(output, page, options.appearance);
    if (output.size() > kMaximumSvgBytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "SVG output exceeds the 64-MiB render limit")};
    }
    for (const auto& item : page.items) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            return std::unexpected{cancelled.error()};
        }
        for (const auto& path : item.paths_mm) {
            if (const auto appended = append_svg_path(output, path, options, stop_token); !appended) {
                return std::unexpected{appended.error()};
            }
        }
        if (output.size() > kMaximumSvgBytes) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "SVG output exceeds the 64-MiB render limit")};
        }
    }
    if (options.draw_disclosure && !generated.scene->disclosure_text.empty()) {
        output += "  <text x=\"3\" y=\"" + number(page.height_mm - 3.0) +
                  "\" font-size=\"3mm\" font-family=\"sans-serif\" fill=\"#5a5a5a\">" +
                  xml_escape(generated.scene->disclosure_text) + "</text>\n";
    }
    output += "</svg>\n";
    if (output.size() > kMaximumSvgBytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "SVG output exceeds the 64-MiB render limit")};
    }
    if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
        return std::unexpected{cancelled.error()};
    }
    return output;
}

[[nodiscard]] Result<void> save_bytes(const QString& destination,
                                      const std::string_view bytes,
                                      const std::stop_token stop_token)
{
    QSaveFile file{destination};
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot open temporary SVG output: " + file.errorString().toStdString())};
    }
    constexpr std::size_t kWriteChunk = 64U * 1024U;
    for (std::size_t offset = 0U; offset < bytes.size();) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            file.cancelWriting();
            return cancelled;
        }
        const auto count = std::min(kWriteChunk, bytes.size() - offset);
        const QByteArray data{bytes.data() + offset, static_cast<qsizetype>(count)};
        if (file.write(data) != data.size()) {
            const auto cause = file.errorString().toStdString();
            file.cancelWriting();
            return std::unexpected{make_error(ErrorCode::io_error, "cannot write SVG output: " + cause)};
        }
        offset += count;
    }
    if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
        file.cancelWriting();
        return cancelled;
    }
    if (!file.commit()) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot atomically replace SVG destination: " +
                                              file.errorString().toStdString())};
    }
    return {};
}

[[nodiscard]] Result<void> prepare_export(const engine::GenerationResult& generated,
                                          const std::size_t page_index,
                                          const std::stop_token stop_token)
{
    if (const auto valid = validate_export(generated, stop_token); !valid) {
        return valid;
    }
    if (page_index >= generated.scene->pages.size()) {
        return std::unexpected{make_error(ErrorCode::invalid_argument, "page index is outside the scene")};
    }
    return {};
}

} // namespace

Result<void> paint_page(QPainter& painter, const engine::Scene& scene,
                        const std::size_t page_index, const RenderOptions& options,
                        const std::stop_token stop_token)
{
    if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
        return cancelled;
    }
    if (page_index >= scene.pages.size()) {
        return std::unexpected{make_error(ErrorCode::invalid_argument, "page index is outside the scene")};
    }
    const auto& page = scene.pages[page_index];
    if (const auto valid = validate_page(page, stop_token); !valid) {
        return valid;
    }

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(QRectF{0.0, 0.0, page.width_mm, page.height_mm},
                     to_qcolor(options.appearance.page_color));
    paint_background_pattern(painter, page, options.appearance);
    Result<void> paint_result;
    for (const auto& item : page.items) {
        if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
            paint_result = std::unexpected{cancelled.error()};
            break;
        }
        if (item.kind == engine::SceneItemKind::missing_glyph) {
            const QRectF marker{item.baseline_mm.x, item.baseline_mm.y - 4.0,
                                std::max(item.advance_mm, 2.0), 4.0};
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen{QColor{180, 32, 32}, 0.25});
            painter.drawRect(marker);
            painter.drawLine(marker.topLeft(), marker.bottomRight());
            painter.drawLine(marker.topRight(), marker.bottomLeft());
            continue;
        }
        for (const auto& path : item.paths_mm) {
            if (const auto painted = paint_path(painter, path, options, stop_token); !painted) {
                paint_result = std::unexpected{painted.error()};
                break;
            }
        }
        if (!paint_result) {
            break;
        }
    }
    if (paint_result && options.draw_disclosure && !scene.disclosure_text.empty()) {
        QFont font = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
        font.setPixelSize(3);
        painter.setFont(font);
        painter.setPen(QColor{90, 90, 90});
        painter.drawText(QPointF{3.0, page.height_mm - 3.0},
                         QString::fromUtf8(scene.disclosure_text.data(),
                                           static_cast<qsizetype>(scene.disclosure_text.size())));
    }
    if (paint_result && stop_token.stop_requested()) {
        paint_result = std::unexpected{make_error(ErrorCode::operation_cancelled,
                                                  "export was cancelled")};
    }
    painter.restore();
    return paint_result;
}

Result<void> export_svg(const engine::GenerationResult& generated,
                        const std::size_t page_index,
                        const QString& destination,
                        const RenderOptions& options,
                        const std::stop_token stop_token)
{
    const auto svg = make_svg(generated, page_index, options, stop_token);
    if (!svg) {
        return std::unexpected{svg.error()};
    }
    return save_bytes(destination, *svg, stop_token);
}

Result<void> export_png(const engine::GenerationResult& generated,
                        const std::size_t page_index,
                        const QString& destination,
                        const unsigned int dpi,
                        const RenderOptions& options,
                        const std::stop_token stop_token)
{
    if (const auto valid = prepare_export(generated, page_index, stop_token); !valid) {
        return valid;
    }
    if (dpi == 0U || dpi > kMaximumRasterDpi) {
        return std::unexpected{make_error(ErrorCode::invalid_argument, "PNG DPI is outside the supported range 1–1200")};
    }
    const auto& page = generated.scene->pages[page_index];
    const double pixels_per_mm = static_cast<double>(dpi) / 25.4;
    const double width_rounded = std::round(page.width_mm * pixels_per_mm);
    const double height_rounded = std::round(page.height_mm * pixels_per_mm);
    if (width_rounded < 1.0 || height_rounded < 1.0 ||
        width_rounded > static_cast<double>(std::numeric_limits<int>::max()) ||
        height_rounded > static_cast<double>(std::numeric_limits<int>::max())) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "PNG page dimensions exceed raster limits")};
    }
    const auto width = static_cast<std::uint64_t>(width_rounded);
    const auto height = static_cast<std::uint64_t>(height_rounded);
    if (width > kMaximumRasterPixels / height) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "PNG pixel count exceeds the 50-megapixel limit")};
    }

    QImage image{static_cast<int>(width), static_cast<int>(height), QImage::Format_ARGB32_Premultiplied};
    if (image.isNull()) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "could not allocate PNG page buffer")};
    }
    image.fill(to_qcolor(options.appearance.page_color));
    const auto dots_per_meter = static_cast<int>(std::lround(static_cast<double>(dpi) / 0.0254));
    image.setDotsPerMeterX(dots_per_meter);
    image.setDotsPerMeterY(dots_per_meter);
    image.setText("Description", QString::fromUtf8(generated.scene->disclosure_text.data(),
                                                    static_cast<qsizetype>(generated.scene->disclosure_text.size())));
    image.setText("Software", QStringLiteral("Handwriting Studio"));

    QPainter painter{&image};
    if (!painter.isActive()) {
        return std::unexpected{make_error(ErrorCode::io_error, "could not start PNG painter")};
    }
    painter.scale(pixels_per_mm, pixels_per_mm);
    const auto painted = paint_page(painter, *generated.scene, page_index, options, stop_token);
    const bool painter_ended = painter.end();
    if (!painted) {
        return painted;
    }
    if (!painter_ended) {
        return std::unexpected{make_error(ErrorCode::io_error, "could not finish PNG painting")};
    }
    if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
        return cancelled;
    }

    QSaveFile file{destination};
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot open temporary PNG output: " + file.errorString().toStdString())};
    }
    QImageWriter writer{&file, "png"};
    if (!writer.write(image)) {
        const auto cause = writer.errorString().toStdString();
        file.cancelWriting();
        return std::unexpected{make_error(ErrorCode::io_error, "cannot encode PNG output: " + cause)};
    }
    if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
        file.cancelWriting();
        return cancelled;
    }
    if (!file.commit()) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot atomically replace PNG destination: " +
                                              file.errorString().toStdString())};
    }
    return {};
}

Result<void> export_pdf(const engine::GenerationResult& generated,
                        const QString& destination,
                        const RenderOptions& options,
                        const std::stop_token stop_token,
                        ExportProgressCallback progress)
{
    if (const auto valid = validate_export(generated, stop_token); !valid) {
        return valid;
    }
    const auto& first_page = generated.scene->pages.front();
    for (const auto& page : generated.scene->pages) {
        if (page.width_mm != first_page.width_mm || page.height_mm != first_page.height_mm) {
            return std::unexpected{make_error(ErrorCode::invalid_argument,
                                              "PDF export requires consistent physical page dimensions")};
        }
    }

    QSaveFile file{destination};
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot open temporary PDF output: " + file.errorString().toStdString())};
    }
    bool render_succeeded = true;
    std::string failure;
    ErrorCode failure_code = ErrorCode::io_error;
    {
        QPdfWriter writer{&file};
        writer.setResolution(300);
        writer.setCreator(QStringLiteral("Handwriting Studio"));
        writer.setTitle(QString::fromUtf8(generated.scene->disclosure_text.data(),
                                          static_cast<qsizetype>(generated.scene->disclosure_text.size())));
        const QPageSize size{QSizeF{first_page.width_mm, first_page.height_mm}, QPageSize::Millimeter,
                             QStringLiteral("Handwriting Studio page"), QPageSize::ExactMatch};
        const QPageLayout layout{size, QPageLayout::Portrait, QMarginsF{0.0, 0.0, 0.0, 0.0},
                                 QPageLayout::Millimeter};
        if (!writer.setPageLayout(layout)) {
            render_succeeded = false;
            failure = "Qt rejected the requested physical PDF page size";
        } else {
            QPainter painter{&writer};
            if (!painter.isActive()) {
                render_succeeded = false;
                failure = "could not start PDF painter";
            } else {
                painter.scale(static_cast<double>(writer.resolution()) / 25.4,
                              static_cast<double>(writer.resolution()) / 25.4);
                for (std::size_t index = 0U; index < generated.scene->pages.size(); ++index) {
                    if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
                        render_succeeded = false;
                        failure = cancelled.error().message;
                        failure_code = cancelled.error().code;
                        break;
                    }
                    if (index > 0U && !writer.newPage()) {
                        render_succeeded = false;
                        failure = "could not create the next PDF page";
                        break;
                    }
                    const auto painted = paint_page(painter, *generated.scene, index, options, stop_token);
                    if (!painted) {
                        render_succeeded = false;
                        failure = painted.error().message;
                        failure_code = painted.error().code;
                        break;
                    }
                    if (progress) progress(index + 1U, generated.scene->pages.size());
                }
                if (!painter.end() && render_succeeded) {
                    render_succeeded = false;
                    failure = "could not finish PDF painting";
                }
            }
        }
    }
    if (!render_succeeded) {
        file.cancelWriting();
        return std::unexpected{make_error(failure_code, std::move(failure))};
    }
    if (const auto cancelled = check_cancelled(stop_token); !cancelled) {
        file.cancelWriting();
        return cancelled;
    }
    if (!file.commit()) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot atomically replace PDF destination: " +
                                              file.errorString().toStdString())};
    }
    return {};
}

} // namespace hw::render
