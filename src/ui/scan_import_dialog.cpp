#include "hw/ui/scan_import_dialog.hpp"

#include "hw/ui/template_sheet_renderer.hpp"
#include "hw/ui/localization.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QStringList>
#include <QVBoxLayout>
#include <QPixmap>
#include <QUuid>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace hw::ui {
namespace {

[[nodiscard]] QString text(const QObject& context, const char* english, const char* russian)
{
    return localize_ui_text(context, english, russian);
}

[[nodiscard]] std::filesystem::path filesystem_path(const QString& path)
{
    const QByteArray utf8 = path.toUtf8();
    std::u8string encoded;
    encoded.reserve(static_cast<std::size_t>(utf8.size()));
    for (const char value : std::string_view{utf8.constData(), static_cast<std::size_t>(utf8.size())}) {
        encoded.push_back(static_cast<char8_t>(static_cast<unsigned char>(value)));
    }
    return std::filesystem::path{encoded};
}

[[nodiscard]] QPainterPath make_preview_path(const geometry::Path& source,
                                             const profile::GlyphVariant& variant,
                                             const import::PixelRect& crop,
                                             const profile::ProfileMetrics& metrics)
{
    QPainterPath result;
    const double scale_x = static_cast<double>(crop.width) / variant.advance;
    const double scale_y = static_cast<double>(crop.height) /
                           (metrics.ascender + metrics.descender);
    const double baseline_top = variant.baseline - metrics.ascender;
    for (const auto& command : source.commands) {
        std::visit([&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, geometry::MoveTo>) {
                result.moveTo(value.point.x * scale_x,
                              (value.point.y - baseline_top) * scale_y);
            } else if constexpr (std::is_same_v<T, geometry::LineTo>) {
                result.lineTo(value.point.x * scale_x,
                              (value.point.y - baseline_top) * scale_y);
            } else if constexpr (std::is_same_v<T, geometry::QuadraticTo>) {
                const QPointF control{value.control.x * scale_x,
                                      (value.control.y - baseline_top) * scale_y};
                const QPointF end{value.point.x * scale_x,
                                  (value.point.y - baseline_top) * scale_y};
                result.quadTo(control, end);
            } else if constexpr (std::is_same_v<T, geometry::CubicTo>) {
                const QPointF control1{value.control1.x * scale_x,
                                       (value.control1.y - baseline_top) * scale_y};
                const QPointF control2{value.control2.x * scale_x,
                                       (value.control2.y - baseline_top) * scale_y};
                const QPointF end{value.point.x * scale_x,
                                  (value.point.y - baseline_top) * scale_y};
                result.cubicTo(control1, control2, end);
            } else if constexpr (std::is_same_v<T, geometry::ClosePath>) {
                result.closeSubpath();
            }
        }, command);
    }
    return result;
}

[[nodiscard]] QImage make_cell_preview(const import::RegisteredPage& page,
                                       const import::PixelRect& crop,
                                       const std::optional<import::CellCandidate>& candidate,
                                       const profile::ProfileMetrics& metrics)
{
    if (!page.raster.valid() || crop.width == 0U || crop.height == 0U ||
        crop.x > page.raster.width || crop.y > page.raster.height ||
        crop.width > page.raster.width - crop.x || crop.height > page.raster.height - crop.y) {
        return {};
    }
    QImage preview{static_cast<int>(crop.width), static_cast<int>(crop.height), QImage::Format_Grayscale8};
    if (preview.isNull()) return {};
    for (std::uint32_t y = 0; y < crop.height; ++y) {
        auto* row = preview.scanLine(static_cast<int>(y));
        const auto source_offset = static_cast<std::size_t>(crop.y + y) * page.raster.width + crop.x;
        std::copy_n(page.raster.grayscale.data() + source_offset, crop.width, row);
    }
    if (candidate && candidate->status == import::CellCandidateStatus::ready && candidate->variant) {
        QImage colored = preview.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter painter{&colored};
        for (const auto& styled : candidate->variant->paths) {
            const auto vector_path = make_preview_path(styled.path, *candidate->variant,
                                                       crop, metrics);
            if (styled.paint.fill) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor{220, 30, 45, 90});
                painter.drawPath(vector_path);
            } else if (styled.paint.stroke) {
                const double scale = static_cast<double>(crop.height) /
                                     (metrics.ascender + metrics.descender);
                QPen pen{QColor{220, 30, 45, 210}};
                pen.setWidthF(std::max(1.0, styled.paint.stroke->width * scale));
                pen.setCapStyle(Qt::RoundCap);
                pen.setJoinStyle(Qt::RoundJoin);
                painter.setPen(pen);
                painter.setBrush(Qt::NoBrush);
                painter.drawPath(vector_path);
            }
        }
        painter.end();
        return colored;
    }
    return preview;
}

