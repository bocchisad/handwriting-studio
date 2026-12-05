#include "hw/io/profile_loader.hpp"
#include "hw/io/template_manifest.hpp"
#include "hw/ui/main_window.hpp"
#include "hw/ui/localization.hpp"
#include "hw/ui/scan_import_coordinator.hpp"
#include "hw/ui/scan_import_dialog.hpp"
#include "hw/ui/template_sheet_renderer.hpp"
#include "hw/import/template_symbols.hpp"
#include "qt_test_support.hpp"

#include <gtest/gtest.h>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QProgressDialog>
#include <QSettings>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QtTest/QTest>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace hw;

constexpr std::string_view kTemplateId = "a1234567-b123-4cde-8fab-0123456789ab";
constexpr double kMillimetersPerInch = 25.4;

class UiLanguagePreferenceGuard final {
public:
    UiLanguagePreferenceGuard()
    {
        QSettings settings;
        existed_ = settings.contains(QStringLiteral("uiLanguage"));
        value_ = settings.value(QStringLiteral("uiLanguage"));
    }

    ~UiLanguagePreferenceGuard()
    {
        QSettings settings;
        if (existed_) settings.setValue(QStringLiteral("uiLanguage"), value_);
        else settings.remove(QStringLiteral("uiLanguage"));
        settings.sync();
    }

private:
    QVariant value_;
    bool existed_{};
};

[[nodiscard]] std::shared_ptr<const profile::ProfileSnapshot> load_profile()
{
    const auto loaded = io::load_profile(std::filesystem::path{HW_SOURCE_DIR} /
                                         "examples/synthetic-generation-profile");
    if (!loaded) throw std::runtime_error(loaded.error().message);
    return *loaded;
}

[[nodiscard]] io::TemplateManifest make_manifest(const profile::ProfileSnapshot& profile,
                                                 const std::vector<std::string>& keys = {"a"})
{
    import::TemplateLayoutOptions options;
    const auto manifest = import::make_template_manifest(profile, keys, options, kTemplateId);
    if (!manifest) throw std::runtime_error(manifest.error().message);
    return *manifest;
}

