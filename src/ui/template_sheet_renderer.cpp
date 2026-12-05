#include "hw/ui/template_sheet_renderer.hpp"

#include "hw/import/template_symbols.hpp"

#include <QColor>
#include <QFile>
#include <QMarginsF>
#include <QPageLayout>
#include <QPageSize>
#include <QPainter>
#include <QPdfWriter>
#include <QPen>
#include <QSaveFile>
#include <QString>
#include <QUuid>

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace hw::ui {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] QString qstring_path(const std::filesystem::path& path)
{
    const auto encoded = path.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(encoded.data()),
                             static_cast<qsizetype>(encoded.size()));
}

[[nodiscard]] QPageLayout page_layout(const io::TemplatePageManifest& page)
{
    const QPageSize size{QSizeF{page.width_mm, page.height_mm}, QPageSize::Millimeter,
                         QStringLiteral("Handwriting Studio custom template")};
    return QPageLayout{size, QPageLayout::Portrait, QMarginsF{0.0, 0.0, 0.0, 0.0},
                       QPageLayout::Millimeter};
}

void draw_pattern(QPainter& painter, const import::TemplateSymbolPattern& pattern,
                  const double x, const double y, const double size)
{
    if (pattern.rows == 0U || pattern.columns == 0U || pattern.modules.empty()) return;
    painter.fillRect(QRectF{x, y, size, size}, Qt::white);
    painter.setPen(Qt::NoPen);
    painter.setBrush(Qt::black);
    const double module_width = size / static_cast<double>(pattern.columns);
    const double module_height = size / static_cast<double>(pattern.rows);
    for (std::uint32_t row = 0; row < pattern.rows; ++row) {
        for (std::uint32_t column = 0; column < pattern.columns; ++column) {
            if (!pattern.is_black(row, column)) continue;
            painter.drawRect(QRectF{x + static_cast<double>(column) * module_width,
                                    y + static_cast<double>(row) * module_height,
                                    module_width + 0.01, module_height + 0.01});
        }
    }
}

void draw_page(QPainter& painter, const io::TemplateManifest& manifest,
               const io::TemplatePageManifest& page, const import::TemplateSymbols& symbols)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(QRectF{0.0, 0.0, page.width_mm, page.height_mm}, Qt::white);

    QFont label_font{QStringLiteral("Sans")};
    label_font.setPixelSize(2);
    painter.setFont(label_font);
    painter.setPen(QColor{70, 82, 97});
    painter.drawText(QRectF{4.0, 3.0, page.width_mm - 8.0, 4.0}, Qt::AlignCenter,
                     QStringLiteral("Handwriting Studio · template %1 · page %2 / %3")
                         .arg(QString::fromStdString(manifest.template_id))
                         .arg(page.index + 1U)
                         .arg(manifest.pages.size()));

    const double qr_size = page.qr_size_mm;
    const double qr_x = page.qr_center_mm.x - qr_size / 2.0;
    const double qr_y = page.qr_center_mm.y - qr_size / 2.0;
    painter.fillRect(QRectF{qr_x - 2.0, qr_y - 2.0, qr_size + 4.0, qr_size + 4.0}, Qt::white);
    draw_pattern(painter, symbols.qr, qr_x, qr_y, qr_size);
    painter.setPen(QColor{100, 110, 122});
    painter.drawText(QRectF{qr_x - 1.0, qr_y + qr_size + 1.0, qr_size + 2.0, 2.5},
                     Qt::AlignCenter, QStringLiteral("Scan this code with the matching .hwtemplate"));

    for (std::size_t index = 0; index < page.markers.size(); ++index) {
        const auto& marker = page.markers[index];
        const double marker_x = marker.center_mm.x - marker.size_mm / 2.0;
        const double marker_y = marker.center_mm.y - marker.size_mm / 2.0;
        draw_pattern(painter, symbols.aruco[index], marker_x, marker_y, marker.size_mm);
    }

    const double units_per_em = static_cast<double>(manifest.source_metrics.units_per_em);
    for (const auto& cell : page.cells) {
        const QRectF cell_rect{cell.cell_rect_mm.x, cell.cell_rect_mm.y,
                               cell.cell_rect_mm.width, cell.cell_rect_mm.height};
        const QRectF em_rect{cell.em_rect_mm.x, cell.em_rect_mm.y,
                             cell.em_rect_mm.width, cell.em_rect_mm.height};
        painter.setPen(QPen{QColor{167, 184, 201}, 0.25});
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(cell_rect);

        painter.setPen(QPen{QColor{222, 229, 236}, 0.18, Qt::DashLine});
        painter.drawRect(em_rect);
        const double baseline_y = em_rect.y() + em_rect.height() *
                                  manifest.source_metrics.baseline / units_per_em;
        const double x_height_y = baseline_y - em_rect.height() *
                                  manifest.source_metrics.x_height / units_per_em;
        const double ascender_y = baseline_y - em_rect.height() *
                                  manifest.source_metrics.ascender / units_per_em;
        const double descender_y = baseline_y + em_rect.height() *
                                   manifest.source_metrics.descender / units_per_em;
        painter.setPen(QPen{QColor{185, 196, 207}, 0.16, Qt::DashLine});
        painter.drawLine(QPointF{em_rect.left(), baseline_y}, QPointF{em_rect.right(), baseline_y});
        painter.drawLine(QPointF{em_rect.left(), x_height_y}, QPointF{em_rect.right(), x_height_y});
        painter.drawLine(QPointF{em_rect.left(), ascender_y}, QPointF{em_rect.right(), ascender_y});
        painter.drawLine(QPointF{em_rect.left(), descender_y}, QPointF{em_rect.right(), descender_y});
        const double advance_x = em_rect.left() + em_rect.width() * cell.advance_units / units_per_em;
        painter.drawLine(QPointF{advance_x, em_rect.top()}, QPointF{advance_x, em_rect.bottom()});

        painter.setPen(QColor{90, 102, 116});
        painter.drawText(QRectF{cell_rect.left() + 0.8, cell_rect.top() + 0.4,
                                cell_rect.width() - 1.6, 3.0},
                         Qt::AlignLeft | Qt::AlignVCenter,
                         QString::fromUtf8(cell.glyph_key.data(),
                                           static_cast<qsizetype>(cell.glyph_key.size())));
        painter.drawText(QRectF{cell_rect.left() + 0.8, cell_rect.bottom() - 2.8,
                                cell_rect.width() - 1.6, 2.2},
                         Qt::AlignLeft | Qt::AlignVCenter,
                         QString::fromStdString(cell.id));
    }
    painter.restore();
}