[[nodiscard]] QString cell_status_text(const QObject& context,
                                       const import::CellCandidateStatus status,
                                       const bool skipped, const bool unresolved)
{
    if (skipped) return text(context, "Skipped", "Пропущено");
    if (unresolved) return text(context, "Needs review", "Нужна проверка");
    return status == import::CellCandidateStatus::ready
        ? text(context, "Ready", "Готово")
        : text(context, "Blank", "Пусто");
}

[[nodiscard]] QColor status_color(const bool skipped, const bool unresolved,
                                  const import::CellCandidateStatus status)
{
    if (skipped) return QColor{95, 108, 120};
    if (unresolved) return QColor{181, 89, 22};
    return status == import::CellCandidateStatus::ready ? QColor{30, 120, 68}
                                                         : QColor{110, 110, 110};
}

} // namespace

struct ScanImportDialog::CellReview {
    std::size_t page_position{};
    import::RegisteredCell cell;
    import::PixelRect crop;
    profile::GlyphKind kind{profile::GlyphKind::stroke};
    std::uint8_t threshold{150U};
    double simplification{0.75};
    double baseline{};
    double advance{};
    application::ScanImportAction action{application::ScanImportAction::append};
    std::string existing_variant_id;
    bool replacement_confirmed{};
    bool skipped{};
    bool reviewed{};
    bool unresolved{};
    std::optional<import::CellCandidate> candidate;
    std::string diagnostic;
};

ScanImportDialog::~ScanImportDialog() = default;

ScanImportDialog::ScanImportDialog(
    std::shared_ptr<const profile::ProfileSnapshot> target_profile,
    io::TemplateManifest manifest, import::RegisteredScanBatch batch, QWidget* parent)
    : QDialog{parent}, target_profile_{std::move(target_profile)}, manifest_{std::move(manifest)},
      batch_{std::move(batch)}
{
    setObjectName(QStringLiteral("scanImportReviewDialog"));
    setWindowTitle(text(*this, "Review scanned template", "Проверка отсканированного шаблона"));
    resize(1080, 760);
    for (std::size_t page_position = 0; page_position < batch_.pages.size(); ++page_position) {
        const auto& page = batch_.pages[page_position];
        for (const auto& cell : page.cells) {
            const auto& manifest_page = manifest_.pages[page.page_index];
            const auto found = std::ranges::find(manifest_page.cells, cell.cell_id,
                                                 &io::TemplateCellManifest::id);
            if (found == manifest_page.cells.end()) continue;
            cells_.push_back(CellReview{
                .page_position = page_position,
                .cell = cell,
                .crop = cell.crop,
                .kind = profile::GlyphKind::stroke,
                .threshold = 150U,
                .simplification = 0.75,
                .baseline = found->baseline_units,
                .advance = found->advance_units,
            });
        }
    }
    build_ui();
}

const std::optional<profile::ProfileSnapshot>& ScanImportDialog::imported_draft() const noexcept
{
    return imported_draft_;
}

std::optional<profile::ProfileSnapshot> ScanImportDialog::take_imported_draft()
{
    return std::move(imported_draft_);
}