[[nodiscard]] import::RegisteredScanBatch make_batch(const io::TemplateManifest& manifest,
                                                      const bool blank = false)
{
    import::RegisteredScanBatch batch;
    import::RegisteredPage page;
    page.page_index = 0U;
    page.raster.width = 120U;
    page.raster.height = 120U;
    page.raster.grayscale.assign(14'400U, 255U);
    for (const auto& cell : manifest.pages.front().cells) {
        page.cells.push_back(import::RegisteredCell{cell.id, cell.glyph_key,
                                                    import::PixelRect{20U, 20U, 50U, 50U}});
        if (blank) continue;
        for (std::uint32_t y = 34U; y <= 56U; ++y) {
            for (std::uint32_t x = 39U; x <= 43U; ++x) {
                page.raster.grayscale[static_cast<std::size_t>(y) * page.raster.width + x] = 0U;
            }
        }
    }
    batch.pages.push_back(std::move(page));
    for (std::size_t index = 1; index < manifest.pages.size(); ++index) {
        batch.missing_page_indexes.push_back(static_cast<std::uint32_t>(index));
    }
    return batch;
}

void draw_pattern(cv::Mat& page, const import::TemplateSymbolPattern& pattern,
                  const geometry::Point center_mm, const double side_mm,
                  const double pixels_per_mm)
{
    cv::Mat modules(static_cast<int>(pattern.rows), static_cast<int>(pattern.columns), CV_8UC1,
                    cv::Scalar{255});
    for (std::uint32_t row = 0; row < pattern.rows; ++row) {
        for (std::uint32_t column = 0; column < pattern.columns; ++column) {
            if (pattern.is_black(row, column)) {
                modules.at<std::uint8_t>(static_cast<int>(row), static_cast<int>(column)) = 0U;
            }
        }
    }
    const int size = std::max(1, static_cast<int>(std::lround(side_mm * pixels_per_mm)));
    cv::Mat scaled;
    cv::resize(modules, scaled, cv::Size{size, size}, 0.0, 0.0, cv::INTER_NEAREST);
    const int left = static_cast<int>(std::lround(center_mm.x * pixels_per_mm)) - size / 2;
    const int top = static_cast<int>(std::lround(center_mm.y * pixels_per_mm)) - size / 2;
    scaled.copyTo(page(cv::Rect{left, top, size, size}));
}

[[nodiscard]] cv::Mat render_registered_page(const io::TemplateManifest& manifest,
                                             const import::TemplateSymbols& symbols,
                                             const std::uint32_t dpi = 120U)
{
    const auto& layout = manifest.pages.front();
    const double pixels_per_mm = static_cast<double>(dpi) / kMillimetersPerInch;
    const int width = static_cast<int>(std::lround(layout.width_mm * pixels_per_mm));
    const int height = static_cast<int>(std::lround(layout.height_mm * pixels_per_mm));
    cv::Mat page(height, width, CV_8UC1, cv::Scalar{255});
    for (const auto& marker : layout.markers) {
        draw_pattern(page, symbols.aruco[marker.id], marker.center_mm, marker.size_mm, pixels_per_mm);
    }
    draw_pattern(page, symbols.qr, layout.qr_center_mm, layout.qr_size_mm, pixels_per_mm);
    for (const auto& cell : layout.cells) {
        const int left = static_cast<int>(std::lround(cell.cell_rect_mm.x * pixels_per_mm));
        const int top = static_cast<int>(std::lround(cell.cell_rect_mm.y * pixels_per_mm));
        const int cell_width = static_cast<int>(std::lround(cell.cell_rect_mm.width * pixels_per_mm));
        const int cell_height = static_cast<int>(std::lround(cell.cell_rect_mm.height * pixels_per_mm));
        cv::rectangle(page, cv::Rect{left, top, cell_width, cell_height}, cv::Scalar{220}, 1);
        cv::line(page,
                 cv::Point{left + cell_width / 2, top + cell_height / 3},
                 cv::Point{left + cell_width / 2, top + cell_height * 2 / 3},
                 cv::Scalar{0}, 3);
    }
    return page;
}

class MessageBoxDismissal final {
public:
    explicit MessageBoxDismissal(QString* captured_text = nullptr) : captured_text_{captured_text}
    {
        timer_.setInterval(10);
        QObject::connect(&timer_, &QTimer::timeout, &timer_, [this] {
            auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (message == nullptr) return;
            if (captured_text_ != nullptr) *captured_text_ = message->text();
            if (auto* button = message->button(QMessageBox::Ok)) button->click();
            else message->accept();
            timer_.stop();
        });
        timer_.start();
    }
    ~MessageBoxDismissal() { timer_.stop(); }
private:
    QString* captured_text_{};
    QTimer timer_;
};

TEST(ScanImportWidgetsTests, GeneratesPdfAndManifestWithSamePageAndCellGeometry)
{
    QTemporaryDir temporary;
    ASSERT_TRUE(temporary.isValid());
    const auto source = load_profile();
    ASSERT_NE(source, nullptr);
    const std::vector<std::string> keys{"a", "b"};
    import::TemplateLayoutOptions layout;
    layout.page_size = import::TemplatePageSize::a5;
    const auto pdf_path = std::filesystem::path{temporary.path().toStdString()} / "sheet.pdf";

    const auto exported = ui::export_template_sheet(*source, keys, layout, kTemplateId, pdf_path);

    ASSERT_TRUE(exported) << exported.error().message;
    auto manifest_path = pdf_path;
    manifest_path.replace_extension(".hwtemplate");
    const auto loaded = io::load_template_manifest(manifest_path);
    ASSERT_TRUE(loaded) << loaded.error().message;
    ASSERT_EQ(loaded->pages.size(), 1U);
    ASSERT_EQ(loaded->pages.front().cells.size(), keys.size());
    EXPECT_EQ(loaded->pages.front().cells[0].glyph_key, "a");
    EXPECT_EQ(loaded->pages.front().cells[1].glyph_key, "b");
    EXPECT_EQ(loaded->pages.front().cells[0].id, "p000-c000");
    EXPECT_EQ(loaded->pages.front().cells[1].id, "p000-c001");
    QFileInfo pdf_info{QString::fromStdString(pdf_path.string())};
    ASSERT_TRUE(pdf_info.exists());
    EXPECT_GT(pdf_info.size(), 1000);
    QFile pdf{pdf_info.filePath()};
    ASSERT_TRUE(pdf.open(QIODevice::ReadOnly));
    EXPECT_TRUE(pdf.read(8).startsWith("%PDF-"));
}

TEST(ScanImportWidgetsTests, CreatesTemplateWithCustomPhysicalPageSize)
{
    QTemporaryDir temporary;
    ASSERT_TRUE(temporary.isValid());
    const auto source = load_profile();
    const QString pdf_path = temporary.filePath(QStringLiteral("custom-sheet.pdf"));
    bool custom_size_selected = false;
    bool pdf_saved = false;
    bool confirmation_closed = false;
    enum class AutomationStep { choose_size, save_pdf, dismiss_result, done };
    auto step = AutomationStep::choose_size;
    QTimer automation;
    automation.setInterval(10);
    QObject::connect(&automation, &QTimer::timeout, &automation, [&] {
        if (step == AutomationStep::save_pdf) {
            auto* file_dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            if (file_dialog == nullptr) return;
            file_dialog->setDirectory(temporary.path());
            file_dialog->selectFile(QStringLiteral("custom-sheet.pdf"));
            if (auto* filename = file_dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))) {
                filename->setText(QStringLiteral("custom-sheet.pdf"));
            }
            auto* buttons = file_dialog->findChild<QDialogButtonBox*>();
            auto* save = buttons == nullptr ? nullptr : buttons->button(QDialogButtonBox::Save);
            if (save != nullptr) {
                step = AutomationStep::dismiss_result;
                pdf_saved = true;
                QTimer::singleShot(0, save, [save] { save->click(); });
            }
            return;
        }
        if (step == AutomationStep::dismiss_result) {
            auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (message == nullptr) return;
            step = AutomationStep::done;
            confirmation_closed = true;
            if (auto* ok = message->button(QMessageBox::Ok)) ok->click();
            else message->accept();
            return;
        }
        if (step != AutomationStep::choose_size) return;
        for (auto* widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() != QStringLiteral("templateCreationDialog")) continue;
            auto* size = widget->findChild<QComboBox*>(QStringLiteral("templatePageSize"));
            auto* width = widget->findChild<QDoubleSpinBox*>(QStringLiteral("templateCustomWidth"));
            auto* height = widget->findChild<QDoubleSpinBox*>(QStringLiteral("templateCustomHeight"));
            auto* create = widget->findChild<QPushButton*>(QStringLiteral("createTemplateButton"));
            if (size == nullptr || width == nullptr || height == nullptr || create == nullptr) return;
            size->setCurrentIndex(size->findData(static_cast<int>(import::TemplatePageSize::custom)));
            width->setValue(180.0);
            height->setValue(250.0);
            custom_size_selected = true;
            step = AutomationStep::save_pdf;
            QTimer::singleShot(0, create, [create] { create->click(); });
            return;
        }
    });
    QTimer watchdog;
    watchdog.setSingleShot(true);
    QObject::connect(&watchdog, &QTimer::timeout, &watchdog, [] {
        for (auto* widget : QApplication::topLevelWidgets()) {
            if (auto* dialog = qobject_cast<QDialog*>(widget)) dialog->reject();
        }
    });
    automation.start();
    watchdog.start(5'000);

    ui::ScanImportDialog::create_template_sheet(nullptr, *source);

    watchdog.stop();
    automation.stop();
    EXPECT_TRUE(custom_size_selected);
    EXPECT_TRUE(pdf_saved);
    EXPECT_TRUE(confirmation_closed);
    auto manifest_path = std::filesystem::path{pdf_path.toStdString()};
    manifest_path.replace_extension(".hwtemplate");
    const auto manifest = io::load_template_manifest(manifest_path);
    ASSERT_TRUE(manifest) << manifest.error().message;
    ASSERT_FALSE(manifest->pages.empty());
    EXPECT_DOUBLE_EQ(manifest->pages.front().width_mm, 180.0);
    EXPECT_DOUBLE_EQ(manifest->pages.front().height_mm, 250.0);
}