[[nodiscard]] std::filesystem::path companion_manifest_path(std::filesystem::path pdf_path)
{
    pdf_path.replace_extension(".hwtemplate");
    return pdf_path;
}

[[nodiscard]] std::filesystem::path staging_path(const std::filesystem::path& destination,
                                                 const std::string_view suffix)
{
    auto result = destination;
    result += ".staging-" + std::string{suffix};
    return result;
}

void remove_file(const std::filesystem::path& path)
{
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

} // namespace

Result<void> write_template_pdf(const io::TemplateManifest& manifest,
                                const std::filesystem::path& pdf_path)
{
    if (pdf_path.empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "template PDF destination cannot be empty")};
    }
    if (const auto valid = io::validate_template_manifest(manifest); !valid) {
        return std::unexpected{valid.error()};
    }
    try {
        QSaveFile destination{qstring_path(pdf_path)};
        if (!destination.open(QIODevice::WriteOnly)) {
            return std::unexpected{make_error(ErrorCode::io_error,
                                              "cannot open template PDF destination: " +
                                                  destination.errorString().toStdString())};
        }
        {
            QPdfWriter writer{&destination};
            writer.setResolution(300);
            writer.setTitle(QStringLiteral("Handwriting Studio scan template"));
            writer.setCreator(QStringLiteral("Handwriting Studio"));
            if (!writer.setPageLayout(page_layout(manifest.pages.front()))) {
                return std::unexpected{make_error(ErrorCode::io_error,
                                                  "cannot configure template PDF page dimensions")};
            }
            QPainter painter{&writer};
            if (!painter.isActive()) {
                return std::unexpected{make_error(ErrorCode::io_error,
                                                  "cannot start vector PDF painter")};
            }
            const double points_per_mm = static_cast<double>(writer.resolution()) / 25.4;
            painter.scale(points_per_mm, points_per_mm);
            for (std::size_t page_index = 0; page_index < manifest.pages.size(); ++page_index) {
                if (page_index > 0U) {
                    if (!writer.setPageLayout(page_layout(manifest.pages[page_index])) || !writer.newPage()) {
                        painter.end();
                        return std::unexpected{make_error(ErrorCode::io_error,
                                                          "cannot create a template PDF page")};
                    }
                }
                const auto symbols = import::make_template_symbols(
                    manifest, static_cast<std::uint32_t>(page_index));
                if (!symbols) {
                    painter.end();
                    return std::unexpected{symbols.error()};
                }
                draw_page(painter, manifest, manifest.pages[page_index], *symbols);
            }
            if (!painter.end()) {
                return std::unexpected{make_error(ErrorCode::io_error,
                                                  "cannot finalize template PDF page drawing")};
            }
        }
        if (!destination.commit()) {
            return std::unexpected{make_error(ErrorCode::io_error,
                                              "cannot atomically save template PDF: " +
                                                  destination.errorString().toStdString())};
        }
        return {};
    } catch (const std::exception& exception) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          std::string{"cannot render template PDF: "} + exception.what())};
    }
}

Result<void> export_template_sheet(const profile::ProfileSnapshot& source_profile,
                                   const std::span<const std::string> glyph_keys,
                                   const import::TemplateLayoutOptions& layout,
                                   const std::string_view template_id,
                                   const std::filesystem::path& pdf_path)
{
    if (pdf_path.empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "template PDF destination cannot be empty")};
    }
    const auto manifest = import::make_template_manifest(source_profile, glyph_keys, layout, template_id);
    if (!manifest) return std::unexpected{manifest.error()};
    const auto manifest_path = companion_manifest_path(pdf_path);
    std::error_code filesystem_error;
    if (std::filesystem::exists(pdf_path, filesystem_error) || filesystem_error ||
        std::filesystem::exists(manifest_path, filesystem_error) || filesystem_error) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "template PDF or companion manifest already exists; choose a new filename")};
    }
    const QString token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto staged_pdf = staging_path(pdf_path, token.toStdString());
    const auto staged_manifest = staging_path(manifest_path, token.toStdString());
    const auto rendered = write_template_pdf(*manifest, staged_pdf);
    if (!rendered) {
        remove_file(staged_pdf);
        return std::unexpected{rendered.error()};
    }
    const auto saved_manifest = io::save_template_manifest_atomically(*manifest, staged_manifest);
    if (!saved_manifest) {
        remove_file(staged_pdf);
        remove_file(staged_manifest);
        return std::unexpected{saved_manifest.error()};
    }
    if (!QFile::rename(qstring_path(staged_pdf), qstring_path(pdf_path))) {
        remove_file(staged_pdf);
        remove_file(staged_manifest);
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot publish template PDF destination")};
    }
    if (!QFile::rename(qstring_path(staged_manifest), qstring_path(manifest_path))) {
        remove_file(pdf_path);
        remove_file(staged_manifest);
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot publish companion template manifest")};
    }
    return {};
}

} // namespace hw::ui