void ScanImportDialog::build_ui()
{
    auto* root = new QVBoxLayout{this};
    root->setContentsMargins(14, 14, 14, 14);
    profile_mismatch_label_ = new QLabel{this};
    profile_mismatch_label_->setObjectName(QStringLiteral("scanProfileMismatch"));
    profile_mismatch_label_->setWordWrap(true);
    const bool profile_mismatch = !target_profile_ || target_profile_->id != manifest_.source_profile_id ||
                                  target_profile_->content_hash != manifest_.source_profile_hash;
    profile_mismatch_label_->setText(profile_mismatch
        ? text(*this,
               "This template was created from a different profile revision. Check each key and metric before importing.",
               "Шаблон создан из другой версии профиля. Перед импортом проверьте ключи и метрики.")
        : text(*this, "Template profile matches the current profile.",
               "Профиль шаблона совпадает с текущим профилем."));
    root->addWidget(profile_mismatch_label_);

    auto* page_row = new QHBoxLayout;
    page_row->addWidget(new QLabel{text(*this, "Scanned page", "Страница скана"), this});
    page_selector_ = new QComboBox{this};
    page_selector_->setObjectName(QStringLiteral("scanPageSelector"));
    for (std::size_t position = 0; position < batch_.pages.size(); ++position) {
        const auto index = batch_.pages[position].page_index;
        page_selector_->addItem(text(*this, "Page %1", "Страница %1")
                                    .arg(static_cast<qulonglong>(index + 1U)),
                                static_cast<qulonglong>(position));
    }
    page_row->addWidget(page_selector_);
    missing_pages_label_ = new QLabel{this};
    missing_pages_label_->setObjectName(QStringLiteral("missingScanPages"));
    QStringList missing;
    for (const auto index : batch_.missing_page_indexes) missing.push_back(QString::number(index + 1U));
    missing_pages_label_->setText(missing.isEmpty()
        ? text(*this, "No pages missing", "Все страницы получены")
        : text(*this, "Missing pages: ", "Нет страниц: ") + missing.join(QStringLiteral(", ")));
    page_row->addWidget(missing_pages_label_, 1);
    root->addLayout(page_row);

    auto* content = new QHBoxLayout;
    cell_list_ = new QListWidget{this};
    cell_list_->setObjectName(QStringLiteral("scanCellList"));
    cell_list_->setMinimumWidth(210);
    content->addWidget(cell_list_);

    auto* review_panel = new QWidget{this};
    auto* review_layout = new QVBoxLayout{review_panel};
    preview_ = new QLabel{review_panel};
    preview_->setObjectName(QStringLiteral("scanCellPreview"));
    preview_->setMinimumSize(360, 280);
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setStyleSheet(QStringLiteral("QLabel { background: #eef1f4; border: 1px solid #b9c2cc; }"));
    review_layout->addWidget(preview_, 2);

    auto* controls = new QFormLayout;
    glyph_key_ = new QLineEdit{review_panel};
    glyph_key_->setObjectName(QStringLiteral("scanGlyphKey"));
    mode_selector_ = new QComboBox{review_panel};
    mode_selector_->setObjectName(QStringLiteral("scanVectorizationMode"));
    mode_selector_->addItem(text(*this, "Centerline stroke", "Центральный штрих"),
                            static_cast<int>(profile::GlyphKind::stroke));
    mode_selector_->addItem(text(*this, "Filled outline", "Залитый контур"),
                            static_cast<int>(profile::GlyphKind::outline));
    threshold_ = new QSpinBox{review_panel};
    threshold_->setObjectName(QStringLiteral("scanThreshold"));
    threshold_->setRange(1, 254);
    simplification_ = new QDoubleSpinBox{review_panel};
    simplification_->setObjectName(QStringLiteral("scanSimplification"));
    simplification_->setRange(0.0, 16.0);
    simplification_->setDecimals(2);
    auto* crop_row = new QWidget{review_panel};
    auto* crop_layout = new QHBoxLayout{crop_row};
    crop_layout->setContentsMargins(0, 0, 0, 0);
    const auto make_crop_spin = [crop_row](const QString& name) {
        auto* spin = new QSpinBox{crop_row};
        spin->setObjectName(name);
        spin->setRange(0, 1'000'000);
        return spin;
    };
    crop_x_ = make_crop_spin(QStringLiteral("scanCropX"));
    crop_y_ = make_crop_spin(QStringLiteral("scanCropY"));
    crop_width_ = make_crop_spin(QStringLiteral("scanCropWidth"));
    crop_height_ = make_crop_spin(QStringLiteral("scanCropHeight"));
    crop_layout->addWidget(crop_x_);
    crop_layout->addWidget(crop_y_);
    crop_layout->addWidget(crop_width_);
    crop_layout->addWidget(crop_height_);
    baseline_ = new QDoubleSpinBox{review_panel};
    baseline_->setObjectName(QStringLiteral("scanBaseline"));
    advance_ = new QDoubleSpinBox{review_panel};
    advance_->setObjectName(QStringLiteral("scanAdvance"));
    candidate_status_ = new QLabel{review_panel};
    candidate_status_->setObjectName(QStringLiteral("scanCandidateStatus"));
    candidate_status_->setWordWrap(true);
    skip_cell_ = new QCheckBox{text(*this, "Skip this cell", "Пропустить символ"), review_panel};
    skip_cell_->setObjectName(QStringLiteral("scanSkipCell"));
    import_action_ = new QComboBox{review_panel};
    import_action_->setObjectName(QStringLiteral("scanImportAction"));
    import_action_->addItem(text(*this, "Append new variant", "Добавить вариант"),
                            static_cast<int>(application::ScanImportAction::append));
    import_action_->addItem(text(*this, "Replace selected variant…", "Заменить выбранный вариант…"),
                            static_cast<int>(application::ScanImportAction::replace));
    existing_variant_ = new QComboBox{review_panel};
    existing_variant_->setObjectName(QStringLiteral("scanExistingVariant"));
    replacement_confirmed_ = new QCheckBox{text(*this, "I confirm this replacement", "Подтверждаю замену"),
                                             review_panel};
    replacement_confirmed_->setObjectName(QStringLiteral("scanReplaceConsent"));
    revectorize_button_ = new QPushButton{text(*this, "Re-vectorize", "Векторизовать снова"), review_panel};
    revectorize_button_->setObjectName(QStringLiteral("scanRevectorizeButton"));
    skip_button_ = new QPushButton{text(*this, "Skip cell", "Пропустить символ"), review_panel};
    skip_button_->setObjectName(QStringLiteral("scanSkipButton"));
    auto* review_actions = new QHBoxLayout;
    review_actions->addWidget(revectorize_button_);
    review_actions->addWidget(skip_button_);
    controls->addRow(text(*this, "Glyph key", "Ключ символа"), glyph_key_);
    controls->addRow(text(*this, "Vectorization", "Векторизация"), mode_selector_);
    controls->addRow(text(*this, "Ink threshold", "Порог чернил"), threshold_);
    controls->addRow(text(*this, "Curve simplification", "Упрощение кривой"), simplification_);
    controls->addRow(text(*this, "Crop x / y / width / height (px)", "Обрезка x / y / ширина / высота (пикс.)"), crop_row);
    controls->addRow(text(*this, "Baseline (source em units)", "Базовая линия (единицы исходного em)"), baseline_);
    controls->addRow(text(*this, "Advance (source em units)", "Шаг (единицы исходного em)"), advance_);
    controls->addRow(QString{}, candidate_status_);
    controls->addRow(QString{}, skip_cell_);
    controls->addRow(text(*this, "Import policy", "Способ импорта"), import_action_);
    controls->addRow(text(*this, "Existing variant", "Существующий вариант"), existing_variant_);
    controls->addRow(QString{}, replacement_confirmed_);
    controls->addRow(QString{}, review_actions);
    review_layout->addLayout(controls, 1);
    content->addWidget(review_panel, 1);
    root->addLayout(content, 1);

    auto* buttons = new QDialogButtonBox{QDialogButtonBox::Cancel, this};
    buttons->setObjectName(QStringLiteral("scanImportDialogButtons"));
    auto* import_button = buttons->addButton(text(*this, "Import reviewed cells", "Импортировать проверенные символы"),
                                              QDialogButtonBox::AcceptRole);
    import_button->setObjectName(QStringLiteral("scanApplyImportButton"));
    root->addWidget(buttons);

    QObject::connect(page_selector_, qOverload<int>(&QComboBox::currentIndexChanged), this,
                     [this] { save_current_controls(); rebuild_cell_list(); });
    QObject::connect(cell_list_, &QListWidget::currentRowChanged, this,
                     [this](const int row) { select_cell(row); });
    QObject::connect(revectorize_button_, &QPushButton::clicked, this,
                     [this] { revectorize_current(); });
    QObject::connect(skip_button_, &QPushButton::clicked, this,
                     [this] { skip_current(); });
    QObject::connect(glyph_key_, &QLineEdit::textChanged, this,
                     [this] { if (!loading_controls_) update_conflict_controls(); });
    QObject::connect(import_action_, qOverload<int>(&QComboBox::currentIndexChanged), this,
                     [this] { if (!loading_controls_) update_conflict_controls(); });
    QObject::connect(skip_cell_, &QCheckBox::toggled, this, [this](const bool skipped) {
        if (loading_controls_ || current_cell_index_ < 0) return;
        auto& state = cells_[static_cast<std::size_t>(current_cell_index_)];
        state.skipped = skipped;
        if (skipped) {
            state.reviewed = true;
            state.diagnostic.clear();
        } else if (!state.candidate) {
            state.reviewed = false;
            state.unresolved = true;
        }
        update_candidate_preview();
        rebuild_cell_list();
    });
    const auto mark_stale = [this] {
        if (loading_controls_ || current_cell_index_ < 0) return;
        auto& state = cells_[static_cast<std::size_t>(current_cell_index_)];
        if (state.skipped) return;
        state.reviewed = false;
        state.unresolved = true;
        state.candidate.reset();
        state.diagnostic = "Settings changed; re-vectorize this cell or explicitly skip it.";
        candidate_status_->setText(text(*this, "Settings changed · re-vectorize or skip",
                                        "Параметры изменены · повторите векторизацию или пропустите"));
        rebuild_cell_list();
    };
    QObject::connect(mode_selector_, qOverload<int>(&QComboBox::currentIndexChanged), this, mark_stale);
    QObject::connect(threshold_, qOverload<int>(&QSpinBox::valueChanged), this, mark_stale);
    QObject::connect(simplification_, qOverload<double>(&QDoubleSpinBox::valueChanged), this, mark_stale);
    QObject::connect(crop_x_, qOverload<int>(&QSpinBox::valueChanged), this, mark_stale);
    QObject::connect(crop_y_, qOverload<int>(&QSpinBox::valueChanged), this, mark_stale);
    QObject::connect(crop_width_, qOverload<int>(&QSpinBox::valueChanged), this, mark_stale);
    QObject::connect(crop_height_, qOverload<int>(&QSpinBox::valueChanged), this, mark_stale);
    QObject::connect(baseline_, qOverload<double>(&QDoubleSpinBox::valueChanged), this, mark_stale);
    QObject::connect(advance_, qOverload<double>(&QDoubleSpinBox::valueChanged), this, mark_stale);
    QObject::connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    QObject::connect(import_button, &QPushButton::clicked, this,
                     [this] { apply_reviewed_batch(); });
    existing_variant_->setEnabled(false);
    replacement_confirmed_->setEnabled(false);
    rebuild_cell_list();
}