TEST(ScanImportWidgetsTests, ManifestReadFailureCompletesAsynchronouslyOnOwnerThread)
{
    QTemporaryDir temporary;
    ASSERT_TRUE(temporary.isValid());
    ui::ScanImportCoordinator coordinator;
    QEventLoop event_loop;
    QTimer watchdog;
    watchdog.setSingleShot(true);
    bool completion_called = false;
    bool completion_on_owner_thread = false;
    domain::ErrorCode completion_error = domain::ErrorCode::invalid_argument;
    QObject::connect(&watchdog, &QTimer::timeout, &event_loop, &QEventLoop::quit);
    const bool started = coordinator.request(
        temporary.filePath(QStringLiteral("missing.hwtemplate")),
        QStringList{temporary.filePath(QStringLiteral("unused.png"))},
        [&coordinator, &event_loop, &completion_called, &completion_on_owner_thread,
         &completion_error](domain::Result<ui::ScanImportResult> result) {
            completion_called = true;
            completion_on_owner_thread = QThread::currentThread() == coordinator.thread();
            if (!result) completion_error = result.error().code;
            event_loop.quit();
        });

    ASSERT_TRUE(started);
    EXPECT_TRUE(coordinator.is_busy());
    EXPECT_FALSE(completion_called);
    watchdog.start(5'000);
    event_loop.exec();
    watchdog.stop();

    EXPECT_TRUE(completion_called);
    EXPECT_TRUE(completion_on_owner_thread);
    EXPECT_EQ(completion_error, domain::ErrorCode::io_error);
    EXPECT_FALSE(coordinator.is_busy());
}

TEST(ScanImportWidgetsTests, ReviewsAndSkipsBlankCellsWithoutImportingThem)
{
    const auto source = load_profile();
    const auto manifest = make_manifest(*source);
    ui::ScanImportDialog dialog{source, manifest, make_batch(manifest, true)};
    auto* skip = dialog.findChild<QCheckBox*>(QStringLiteral("scanSkipCell"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("scanCandidateStatus"));
    ASSERT_NE(skip, nullptr);
    ASSERT_NE(status, nullptr);
    EXPECT_TRUE(skip->isChecked());
    EXPECT_NE(status->text().indexOf(QStringLiteral("Skipped")), -1);

    dialog.reject();

    EXPECT_FALSE(dialog.imported_draft().has_value());
    EXPECT_EQ(source->revision, 1U);
}

TEST(ScanImportWidgetsTests, LocalizesReviewStatusesAndPageEntriesInRussian)
{
    UiLanguagePreferenceGuard restore_language;
    ASSERT_TRUE(ui::save_ui_language_preference(ui::UiLanguage::russian));
    const auto source = load_profile();
    const auto manifest = make_manifest(*source);

    ui::ScanImportDialog blank_dialog{source, manifest, make_batch(manifest, true)};
    auto* blank_status = blank_dialog.findChild<QLabel*>(QStringLiteral("scanCandidateStatus"));
    auto* blank_cells = blank_dialog.findChild<QListWidget*>(QStringLiteral("scanCellList"));
    auto* page_selector = blank_dialog.findChild<QComboBox*>(QStringLiteral("scanPageSelector"));
    ASSERT_NE(blank_status, nullptr);
    ASSERT_NE(blank_cells, nullptr);
    ASSERT_NE(page_selector, nullptr);
    ASSERT_NE(blank_cells->item(0), nullptr);
    EXPECT_EQ(page_selector->itemText(0), QStringLiteral("Страница 1"));
    EXPECT_EQ(blank_status->text(), QStringLiteral("Пропущено"));
    EXPECT_NE(blank_cells->item(0)->text().indexOf(QStringLiteral("Пропущено")), -1);

    ui::ScanImportDialog ready_dialog{source, manifest, make_batch(manifest)};
    auto* ready_status = ready_dialog.findChild<QLabel*>(QStringLiteral("scanCandidateStatus"));
    auto* ready_cells = ready_dialog.findChild<QListWidget*>(QStringLiteral("scanCellList"));
    auto* crop_width = ready_dialog.findChild<QSpinBox*>(QStringLiteral("scanCropWidth"));
    ASSERT_NE(ready_status, nullptr);
    ASSERT_NE(ready_cells, nullptr);
    ASSERT_NE(crop_width, nullptr);
    ASSERT_NE(ready_cells->item(0), nullptr);
    EXPECT_EQ(ready_status->text(), QStringLiteral("Готово"));
    crop_width->setValue(0);
    ASSERT_NE(ready_cells->item(0), nullptr);
    EXPECT_NE(ready_cells->item(0)->text().indexOf(QStringLiteral("Не проверено")), -1);
}

TEST(ScanImportWidgetsTests, RecropsRetunesAndRevectorizesFailedCell)
{
    const auto source = load_profile();
    const auto manifest = make_manifest(*source);
    ui::ScanImportDialog dialog{source, manifest, make_batch(manifest)};
    auto* crop_x = dialog.findChild<QSpinBox*>(QStringLiteral("scanCropX"));
    auto* revectorize = dialog.findChild<QPushButton*>(QStringLiteral("scanRevectorizeButton"));
    auto* status = dialog.findChild<QLabel*>(QStringLiteral("scanCandidateStatus"));
    auto* preview = dialog.findChild<QLabel*>(QStringLiteral("scanCellPreview"));
    ASSERT_NE(crop_x, nullptr);
    ASSERT_NE(revectorize, nullptr);
    ASSERT_NE(status, nullptr);
    ASSERT_NE(preview, nullptr);
    EXPECT_NE(status->text().indexOf(QStringLiteral("Ready")), -1);
    EXPECT_FALSE(preview->pixmap().isNull());

    crop_x->setValue(90);
    revectorize->click();
    EXPECT_NE(status->text().indexOf(QStringLiteral("outside")), -1);

    crop_x->setValue(20);
    revectorize->click();
    EXPECT_NE(status->text().indexOf(QStringLiteral("Ready")), -1);
    EXPECT_FALSE(preview->pixmap().isNull());
}

TEST(ScanImportWidgetsTests, RequiresExplicitChoiceForVariantConflict)
{
    const auto source = load_profile();
    const auto manifest = make_manifest(*source);
    ui::ScanImportDialog dialog{source, manifest, make_batch(manifest)};
    auto* action = dialog.findChild<QComboBox*>(QStringLiteral("scanImportAction"));
    auto* existing = dialog.findChild<QComboBox*>(QStringLiteral("scanExistingVariant"));
    auto* consent = dialog.findChild<QCheckBox*>(QStringLiteral("scanReplaceConsent"));
    auto* apply = dialog.findChild<QPushButton*>(QStringLiteral("scanApplyImportButton"));
    ASSERT_NE(action, nullptr);
    ASSERT_NE(existing, nullptr);
    ASSERT_NE(consent, nullptr);
    ASSERT_NE(apply, nullptr);
    action->setCurrentIndex(action->findData(static_cast<int>(application::ScanImportAction::replace)));
    ASSERT_GT(existing->count(), 0);
    consent->setChecked(false);
    {
        MessageBoxDismissal dismiss;
        apply->click();
        QCoreApplication::processEvents();
    }
    EXPECT_EQ(dialog.result(), 0);
    EXPECT_FALSE(dialog.imported_draft().has_value());

    consent->setChecked(true);
    apply->click();
    ASSERT_EQ(dialog.result(), QDialog::Accepted);
    ASSERT_TRUE(dialog.imported_draft().has_value());
    EXPECT_EQ(dialog.imported_draft()->glyphs.size(), source->glyphs.size());
}

TEST(ScanImportWidgetsTests, CancelLeavesProfileUnchanged)
{
    const auto source = load_profile();
    const auto original_hash = source->content_hash;
    const auto original_glyph_count = source->glyphs.size();
    const auto manifest = make_manifest(*source);
    ui::ScanImportDialog dialog{source, manifest, make_batch(manifest)};

    dialog.reject();

    EXPECT_FALSE(dialog.imported_draft().has_value());
    EXPECT_EQ(source->content_hash, original_hash);
    EXPECT_EQ(source->glyphs.size(), original_glyph_count);
}

TEST(ScanImportWidgetsTests, ImportsReviewedSyntheticPageThroughMainWindow)
{
    QTemporaryDir temporary;
    ASSERT_TRUE(temporary.isValid());
    const auto source = load_profile();
    const auto manifest = make_manifest(*source);
    const auto symbols = import::make_template_symbols(manifest, 0U);
    ASSERT_TRUE(symbols) << symbols.error().message;
    const cv::Mat scan = render_registered_page(manifest, *symbols);
    const QString image_path = temporary.filePath(QStringLiteral("scan.png"));
    ASSERT_TRUE(cv::imwrite(image_path.toStdString(), scan));
    const QString manifest_path = temporary.filePath(QStringLiteral("scan.hwtemplate"));
    ASSERT_TRUE(io::save_template_manifest_atomically(manifest, std::filesystem::path{manifest_path.toStdString()}));

    ui::MainWindowOptions options;
    options.app_data_directory = std::filesystem::path{temporary.path().toStdString()} / "app-data";
    options.autosave_interval_ms = 0;
    options.prompt_for_recovery = false;
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic"), source}}, nullptr, options};
    window.show();
    auto* action = window.findChild<QAction*>(QStringLiteral("importScanAction"));
    ASSERT_NE(action, nullptr);

    bool manifest_selected = false;
    bool image_selected = false;
    bool import_clicked = false;
    bool registration_busy_observed = false;
    bool event_loop_advanced_during_registration = false;
    QString import_error;
    QTimer automation;
    automation.setInterval(10);
    QObject::connect(&automation, &QTimer::timeout, &automation, [&] {
        if (auto* file_dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
            const bool is_manifest = !manifest_selected;
            const QString target = is_manifest ? manifest_path : image_path;
            file_dialog->setDirectory(QFileInfo{target}.absolutePath());
            file_dialog->selectFile(QFileInfo{target}.fileName());
            if (auto* filename = file_dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))) {
                filename->setText(QFileInfo{target}.fileName());
            }
            auto* buttons = file_dialog->findChild<QDialogButtonBox*>();
            auto* open = buttons == nullptr ? nullptr : buttons->button(QDialogButtonBox::Open);
            if (open != nullptr) {
                open->click();
                if (is_manifest) manifest_selected = true;
                else image_selected = true;
            }
            return;
        }
        if (auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            import_error = message->text();
            if (auto* ok = message->button(QMessageBox::Ok)) ok->click();
            for (auto* widget : QApplication::topLevelWidgets()) {
                if (widget->objectName() == QStringLiteral("scanImportReviewDialog")) {
                    widget->close();
                    break;
                }
            }
            return;
        }
        if (auto* progress = qobject_cast<QProgressDialog*>(QApplication::activeModalWidget())) {
            if (progress->objectName() == QStringLiteral("scanRegistrationProgress")) {
                registration_busy_observed = true;
                event_loop_advanced_during_registration = true;
            }
            return;
        }
        for (auto* widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() != QStringLiteral("scanImportReviewDialog")) continue;
            auto* import_button = widget->findChild<QPushButton*>(QStringLiteral("scanApplyImportButton"));
            if (import_button != nullptr && !import_clicked) {
                import_clicked = true;
                {
                    MessageBoxDismissal dismiss{&import_error};
                    import_button->click();
                }
                if (!import_error.isEmpty()) widget->close();
            }
            return;
        }
    });
    automation.start();
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &window, [&] {
        auto* modal = QApplication::activeModalWidget();
        ADD_FAILURE() << "scan import UI did not leave its modal workflow before the safety timeout";
        automation.stop();
        if (modal != nullptr) modal->close();
    });
    timeout.start(20'000);
    action->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(import_clicked || !import_error.isEmpty(), 20'000);
    timeout.stop();
    automation.stop();
    EXPECT_TRUE(manifest_selected);
    EXPECT_TRUE(image_selected);
    EXPECT_TRUE(import_clicked);
    EXPECT_TRUE(import_error.isEmpty()) << import_error.toStdString();
    EXPECT_TRUE(registration_busy_observed);
    EXPECT_TRUE(event_loop_advanced_during_registration);

    auto* glyphs = window.findChild<QListWidget*>(QStringLiteral("glyphList"));
    auto* variants = window.findChild<QListWidget*>(QStringLiteral("variantList"));
    ASSERT_NE(glyphs, nullptr);
    ASSERT_NE(variants, nullptr);
    int a_row = -1;
    for (int row = 0; row < glyphs->count(); ++row) {
        if (glyphs->item(row)->data(Qt::UserRole).toString() == QStringLiteral("a")) {
            a_row = row;
            break;
        }
    }
    ASSERT_GE(a_row, 0);
    glyphs->setCurrentRow(a_row);
    QCoreApplication::processEvents();
    EXPECT_TRUE(std::ranges::any_of(variants->findItems(QStringLiteral("scan-a1234567-p000-c000"),
                                                        Qt::MatchExactly),
                                   [](const QListWidgetItem*) { return true; }));
}

TEST(ScanImportWidgetsTests, CancelsBackgroundRegistrationBeforeReviewWithoutChangingProfile)
{
    QTemporaryDir temporary;
    ASSERT_TRUE(temporary.isValid());
    const auto source = load_profile();
    const auto original_hash = source->content_hash;
    const auto original_revision = source->revision;
    const auto manifest = make_manifest(*source);
    const auto symbols = import::make_template_symbols(manifest, 0U);
    ASSERT_TRUE(symbols) << symbols.error().message;
    const cv::Mat scan = render_registered_page(manifest, *symbols);
    const QString image_path = temporary.filePath(QStringLiteral("scan.png"));
    ASSERT_TRUE(cv::imwrite(image_path.toStdString(), scan));
    const QString manifest_path = temporary.filePath(QStringLiteral("scan.hwtemplate"));
    ASSERT_TRUE(io::save_template_manifest_atomically(manifest,
        std::filesystem::path{manifest_path.toStdString()}));

    ui::MainWindowOptions options;
    options.app_data_directory = std::filesystem::path{temporary.path().toStdString()} / "app-data";
    options.autosave_interval_ms = 0;
    options.prompt_for_recovery = false;
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic"), source}}, nullptr, options};
    window.show();
    auto* action = window.findChild<QAction*>(QStringLiteral("importScanAction"));
    ASSERT_NE(action, nullptr);

    bool manifest_selected = false;
    bool image_selected = false;
    bool cancellation_requested = false;
    bool review_opened = false;
    QTimer automation;
    automation.setInterval(10);
    QObject::connect(&automation, &QTimer::timeout, &automation, [&] {
        if (auto* file_dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
            const QString target = manifest_selected ? image_path : manifest_path;
            file_dialog->setDirectory(QFileInfo{target}.absolutePath());
            file_dialog->selectFile(QFileInfo{target}.fileName());
            if (auto* filename = file_dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))) {
                filename->setText(QFileInfo{target}.fileName());
            }
            auto* buttons = file_dialog->findChild<QDialogButtonBox*>();
            auto* open = buttons == nullptr ? nullptr : buttons->button(QDialogButtonBox::Open);
            if (open != nullptr) {
                open->click();
                if (!manifest_selected) manifest_selected = true;
                else image_selected = true;
            }
            return;
        }
        if (auto* progress = qobject_cast<QProgressDialog*>(QApplication::activeModalWidget())) {
            if (progress->objectName() == QStringLiteral("scanRegistrationProgress")) {
                cancellation_requested = true;
                const auto cancel_buttons = progress->findChildren<QPushButton*>();
                if (!cancel_buttons.empty()) cancel_buttons.front()->click();
            }
            return;
        }
        for (auto* widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() != QStringLiteral("scanImportReviewDialog")) continue;
            review_opened = true;
            qobject_cast<QDialog*>(widget)->reject();
            return;
        }
    });
    automation.start();
    action->trigger();
    QTRY_VERIFY_WITH_TIMEOUT(cancellation_requested || review_opened, 5'000);
    if (cancellation_requested) {
        auto* state = window.findChild<QLabel*>(QStringLiteral("jobState"));
        ASSERT_NE(state, nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(state->text().contains(QStringLiteral("cancel"), Qt::CaseInsensitive) ||
                                     state->text().contains(QString::fromUtf8("отмен"), Qt::CaseInsensitive),
                                 5'000);
    }
    automation.stop();

    EXPECT_TRUE(manifest_selected);
    EXPECT_TRUE(image_selected);
    EXPECT_TRUE(cancellation_requested);
    EXPECT_FALSE(review_opened);
    EXPECT_EQ(source->content_hash, original_hash);
    EXPECT_EQ(source->revision, original_revision);
}

} // namespace

int main(int argc, char** argv)
{
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    hw::test::AppDataDirectoryCleanup app_data_cleanup;
    hw::test::enable_isolated_qt_test_paths();
    QApplication application{argc, argv};
    hw::test::isolate_qt_test_application();
    app_data_cleanup.set_directory(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    ::testing::InitGoogleTest(&argc, argv);
    ::testing::UnitTest::GetInstance()->listeners().Append(new hw::test::RecoveryFileCleanup);
    return RUN_ALL_TESTS();
}