void ScanImportDialog::rebuild_cell_list()
{
    if (cell_list_ == nullptr || page_selector_ == nullptr) return;
    const int previous_index = current_cell_index_;
    const auto current_position = page_selector_->currentData().toULongLong();
    int desired_row = -1;
    {
        QSignalBlocker block{cell_list_};
        cell_list_->clear();
        int previous_row = -1;
        for (std::size_t index = 0; index < cells_.size(); ++index) {
            const auto& cell = cells_[index];
            if (cell.page_position != static_cast<std::size_t>(current_position)) continue;
            const QString name = QString::fromUtf8(cell.cell.glyph_key.data(),
                                                    static_cast<qsizetype>(cell.cell.glyph_key.size()));
            const auto status = cell.candidate ? cell.candidate->status : import::CellCandidateStatus::blank;
            auto* item = new QListWidgetItem{QString::fromStdString(cell.cell.cell_id) +
                                             QStringLiteral(" · ") + name +
                                             QStringLiteral(" · ") +
                                             (cell.reviewed
                                                  ? cell_status_text(*this, status, cell.skipped, cell.unresolved)
                                                  : text(*this, "Not reviewed", "Не проверено")),
                                             cell_list_};
            item->setData(Qt::UserRole, static_cast<qulonglong>(index));
            item->setForeground(cell.reviewed ? status_color(cell.skipped, cell.unresolved, status)
                                              : QColor{90, 100, 110});
            const int row = cell_list_->count() - 1;
            if (static_cast<int>(index) == previous_index) previous_row = row;
            if (desired_row < 0) desired_row = row;
        }
        if (previous_row >= 0) desired_row = previous_row;
        if (desired_row >= 0) cell_list_->setCurrentRow(desired_row);
    }
    if (desired_row < 0) {
        current_cell_index_ = -1;
        return;
    }
    const int selected_index = static_cast<int>(cell_list_->item(desired_row)->data(Qt::UserRole).toULongLong());
    if (selected_index != previous_index) {
        current_cell_index_ = selected_index;
        load_current_controls();
        if (!cells_[static_cast<std::size_t>(current_cell_index_)].reviewed) revectorize_current();
    } else {
        current_cell_index_ = selected_index;
    }
}

void ScanImportDialog::select_cell(const int row)
{
    save_current_controls();
    if (row < 0 || row >= cell_list_->count()) {
        current_cell_index_ = -1;
        return;
    }
    current_cell_index_ = static_cast<int>(cell_list_->item(row)->data(Qt::UserRole).toULongLong());
    load_current_controls();
    if (!cells_[static_cast<std::size_t>(current_cell_index_)].reviewed) revectorize_current();
    update_candidate_preview();
}

void ScanImportDialog::save_current_controls()
{
    if (loading_controls_ || current_cell_index_ < 0) return;
    auto& state = cells_[static_cast<std::size_t>(current_cell_index_)];
    state.cell.glyph_key = glyph_key_->text().toUtf8().toStdString();
    state.kind = static_cast<profile::GlyphKind>(mode_selector_->currentData().toInt());
    state.threshold = static_cast<std::uint8_t>(threshold_->value());
    state.simplification = simplification_->value();
    state.crop = import::PixelRect{static_cast<std::uint32_t>(crop_x_->value()),
                                   static_cast<std::uint32_t>(crop_y_->value()),
                                   static_cast<std::uint32_t>(crop_width_->value()),
                                   static_cast<std::uint32_t>(crop_height_->value())};
    state.baseline = baseline_->value();
    state.advance = advance_->value();
    state.action = static_cast<application::ScanImportAction>(import_action_->currentData().toInt());
    state.existing_variant_id = state.action == application::ScanImportAction::replace
        ? existing_variant_->currentData().toString().toStdString() : std::string{};
    state.replacement_confirmed = state.action == application::ScanImportAction::replace &&
                                  replacement_confirmed_->isChecked();
}

void ScanImportDialog::load_current_controls()
{
    if (current_cell_index_ < 0) return;
    loading_controls_ = true;
    const auto& state = cells_[static_cast<std::size_t>(current_cell_index_)];
    glyph_key_->setText(QString::fromUtf8(state.cell.glyph_key.data(),
                                         static_cast<qsizetype>(state.cell.glyph_key.size())));
    mode_selector_->setCurrentIndex(mode_selector_->findData(static_cast<int>(state.kind)));
    threshold_->setValue(state.threshold);
    simplification_->setValue(state.simplification);
    crop_x_->setMaximum(static_cast<int>(current_page()->raster.width));
    crop_y_->setMaximum(static_cast<int>(current_page()->raster.height));
    crop_width_->setMaximum(static_cast<int>(current_page()->raster.width));
    crop_height_->setMaximum(static_cast<int>(current_page()->raster.height));
    crop_x_->setValue(static_cast<int>(state.crop.x));
    crop_y_->setValue(static_cast<int>(state.crop.y));
    crop_width_->setValue(static_cast<int>(state.crop.width));
    crop_height_->setValue(static_cast<int>(state.crop.height));
    baseline_->setRange(0.0, static_cast<double>(manifest_.source_metrics.units_per_em));
    baseline_->setDecimals(2);
    baseline_->setValue(state.baseline);
    advance_->setRange(0.0, 1'000'000.0);
    advance_->setDecimals(2);
    advance_->setValue(state.advance);
    skip_cell_->setChecked(state.skipped);
    import_action_->setCurrentIndex(import_action_->findData(static_cast<int>(state.action)));
    replacement_confirmed_->setChecked(state.replacement_confirmed);
    candidate_status_->setText(state.diagnostic.empty()
        ? (state.candidate ? cell_status_text(*this, state.candidate->status,
                                              state.skipped, state.unresolved)
                           : text(*this, "Not reviewed yet", "Ещё не проверено"))
        : QString::fromStdString(state.diagnostic));
    update_conflict_controls();
    loading_controls_ = false;
}

void ScanImportDialog::update_conflict_controls()
{
    const QString key = glyph_key_->text();
    const bool replacing = import_action_->currentData().toInt() ==
                           static_cast<int>(application::ScanImportAction::replace);
    QSignalBlocker block{existing_variant_};
    existing_variant_->clear();
    if (target_profile_) {
        const auto glyph = std::ranges::find(target_profile_->glyphs,
                                             key.toUtf8().toStdString(), &profile::Glyph::key);
        if (glyph != target_profile_->glyphs.end()) {
            for (const auto& variant : glyph->variants) {
                existing_variant_->addItem(QString::fromStdString(variant.id),
                                           QString::fromStdString(variant.id));
            }
        }
    }
    existing_variant_->setEnabled(replacing && existing_variant_->count() > 0);
    replacement_confirmed_->setEnabled(replacing && existing_variant_->count() > 0);
}

void ScanImportDialog::update_candidate_preview()
{
    if (current_cell_index_ < 0) return;
    const auto& state = cells_[static_cast<std::size_t>(current_cell_index_)];
    const auto* page = current_page();
    if (page == nullptr) return;
    const QImage image = make_cell_preview(*page, state.crop, state.candidate,
                                          manifest_.source_metrics);
    preview_->setPixmap(QPixmap::fromImage(image).scaled(preview_->size(), Qt::KeepAspectRatio,
                                                        Qt::SmoothTransformation));
    if (!state.diagnostic.empty()) {
        candidate_status_->setText(QString::fromStdString(state.diagnostic));
    }
}

void ScanImportDialog::revectorize_current()
{
    save_current_controls();
    if (current_cell_index_ < 0) return;
    auto& state = cells_[static_cast<std::size_t>(current_cell_index_)];
    const auto* page = current_page();
    if (page == nullptr) return;
    import::VectorizationOptions options;
    options.threshold = state.threshold;
    options.simplification_tolerance_pixels = state.simplification;
    options.baseline_units = state.baseline;
    options.advance_units = state.advance;
    const auto candidate = import::vectorize_cell(page->raster, state.crop, state.kind,
                                                  options, manifest_.source_metrics);
    if (!candidate) {
        state.candidate.reset();
        state.unresolved = true;
        state.reviewed = false;
        state.skipped = false;
        state.diagnostic = candidate.error().message;
    } else {
        state.candidate = *candidate;
        state.unresolved = false;
        state.reviewed = true;
        state.diagnostic.clear();
        state.skipped = candidate->status == import::CellCandidateStatus::blank;
    }
    load_current_controls();
    update_candidate_preview();
    rebuild_cell_list();
}

void ScanImportDialog::skip_current()
{
    if (current_cell_index_ < 0) return;
    save_current_controls();
    auto& state = cells_[static_cast<std::size_t>(current_cell_index_)];
    state.skipped = true;
    state.reviewed = true;
    state.unresolved = false;
    state.diagnostic.clear();
    load_current_controls();
    update_candidate_preview();
    rebuild_cell_list();
}

void ScanImportDialog::apply_reviewed_batch()
{
    save_current_controls();
    if (!target_profile_) return;
    std::vector<application::ScanImportDecision> decisions;
    decisions.reserve(cells_.size());
    for (const auto& cell : cells_) {
        if (!cell.reviewed) {
            QMessageBox::warning(this, text(*this, "Cell needs review", "Нужна проверка символа"),
                                 QString::fromStdString(cell.cell.cell_id) + QStringLiteral(": ") +
                                     text(*this, "re-vectorize the cell or explicitly skip it.",
                                          "повторите векторизацию или явно пропустите символ."));
            return;
        }
        import::CellCandidate candidate;
        if (cell.candidate) {
            candidate = *cell.candidate;
        } else {
            candidate = import::CellCandidate{import::CellCandidateStatus::blank, cell.kind, 0U,
                                               std::nullopt};
        }
        if (!cell.skipped && (!cell.candidate ||
                              cell.candidate->status != import::CellCandidateStatus::ready)) {
            QMessageBox::warning(this, text(*this, "Cell has no vector geometry", "Нет векторной геометрии"),
                                 text(*this, "A blank or unresolved cell must be skipped or re-vectorized.",
                                      "Пустой или неразрешённый символ нужно пропустить или векторизовать снова."));
            return;
        }
        decisions.push_back(application::ScanImportDecision{
            .template_id = manifest_.template_id,
            .cell_id = cell.cell.cell_id,
            .glyph_key = cell.cell.glyph_key,
            .action = cell.skipped ? application::ScanImportAction::skip : cell.action,
            .existing_variant_id = cell.skipped ? std::string{} : cell.existing_variant_id,
            .replacement_confirmed = !cell.skipped && cell.replacement_confirmed,
            .candidate = std::move(candidate),
        });
    }
    const auto session = application::ScanImportSession::begin(target_profile_, manifest_.source_metrics);
    if (!session) {
        QMessageBox::warning(this, text(*this, "Scan import unavailable", "Импорт скана недоступен"),
                             QString::fromStdString(session.error().message));
        return;
    }
    const auto imported = session->apply_batch(decisions);
    if (!imported) {
        QMessageBox::warning(this, text(*this, "Scan import rejected", "Импорт скана отклонён"),
                             QString::fromStdString(imported.error().message));
        return;
    }
    imported_draft_ = std::move(*imported);
    accept();
}

import::RegisteredPage* ScanImportDialog::current_page() noexcept
{
    if (current_cell_index_ < 0) return nullptr;
    const auto& state = cells_[static_cast<std::size_t>(current_cell_index_)];
    if (state.page_position >= batch_.pages.size()) return nullptr;
    return &batch_.pages[state.page_position];
}

const import::RegisteredPage* ScanImportDialog::current_page() const noexcept
{
    if (current_cell_index_ < 0) return nullptr;
    const auto& state = cells_[static_cast<std::size_t>(current_cell_index_)];
    if (state.page_position >= batch_.pages.size()) return nullptr;
    return &batch_.pages[state.page_position];
}

void ScanImportDialog::create_template_sheet(QWidget* parent,
                                             const profile::ProfileSnapshot& source_profile)
{
    QDialog dialog{parent};
    dialog.setObjectName(QStringLiteral("templateCreationDialog"));
    dialog.setWindowTitle(text(dialog, "Create scan template", "Создать шаблон для сканирования"));
    dialog.resize(520, 620);
    auto* layout = new QVBoxLayout{&dialog};
    auto* description = new QLabel{text(dialog,
        "Choose the profile keys to print. Each cell will keep its key and source metrics in a companion manifest.",
        "Выберите символы профиля для печати. Манифест сохранит ключи и исходные метрики каждого поля."), &dialog};
    description->setWordWrap(true);
    layout->addWidget(description);
    auto* keys = new QListWidget{&dialog};
    keys->setObjectName(QStringLiteral("templateGlyphKeys"));
    for (const auto& glyph : source_profile.glyphs) {
        auto* item = new QListWidgetItem{QString::fromUtf8(glyph.key.data(),
                                                           static_cast<qsizetype>(glyph.key.size())), keys};
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked);
    }
    layout->addWidget(keys, 1);
    auto* page_size = new QComboBox{&dialog};
    page_size->setObjectName(QStringLiteral("templatePageSize"));
    page_size->addItem(QStringLiteral("A4"), static_cast<int>(import::TemplatePageSize::a4));
    page_size->addItem(QStringLiteral("A5"), static_cast<int>(import::TemplatePageSize::a5));
    page_size->addItem(QStringLiteral("Letter"), static_cast<int>(import::TemplatePageSize::letter));
    page_size->addItem(text(dialog, "Custom", "Свой размер"),
                       static_cast<int>(import::TemplatePageSize::custom));
    auto* custom_width = new QDoubleSpinBox{&dialog};
    custom_width->setObjectName(QStringLiteral("templateCustomWidth"));
    custom_width->setRange(1.0, 5000.0);
    custom_width->setDecimals(1);
    custom_width->setValue(210.0);
    custom_width->setSuffix(QStringLiteral(" mm"));
    auto* custom_height = new QDoubleSpinBox{&dialog};
    custom_height->setObjectName(QStringLiteral("templateCustomHeight"));
    custom_height->setRange(1.0, 5000.0);
    custom_height->setDecimals(1);
    custom_height->setValue(297.0);
    custom_height->setSuffix(QStringLiteral(" mm"));
    auto* margin = new QDoubleSpinBox{&dialog};
    margin->setObjectName(QStringLiteral("templateMargin"));
    margin->setRange(5.0, 40.0);
    margin->setValue(12.0);
    margin->setSuffix(QStringLiteral(" mm"));
    auto* form = new QFormLayout;
    form->addRow(text(dialog, "Page size", "Формат страницы"), page_size);
    form->addRow(text(dialog, "Custom width", "Своя ширина"), custom_width);
    form->addRow(text(dialog, "Custom height", "Своя высота"), custom_height);
    form->addRow(text(dialog, "Margins", "Поля"), margin);
    const auto update_custom_size_enabled = [page_size, custom_width, custom_height] {
        const bool custom = page_size->currentData().toInt() ==
                            static_cast<int>(import::TemplatePageSize::custom);
        custom_width->setEnabled(custom);
        custom_height->setEnabled(custom);
    };
    QObject::connect(page_size, &QComboBox::currentIndexChanged, &dialog,
                     update_custom_size_enabled);
    update_custom_size_enabled();
    layout->addLayout(form);
    auto* buttons = new QDialogButtonBox{QDialogButtonBox::Cancel, &dialog};
    auto* create_button = buttons->addButton(text(dialog, "Create PDF + manifest", "Создать PDF и манифест"),
                                              QDialogButtonBox::AcceptRole);
    create_button->setObjectName(QStringLiteral("createTemplateButton"));
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(create_button, &QPushButton::clicked, &dialog, [&] {
        std::vector<std::string> selected_keys;
        for (int row = 0; row < keys->count(); ++row) {
            const auto* item = keys->item(row);
            if (item->checkState() != Qt::Checked) continue;
            selected_keys.push_back(item->text().toUtf8().toStdString());
        }
        if (selected_keys.empty() || selected_keys.size() > 512U) {
            QMessageBox::warning(&dialog, text(dialog, "Select template keys", "Выберите символы"),
                                 text(dialog, "Select between 1 and 512 keys.",
                                      "Выберите от 1 до 512 символов."));
            return;
        }
        QString pdf_name = QFileDialog::getSaveFileName(
            &dialog, text(dialog, "Save template PDF", "Сохранить шаблон PDF"),
            QStringLiteral("handwriting-template.pdf"), QStringLiteral("PDF files (*.pdf)"));
        if (pdf_name.isEmpty()) return;
        if (!pdf_name.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) pdf_name += QStringLiteral(".pdf");
        import::TemplateLayoutOptions options;
        options.page_size = static_cast<import::TemplatePageSize>(page_size->currentData().toInt());
        options.custom_page_width_mm = custom_width->value();
        options.custom_page_height_mm = custom_height->value();
        options.margin_mm = margin->value();
        const auto template_id = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
        const auto exported = export_template_sheet(source_profile, selected_keys, options,
                                                    template_id, filesystem_path(pdf_name));
        if (!exported) {
            QMessageBox::critical(&dialog, text(dialog, "Template export failed", "Не удалось создать шаблон"),
                                  QString::fromStdString(exported.error().message));
            return;
        }
        QMessageBox::information(&dialog, text(dialog, "Template created", "Шаблон создан"),
                                 text(dialog, "The PDF and matching .hwtemplate manifest were saved.",
                                      "Сохранены PDF и соответствующий манифест .hwtemplate."));
        dialog.accept();
    });
    dialog.exec();
}

} // namespace hw::ui
