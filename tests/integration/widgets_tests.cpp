#include "hw/io/profile_loader.hpp"
#include "hw/application/project_store.hpp"
#include "hw/application/scene_codec.hpp"
#include "hw/engine/generator.hpp"
#include "hw/ui/scene_view.hpp"
#include "hw/ui/export_coordinator.hpp"
#include "hw/ui/generation_coordinator.hpp"
#include "hw/ui/glyph_canvas.hpp"
#include "hw/ui/glyph_editor.hpp"
#include "hw/ui/localization.hpp"
#include "hw/ui/main_window.hpp"
#include "qt_test_support.hpp"

#include <gtest/gtest.h>

#include <QApplication>
#include <QAbstractButton>
#include <QAction>
#include <QComboBox>
#include <QCheckBox>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QDoubleSpinBox>
#include <QImage>
#include <QLineEdit>
#include <QImageReader>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QMessageBox>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QSettings>
#include <QStandardPaths>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QTemporaryDir>
#include <QKeySequence>
#include <QWheelEvent>
#include <QtTest/QTest>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace hw;

class SettingsValueGuard {
public:
    explicit SettingsValueGuard(QString key) : key_{std::move(key)}
    {
        QSettings settings;
        existed_ = settings.contains(key_);
        value_ = settings.value(key_);
    }

    ~SettingsValueGuard()
    {
        QSettings settings;
        if (existed_) settings.setValue(key_, value_);
        else settings.remove(key_);
        settings.sync();
    }

private:
    QString key_;
    QVariant value_;
    bool existed_{};
};

[[nodiscard]] bool is_pending_variant_label(const QString& text)
{
    return text.contains(QStringLiteral("pending"), Qt::CaseInsensitive) ||
           text.contains(QString::fromUtf8("ожидает штрих"), Qt::CaseInsensitive);
}

[[nodiscard]] std::shared_ptr<const profile::ProfileSnapshot> load_sample_profile()
{
    const auto loaded = io::load_profile(
        std::filesystem::path{HW_SOURCE_DIR} / "examples" / "synthetic-generation-profile");
    if (!loaded) {
        ADD_FAILURE() << loaded.error().message;
        return {};
    }
    return *loaded;
}

[[nodiscard]] bool choose_save_path(QPushButton* button, const QString& path)
{
    bool accepted = false;
    QTimer choose_timer;
    choose_timer.setInterval(25);
    QObject::connect(&choose_timer, &QTimer::timeout, &choose_timer, [&] {
        auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (dialog != nullptr && (!dialog->isVisible() || !dialog->isModal())) dialog = nullptr;
        if (dialog == nullptr) {
            for (auto* widget : QApplication::topLevelWidgets()) {
                dialog = qobject_cast<QFileDialog*>(widget);
                if (dialog != nullptr) {
                    break;
                }
            }
        }
        if (dialog == nullptr) {
            return;
        }
        dialog->selectFile(path);
        auto* button_box = dialog->findChild<QDialogButtonBox*>();
        if (button_box == nullptr) {
            return;
        }
        auto* save_button = button_box->button(QDialogButtonBox::Save);
        if (save_button == nullptr) {
            return;
        }
        save_button->click();
        accepted = true;
        choose_timer.stop();
    });

    QTimer timeout_timer;
    timeout_timer.setSingleShot(true);
    QObject::connect(&timeout_timer, &QTimer::timeout, &timeout_timer, [&] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
            dialog->reject();
        }
    });

    choose_timer.start(10);
    timeout_timer.start(5000);
    button->click();
    choose_timer.stop();
    timeout_timer.stop();
    return accepted;
}

[[nodiscard]] bool choose_file_dialog_path(const std::function<void()>& trigger,
                                           const QString& path,
                                           const QDialogButtonBox::StandardButton role)
{
    bool accepted = false;
    QTimer choose_timer;
    choose_timer.setInterval(25);
    QObject::connect(&choose_timer, &QTimer::timeout, &choose_timer, [&] {
        auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (dialog != nullptr && (!dialog->isVisible() || !dialog->isModal())) dialog = nullptr;
        if (dialog == nullptr) {
            for (auto* widget : QApplication::topLevelWidgets()) {
                dialog = qobject_cast<QFileDialog*>(widget);
                if (dialog != nullptr && dialog->isVisible() && dialog->isModal()) break;
                dialog = nullptr;
            }
        }
        if (dialog == nullptr) return;
        dialog->setDirectory(QFileInfo{path}.absolutePath());
        dialog->selectFile(QFileInfo{path}.fileName());
        if (auto* filename = dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit")); filename != nullptr) {
            filename->setText(QFileInfo{path}.fileName());
        }
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        auto* button = buttons == nullptr ? nullptr : buttons->button(role);
        if (button == nullptr) return;
        button->click();
        accepted = true;
        choose_timer.stop();
    });
    QTimer timeout_timer;
    timeout_timer.setSingleShot(true);
    QObject::connect(&timeout_timer, &QTimer::timeout, &timeout_timer, [&] {
        if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) dialog->reject();
    });
    choose_timer.start(10);
    timeout_timer.start(5000);
    trigger();
    choose_timer.stop();
    timeout_timer.stop();
    return accepted;
}

[[nodiscard]] bool choose_color_dialog_color(QPushButton* button, const QColor& color)
{
    bool accepted = false;
    QTimer choose_timer;
    choose_timer.setInterval(10);
    QObject::connect(&choose_timer, &QTimer::timeout, &choose_timer, [&] {
        auto* dialog = qobject_cast<QColorDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr || !dialog->isVisible()) return;
        dialog->setCurrentColor(color);
        dialog->accept();
        accepted = true;
        choose_timer.stop();
    });
    QTimer timeout_timer;
    timeout_timer.setSingleShot(true);
    QObject::connect(&timeout_timer, &QTimer::timeout, &timeout_timer, [&] {
        if (auto* dialog = qobject_cast<QColorDialog*>(QApplication::activeModalWidget())) dialog->reject();
    });
    choose_timer.start();
    timeout_timer.start(5000);
    button->click();
    choose_timer.stop();
    timeout_timer.stop();
    return accepted;
}

class MessageBoxButtonClicker {
public:
    explicit MessageBoxButtonClicker(const QString& object_name) : object_name_{object_name}
    {
        timer_.setInterval(20);
        QObject::connect(&timer_, &QTimer::timeout, &timer_, [this] {
            auto* message = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (message == nullptr || !message->isVisible()) return;
            auto* button = message->findChild<QAbstractButton*>(object_name_);
            if (button == nullptr) return;
            button->click();
            chosen_ = true;
            timer_.stop();
        });
        timer_.start();
    }

    [[nodiscard]] bool chosen() const noexcept { return chosen_; }

private:
    QString object_name_;
    QTimer timer_;
    bool chosen_{};
};

[[nodiscard]] std::string read_file(const std::filesystem::path& path)
{
    std::ifstream stream{path, std::ios::binary};
    return {std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
}

[[nodiscard]] std::map<std::string, std::string> read_directory_files(const std::filesystem::path& root)
{
    std::map<std::string, std::string> result;
    for (const auto& entry : std::filesystem::recursive_directory_iterator{root}) {
        if (!entry.is_regular_file()) continue;
        result.emplace(entry.path().lexically_relative(root).generic_string(), read_file(entry.path()));
    }
    return result;
}

[[nodiscard]] QPoint widget_point(const geometry::Point point)
{
    return QPoint{qRound(point.x), qRound(point.y)};
}

void open_glyph_editor(ui::MainWindow& window)
{
    window.show();
    auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("workspaceTabs"));
    ASSERT_NE(tabs, nullptr);
    tabs->setCurrentIndex(1);
    QCoreApplication::processEvents();
}

void draw_canvas_gesture(ui::GlyphCanvas* canvas, const QPoint start, const QPoint finish)
{
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(canvas, finish, 10);
    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, finish);
    QCoreApplication::processEvents();
}

void draw_canvas_path(ui::GlyphCanvas* canvas, const std::vector<QPoint>& points)
{
    if (points.size() < 2U) return;
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, points.front());
    for (std::size_t index = 1; index < points.size(); ++index) {
        QTest::mouseMove(canvas, points[index], 10);
    }
    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, points.back());
    QCoreApplication::processEvents();
}

TEST(WidgetsTests, MainWindowProvidesSampleProfileEditorPreviewAndGenerationControls)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};

    ASSERT_NE(window.findChild<QComboBox*>(QStringLiteral("profileSelector")), nullptr);
    const auto* text_editor = window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    ASSERT_NE(text_editor, nullptr);
    EXPECT_EQ(text_editor->toPlainText(), QStringLiteral("hello, world!"));
    EXPECT_NE(window.findChild<QWidget*>(QStringLiteral("scenePreview")), nullptr);
    EXPECT_NE(window.findChild<QPushButton*>(QStringLiteral("generateButton")), nullptr);
    EXPECT_NE(window.findChild<QPushButton*>(QStringLiteral("cancelGenerationButton")), nullptr);
    EXPECT_NE(window.findChild<QSpinBox*>(QStringLiteral("pageNumber")), nullptr);
    const auto* progress = window.findChild<QProgressBar*>(QStringLiteral("jobProgress"));
    ASSERT_NE(progress, nullptr);
    EXPECT_FALSE(progress->isVisible());

    auto* about_action = window.findChild<QAction*>(QStringLiteral("aboutHandwritingStudioAction"));
    ASSERT_NE(about_action, nullptr);
    window.show();
    QCoreApplication::processEvents();
    about_action->trigger();
    QCoreApplication::processEvents();
    QMessageBox* about_dialog = nullptr;
    for (auto* widget : QApplication::topLevelWidgets()) {
        auto* message = qobject_cast<QMessageBox*>(widget);
        if (message != nullptr && message->isVisible()
            && message->text().contains(QStringLiteral("Qt 6.12.0"))) {
            about_dialog = message;
            break;
        }
    }
    ASSERT_NE(about_dialog, nullptr);
    const QString about_text = about_dialog->text();
    about_dialog->close();
    EXPECT_TRUE(about_text.contains(QStringLiteral("LGPL-3.0-only")));
}

TEST(WidgetsTests, GlyphCoverageTargetsShowExplicitDenominatorsAndMissingRows)
{
    auto base = load_sample_profile();
    ASSERT_TRUE(base);
    auto fixture = std::make_shared<profile::ProfileSnapshot>(*base);
    fixture->glyphs.push_back(profile::Glyph{"Ж", {}});
    const ui::ProfileChoice choice{QStringLiteral("Coverage fixture"), fixture};
    ui::GlyphEditorWidget editor{{choice}};

    auto* target = editor.findChild<QComboBox*>(QStringLiteral("glyphCoverageTarget"));
    auto* summary = editor.findChild<QLabel*>(QStringLiteral("glyphCoverageSummary"));
    auto* glyphs = editor.findChild<QListWidget*>(QStringLiteral("glyphList"));
    ASSERT_NE(target, nullptr);
    ASSERT_NE(summary, nullptr);
    ASSERT_NE(glyphs, nullptr);

    target->setCurrentIndex(target->findData(static_cast<int>(ui::CoverageTarget::profile_keys)));
    EXPECT_TRUE(summary->text().contains(QStringLiteral("/ %1").arg(fixture->glyphs.size())));
    const auto variantless_rows = glyphs->findItems(QStringLiteral("Ж"), Qt::MatchStartsWith);
    ASSERT_FALSE(variantless_rows.empty());
    auto* variantless = variantless_rows.front();
    ASSERT_NE(variantless, nullptr);
    EXPECT_EQ(variantless->data(Qt::UserRole + 1).toString(), QStringLiteral("missing"));

    target->setCurrentIndex(target->findData(static_cast<int>(ui::CoverageTarget::russian_alphabet)));
    EXPECT_TRUE(summary->text().contains(QStringLiteral("/ 66")));
    EXPECT_NE(glyphs->findItems(QStringLiteral("Ж"), Qt::MatchStartsWith).size(), 0);

    target->setCurrentIndex(target->findData(static_cast<int>(ui::CoverageTarget::english_alphabet)));
    EXPECT_TRUE(summary->text().contains(QStringLiteral("/ 52")));
    target->setCurrentIndex(target->findData(static_cast<int>(ui::CoverageTarget::digits)));
    EXPECT_TRUE(summary->text().contains(QStringLiteral("/ 10")));

    editor.set_document_text(QStringLiteral("aЖa!"));
    target->setCurrentIndex(target->findData(static_cast<int>(ui::CoverageTarget::document_text)));
    EXPECT_TRUE(summary->text().contains(QStringLiteral("/ 3")));
}

TEST(WidgetsTests, GlyphEditorProfileSelectionStaysSynchronizedWithDocumentProfile)
{
    auto first = load_sample_profile();
    ASSERT_TRUE(first);
    const auto second_loaded = io::load_profile(std::filesystem::path{HW_SOURCE_DIR} / "examples" / "profile");
    ASSERT_TRUE(second_loaded);
    auto second = *second_loaded;
    const std::vector<ui::ProfileChoice> profiles{
        {QStringLiteral("First profile"), first},
        {QStringLiteral("Second profile"), second},
    };
    ui::MainWindow window{profiles};
    auto* document_profile = window.findChild<QComboBox*>(QStringLiteral("profileSelector"));
    auto* editor_profile = window.findChild<QComboBox*>(QStringLiteral("glyphEditorProfileSelector"));
    ASSERT_NE(document_profile, nullptr);
    ASSERT_NE(editor_profile, nullptr);

    editor_profile->setCurrentIndex(1);
    EXPECT_EQ(document_profile->currentIndex(), 1);
    EXPECT_EQ(editor_profile->currentIndex(), 1);
    document_profile->setCurrentIndex(0);
    EXPECT_EQ(editor_profile->currentIndex(), 0);
}

TEST(WidgetsTests, OpenProfileAndSaveAsCreateARevisionWithoutChangingTheBundledSource)
{
    const auto source = std::filesystem::path{HW_SOURCE_DIR} / "examples" /
                        "synthetic-generation-profile";
    auto profile = io::load_profile(source);
    ASSERT_TRUE(profile);
    const auto source_bytes_before = read_directory_files(source);
    ASSERT_FALSE(source_bytes_before.empty());

    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Bundled sample"), *profile, source, true}}};
    auto* save_as = window.findChild<QPushButton*>(QStringLiteral("saveProfileAsButton"));
    auto* open = window.findChild<QPushButton*>(QStringLiteral("openProfileButton"));
    auto* editor_profile = window.findChild<QComboBox*>(QStringLiteral("glyphEditorProfileSelector"));
    auto* document_profile = window.findChild<QComboBox*>(QStringLiteral("profileSelector"));
    ASSERT_NE(save_as, nullptr);
    ASSERT_NE(open, nullptr);
    ASSERT_NE(editor_profile, nullptr);
    ASSERT_NE(document_profile, nullptr);

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString destination = directory.filePath(QStringLiteral("sample-copy.hwprofile"));
    ASSERT_TRUE(choose_file_dialog_path([&] { save_as->click(); }, destination,
                                        QDialogButtonBox::Save));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(destination) && QFileInfo{destination}.size() > 0, 5000);

    const auto reopened = io::load_profile(std::filesystem::path{destination.toStdString()});
    ASSERT_TRUE(reopened);
    EXPECT_EQ((*reopened)->id, (*profile)->id);
    EXPECT_EQ((*reopened)->revision, (*profile)->revision + 1U);
    EXPECT_FALSE((*reopened)->content_hash.empty());
    EXPECT_EQ(read_directory_files(source), source_bytes_before);
    EXPECT_EQ(document_profile->currentText(), QString::fromStdString((*reopened)->name));

    ASSERT_TRUE(choose_file_dialog_path([&] { open->click(); }, destination,
                                        QDialogButtonBox::Open));
    EXPECT_EQ(editor_profile->currentText(), QString::fromStdString((*reopened)->name));
    EXPECT_EQ(document_profile->currentIndex(), editor_profile->currentIndex());
    EXPECT_EQ(read_directory_files(source), source_bytes_before);
}

TEST(WidgetsTests, GlyphContextAndAnchorPropertiesAreOneUndoableEdit)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::GlyphEditorWidget editor{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    auto* glyph_list = editor.findChild<QListWidget*>(QStringLiteral("glyphList"));
    auto* variants = editor.findChild<QListWidget*>(QStringLiteral("variantList"));
    auto* apply = editor.findChild<QPushButton*>(QStringLiteral("applyGlyphPropertiesButton"));
    auto* undo = editor.findChild<QPushButton*>(QStringLiteral("undoGlyphButton"));
    auto* redo = editor.findChild<QPushButton*>(QStringLiteral("redoGlyphButton"));
    auto* initial = editor.findChild<QCheckBox*>(QStringLiteral("glyphContextInitial"));
    auto* medial = editor.findChild<QCheckBox*>(QStringLiteral("glyphContextMedial"));
    auto* final = editor.findChild<QCheckBox*>(QStringLiteral("glyphContextFinal"));
    auto* isolated = editor.findChild<QCheckBox*>(QStringLiteral("glyphContextIsolated"));
    auto* entry_enabled = editor.findChild<QCheckBox*>(QStringLiteral("glyphEntryAnchorEnabled"));
    auto* entry_x = editor.findChild<QDoubleSpinBox*>(QStringLiteral("glyphEntryAnchorXSpin"));
    auto* entry_y = editor.findChild<QDoubleSpinBox*>(QStringLiteral("glyphEntryAnchorYSpin"));
    auto* exit_enabled = editor.findChild<QCheckBox*>(QStringLiteral("glyphExitAnchorEnabled"));
    auto* status = editor.findChild<QLabel*>(QStringLiteral("glyphEditorStatus"));
    ASSERT_NE(glyph_list, nullptr);
    ASSERT_NE(variants, nullptr);
    ASSERT_NE(apply, nullptr);
    ASSERT_NE(undo, nullptr);
    ASSERT_NE(redo, nullptr);
    ASSERT_NE(initial, nullptr);
    ASSERT_NE(medial, nullptr);
    ASSERT_NE(final, nullptr);
    ASSERT_NE(isolated, nullptr);
    ASSERT_NE(entry_enabled, nullptr);
    ASSERT_NE(entry_x, nullptr);
    ASSERT_NE(entry_y, nullptr);
    ASSERT_NE(exit_enabled, nullptr);
    ASSERT_NE(status, nullptr);

    const auto glyph_rows = glyph_list->findItems(QStringLiteral("a  "), Qt::MatchStartsWith);
    ASSERT_FALSE(glyph_rows.empty());
    glyph_list->setCurrentItem(glyph_rows.front());
    variants->setCurrentRow(0);
    auto* canvas = editor.findChild<ui::GlyphCanvas*>(QStringLiteral("glyphCanvas"));
    ASSERT_NE(canvas, nullptr);
    ASSERT_TRUE(canvas->active_variant());
    const auto original = *canvas->active_variant();
    std::shared_ptr<const profile::ProfileSnapshot> latest;
    QObject::connect(&editor, &ui::GlyphEditorWidget::profileChoiceChanged, &editor,
                     [&](ui::ProfileChoice choice) { latest = std::move(choice.snapshot); });

    initial->setChecked(true);
    medial->setChecked(false);
    final->setChecked(false);
    isolated->setChecked(false);
    entry_enabled->setChecked(true);
    entry_x->setValue(42.0);
    entry_y->setValue(120.0);
    exit_enabled->setChecked(false);
    apply->click();

    ASSERT_TRUE(latest);
    const auto edited_glyph = std::ranges::find(latest->glyphs, std::string{"a"},
                                                &profile::Glyph::key);
    ASSERT_NE(edited_glyph, latest->glyphs.end());
    const auto edited_variant = std::ranges::find(edited_glyph->variants, original.id,
                                                  &profile::GlyphVariant::id);
    ASSERT_NE(edited_variant, edited_glyph->variants.end());
    EXPECT_EQ(edited_variant->contexts, (std::vector<profile::GlyphContext>{profile::GlyphContext::initial}));
    ASSERT_TRUE(edited_variant->anchors);
    ASSERT_TRUE(edited_variant->anchors->entry);
    EXPECT_EQ(*edited_variant->anchors->entry, (geometry::Point{42.0, 120.0}));
    EXPECT_FALSE(edited_variant->anchors->exit);

    undo->click();
    ASSERT_TRUE(latest);
    const auto undone_glyph = std::ranges::find(latest->glyphs, std::string{"a"},
                                                &profile::Glyph::key);
    ASSERT_NE(undone_glyph, latest->glyphs.end());
    const auto undone_variant = std::ranges::find(undone_glyph->variants, original.id,
                                                  &profile::GlyphVariant::id);
    ASSERT_NE(undone_variant, undone_glyph->variants.end());
    EXPECT_EQ(undone_variant->contexts, original.contexts);
    EXPECT_EQ(undone_variant->anchors.has_value(), original.anchors.has_value());
    if (undone_variant->anchors && original.anchors) {
        EXPECT_EQ(undone_variant->anchors->entry, original.anchors->entry);
        EXPECT_EQ(undone_variant->anchors->exit, original.anchors->exit);
    }
    redo->click();
    ASSERT_TRUE(latest);
    const auto redone_glyph = std::ranges::find(latest->glyphs, std::string{"a"},
                                                &profile::Glyph::key);
    ASSERT_NE(redone_glyph, latest->glyphs.end());
    const auto redone_variant = std::ranges::find(redone_glyph->variants, original.id,
                                                  &profile::GlyphVariant::id);
    ASSERT_NE(redone_variant, redone_glyph->variants.end());
    EXPECT_EQ(redone_variant->contexts, (std::vector<profile::GlyphContext>{profile::GlyphContext::initial}));
    ASSERT_TRUE(redone_variant->anchors);
    EXPECT_EQ(redone_variant->anchors->entry,
              (std::optional<geometry::Point>{geometry::Point{42.0, 120.0}}));
    EXPECT_EQ(status->property("validationError").toBool(), false);
}

TEST(WidgetsTests, LigatureEditorImportsGeometryValidatesSequencesAndSavesV2Profile)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::GlyphEditorWidget editor{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    auto* open_editor = editor.findChild<QPushButton*>(QStringLiteral("openLigatureEditorButton"));
    ASSERT_NE(open_editor, nullptr);
    std::shared_ptr<const profile::ProfileSnapshot> latest;
    QObject::connect(&editor, &ui::GlyphEditorWidget::profileChoiceChanged, &editor,
                     [&](ui::ProfileChoice choice) { latest = std::move(choice.snapshot); });
    open_editor->click();
    QCoreApplication::processEvents();

    auto* id = editor.findChild<QLineEdit*>(QStringLiteral("ligatureIdEdit"));
    auto* sequence = editor.findChild<QLineEdit*>(QStringLiteral("ligatureSequenceEdit"));
    auto* variant_id = editor.findChild<QLineEdit*>(QStringLiteral("ligatureVariantIdEdit"));
    auto* apply = editor.findChild<QPushButton*>(QStringLiteral("applyLigatureButton"));
    auto* import = editor.findChild<QPushButton*>(QStringLiteral("importLigatureSvgButton"));
    auto* undo = editor.findChild<QPushButton*>(QStringLiteral("undoLigatureButton"));
    auto* redo = editor.findChild<QPushButton*>(QStringLiteral("redoLigatureButton"));
    auto* status = editor.findChild<QLabel*>(QStringLiteral("ligatureEditorStatus"));
    auto* save_as = editor.findChild<QPushButton*>(QStringLiteral("saveProfileAsButton"));
    ASSERT_NE(id, nullptr);
    ASSERT_NE(sequence, nullptr);
    ASSERT_NE(variant_id, nullptr);
    ASSERT_NE(apply, nullptr);
    ASSERT_NE(import, nullptr);
    ASSERT_NE(undo, nullptr);
    ASSERT_NE(redo, nullptr);
    ASSERT_NE(status, nullptr);
    ASSERT_NE(save_as, nullptr);

    const std::size_t initial_ligatures = profile->ligatures.size();
    id->setText(QStringLiteral("test-ab"));
    sequence->setText(QStringLiteral("a absent-key"));
    variant_id->setText(QStringLiteral("joined-ab"));
    apply->click();
    EXPECT_TRUE(status->property("validationError").toBool());
    EXPECT_EQ(status->text(), QStringLiteral("ligature sequence references an unknown glyph key"));
    EXPECT_FALSE(latest);

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString svg_path = directory.filePath(QStringLiteral("ligature.svg"));
    {
        std::ofstream file{svg_path.toStdString(), std::ios::binary};
        ASSERT_TRUE(file.good());
        file << R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 50"><path d="M10 10 L90 40" fill="none" stroke="#204060" stroke-width="2" stroke-linecap="round"/></svg>)";
        ASSERT_TRUE(file.good());
    }
    ASSERT_TRUE(choose_file_dialog_path([&] { import->click(); }, svg_path,
                                        QDialogButtonBox::Open));

    sequence->setText(QStringLiteral("a b"));
    apply->click();
    ASSERT_TRUE(latest);
    EXPECT_EQ(latest->ligatures.size(), initial_ligatures + 1U);
    const auto ligature = std::ranges::find(latest->ligatures, std::string{"test-ab"},
                                             &profile::LigatureDefinition::id);
    ASSERT_NE(ligature, latest->ligatures.end());
    EXPECT_EQ(ligature->sequence, (std::vector<std::string>{"a", "b"}));
    ASSERT_EQ(ligature->variants.size(), 1U);
    ASSERT_EQ(ligature->variants.front().paths.size(), 1U);

    undo->click();
    ASSERT_TRUE(latest);
    EXPECT_EQ(latest->ligatures.size(), initial_ligatures);
    redo->click();
    ASSERT_TRUE(latest);
    EXPECT_EQ(latest->ligatures.size(), initial_ligatures + 1U);

    auto* add_variant = editor.findChild<QPushButton*>(QStringLiteral("addLigatureVariantButton"));
    ASSERT_NE(add_variant, nullptr);
    add_variant->click();
    variant_id->setText(QStringLiteral("joined-ab-second"));
    ASSERT_TRUE(choose_file_dialog_path([&] { import->click(); }, svg_path,
                                        QDialogButtonBox::Open));
    apply->click();
    ASSERT_TRUE(latest);
    const auto updated_ligature = std::ranges::find(latest->ligatures, std::string{"test-ab"},
                                                     &profile::LigatureDefinition::id);
    ASSERT_NE(updated_ligature, latest->ligatures.end());
    ASSERT_EQ(updated_ligature->variants.size(), 2U);
    EXPECT_EQ(updated_ligature->variants[1].id, "joined-ab-second");

    auto* accept = editor.findChild<QPushButton*>(QStringLiteral("acceptLigatureDraftButton"));
    ASSERT_NE(accept, nullptr);
    accept->click();
    const QString destination = directory.filePath(QStringLiteral("ligature-profile.hwprofile"));
    ASSERT_TRUE(choose_file_dialog_path([&] { save_as->click(); }, destination,
                                        QDialogButtonBox::Save));
    const auto reopened = io::load_profile(std::filesystem::path{destination.toStdString()});
    ASSERT_TRUE(reopened) << reopened.error().message;
    const auto saved_ligature = std::ranges::find((*reopened)->ligatures, std::string{"test-ab"},
                                                   &profile::LigatureDefinition::id);
    ASSERT_NE(saved_ligature, (*reopened)->ligatures.end());
    EXPECT_EQ(saved_ligature->sequence, (std::vector<std::string>{"a", "b"}));
    ASSERT_EQ(saved_ligature->variants.size(), 2U);
    EXPECT_EQ(saved_ligature->variants[1].id, "joined-ab-second");
    ASSERT_EQ(saved_ligature->variants.front().paths.size(), 1U);
    ASSERT_EQ(saved_ligature->variants[1].paths.size(), 1U);
}

TEST(WidgetsTests, SvgImportFitsPathsToEmAndCreatesOneUndoableEdit)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::GlyphEditorWidget editor{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    editor.show();
    QCoreApplication::processEvents();

    auto* glyph_list = editor.findChild<QListWidget*>(QStringLiteral("glyphList"));
    auto* variant_list = editor.findChild<QListWidget*>(QStringLiteral("variantList"));
    auto* canvas = editor.findChild<ui::GlyphCanvas*>(QStringLiteral("glyphCanvas"));
    auto* import = editor.findChild<QPushButton*>(QStringLiteral("importSvgButton"));
    auto* undo_button = editor.findChild<QPushButton*>(QStringLiteral("undoGlyphButton"));
    auto* redo_button = editor.findChild<QPushButton*>(QStringLiteral("redoGlyphButton"));
    auto* save_as = editor.findChild<QPushButton*>(QStringLiteral("saveProfileAsButton"));
    auto* status = editor.findChild<QLabel*>(QStringLiteral("glyphEditorStatus"));
    ASSERT_NE(glyph_list, nullptr);
    ASSERT_NE(variant_list, nullptr);
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(import, nullptr);
    ASSERT_NE(undo_button, nullptr);
    ASSERT_NE(redo_button, nullptr);
    ASSERT_NE(save_as, nullptr);
    ASSERT_NE(status, nullptr);

    const auto glyph_rows = glyph_list->findItems(QStringLiteral("a  "), Qt::MatchStartsWith);
    ASSERT_FALSE(glyph_rows.empty());
    glyph_list->setCurrentItem(glyph_rows.front());
    variant_list->setCurrentRow(0);
    ASSERT_TRUE(canvas->active_variant());
    const std::size_t initial_path_count = canvas->active_variant()->paths.size();
    const auto initial_variant_id = canvas->active_variant()->id;

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString svg_path = directory.filePath(QStringLiteral("import.svg"));
    {
        std::ofstream file{svg_path.toStdString(), std::ios::binary};
        ASSERT_TRUE(file.good());
        file << R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 50"><path d="M10 10 L90 40" fill="none" stroke="#204060" stroke-width="2" stroke-linecap="round"/></svg>)";
        ASSERT_TRUE(file.good());
    }
    ASSERT_TRUE(choose_file_dialog_path([&] { import->click(); }, svg_path,
                                        QDialogButtonBox::Open));

    ASSERT_TRUE(canvas->active_variant());
    ASSERT_EQ(canvas->active_variant()->paths.size(), initial_path_count + 1U);
    EXPECT_EQ(canvas->active_variant()->id, initial_variant_id);
    const auto& imported = canvas->active_variant()->paths.back();
    ASSERT_TRUE(imported.paint.stroke);
    EXPECT_EQ(imported.paint.stroke->color, (geometry::Color{32U, 64U, 96U, 255U}));
    EXPECT_DOUBLE_EQ(imported.paint.stroke->width,
                     2.0 * static_cast<double>(profile->metrics.units_per_em) / 100.0);
    ASSERT_GE(imported.path.commands.size(), 2U);
    const double scale = static_cast<double>(profile->metrics.units_per_em) / 100.0;
    const double vertical_offset =
        (static_cast<double>(profile->metrics.units_per_em) - 50.0 * scale) / 2.0;
    EXPECT_EQ(std::get<geometry::MoveTo>(imported.path.commands.front()).point,
              (geometry::Point{10.0 * scale, vertical_offset + 10.0 * scale}));
    EXPECT_EQ(std::get<geometry::LineTo>(imported.path.commands.back()).point,
              (geometry::Point{90.0 * scale, vertical_offset + 40.0 * scale}));
    EXPECT_FALSE(status->property("validationError").toBool());

    undo_button->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_EQ(canvas->active_variant()->paths.size(), initial_path_count);
    redo_button->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_EQ(canvas->active_variant()->paths.size(), initial_path_count + 1U);

    const QString saved_profile_path = directory.filePath(QStringLiteral("imported.hwprofile"));
    ASSERT_TRUE(choose_file_dialog_path([&] { save_as->click(); }, saved_profile_path,
                                        QDialogButtonBox::Save));
    const auto reopened = io::load_profile(std::filesystem::path{saved_profile_path.toStdString()});
    ASSERT_TRUE(reopened);
    EXPECT_EQ((*reopened)->revision, profile->revision + 1U);
    const auto saved_glyph = std::ranges::find((*reopened)->glyphs, std::string{"a"},
                                               &profile::Glyph::key);
    ASSERT_NE(saved_glyph, (*reopened)->glyphs.end());
    const auto saved_variant = std::ranges::find(saved_glyph->variants, initial_variant_id,
                                                 &profile::GlyphVariant::id);
    ASSERT_NE(saved_variant, saved_glyph->variants.end());
    ASSERT_EQ(saved_variant->paths.size(), initial_path_count + 1U);
    EXPECT_EQ(std::get<geometry::LineTo>(saved_variant->paths.back().path.commands.back()).point,
              (geometry::Point{90.0 * scale, vertical_offset + 40.0 * scale}));
}

TEST(WidgetsTests, SvgImportRejectsUnsupportedMalformedAndOversizedFilesWithoutMutation)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::GlyphEditorWidget editor{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    editor.show();
    QCoreApplication::processEvents();

    auto* glyph_list = editor.findChild<QListWidget*>(QStringLiteral("glyphList"));
    auto* variant_list = editor.findChild<QListWidget*>(QStringLiteral("variantList"));
    auto* canvas = editor.findChild<ui::GlyphCanvas*>(QStringLiteral("glyphCanvas"));
    auto* import = editor.findChild<QPushButton*>(QStringLiteral("importSvgButton"));
    auto* status = editor.findChild<QLabel*>(QStringLiteral("glyphEditorStatus"));
    ASSERT_NE(glyph_list, nullptr);
    ASSERT_NE(variant_list, nullptr);
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(import, nullptr);
    ASSERT_NE(status, nullptr);

    const auto glyph_rows = glyph_list->findItems(QStringLiteral("a  "), Qt::MatchStartsWith);
    ASSERT_FALSE(glyph_rows.empty());
    glyph_list->setCurrentItem(glyph_rows.front());
    variant_list->setCurrentRow(0);
    ASSERT_TRUE(canvas->active_variant());
    const auto before_variant = *canvas->active_variant();
    const auto serialize_variant = [profile](const profile::GlyphVariant& variant) {
        auto snapshot = *profile;
        const auto glyph = std::ranges::find(snapshot.glyphs, std::string{"a"},
                                              &profile::Glyph::key);
        if (glyph == snapshot.glyphs.end()) {
            return domain::Result<std::vector<io::ArchiveEntry>>{
                std::unexpected{domain::Error{domain::ErrorCode::invalid_profile,
                                              "glyph fixture is missing"}}};
        }
        const auto found = std::ranges::find(glyph->variants, variant.id,
                                              &profile::GlyphVariant::id);
        if (found == glyph->variants.end()) {
            return domain::Result<std::vector<io::ArchiveEntry>>{
                std::unexpected{domain::Error{domain::ErrorCode::invalid_profile,
                                              "variant fixture is missing"}}};
        }
        *found = variant;
        return io::serialize_profile_snapshot(snapshot);
    };
    const auto before_entries = serialize_variant(before_variant);
    ASSERT_TRUE(before_entries);
    QSignalSpy profile_changes{&editor, &ui::GlyphEditorWidget::profileChoiceChanged};

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    struct ImportCase {
        QString file_name;
        std::string content;
        QString expected_code;
    };
    const std::vector<ImportCase> cases{
        {QStringLiteral("unsupported.svg"),
         R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><rect width="2" height="2"/></svg>)",
         QStringLiteral("UNSUPPORTED_SVG")},
        {QStringLiteral("malformed.svg"),
         R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 L1 1"></svg>)",
         QStringLiteral("PARSE_ERROR")},
        {QStringLiteral("oversized.svg"), std::string(static_cast<std::size_t>(1024U * 1024U + 1U), 'x'),
         QStringLiteral("RESOURCE_LIMIT")},
    };
    for (const auto& test_case : cases) {
        const auto expected_bytes = std::as_bytes(std::span{
            test_case.content.data(), test_case.content.size()});
        const auto expected_error = io::read_svg(expected_bytes);
        ASSERT_FALSE(expected_error);
        EXPECT_EQ(QString::fromLatin1(domain::error_code_name(expected_error.error().code).data(),
                                      static_cast<qsizetype>(domain::error_code_name(expected_error.error().code).size())),
                  test_case.expected_code);
        const QString path = directory.filePath(test_case.file_name);
        {
            std::ofstream file{path.toStdString(), std::ios::binary};
            ASSERT_TRUE(file.good());
            file.write(test_case.content.data(), static_cast<std::streamsize>(test_case.content.size()));
            ASSERT_TRUE(file.good());
        }
        ASSERT_TRUE(choose_file_dialog_path([&] { import->click(); }, path,
                                            QDialogButtonBox::Open));
        EXPECT_TRUE(status->property("validationError").toBool());
        EXPECT_EQ(status->property("errorCode").toString(), test_case.expected_code);
        EXPECT_EQ(status->property("sourcePath").toString(), path);
        EXPECT_EQ(status->text(), QString::fromStdString(expected_error.error().message));
        ASSERT_TRUE(canvas->active_variant());
        EXPECT_EQ(canvas->active_variant()->id, before_variant.id);
        ASSERT_EQ(canvas->active_variant()->paths.size(), before_variant.paths.size());
        const auto after_entries = serialize_variant(*canvas->active_variant());
        ASSERT_TRUE(after_entries);
        ASSERT_EQ(after_entries->size(), before_entries->size());
        for (std::size_t index = 0; index < before_entries->size(); ++index) {
            EXPECT_EQ((*after_entries)[index].name, (*before_entries)[index].name);
            EXPECT_EQ((*after_entries)[index].bytes, (*before_entries)[index].bytes);
        }
    }
    EXPECT_EQ(profile_changes.count(), 0);
}

TEST(WidgetsTests, GlyphEditorKeyboardShortcutsStayWithTheFocusedWorkspace)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    open_glyph_editor(window);
    if (QGuiApplication::platformName() == QStringLiteral("cocoa")) {
        window.activateWindow();
        if (!QTest::qWaitForWindowActive(&window, 1000)) {
            GTEST_SKIP() << "Cocoa shortcut routing requires an active native window";
        }
    }

    auto* editor = window.findChild<ui::GlyphEditorWidget*>();
    auto* tabs = window.findChild<QTabWidget*>(QStringLiteral("workspaceTabs"));
    auto* source_text = window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    auto* glyph_list = window.findChild<QListWidget*>(QStringLiteral("glyphList"));
    auto* variant_list = window.findChild<QListWidget*>(QStringLiteral("variantList"));
    auto* canvas = window.findChild<ui::GlyphCanvas*>(QStringLiteral("glyphCanvas"));
    auto* tool = window.findChild<QComboBox*>(QStringLiteral("glyphToolSelector"));
    auto* weight = window.findChild<QDoubleSpinBox*>(QStringLiteral("glyphWeightSpin"));
    auto* apply = window.findChild<QPushButton*>(QStringLiteral("applyGlyphPropertiesButton"));
    auto* fit = window.findChild<QAction*>(QStringLiteral("fitGlyphCanvasAction"));
    auto* glyph_undo = window.findChild<QAction*>(QStringLiteral("glyphUndoAction"));
    auto* add = window.findChild<QAction*>(QStringLiteral("addGlyphVariantAction"));
    auto* remove = window.findChild<QAction*>(QStringLiteral("removeGlyphVariantAction"));
    ASSERT_NE(editor, nullptr);
    ASSERT_NE(tabs, nullptr);
    ASSERT_NE(source_text, nullptr);
    ASSERT_NE(glyph_list, nullptr);
    ASSERT_NE(variant_list, nullptr);
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(tool, nullptr);
    ASSERT_NE(weight, nullptr);
    ASSERT_NE(apply, nullptr);
    ASSERT_NE(fit, nullptr);
    ASSERT_NE(glyph_undo, nullptr);
    ASSERT_NE(add, nullptr);
    ASSERT_NE(remove, nullptr);
    auto* undo_button = window.findChild<QPushButton*>(QStringLiteral("undoGlyphButton"));
    ASSERT_NE(undo_button, nullptr);

    const auto glyph_rows = glyph_list->findItems(QStringLiteral("a  "), Qt::MatchStartsWith);
    ASSERT_FALSE(glyph_rows.empty());
    glyph_list->setCurrentItem(glyph_rows.front());
    variant_list->setCurrentRow(0);
    auto* pen_tool = window.findChild<QAction*>(QStringLiteral("glyphPenToolAction"));
    auto* select_tool = window.findChild<QAction*>(QStringLiteral("glyphSelectToolAction"));
    auto* pan_tool = window.findChild<QAction*>(QStringLiteral("glyphPanToolAction"));
    ASSERT_NE(pen_tool, nullptr);
    ASSERT_NE(select_tool, nullptr);
    ASSERT_NE(pan_tool, nullptr);
    const auto send_shortcut = [](QWidget* target, const QKeySequence& sequence) {
        target->window()->activateWindow();
        if (QGuiApplication::platformName() == QStringLiteral("cocoa")) {
            if (!QTest::qWaitForWindowActive(target->window(), 1000)) return;
        }
        target->setFocus();
        QCoreApplication::processEvents();
        const QKeyCombination combination = sequence[0];
        QTest::keyClick(target, combination.key(), combination.keyboardModifiers());
        QCoreApplication::processEvents();
    };

    send_shortcut(canvas, pen_tool->shortcuts().front());
    EXPECT_EQ(canvas->focusPolicy(), Qt::StrongFocus);
    EXPECT_EQ(tool->currentData().toInt(), static_cast<int>(ui::GlyphCanvasTool::pen));
    send_shortcut(canvas, pan_tool->shortcuts().front());
    EXPECT_EQ(tool->currentData().toInt(), static_cast<int>(ui::GlyphCanvasTool::pan));
    send_shortcut(canvas, select_tool->shortcuts().front());
    EXPECT_EQ(tool->currentData().toInt(), static_cast<int>(ui::GlyphCanvasTool::select));

    canvas->zoom_by(2.0);
    EXPECT_GT(canvas->transform().zoom(), 1.0);
    QSignalSpy fit_triggered{fit, &QAction::triggered};
    send_shortcut(canvas, fit->shortcuts().front());
    EXPECT_EQ(fit_triggered.count(), 1);
    EXPECT_DOUBLE_EQ(canvas->transform().zoom(), 1.0);

    ASSERT_TRUE(canvas->active_variant());
    ASSERT_TRUE(canvas->isEnabled());
    const double before_weight = canvas->active_variant()->weight;
    weight->setValue(before_weight + 0.25);
    apply->click();
    ASSERT_DOUBLE_EQ(canvas->active_variant()->weight, before_weight + 0.25);
    QSignalSpy undo_triggered{glyph_undo, &QAction::triggered};
    send_shortcut(canvas, QKeySequence{QKeySequence::Undo});
    EXPECT_EQ(undo_triggered.count(), 1);
    ASSERT_DOUBLE_EQ(canvas->active_variant()->weight, before_weight);
    send_shortcut(canvas, QKeySequence{QKeySequence::Redo});
    ASSERT_DOUBLE_EQ(canvas->active_variant()->weight, before_weight + 0.25);
    send_shortcut(canvas, QKeySequence{QKeySequence::Undo});
    ASSERT_DOUBLE_EQ(canvas->active_variant()->weight, before_weight);
    send_shortcut(canvas, QKeySequence{Qt::CTRL | Qt::Key_Y});
    ASSERT_DOUBLE_EQ(canvas->active_variant()->weight, before_weight + 0.25);

    const QString document_before = source_text->toPlainText();
    tabs->setCurrentIndex(0);
    source_text->setFocus();
    QTest::keyClick(source_text, Qt::Key_A,
                    QKeySequence{QKeySequence::Undo}[0].keyboardModifiers());
    QTest::keyClicks(source_text, QStringLiteral("separate document edit"));
    const QString document_edited = source_text->toPlainText();
    ASSERT_NE(document_edited, document_before);
    send_shortcut(source_text, QKeySequence{QKeySequence::Undo});
    EXPECT_EQ(source_text->toPlainText(), document_before);
    tabs->setCurrentIndex(1);
    ASSERT_DOUBLE_EQ(canvas->active_variant()->weight, before_weight + 0.25);
    send_shortcut(canvas, add->shortcuts().front());
    EXPECT_TRUE(is_pending_variant_label(variant_list->currentItem()->text()))
        << variant_list->currentItem()->text().toStdString();
    send_shortcut(canvas, remove->shortcuts().front());
    EXPECT_FALSE(is_pending_variant_label(variant_list->currentItem()->text()));
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_DOUBLE_EQ(canvas->active_variant()->weight, before_weight + 0.25);
    const std::string removed_variant_id = canvas->active_variant()->id;
    const int variant_count_before_remove = variant_list->count();
    MessageBoxButtonClicker confirm_remove{QStringLiteral("confirmRemoveVariantButton")};
    send_shortcut(canvas, remove->shortcuts().front());
    EXPECT_TRUE(confirm_remove.chosen());
    EXPECT_TRUE(undo_button->isEnabled());
    EXPECT_EQ(variant_list->count(), variant_count_before_remove - 1);
    send_shortcut(variant_list, QKeySequence{QKeySequence::Undo});
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_EQ(variant_list->count(), variant_count_before_remove);
    bool restored_variant_visible = false;
    for (int row = 0; row < variant_list->count(); ++row) {
        if (variant_list->item(row)->data(Qt::UserRole).toString().toStdString() == removed_variant_id) {
            restored_variant_visible = true;
            variant_list->setCurrentRow(row);
            break;
        }
    }
    EXPECT_TRUE(restored_variant_visible);
    EXPECT_DOUBLE_EQ(canvas->active_variant()->weight, before_weight + 0.25);
}

TEST(WidgetsTests, GlyphCanvasDrawIsOneStyledUndoableGesture)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    open_glyph_editor(window);
    auto* glyph_list = window.findChild<QListWidget*>(QStringLiteral("glyphList"));
    auto* variant_list = window.findChild<QListWidget*>(QStringLiteral("variantList"));
    auto* canvas = window.findChild<ui::GlyphCanvas*>(QStringLiteral("glyphCanvas"));
    auto* tool = window.findChild<QComboBox*>(QStringLiteral("glyphToolSelector"));
    auto* kind = window.findChild<QComboBox*>(QStringLiteral("glyphKindSelector"));
    auto* stroke_color = window.findChild<QLineEdit*>(QStringLiteral("glyphStrokeColor"));
    auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("glyphStrokeWidthSpin"));
    auto* undo = window.findChild<QPushButton*>(QStringLiteral("undoGlyphButton"));
    auto* redo = window.findChild<QPushButton*>(QStringLiteral("redoGlyphButton"));
    auto* add = window.findChild<QPushButton*>(QStringLiteral("addVariantButton"));
    auto* fill_color = window.findChild<QLineEdit*>(QStringLiteral("glyphFillColor"));
    auto* apply = window.findChild<QPushButton*>(QStringLiteral("applyGlyphPropertiesButton"));
    auto* fill_rule = window.findChild<QComboBox*>(QStringLiteral("glyphFillRuleSelector"));
    auto* cap = window.findChild<QComboBox*>(QStringLiteral("glyphLineCapSelector"));
    auto* join = window.findChild<QComboBox*>(QStringLiteral("glyphLineJoinSelector"));
    auto* weight = window.findChild<QDoubleSpinBox*>(QStringLiteral("glyphWeightSpin"));
    ASSERT_NE(glyph_list, nullptr);
    ASSERT_NE(variant_list, nullptr);
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(tool, nullptr);
    ASSERT_NE(kind, nullptr);
    ASSERT_NE(stroke_color, nullptr);
    ASSERT_NE(stroke_width, nullptr);
    ASSERT_NE(undo, nullptr);
    ASSERT_NE(redo, nullptr);
    ASSERT_NE(add, nullptr);
    ASSERT_NE(fill_color, nullptr);
    ASSERT_NE(apply, nullptr);
    ASSERT_NE(fill_rule, nullptr);
    ASSERT_NE(cap, nullptr);
    ASSERT_NE(join, nullptr);
    ASSERT_NE(weight, nullptr);

    const auto glyph_rows = glyph_list->findItems(QStringLiteral("a  "), Qt::MatchStartsWith);
    ASSERT_FALSE(glyph_rows.empty());
    auto* glyph = glyph_rows.front();
    ASSERT_NE(glyph, nullptr);
    glyph_list->setCurrentItem(glyph);
    variant_list->setCurrentRow(0);
    kind->setCurrentIndex(kind->findData(static_cast<int>(profile::GlyphKind::stroke)));
    stroke_color->setText(QStringLiteral("#E02040"));
    stroke_width->setValue(36.0);
    tool->setCurrentIndex(tool->findData(static_cast<int>(ui::GlyphCanvasTool::pen)));
    QCoreApplication::processEvents();

    ASSERT_TRUE(canvas->active_variant());
    const std::size_t initial_path_count = canvas->active_variant()->paths.size();
    const auto transform = canvas->transform();
    const QPoint start = widget_point(transform.model_to_widget(geometry::Point{180.0, 640.0}));
    const QPoint finish = widget_point(transform.model_to_widget(geometry::Point{360.0, 520.0}));
    draw_canvas_gesture(canvas, start, finish);

    ASSERT_TRUE(canvas->active_variant());
    ASSERT_EQ(canvas->active_variant()->paths.size(), initial_path_count + 1U);
    const auto& added_path = canvas->active_variant()->paths.back();
    ASSERT_TRUE(added_path.paint.stroke);
    EXPECT_EQ(added_path.paint.stroke->color.red, 224U);
    EXPECT_EQ(added_path.paint.stroke->color.green, 32U);
    EXPECT_EQ(added_path.paint.stroke->color.blue, 64U);
    EXPECT_DOUBLE_EQ(added_path.paint.stroke->width, 36.0);
    EXPECT_EQ(std::get<geometry::MoveTo>(added_path.path.commands.front()).point,
              transform.widget_to_model(geometry::Point{static_cast<double>(start.x()),
                                                        static_cast<double>(start.y())}));

    undo->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_EQ(canvas->active_variant()->paths.size(), initial_path_count);
    redo->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_EQ(canvas->active_variant()->paths.size(), initial_path_count + 1U);
    EXPECT_DOUBLE_EQ(canvas->active_variant()->paths.back().paint.stroke->width, 36.0);

    const std::string previous_variant_id = canvas->active_variant()->id;
    add->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_TRUE(canvas->active_variant()->paths.empty());
    kind->setCurrentIndex(kind->findData(static_cast<int>(profile::GlyphKind::outline)));
    fill_color->setText(QStringLiteral("#2468AC"));
    fill_rule->setCurrentIndex(fill_rule->findData(static_cast<int>(geometry::FillRule::evenodd)));
    cap->setCurrentIndex(cap->findData(static_cast<int>(geometry::StrokeLineCap::square)));
    join->setCurrentIndex(join->findData(static_cast<int>(geometry::StrokeLineJoin::bevel)));
    weight->setValue(2.5);
    apply->click();
    const auto outline_transform = canvas->transform();
    const std::vector<QPoint> outline_points{
        widget_point(outline_transform.model_to_widget(geometry::Point{180.0, 680.0})),
        widget_point(outline_transform.model_to_widget(geometry::Point{480.0, 650.0})),
        widget_point(outline_transform.model_to_widget(geometry::Point{330.0, 300.0})),
    };
    draw_canvas_path(canvas, outline_points);
    ASSERT_TRUE(canvas->active_variant());
    ASSERT_EQ(canvas->active_variant()->paths.size(), 1U);
    EXPECT_EQ(canvas->active_variant()->kind, profile::GlyphKind::outline);
    EXPECT_DOUBLE_EQ(canvas->active_variant()->weight, 2.5);
    const auto& outline = canvas->active_variant()->paths.front();
    ASSERT_TRUE(outline.paint.fill);
    EXPECT_EQ(outline.paint.fill->red, 36U);
    EXPECT_EQ(outline.paint.fill->green, 104U);
    EXPECT_EQ(outline.paint.fill->blue, 172U);
    EXPECT_EQ(outline.paint.fill_rule, geometry::FillRule::evenodd);
    EXPECT_TRUE(std::holds_alternative<geometry::ClosePath>(outline.path.commands.back()));
    undo->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_EQ(canvas->active_variant()->id, previous_variant_id);
    redo->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_EQ(canvas->active_variant()->paths.size(), 1U);
    EXPECT_DOUBLE_EQ(canvas->active_variant()->weight, 2.5);
}

TEST(WidgetsTests, GlyphCanvasEditsNodesAndVariantMetricsWithExactUndoRedo)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    open_glyph_editor(window);
    auto* glyph_list = window.findChild<QListWidget*>(QStringLiteral("glyphList"));
    auto* variant_list = window.findChild<QListWidget*>(QStringLiteral("variantList"));
    auto* canvas = window.findChild<ui::GlyphCanvas*>(QStringLiteral("glyphCanvas"));
    auto* advance = window.findChild<QDoubleSpinBox*>(QStringLiteral("glyphAdvanceSpin"));
    auto* baseline = window.findChild<QDoubleSpinBox*>(QStringLiteral("glyphBaselineSpin"));
    auto* apply = window.findChild<QPushButton*>(QStringLiteral("applyGlyphPropertiesButton"));
    auto* undo = window.findChild<QPushButton*>(QStringLiteral("undoGlyphButton"));
    auto* redo = window.findChild<QPushButton*>(QStringLiteral("redoGlyphButton"));
    ASSERT_NE(glyph_list, nullptr);
    ASSERT_NE(variant_list, nullptr);
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(advance, nullptr);
    ASSERT_NE(baseline, nullptr);
    ASSERT_NE(apply, nullptr);
    ASSERT_NE(undo, nullptr);
    ASSERT_NE(redo, nullptr);
    const auto glyph_rows = glyph_list->findItems(QStringLiteral("a  "), Qt::MatchStartsWith);
    ASSERT_FALSE(glyph_rows.empty());
    auto* glyph = glyph_rows.front();
    ASSERT_NE(glyph, nullptr);
    glyph_list->setCurrentItem(glyph);
    variant_list->setCurrentRow(0);
    QCoreApplication::processEvents();

    ASSERT_TRUE(canvas->active_variant());
    const auto original = *canvas->active_variant();
    const auto* original_move = std::get_if<geometry::MoveTo>(&original.paths.front().path.commands.front());
    ASSERT_NE(original_move, nullptr);
    const auto transform = canvas->transform();
    const QPoint start = widget_point(transform.model_to_widget(original_move->point));
    const QPoint finish = start + QPoint{14, 11};
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(canvas, finish, 10);
    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, finish);
    QCoreApplication::processEvents();

    ASSERT_TRUE(canvas->active_variant());
    const auto node_edited = *canvas->active_variant();
    const auto* edited_move = std::get_if<geometry::MoveTo>(&node_edited.paths.front().path.commands.front());
    ASSERT_NE(edited_move, nullptr);
    EXPECT_NE(edited_move->point, original_move->point);
    undo->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_EQ(std::get<geometry::MoveTo>(canvas->active_variant()->paths.front().path.commands.front()).point,
              original_move->point);
    redo->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_EQ(std::get<geometry::MoveTo>(canvas->active_variant()->paths.front().path.commands.front()).point,
              edited_move->point);

    const double old_advance = canvas->active_variant()->advance;
    const double old_baseline = canvas->active_variant()->baseline;
    advance->setValue(old_advance + 25.0);
    baseline->setValue(old_baseline - 7.0);
    apply->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_DOUBLE_EQ(canvas->active_variant()->advance, old_advance + 25.0);
    EXPECT_DOUBLE_EQ(canvas->active_variant()->baseline, old_baseline - 7.0);
    undo->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_DOUBLE_EQ(canvas->active_variant()->advance, old_advance);
    EXPECT_DOUBLE_EQ(canvas->active_variant()->baseline, old_baseline);
    redo->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_DOUBLE_EQ(canvas->active_variant()->advance, old_advance + 25.0);
    EXPECT_DOUBLE_EQ(canvas->active_variant()->baseline, old_baseline - 7.0);
}

TEST(WidgetsTests, MissingGlyphVariantIsCommittedOnlyAfterDrawingAndRemainsUndoable)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    open_glyph_editor(window);
    auto* coverage_target = window.findChild<QComboBox*>(QStringLiteral("glyphCoverageTarget"));
    auto* glyph_list = window.findChild<QListWidget*>(QStringLiteral("glyphList"));
    auto* variant_list = window.findChild<QListWidget*>(QStringLiteral("variantList"));
    auto* add = window.findChild<QPushButton*>(QStringLiteral("addVariantButton"));
    auto* remove = window.findChild<QPushButton*>(QStringLiteral("removeVariantButton"));
    auto* canvas = window.findChild<ui::GlyphCanvas*>(QStringLiteral("glyphCanvas"));
    auto* undo = window.findChild<QPushButton*>(QStringLiteral("undoGlyphButton"));
    auto* redo = window.findChild<QPushButton*>(QStringLiteral("redoGlyphButton"));
    auto* summary = window.findChild<QLabel*>(QStringLiteral("glyphCoverageSummary"));
    ASSERT_NE(coverage_target, nullptr);
    ASSERT_NE(glyph_list, nullptr);
    ASSERT_NE(variant_list, nullptr);
    ASSERT_NE(add, nullptr);
    ASSERT_NE(remove, nullptr);
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(undo, nullptr);
    ASSERT_NE(redo, nullptr);
    ASSERT_NE(summary, nullptr);

    coverage_target->setCurrentIndex(coverage_target->findData(
        static_cast<int>(ui::CoverageTarget::russian_alphabet)));
    const auto missing_rows = glyph_list->findItems(QStringLiteral("Ж  "), Qt::MatchStartsWith);
    ASSERT_FALSE(missing_rows.empty());
    auto* missing = missing_rows.front();
    ASSERT_NE(missing, nullptr);
    glyph_list->setCurrentItem(missing);
    add->click();
    EXPECT_TRUE(summary->text().contains(QStringLiteral("/ 66")));
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_TRUE(canvas->active_variant()->paths.empty());
    auto* save = window.findChild<QPushButton*>(QStringLiteral("saveProfileButton"));
    ASSERT_NE(save, nullptr);
    EXPECT_FALSE(save->isEnabled());

    const auto transform = canvas->transform();
    draw_canvas_gesture(canvas,
        widget_point(transform.model_to_widget(geometry::Point{160.0, 650.0})),
        widget_point(transform.model_to_widget(geometry::Point{370.0, 520.0})));
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_EQ(canvas->active_variant()->paths.size(), 1U);
    EXPECT_TRUE(summary->text().contains(QStringLiteral("1 / 66")));
    ASSERT_EQ(variant_list->count(), 1);

    undo->click();
    EXPECT_TRUE(summary->text().contains(QStringLiteral("0 / 66")));
    redo->click();
    EXPECT_TRUE(summary->text().contains(QStringLiteral("1 / 66")));

    MessageBoxButtonClicker confirmation{QStringLiteral("confirmRemoveVariantButton")};
    remove->click();
    EXPECT_TRUE(confirmation.chosen());
    EXPECT_TRUE(summary->text().contains(QStringLiteral("0 / 66")));
    EXPECT_EQ(glyph_list->currentItem()->data(Qt::UserRole + 1).toString(), QStringLiteral("missing"));
    undo->click();
    EXPECT_TRUE(summary->text().contains(QStringLiteral("1 / 66")));
}

TEST(WidgetsTests, GlyphCanvasMovesCurveControlPointsAndPansZoomsAndFits)
{
    auto loaded = load_sample_profile();
    ASSERT_TRUE(loaded);
    auto fixture = std::make_shared<profile::ProfileSnapshot>(*loaded);
    auto glyph = std::ranges::find(fixture->glyphs, "a", &profile::Glyph::key);
    ASSERT_NE(glyph, fixture->glyphs.end());
    ASSERT_FALSE(glyph->variants.empty());
    auto& path = glyph->variants.front().paths.front().path;
    path.commands = {
        geometry::MoveTo{{100.0, 500.0}},
        geometry::CubicTo{{200.0, 120.0}, {420.0, 120.0}, {520.0, 500.0}},
        geometry::LineTo{{520.0, 800.0}},
        geometry::ClosePath{},
    };
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Curve fixture"), fixture}}};
    open_glyph_editor(window);
    auto* glyph_list = window.findChild<QListWidget*>(QStringLiteral("glyphList"));
    auto* canvas = window.findChild<ui::GlyphCanvas*>(QStringLiteral("glyphCanvas"));
    auto* fit = window.findChild<QPushButton*>(QStringLiteral("fitGlyphCanvasButton"));
    ASSERT_NE(glyph_list, nullptr);
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(fit, nullptr);
    const auto glyph_rows = glyph_list->findItems(QStringLiteral("a  "), Qt::MatchStartsWith);
    ASSERT_FALSE(glyph_rows.empty());
    glyph_list->setCurrentItem(glyph_rows.front());
    QCoreApplication::processEvents();
    ASSERT_TRUE(canvas->active_variant());
    const auto original_variant = *canvas->active_variant();
    const auto original_curve = std::get<geometry::CubicTo>(
        original_variant.paths.front().path.commands[1]);
    const auto initial_transform = canvas->transform();
    const QPoint control_start = widget_point(initial_transform.model_to_widget(original_curve.control1));
    const QPoint control_finish = control_start + QPoint{16, 12};
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, control_start);
    QTest::mouseMove(canvas, control_finish, 10);
    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, control_finish);
    QCoreApplication::processEvents();
    ASSERT_TRUE(canvas->active_variant());
    const auto control_edited = std::get<geometry::CubicTo>(
        canvas->active_variant()->paths.front().path.commands[1]);
    EXPECT_NE(control_edited.control1, original_curve.control1);
    window.findChild<QPushButton*>(QStringLiteral("undoGlyphButton"))->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_EQ(std::get<geometry::CubicTo>(
        canvas->active_variant()->paths.front().path.commands[1]).control1, original_curve.control1);
    window.findChild<QPushButton*>(QStringLiteral("redoGlyphButton"))->click();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_EQ(std::get<geometry::CubicTo>(
        canvas->active_variant()->paths.front().path.commands[1]).control1, control_edited.control1);

    const QPointF cursor{canvas->width() * 0.45, canvas->height() * 0.45};
    const geometry::Point before_zoom = canvas->transform().widget_to_model(
        geometry::Point{cursor.x(), cursor.y()});
    QWheelEvent wheel{cursor, canvas->mapToGlobal(cursor.toPoint()), QPoint{}, QPoint{0, 120},
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false};
    QCoreApplication::sendEvent(canvas, &wheel);
    EXPECT_GT(canvas->transform().zoom(), 1.0);
    const auto after_zoom = canvas->transform().model_to_widget(before_zoom);
    EXPECT_NEAR(after_zoom.x, cursor.x(), 1.0);
    EXPECT_NEAR(after_zoom.y, cursor.y(), 1.0);

    const auto before_pan = canvas->transform().square_origin();
    const QPoint pan_start{canvas->width() / 2, canvas->height() / 2};
    const QPoint pan_finish = pan_start + QPoint{18, 13};
    QTest::mousePress(canvas, Qt::MiddleButton, Qt::NoModifier, pan_start);
    QTest::mouseMove(canvas, pan_finish, 10);
    QTest::mouseRelease(canvas, Qt::MiddleButton, Qt::NoModifier, pan_finish);
    const auto after_pan = canvas->transform().square_origin();
    EXPECT_NEAR(after_pan.x, before_pan.x + 18.0, 1.0);
    EXPECT_NEAR(after_pan.y, before_pan.y + 13.0, 1.0);
    fit->click();
    EXPECT_DOUBLE_EQ(canvas->transform().zoom(), 1.0);
}

TEST(WidgetsTests, SaveAsAndOpenRestoreFrozenSceneAndDocumentControlsBeforeRegeneration)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    auto* text_editor = window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* selector = window.findChild<QComboBox*>(QStringLiteral("pageSize"));
    auto* margin = window.findChild<QDoubleSpinBox*>(QStringLiteral("pageMargin"));
    auto* seed = window.findChild<QLineEdit*>(QStringLiteral("generationSeed"));
    auto* preview = static_cast<ui::SceneView*>(window.findChild<QGraphicsView*>(QStringLiteral("scenePreview")));
    auto* save_as = window.findChild<QAction*>(QStringLiteral("saveProjectAsAction"));
    auto* open = window.findChild<QAction*>(QStringLiteral("openProjectAction"));
    ASSERT_NE(text_editor, nullptr);
    ASSERT_NE(generate, nullptr);
    ASSERT_NE(selector, nullptr);
    ASSERT_NE(margin, nullptr);
    ASSERT_NE(seed, nullptr);
    ASSERT_NE(preview, nullptr);
    ASSERT_NE(save_as, nullptr);
    ASSERT_NE(open, nullptr);

    text_editor->setPlainText(QStringLiteral("abc"));
    selector->setCurrentIndex(selector->findText(QStringLiteral("A5")));
    margin->setValue(12.0);
    seed->setText(QStringLiteral("123"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                             preview->scene_snapshot()->source_text == "abc", 5000);

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString destination = directory.filePath("document.hwproject");
    ASSERT_TRUE(choose_file_dialog_path([&] { save_as->trigger(); }, destination, QDialogButtonBox::Save));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(destination) && QFileInfo{destination}.size() > 0, 5000);

    text_editor->setPlainText(QStringLiteral("a"));
    selector->setCurrentIndex(selector->findText(QStringLiteral("A4")));
    seed->setText(QStringLiteral("7"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                             preview->scene_snapshot()->source_text == "a", 5000);

    ASSERT_TRUE(choose_file_dialog_path([&] { open->trigger(); }, destination, QDialogButtonBox::Open));

    ASSERT_NE(preview->scene_snapshot(), nullptr);
    EXPECT_EQ(preview->scene_snapshot()->source_text, "abc");
    EXPECT_EQ(text_editor->toPlainText(), QStringLiteral("abc"));
    EXPECT_EQ(selector->currentText(), QStringLiteral("A5"));
    EXPECT_DOUBLE_EQ(margin->value(), 12.0);
    EXPECT_EQ(seed->text(), QStringLiteral("123"));

    text_editor->setPlainText(QStringLiteral("world"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                             preview->scene_snapshot()->source_text == "world", 5000);
}

TEST(WidgetsTests, CustomPageSizeAndBackgroundAppearancePersistWithProject)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    ui::MainWindowOptions options;
    options.app_data_directory = std::filesystem::path{directory.path().toStdString()} / "app-data";
    options.autosave_interval_ms = 0;
    options.prompt_for_recovery = false;
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}},
                          nullptr, options};
    auto* size = window.findChild<QComboBox*>(QStringLiteral("pageSize"));
    auto* width = window.findChild<QDoubleSpinBox*>(QStringLiteral("pageWidthMm"));
    auto* height = window.findChild<QDoubleSpinBox*>(QStringLiteral("pageHeightMm"));
    auto* background = window.findChild<QComboBox*>(QStringLiteral("pageBackgroundStyle"));
    auto* color = window.findChild<QPushButton*>(QStringLiteral("pageBackgroundColorButton"));
    auto* source = window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* preview = static_cast<ui::SceneView*>(window.findChild<QGraphicsView*>(QStringLiteral("scenePreview")));
    auto* save_as = window.findChild<QAction*>(QStringLiteral("saveProjectAsAction"));
    auto* open = window.findChild<QAction*>(QStringLiteral("openProjectAction"));
    ASSERT_NE(size, nullptr);
    ASSERT_NE(width, nullptr);
    ASSERT_NE(height, nullptr);
    ASSERT_NE(background, nullptr);
    ASSERT_NE(color, nullptr);
    ASSERT_NE(source, nullptr);
    ASSERT_NE(generate, nullptr);
    ASSERT_NE(preview, nullptr);
    ASSERT_NE(save_as, nullptr);
    ASSERT_NE(open, nullptr);

    size->setCurrentIndex(size->findText(QStringLiteral("A4")));
    EXPECT_DOUBLE_EQ(width->value(), 210.0);
    EXPECT_DOUBLE_EQ(height->value(), 297.0);
    size->setCurrentIndex(size->findText(QStringLiteral("A5")));
    EXPECT_DOUBLE_EQ(width->value(), 148.0);
    EXPECT_DOUBLE_EQ(height->value(), 210.0);
    size->setCurrentIndex(size->findText(QStringLiteral("Letter")));
    EXPECT_DOUBLE_EQ(width->value(), 215.9);
    EXPECT_DOUBLE_EQ(height->value(), 279.4);
    size->setCurrentIndex(size->findData(QStringLiteral("custom")));
    width->setValue(10.0);
    EXPECT_DOUBLE_EQ(width->value(), 20.0);
    width->setValue(180.0);
    height->setValue(250.0);
    background->setCurrentIndex(background->findData(
        static_cast<int>(application::PageBackgroundStyle::grid)));
    ASSERT_TRUE(choose_color_dialog_color(color, QColor{171, 205, 239, 255}));
    source->setPlainText(QStringLiteral("abc"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                             preview->scene_snapshot()->source_text == "abc", 5000);
    ASSERT_EQ(preview->scene_snapshot()->pages.front().width_mm, 180.0);
    ASSERT_EQ(preview->scene_snapshot()->pages.front().height_mm, 250.0);

    const QString destination = directory.filePath("custom-background.hwproject");
    ASSERT_TRUE(choose_file_dialog_path([&] { save_as->trigger(); }, destination,
                                        QDialogButtonBox::Save));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(destination) && QFileInfo{destination}.size() > 0, 5000);

    size->setCurrentIndex(size->findText(QStringLiteral("A4")));
    background->setCurrentIndex(background->findData(
        static_cast<int>(application::PageBackgroundStyle::blank)));
    ASSERT_TRUE(choose_file_dialog_path([&] { open->trigger(); }, destination,
                                        QDialogButtonBox::Open));

    EXPECT_EQ(size->currentData().toString(), QStringLiteral("custom"));
    EXPECT_DOUBLE_EQ(width->value(), 180.0);
    EXPECT_DOUBLE_EQ(height->value(), 250.0);
    EXPECT_EQ(background->currentData().toInt(),
              static_cast<int>(application::PageBackgroundStyle::grid));
    EXPECT_NE(color->styleSheet().indexOf(QStringLiteral("rgba(171, 205, 239, 255)")), -1);
}

TEST(WidgetsTests, RussianEnglishPreferencePersistsAndRequestsRestart)
{
    SettingsValueGuard restore{QStringLiteral("uiLanguage")};
    ASSERT_TRUE(ui::save_ui_language_preference(ui::UiLanguage::english));
    EXPECT_EQ(ui::current_ui_language(), ui::UiLanguage::english);
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    auto* english = window.findChild<QAction*>(QStringLiteral("uiLanguageEnglishAction"));
    auto* russian = window.findChild<QAction*>(QStringLiteral("uiLanguageRussianAction"));
    ASSERT_NE(english, nullptr);
    ASSERT_NE(russian, nullptr);
    EXPECT_TRUE(english->isChecked());
    EXPECT_FALSE(russian->isChecked());
    EXPECT_EQ(ui::localize_ui_text_for_language(ui::UiLanguage::english, window, "Document", "Документ"),
              QStringLiteral("Document"));
    EXPECT_EQ(ui::localize_ui_text_for_language(ui::UiLanguage::russian, window, "Document", "Документ"),
              QString::fromUtf8("Документ"));

    bool notice_seen = false;
    QTimer notice_timer;
    notice_timer.setInterval(10);
    QObject::connect(&notice_timer, &QTimer::timeout, &notice_timer, [&] {
        auto* notice = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (notice == nullptr || notice->objectName() != QStringLiteral("languageRestartNotice")) return;
        notice_seen = notice->text().contains(QStringLiteral("Restart Handwriting Studio"));
        if (auto* ok = notice->button(QMessageBox::Ok); ok != nullptr) ok->click();
        notice_timer.stop();
    });
    QTimer timeout_timer;
    timeout_timer.setSingleShot(true);
    QObject::connect(&timeout_timer, &QTimer::timeout, &timeout_timer, [&] {
        if (auto* notice = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) notice->reject();
    });
    notice_timer.start();
    timeout_timer.start(5000);
    russian->trigger();
    notice_timer.stop();
    timeout_timer.stop();

    QSettings settings;
    EXPECT_TRUE(notice_seen);
    EXPECT_TRUE(russian->isChecked());
    EXPECT_EQ(settings.value(QStringLiteral("uiLanguage")).toString(), QStringLiteral("ru"));
    EXPECT_EQ(ui::current_ui_language(), ui::UiLanguage::english);
}

TEST(WidgetsTests, PrimaryActionsHaveKeyboardShortcutsAndAccessibleNames)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    const auto action = [&](const char* name) {
        return window.findChild<QAction*>(QString::fromLatin1(name));
    };
    ASSERT_NE(action("openProjectAction"), nullptr);
    ASSERT_NE(action("saveProjectAction"), nullptr);
    ASSERT_NE(action("saveProjectAsAction"), nullptr);
    ASSERT_NE(action("exportPdfAction"), nullptr);
    ASSERT_NE(action("generateAction"), nullptr);
    ASSERT_NE(action("newVariationAction"), nullptr);
    EXPECT_EQ(action("openProjectAction")->shortcut(), QKeySequence::Open);
    EXPECT_EQ(action("saveProjectAction")->shortcut(), QKeySequence::Save);
    EXPECT_EQ(action("saveProjectAsAction")->shortcut(), QKeySequence::SaveAs);
    EXPECT_EQ(action("exportPdfAction")->shortcut(), QKeySequence::Print);
    EXPECT_EQ(action("generateAction")->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_Return));
    EXPECT_EQ(action("newVariationAction")->shortcut(),
              QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_N));

    const std::vector<QString> accessible_widgets{
        QStringLiteral("generateButton"), QStringLiteral("variationButton"),
        QStringLiteral("cancelGenerationButton"), QStringLiteral("sourceText"),
        QStringLiteral("pageSize"), QStringLiteral("pageWidthMm"), QStringLiteral("pageHeightMm"),
        QStringLiteral("pageMargin"), QStringLiteral("lineHeight"),
        QStringLiteral("pageBackgroundStyle"), QStringLiteral("pageBackgroundColorButton"),
        QStringLiteral("pageNumber"), QStringLiteral("generationSeed"), QStringLiteral("variationPercent"),
        QStringLiteral("inkColorButton"), QStringLiteral("exportPdfButton"),
        QStringLiteral("exportSvgButton"), QStringLiteral("exportPngButton"),
        QStringLiteral("jobState"), QStringLiteral("jobProgress"), QStringLiteral("glyphFilter"),
    };
    for (const auto& name : accessible_widgets) {
        const auto* widget = window.findChild<QWidget*>(name);
        ASSERT_NE(widget, nullptr) << name.toStdString();
        EXPECT_FALSE(widget->accessibleName().trimmed().isEmpty()) << name.toStdString();
    }
    const auto* page_number = window.findChild<QSpinBox*>(QStringLiteral("pageNumber"));
    ASSERT_NE(page_number, nullptr);
    const auto* page_number_label = window.findChild<QLabel*>(QStringLiteral("pageNumberLabel"));
    ASSERT_NE(page_number_label, nullptr);
    EXPECT_EQ(page_number_label->buddy(), page_number);
}

TEST(WidgetsTests, LayoutFitsAtConfiguredScaleFactor)
{
    SettingsValueGuard restore{QStringLiteral("uiLanguage")};
    const QByteArray test_language = qgetenv("HW_UI_TEST_LANGUAGE");
    const auto language = test_language == QByteArrayLiteral("ru")
        ? ui::UiLanguage::russian : ui::UiLanguage::english;
    ASSERT_TRUE(ui::save_ui_language_preference(language));
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    window.resize(1280, 820);
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 1000);
    QCoreApplication::processEvents();
    EXPECT_EQ(window.size(), QSize(1280, 820));

    const auto* settings_scroll = window.findChild<QScrollArea*>(QStringLiteral("settingsScrollArea"));
    const auto* glyph_scroll = window.findChild<QScrollArea*>(QStringLiteral("glyphEditorScrollArea"));
    ASSERT_NE(settings_scroll, nullptr);
    ASSERT_NE(glyph_scroll, nullptr);
    for (const auto* scroll_area : {settings_scroll, glyph_scroll}) {
        const QPoint top_left = scroll_area->mapTo(&window, QPoint{0, 0});
        EXPECT_TRUE(window.rect().contains(QRect{top_left, scroll_area->size()}))
            << scroll_area->objectName().toStdString();
    }
    EXPECT_GT(settings_scroll->verticalScrollBar()->maximum(), 0)
        << "The settings panel should expose its lower controls by scrolling";
    const auto* settings_content = window.findChild<QWidget*>(QStringLiteral("settingsPanel"));
    const auto* glyph_content = window.findChild<QWidget*>(QStringLiteral("glyphEditorContent"));
    ASSERT_NE(settings_content, nullptr);
    ASSERT_NE(glyph_content, nullptr);

    const auto visible_children = window.findChildren<QWidget*>();
    for (const auto* widget : visible_children) {
        if (!widget->isVisible() || widget->window() != &window) continue;
        const bool in_scroll_content = settings_content->isAncestorOf(widget) ||
                                       glyph_content->isAncestorOf(widget);
        if (!in_scroll_content) {
            const QPoint top_left = widget->mapTo(&window, QPoint{0, 0});
            const QRect bounds{top_left, widget->size()};
            EXPECT_TRUE(window.rect().contains(bounds)) << widget->objectName().toStdString()
                << " window=" << window.width() << "x" << window.height()
                << " widget=" << bounds.x() << "," << bounds.y() << " "
                << bounds.width() << "x" << bounds.height();
        }
        if (const auto* button = qobject_cast<const QPushButton*>(widget)) {
            const QFontMetrics metrics{button->font()};
            EXPECT_LE(metrics.horizontalAdvance(button->text()) + 16, button->width())
                << button->objectName().toStdString() << " text=" << button->text().toStdString();
        }
    }
}

TEST(WidgetsTests, CursivePresetSelectionIsStoredInTheGeneratedScene)
{
    const auto loaded = io::load_profile(std::filesystem::path{HW_SOURCE_DIR} / "examples" /
                                         "m6-cursive-profile");
    ASSERT_TRUE(loaded) << (loaded ? "" : loaded.error().message);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Cursive fixture"), *loaded}}};
    auto* presets = window.findChild<QComboBox*>(QStringLiteral("cursivePresetSelector"));
    auto* source = window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* preview = static_cast<ui::SceneView*>(window.findChild<QGraphicsView*>(QStringLiteral("scenePreview")));
    ASSERT_NE(presets, nullptr);
    ASSERT_NE(source, nullptr);
    ASSERT_NE(generate, nullptr);
    ASSERT_NE(preview, nullptr);
    ASSERT_GE(presets->findData(QStringLiteral("gentle")), 0);

    EXPECT_TRUE(presets->currentData().toString().isEmpty());
    presets->setCurrentIndex(presets->findData(QStringLiteral("gentle")));
    source->setPlainText(QStringLiteral("a"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                             preview->scene_snapshot()->source_text == "a", 5000);
    ASSERT_TRUE(preview->scene_snapshot()->cursive_preset_id.has_value());
    EXPECT_EQ(*preview->scene_snapshot()->cursive_preset_id, "gentle");
}

TEST(WidgetsTests, PlacementAdjustmentIsDisabledOnlyWhenSceneGeometryIsInvalid)
{
    const auto loaded = load_sample_profile();
    ASSERT_TRUE(loaded);
    auto overflow_profile = std::make_shared<profile::ProfileSnapshot>(*loaded);
    auto glyph = std::ranges::find(overflow_profile->glyphs, "a", &profile::Glyph::key);
    ASSERT_NE(glyph, overflow_profile->glyphs.end());
    ASSERT_FALSE(glyph->variants.empty());
    for (auto& variant : glyph->variants) {
        ASSERT_FALSE(variant.paths.empty());
        variant.paths.front().path.commands = {
            geometry::MoveTo{{500'000.0, 500.0}},
            geometry::LineTo{{500'010.0, 600.0}},
            geometry::LineTo{{500'020.0, 500.0}},
            geometry::ClosePath{},
        };
    }

    ui::MainWindow overflow_window{{ui::ProfileChoice{QStringLiteral("Overflow fixture"), overflow_profile}}};
    auto* overflow_source = overflow_window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    auto* overflow_generate = overflow_window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* overflow_adjust = overflow_window.findChild<QPushButton*>(QStringLiteral("adjustPlacementButton"));
    auto* overflow_export = overflow_window.findChild<QPushButton*>(QStringLiteral("exportSvgButton"));
    auto* overflow_diagnostics = overflow_window.findChild<QListWidget*>(QStringLiteral("diagnosticsList"));
    auto* overflow_preview = static_cast<ui::SceneView*>(
        overflow_window.findChild<QGraphicsView*>(QStringLiteral("scenePreview")));
    ASSERT_NE(overflow_source, nullptr);
    ASSERT_NE(overflow_generate, nullptr);
    ASSERT_NE(overflow_adjust, nullptr);
    ASSERT_NE(overflow_export, nullptr);
    ASSERT_NE(overflow_diagnostics, nullptr);
    ASSERT_NE(overflow_preview, nullptr);
    overflow_source->setPlainText(QStringLiteral("a"));
    overflow_generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(overflow_preview->scene_snapshot() &&
                             overflow_preview->scene_snapshot()->source_text == "a", 5000);
    ASSERT_FALSE(overflow_preview->scene_snapshot()->pages.front().items.empty());
    EXPECT_GT(overflow_preview->scene_snapshot()->pages.front().items.front().bounds_mm.max_x,
              overflow_preview->scene_snapshot()->pages.front().width_mm);
    ASSERT_FALSE(overflow_export->isEnabled());
    ASSERT_GT(overflow_diagnostics->count(), 0);
    EXPECT_TRUE(overflow_diagnostics->item(0)->text().contains(QStringLiteral("PAGE_OVERFLOW")));
    EXPECT_FALSE(overflow_adjust->isEnabled());

    ui::MainWindow missing_glyph_window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), loaded}}};
    auto* missing_source = missing_glyph_window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    auto* missing_generate = missing_glyph_window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* missing_adjust = missing_glyph_window.findChild<QPushButton*>(QStringLiteral("adjustPlacementButton"));
    auto* missing_export = missing_glyph_window.findChild<QPushButton*>(QStringLiteral("exportSvgButton"));
    ASSERT_NE(missing_source, nullptr);
    ASSERT_NE(missing_generate, nullptr);
    ASSERT_NE(missing_adjust, nullptr);
    ASSERT_NE(missing_export, nullptr);
    missing_source->setPlainText(QStringLiteral("😀"));
    missing_generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(missing_glyph_window.findChild<QListWidget*>(QStringLiteral("diagnosticsList"))->count() > 0,
                             5000);
    EXPECT_FALSE(missing_export->isEnabled());
    EXPECT_TRUE(missing_adjust->isEnabled());
}

TEST(WidgetsTests, ManualPlacementUndoRedoPersistsAndKeepsExportDisclosure)
{
    const auto loaded = io::load_profile(std::filesystem::path{HW_SOURCE_DIR} / "examples" /
                                         "m6-cursive-profile");
    ASSERT_TRUE(loaded) << (loaded ? "" : loaded.error().message);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Cursive fixture"), *loaded}}};
    auto* source = window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* adjust = window.findChild<QPushButton*>(QStringLiteral("adjustPlacementButton"));
    auto* selection = window.findChild<QLabel*>(QStringLiteral("placementSelectionLabel"));
    auto* undo = window.findChild<QAction*>(QStringLiteral("placementUndoAction"));
    auto* redo = window.findChild<QAction*>(QStringLiteral("placementRedoAction"));
    auto* preview = static_cast<ui::SceneView*>(window.findChild<QGraphicsView*>(QStringLiteral("scenePreview")));
    auto* save_as = window.findChild<QAction*>(QStringLiteral("saveProjectAsAction"));
    auto* open = window.findChild<QAction*>(QStringLiteral("openProjectAction"));
    ASSERT_NE(source, nullptr);
    ASSERT_NE(generate, nullptr);
    ASSERT_NE(adjust, nullptr);
    ASSERT_NE(selection, nullptr);
    ASSERT_NE(undo, nullptr);
    ASSERT_NE(redo, nullptr);
    ASSERT_NE(preview, nullptr);
    ASSERT_NE(save_as, nullptr);
    ASSERT_NE(open, nullptr);

    source->setPlainText(QStringLiteral("a"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                             preview->scene_snapshot()->source_text == "a", 5000);
    window.show();
    QCoreApplication::processEvents();
    preview->fit_page();
    const auto before_scene = preview->scene_snapshot();
    ASSERT_EQ(before_scene->pages.size(), 1U);
    ASSERT_EQ(before_scene->pages.front().items.size(), 1U);
    const auto before_item = before_scene->pages.front().items.front();
    ASSERT_NE(before_item.placement_id, 0U);
    const auto before_json = application::serialize_scene_json(engine::GenerationResult{before_scene, {}, true});
    ASSERT_TRUE(before_json) << before_json.error().message;

    adjust->click();
    const double center_x = (before_item.bounds_mm.min_x + before_item.bounds_mm.max_x) / 2.0;
    const double center_y = (before_item.bounds_mm.min_y + before_item.bounds_mm.max_y) / 2.0;
    const QPoint drag_start = preview->mapFromScene(QPointF{center_x, center_y});
    const QPoint drag_finish = preview->mapFromScene(QPointF{center_x + 2.0, center_y});
    QTest::mouseClick(preview->viewport(), Qt::LeftButton, Qt::NoModifier, drag_start);
    EXPECT_TRUE(selection->text().contains(QString::number(before_item.placement_id)));
    QTest::mousePress(preview->viewport(), Qt::LeftButton, Qt::NoModifier, drag_start);
    QTest::mouseMove(preview->viewport(), drag_finish, 25);
    QTest::mouseRelease(preview->viewport(), Qt::LeftButton, Qt::NoModifier, drag_finish);
    QCoreApplication::processEvents();

    const auto moved_scene = preview->scene_snapshot();
    ASSERT_TRUE(moved_scene);
    const auto moved_item = moved_scene->pages.front().items.front();
    EXPECT_NE(moved_item.baseline_mm.x, before_item.baseline_mm.x);
    const auto moved_json = application::serialize_scene_json(engine::GenerationResult{moved_scene, {}, true});
    ASSERT_TRUE(moved_json) << moved_json.error().message;
    EXPECT_NE(*moved_json, *before_json);
    undo->trigger();
    QCoreApplication::processEvents();
    const auto undone_json = application::serialize_scene_json(
        engine::GenerationResult{preview->scene_snapshot(), {}, true});
    ASSERT_TRUE(undone_json) << undone_json.error().message;
    EXPECT_EQ(*undone_json, *before_json);
    redo->trigger();
    QCoreApplication::processEvents();
    const auto redone_json = application::serialize_scene_json(
        engine::GenerationResult{preview->scene_snapshot(), {}, true});
    ASSERT_TRUE(redone_json) << redone_json.error().message;
    EXPECT_EQ(*redone_json, *moved_json);

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString project_path = directory.filePath(QStringLiteral("edited.hwproject"));
    ASSERT_TRUE(choose_file_dialog_path([&] { save_as->trigger(); }, project_path,
                                        QDialogButtonBox::Save));
    const auto reopened = application::load_project(std::filesystem::path{project_path.toStdString()});
    ASSERT_TRUE(reopened) << reopened.error().message;
    const auto& stored_item = reopened->generation.scene->pages.front().items.front();
    EXPECT_EQ(stored_item.placement_id, moved_item.placement_id);
    EXPECT_DOUBLE_EQ(stored_item.baseline_mm.x, moved_item.baseline_mm.x);
    EXPECT_DOUBLE_EQ(stored_item.baseline_mm.y, moved_item.baseline_mm.y);
    EXPECT_EQ(reopened->generation.scene->disclosure_text, moved_scene->disclosure_text);

    source->setPlainText(QStringLiteral("b"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                             preview->scene_snapshot()->source_text == "b", 5000);
    ASSERT_TRUE(choose_file_dialog_path([&] { open->trigger(); }, project_path,
                                        QDialogButtonBox::Open));
    ASSERT_EQ(preview->scene_snapshot()->pages.front().items.front().placement_id,
              moved_item.placement_id);

    auto* export_svg = window.findChild<QPushButton*>(QStringLiteral("exportSvgButton"));
    ASSERT_NE(export_svg, nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(export_svg->isEnabled(), 5000);
    const QString svg_path = directory.filePath(QStringLiteral("edited.svg"));
    ASSERT_TRUE(choose_save_path(export_svg, svg_path));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(svg_path) && QFileInfo{svg_path}.size() > 0, 5000);
    const auto svg = read_file(std::filesystem::path{svg_path.toStdString()});
    EXPECT_NE(svg.find("Digitally generated artwork"), std::string::npos);
}

TEST(WidgetsTests, ProfileEditKeepsCommittedProjectSceneUntilExplicitGeneration)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    auto* source_text = window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    auto* seed = window.findChild<QLineEdit*>(QStringLiteral("generationSeed"));
    auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* preview = static_cast<ui::SceneView*>(window.findChild<QGraphicsView*>(QStringLiteral("scenePreview")));
    auto* save_as = window.findChild<QAction*>(QStringLiteral("saveProjectAsAction"));
    auto* open = window.findChild<QAction*>(QStringLiteral("openProjectAction"));
    ASSERT_NE(source_text, nullptr);
    ASSERT_NE(seed, nullptr);
    ASSERT_NE(generate, nullptr);
    ASSERT_NE(preview, nullptr);
    ASSERT_NE(save_as, nullptr);
    ASSERT_NE(open, nullptr);

    source_text->setPlainText(QStringLiteral("a"));
    seed->setText(QStringLiteral("42"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                             preview->scene_snapshot()->source_text == "a", 5000);
    const auto old_scene = preview->scene_snapshot();
    ASSERT_EQ(old_scene->pages.size(), 1U);
    ASSERT_EQ(old_scene->pages.front().items.size(), 1U);
    const auto old_item = old_scene->pages.front().items.front();
    ASSERT_EQ(old_item.kind, engine::SceneItemKind::glyph);

    open_glyph_editor(window);
    auto* glyph_list = window.findChild<QListWidget*>(QStringLiteral("glyphList"));
    auto* variant_list = window.findChild<QListWidget*>(QStringLiteral("variantList"));
    auto* canvas = window.findChild<ui::GlyphCanvas*>(QStringLiteral("glyphCanvas"));
    auto* advance = window.findChild<QDoubleSpinBox*>(QStringLiteral("glyphAdvanceSpin"));
    auto* baseline = window.findChild<QDoubleSpinBox*>(QStringLiteral("glyphBaselineSpin"));
    auto* apply = window.findChild<QPushButton*>(QStringLiteral("applyGlyphPropertiesButton"));
    ASSERT_NE(glyph_list, nullptr);
    ASSERT_NE(variant_list, nullptr);
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(advance, nullptr);
    ASSERT_NE(baseline, nullptr);
    ASSERT_NE(apply, nullptr);

    const auto glyph_rows = glyph_list->findItems(QStringLiteral("a  "), Qt::MatchStartsWith);
    ASSERT_FALSE(glyph_rows.empty());
    glyph_list->setCurrentItem(glyph_rows.front());
    int selected_variant_row = -1;
    for (int row = 0; row < variant_list->count(); ++row) {
        if (variant_list->item(row)->data(Qt::UserRole).toString().toStdString() == old_item.variant_id) {
            selected_variant_row = row;
            break;
        }
    }
    ASSERT_GE(selected_variant_row, 0);
    variant_list->setCurrentRow(selected_variant_row);
    ASSERT_TRUE(canvas->active_variant());
    ASSERT_EQ(canvas->active_variant()->id, old_item.variant_id);

    const double edited_advance = canvas->active_variant()->advance + 45.0;
    const double edited_baseline = canvas->active_variant()->baseline - 35.0;
    advance->setValue(edited_advance);
    baseline->setValue(edited_baseline);
    apply->click();
    QCoreApplication::processEvents();
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_DOUBLE_EQ(canvas->active_variant()->advance, edited_advance);
    EXPECT_DOUBLE_EQ(canvas->active_variant()->baseline, edited_baseline);
    EXPECT_EQ(preview->scene_snapshot(), old_scene);
    EXPECT_EQ(preview->scene_snapshot()->pages.front().items.front().advance_mm, old_item.advance_mm);
    EXPECT_TRUE(generate->isEnabled());
    ASSERT_TRUE(save_as->isEnabled());

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString destination = directory.filePath(QStringLiteral("edited-profile-old-scene.hwproject"));
    ASSERT_TRUE(choose_file_dialog_path([&] { save_as->trigger(); }, destination,
                                        QDialogButtonBox::Save));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(destination) && QFileInfo{destination}.size() > 0, 5000);

    const auto saved_project = application::load_project(std::filesystem::path{destination.toStdString()});
    ASSERT_TRUE(saved_project) << saved_project.error().message;
    ASSERT_TRUE(saved_project->profile);
    ASSERT_TRUE(saved_project->generation.scene);
    EXPECT_EQ(saved_project->profile->id, profile->id);
    EXPECT_NE(saved_project->profile->content_hash, profile->content_hash);
    EXPECT_EQ(saved_project->generation.scene->profile_content_hash, old_scene->profile_content_hash);
    const auto saved_glyph = std::ranges::find(saved_project->profile->glyphs, std::string{"a"},
                                               &profile::Glyph::key);
    ASSERT_NE(saved_glyph, saved_project->profile->glyphs.end());
    const auto saved_variant = std::ranges::find(saved_glyph->variants, old_item.variant_id,
                                                 &profile::GlyphVariant::id);
    ASSERT_NE(saved_variant, saved_glyph->variants.end());
    EXPECT_DOUBLE_EQ(saved_variant->advance, edited_advance);
    EXPECT_DOUBLE_EQ(saved_variant->baseline, edited_baseline);
    const engine::GenerationResult old_generation{old_scene, {}, true};
    const auto original_scene_json = application::serialize_scene_json(old_generation);
    const auto saved_scene_json = application::serialize_scene_json(saved_project->generation);
    ASSERT_TRUE(original_scene_json);
    ASSERT_TRUE(saved_scene_json);
    EXPECT_EQ(*saved_scene_json, *original_scene_json);

    source_text->setPlainText(QStringLiteral("temporary"));
    ASSERT_TRUE(choose_file_dialog_path([&] { open->trigger(); }, destination,
                                        QDialogButtonBox::Open));
    EXPECT_EQ(source_text->toPlainText(), QStringLiteral("a"));
    const auto reopened_frozen_scene = preview->scene_snapshot();
    ASSERT_NE(reopened_frozen_scene, nullptr);
    const auto reopened_scene_json = application::serialize_scene_json(
        engine::GenerationResult{reopened_frozen_scene, {}, true});
    ASSERT_TRUE(reopened_scene_json);
    EXPECT_EQ(*reopened_scene_json, *original_scene_json);

    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() != reopened_frozen_scene, 5000);
    ASSERT_EQ(preview->scene_snapshot()->pages.size(), 1U);
    ASSERT_EQ(preview->scene_snapshot()->pages.front().items.size(), 1U);
    const auto& regenerated_item = preview->scene_snapshot()->pages.front().items.front();
    EXPECT_EQ(regenerated_item.variant_id, old_item.variant_id);
    EXPECT_NE(regenerated_item.advance_mm, old_item.advance_mm);
    EXPECT_NE(regenerated_item.bounds_mm.min_y, old_item.bounds_mm.min_y);
    EXPECT_NE(preview->scene_snapshot()->profile_content_hash, old_scene->profile_content_hash);
}

TEST(WidgetsTests, EmptyPendingGlyphVariantBlocksGenerationAndProjectSaving)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    auto* source_text = window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* save_as = window.findChild<QAction*>(QStringLiteral("saveProjectAsAction"));
    auto* preview = static_cast<ui::SceneView*>(window.findChild<QGraphicsView*>(QStringLiteral("scenePreview")));
    ASSERT_NE(source_text, nullptr);
    ASSERT_NE(generate, nullptr);
    ASSERT_NE(save_as, nullptr);
    ASSERT_NE(preview, nullptr);
    source_text->setPlainText(QStringLiteral("a"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                             preview->scene_snapshot()->source_text == "a", 5000);
    ASSERT_TRUE(generate->isEnabled());
    ASSERT_TRUE(save_as->isEnabled());

    open_glyph_editor(window);
    auto* glyph_editor = window.findChild<ui::GlyphEditorWidget*>();
    auto* glyph_list = window.findChild<QListWidget*>(QStringLiteral("glyphList"));
    auto* variant_list = window.findChild<QListWidget*>(QStringLiteral("variantList"));
    auto* add = window.findChild<QPushButton*>(QStringLiteral("addVariantButton"));
    auto* remove = window.findChild<QPushButton*>(QStringLiteral("removeVariantButton"));
    auto* progress = window.findChild<QProgressBar*>(QStringLiteral("jobProgress"));
    ASSERT_NE(glyph_editor, nullptr);
    ASSERT_NE(glyph_list, nullptr);
    ASSERT_NE(variant_list, nullptr);
    ASSERT_NE(add, nullptr);
    ASSERT_NE(remove, nullptr);
    ASSERT_NE(progress, nullptr);
    QSignalSpy validity_changes{glyph_editor, &ui::GlyphEditorWidget::profileDraftValidityChanged};
    const auto glyph_rows = glyph_list->findItems(QStringLiteral("a  "), Qt::MatchStartsWith);
    ASSERT_FALSE(glyph_rows.empty());
    glyph_list->setCurrentItem(glyph_rows.front());
    add->click();
    ASSERT_FALSE(validity_changes.isEmpty());
    EXPECT_FALSE(validity_changes.last().at(0).toBool());
    EXPECT_FALSE(generate->isEnabled());
    EXPECT_FALSE(save_as->isEnabled());
    ASSERT_TRUE(remove->isEnabled());
    EXPECT_TRUE(remove->text().contains(QStringLiteral("Discard"), Qt::CaseInsensitive) ||
                remove->text().contains(QString::fromUtf8("Отменить")));
    remove->click();
    QCoreApplication::processEvents();
    ASSERT_FALSE(validity_changes.isEmpty());
    EXPECT_TRUE(validity_changes.last().at(0).toBool());
    ASSERT_NE(variant_list->currentItem(), nullptr);
    EXPECT_FALSE(is_pending_variant_label(variant_list->currentItem()->text()));
    EXPECT_FALSE(progress->isVisible());
    EXPECT_TRUE(generate->isEnabled());
    EXPECT_TRUE(save_as->isEnabled());
}

TEST(WidgetsTests, ExplicitNamedOverwriteBacksUpWhileRecoveryAutosaveLeavesBackupAlone)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto root = std::filesystem::path{directory.path().toStdString()};
    const auto app_data = root / "app-data";
    const auto project_path = root / "explicit-save.hwproject";
    const auto backup_path = std::filesystem::path{project_path.string() + ".bak"};
    const auto recovery_path = app_data / "recovery" / "last-session.hwproject";
    ui::MainWindowOptions options;
    options.app_data_directory = app_data;
    options.autosave_interval_ms = 25;
    options.prompt_for_recovery = false;
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}},
                          nullptr, options};
    auto* editor = window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* save_as = window.findChild<QAction*>(QStringLiteral("saveProjectAsAction"));
    auto* save = window.findChild<QAction*>(QStringLiteral("saveProjectAction"));
    auto* preview = static_cast<ui::SceneView*>(window.findChild<QGraphicsView*>(QStringLiteral("scenePreview")));
    ASSERT_NE(editor, nullptr);
    ASSERT_NE(generate, nullptr);
    ASSERT_NE(save_as, nullptr);
    ASSERT_NE(save, nullptr);
    ASSERT_NE(preview, nullptr);

    editor->setPlainText(QStringLiteral("abc"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                             preview->scene_snapshot()->source_text == "abc", 5000);
    ASSERT_TRUE(choose_file_dialog_path(
        [&] { save_as->trigger(); }, QString::fromStdString(project_path.string()), QDialogButtonBox::Save));
    ASSERT_TRUE(std::filesystem::exists(project_path));
    EXPECT_FALSE(std::filesystem::exists(backup_path));
    const std::string first_project_bytes = read_file(project_path);

    editor->setPlainText(QStringLiteral("def"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                             preview->scene_snapshot()->source_text == "def", 5000);
    save->trigger();
    ASSERT_TRUE(std::filesystem::exists(backup_path));
    EXPECT_EQ(read_file(backup_path), first_project_bytes);
    const std::string published_backup_bytes = read_file(backup_path);
    const auto backed_up = application::load_project(backup_path);
    ASSERT_TRUE(backed_up) << backed_up.error().message;
    EXPECT_EQ(backed_up->source_text, "abc");

    editor->setPlainText(QStringLiteral("ghi"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                             preview->scene_snapshot()->source_text == "ghi", 5000);
    QTRY_VERIFY_WITH_TIMEOUT(std::filesystem::exists(recovery_path), 5000);

    EXPECT_EQ(read_file(backup_path), published_backup_bytes);
    const auto still_named = application::load_project(project_path);
    ASSERT_TRUE(still_named) << still_named.error().message;
    EXPECT_EQ(still_named->source_text, "def");
    const auto recovery = application::load_project(recovery_path);
    ASSERT_TRUE(recovery) << recovery.error().message;
    EXPECT_EQ(recovery->source_text, "ghi");
}

TEST(WidgetsTests, RecoveryIsSeparateAndStartupRequiresRecoverOrDiscardChoice)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto app_data = std::filesystem::path{directory.path().toStdString()} / "app-data";
    std::filesystem::create_directories(app_data);
    const auto recovery_path = app_data / "recovery" / "last-session.hwproject";
    const auto named_path = std::filesystem::path{directory.path().toStdString()} / "named.hwproject";
    const auto recovered_save_path = std::filesystem::path{directory.path().toStdString()} / "recovered-save.hwproject";
    ui::MainWindowOptions options;
    options.app_data_directory = app_data;
    options.autosave_interval_ms = 25;
    options.prompt_for_recovery = false;
    const std::vector<ui::ProfileChoice> profiles{{QStringLiteral("Synthetic alphabet"), profile}};
    std::string named_bytes;
    std::uint64_t named_revision{};

    {
        ui::MainWindow window{profiles, nullptr, options};
        auto* editor = window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
        auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
        auto* save_as = window.findChild<QAction*>(QStringLiteral("saveProjectAsAction"));
        auto* preview = static_cast<ui::SceneView*>(window.findChild<QGraphicsView*>(QStringLiteral("scenePreview")));
        ASSERT_NE(editor, nullptr);
        ASSERT_NE(generate, nullptr);
        ASSERT_NE(save_as, nullptr);
        ASSERT_NE(preview, nullptr);

        editor->setPlainText(QStringLiteral("abc"));
        generate->click();
        QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                                 preview->scene_snapshot()->source_text == "abc", 5000);
        const QString named_qpath = QString::fromStdString(named_path.string());
        ASSERT_TRUE(choose_file_dialog_path([&] { save_as->trigger(); }, named_qpath, QDialogButtonBox::Save));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(named_qpath), 5000);
        named_bytes = read_file(named_path);
        ASSERT_FALSE(named_bytes.empty());
        const auto named_before_recovery = application::load_project(named_path);
        ASSERT_TRUE(named_before_recovery) << named_before_recovery.error().message;
        named_revision = named_before_recovery->revision;

        editor->setPlainText(QStringLiteral("def"));
        generate->click();
        QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                                 preview->scene_snapshot()->source_text == "def", 5000);
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(QString::fromStdString(recovery_path.string())), 5000);
        const auto recovery = application::load_project(recovery_path);
        ASSERT_TRUE(recovery) << recovery.error().message;
        EXPECT_EQ(recovery->source_text, "def");
        EXPECT_EQ(recovery->generation.scene->source_text, "def");
        EXPECT_EQ(read_file(named_path), named_bytes);
        const auto named = application::load_project(named_path);
        ASSERT_TRUE(named) << named.error().message;
        EXPECT_EQ(named->revision, named_revision);
        EXPECT_EQ(named->source_text, "abc");
    }

    options.prompt_for_recovery = true;
    MessageBoxButtonClicker recover_choice{QStringLiteral("recoverProjectButton")};
    {
        ui::MainWindow recovered_window{profiles, nullptr, options};
        QTRY_VERIFY_WITH_TIMEOUT(recover_choice.chosen(), 5000);
        auto* editor = recovered_window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
        auto* save = recovered_window.findChild<QAction*>(QStringLiteral("saveProjectAction"));
        auto* preview = static_cast<ui::SceneView*>(recovered_window.findChild<QGraphicsView*>(QStringLiteral("scenePreview")));
        ASSERT_NE(editor, nullptr);
        ASSERT_NE(save, nullptr);
        ASSERT_NE(preview, nullptr);
        EXPECT_EQ(editor->toPlainText(), QStringLiteral("def"));
        ASSERT_NE(preview->scene_snapshot(), nullptr);
        EXPECT_EQ(preview->scene_snapshot()->source_text, "def");
        EXPECT_TRUE(save->isEnabled());

        const QString recovered_qpath = QString::fromStdString(recovered_save_path.string());
        ASSERT_TRUE(choose_file_dialog_path([&] { save->trigger(); }, recovered_qpath, QDialogButtonBox::Save));
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(recovered_qpath), 5000);
        EXPECT_FALSE(std::filesystem::exists(recovery_path));
        EXPECT_EQ(read_file(named_path), named_bytes);
        const auto explicitly_saved = application::load_project(recovered_save_path);
        ASSERT_TRUE(explicitly_saved) << explicitly_saved.error().message;
        EXPECT_EQ(explicitly_saved->source_text, "def");

        editor->setPlainText(QStringLiteral("fed"));
        recovered_window.findChild<QPushButton*>(QStringLiteral("generateButton"))->click();
        QTRY_VERIFY_WITH_TIMEOUT(preview->scene_snapshot() &&
                                 preview->scene_snapshot()->source_text == "fed", 5000);
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(QString::fromStdString(recovery_path.string())), 5000);
    }

    const std::string recovered_named_bytes = read_file(recovered_save_path);
    MessageBoxButtonClicker discard_choice{QStringLiteral("discardRecoveryButton")};
    ui::MainWindow discard_window{profiles, nullptr, options};
    QTRY_VERIFY_WITH_TIMEOUT(discard_choice.chosen(), 5000);
    EXPECT_FALSE(std::filesystem::exists(recovery_path));
    EXPECT_EQ(read_file(named_path), named_bytes);
    EXPECT_EQ(read_file(recovered_save_path), recovered_named_bytes);
    const auto retained = application::load_project(recovered_save_path);
    ASSERT_TRUE(retained) << retained.error().message;
    EXPECT_EQ(retained->source_text, "def");
}

TEST(WidgetsTests, RecentProjectsAreOrderedDeduplicatedAndBoundedToTen)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const auto app_data = std::filesystem::path{directory.path().toStdString()} / "app-data";
    std::filesystem::create_directories(app_data);
    const auto settings_path = app_data / "settings.ini";
    ui::MainWindowOptions options;
    options.app_data_directory = app_data;
    options.autosave_interval_ms = -1;
    options.prompt_for_recovery = false;
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}, nullptr, options};
    auto* editor = window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* save_as = window.findChild<QAction*>(QStringLiteral("saveProjectAsAction"));
    auto* open = window.findChild<QAction*>(QStringLiteral("openProjectAction"));
    ASSERT_NE(editor, nullptr);
    ASSERT_NE(generate, nullptr);
    ASSERT_NE(save_as, nullptr);
    ASSERT_NE(open, nullptr);
    editor->setPlainText(QStringLiteral("abc"));
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QPushButton*>(QStringLiteral("exportSvgButton"))->isEnabled(), 5000);

    std::vector<std::filesystem::path> paths;
    for (int index = 0; index < 11; ++index) {
        const auto path = std::filesystem::path{directory.path().toStdString()} /
                          ("recent-" + std::to_string(index) + ".hwproject");
        paths.push_back(path);
        ASSERT_TRUE(choose_file_dialog_path(
            [&] { save_as->trigger(); }, QString::fromStdString(path.string()), QDialogButtonBox::Save));
        ASSERT_TRUE(std::filesystem::exists(path));
    }

    QSettings settings{QString::fromStdString(settings_path.string()), QSettings::IniFormat};
    QStringList recent = settings.value(QStringLiteral("recentProjects")).toStringList();
    ASSERT_EQ(recent.size(), 10);
    EXPECT_EQ(recent.front(), QString::fromStdString(paths.back().string()));
    EXPECT_FALSE(recent.contains(QString::fromStdString(paths.front().string())));

    const int reopen_index = 4;
    ASSERT_TRUE(choose_file_dialog_path(
        [&] { open->trigger(); }, QString::fromStdString(paths[reopen_index].string()), QDialogButtonBox::Open));
    settings.sync();
    recent = settings.value(QStringLiteral("recentProjects")).toStringList();
    ASSERT_EQ(recent.size(), 10);
    EXPECT_EQ(recent.front(), QString::fromStdString(paths[reopen_index].string()));
}

TEST(WidgetsTests, BundledSampleProfilesLoadFromTheExecutableResourceDirectory)
{
    const std::filesystem::path profiles_directory{HW_BUNDLED_PROFILE_DIR};
    const auto synthetic = io::load_profile(profiles_directory / "synthetic-generation-profile");
    ASSERT_TRUE(synthetic) << (synthetic ? "" : synthetic.error().message);

    const auto basic = io::load_profile(profiles_directory / "profile");
    ASSERT_TRUE(basic) << (basic ? "" : basic.error().message);
}

TEST(WidgetsTests, PdfExportButtonWritesTheCurrentScene)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* export_pdf = window.findChild<QPushButton*>(QStringLiteral("exportPdfButton"));
    ASSERT_NE(generate, nullptr);
    ASSERT_NE(export_pdf, nullptr);
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(export_pdf->isEnabled(), 5000);

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString destination = directory.filePath("document.pdf");
    ASSERT_TRUE(choose_save_path(export_pdf, destination));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(destination) && QFileInfo{destination}.size() > 0, 5000);

    QFile file{destination};
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_EQ(file.read(5), QByteArrayLiteral("%PDF-"));
}

TEST(WidgetsTests, SvgExportButtonWritesTheCurrentPage)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* export_svg = window.findChild<QPushButton*>(QStringLiteral("exportSvgButton"));
    ASSERT_NE(generate, nullptr);
    ASSERT_NE(export_svg, nullptr);
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(export_svg->isEnabled(), 5000);

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString destination = directory.filePath("page.svg");
    ASSERT_TRUE(choose_save_path(export_svg, destination));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(destination) && QFileInfo{destination}.size() > 0, 5000);

    QFile file{destination};
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const QByteArray contents = file.readAll();
    EXPECT_TRUE(contents.startsWith("<?xml"));
    EXPECT_TRUE(contents.contains("<svg"));
    EXPECT_TRUE(contents.contains("Digitally generated artwork"));
}

TEST(WidgetsTests, PngExportButtonWritesAReadableThreeHundredDpiPage)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* export_png = window.findChild<QPushButton*>(QStringLiteral("exportPngButton"));
    ASSERT_NE(generate, nullptr);
    ASSERT_NE(export_png, nullptr);
    generate->click();
    QTRY_VERIFY_WITH_TIMEOUT(export_png->isEnabled(), 5000);

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString destination = directory.filePath("page.png");
    ASSERT_TRUE(choose_save_path(export_png, destination));
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(destination) && QFileInfo{destination}.size() > 0, 5000);

    QImageReader image{destination};
    ASSERT_TRUE(image.canRead());
    EXPECT_EQ(image.size(), QSize(2480, 3508));
}

TEST(WidgetsTests, MissingGlyphsAreListedAndPreventExport)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Synthetic alphabet"), profile}}};
    auto* text_editor = window.findChild<QPlainTextEdit*>(QStringLiteral("sourceText"));
    auto* generate = window.findChild<QPushButton*>(QStringLiteral("generateButton"));
    auto* diagnostics = window.findChild<QListWidget*>(QStringLiteral("diagnosticsList"));
    auto* export_svg = window.findChild<QPushButton*>(QStringLiteral("exportSvgButton"));
    ASSERT_NE(text_editor, nullptr);
    ASSERT_NE(generate, nullptr);
    ASSERT_NE(diagnostics, nullptr);
    ASSERT_NE(export_svg, nullptr);
    text_editor->setPlainText(QString::fromUtf8("hello 😀"));
    generate->click();

    QTRY_VERIFY_WITH_TIMEOUT(diagnostics->count() > 0, 5000);

    EXPECT_FALSE(export_svg->isEnabled());
    EXPECT_TRUE(diagnostics->item(0)->text().contains(QStringLiteral("U+1F600")));
    const auto* state = window.findChild<QLabel*>(QStringLiteral("jobState"));
    ASSERT_NE(state, nullptr);
    EXPECT_TRUE(state->text().contains(QStringLiteral("blocked"), Qt::CaseInsensitive) ||
                state->text().contains(QString::fromUtf8("заблокирован"), Qt::CaseInsensitive));
}

TEST(WidgetsTests, SlowGenerationLeavesEventLoopResponsiveAndDiscardsStaleWork)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    ui::GenerationCoordinator coordinator;
    QSignalSpy completed{&coordinator, &ui::GenerationCoordinator::generation_completed};
    QSignalSpy stale{&coordinator, &ui::GenerationCoordinator::stale_result_discarded};
    ASSERT_TRUE(completed.isValid());
    ASSERT_TRUE(stale.isValid());
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    timeout.setInterval(15'000);
    QObject::connect(&coordinator, &ui::GenerationCoordinator::generation_completed,
                     &loop, &QEventLoop::quit);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);

    engine::GenerationSettings slow_settings;
    slow_settings.page_width_mm = 10'000.0;
    slow_settings.page_height_mm = 10'000.0;
    slow_settings.margin_left_mm = 0.0;
    slow_settings.margin_right_mm = 0.0;
    slow_settings.margin_top_mm = 0.0;
    slow_settings.margin_bottom_mm = 0.0;
    slow_settings.em_size_mm = 1.0;
    slow_settings.line_height_mm = 1.0;
    const std::string large_text(2'000'000U, 'a');
    coordinator.request(profile, large_text, slow_settings);

    bool timer_ran_while_busy = false;
    QTimer::singleShot(0, &coordinator, [&] {
        timer_ran_while_busy = coordinator.is_busy();
        coordinator.request(profile, "hello", engine::GenerationSettings{});
    });

    timeout.start();
    loop.exec();

    ASSERT_TRUE(timer_ran_while_busy);
    ASSERT_EQ(completed.count(), 1);
    ASSERT_GE(stale.count(), 1);
    ASSERT_FALSE(coordinator.is_busy());
    ASSERT_TRUE(coordinator.current_result().has_value());
    ASSERT_TRUE(coordinator.current_result()->scene);
    EXPECT_EQ(coordinator.current_result()->scene->source_text, "hello");
}

TEST(WidgetsTests, CancellingBackgroundExportLeavesPreviousDestinationUntouched)
{
    auto profile = load_sample_profile();
    ASSERT_TRUE(profile);
    auto generated = engine::generate("a", *profile);
    ASSERT_TRUE(generated) << (generated ? "" : generated.error().message);
    auto mutable_scene = std::make_shared<engine::Scene>(*generated->scene);
    geometry::Path long_path;
    long_path.commands.emplace_back(geometry::MoveTo{{0.0, 0.0}});
    for (std::size_t index = 0U; index < 200'000U; ++index) {
        long_path.commands.emplace_back(geometry::LineTo{
            {static_cast<double>(index % 100U), static_cast<double>(index % 200U)}});
    }
    geometry::Paint paint;
    paint.stroke = geometry::StrokeStyle{geometry::Color{20, 30, 40, 255}, 0.5};
    mutable_scene->pages.front().items.front().paths_mm.push_back(
        geometry::StyledPath{std::move(long_path), std::move(paint)});
    generated->scene = std::shared_ptr<const engine::Scene>{std::move(mutable_scene)};

    QTemporaryDir directory;
    ASSERT_TRUE(directory.isValid());
    const QString destination = directory.filePath("previous.svg");
    {
        std::ofstream stream{std::filesystem::path{destination.toStdString()}, std::ios::binary};
        stream << "previous-output";
    }

    ui::ExportCoordinator coordinator;
    QSignalSpy cancelled{&coordinator, &ui::ExportCoordinator::export_cancelled};
    ASSERT_TRUE(cancelled.isValid());
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    timeout.setInterval(10'000);
    QObject::connect(&coordinator, &ui::ExportCoordinator::export_cancelled,
                     &loop, &QEventLoop::quit);
    QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
    ui::ExportRequest request;
    request.generated = *generated;
    request.format = ui::ExportFormat::svg;
    request.destination = destination;
    ASSERT_TRUE(coordinator.start(std::move(request)));
    coordinator.cancel();
    timeout.start();
    loop.exec();

    ASSERT_EQ(cancelled.count(), 1);
    EXPECT_FALSE(coordinator.is_busy());
    std::ifstream stream{std::filesystem::path{destination.toStdString()}, std::ios::binary};
    const std::string contents{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
    EXPECT_EQ(contents, "previous-output");
}

TEST(WidgetsTests, GlyphCanvasShowsTheActiveVariantBaselineAndInkBounds)
{
    ui::GlyphCanvas canvas;
    canvas.resize(520, 420);
    profile::GlyphVariant variant;
    variant.id = "canvas-guides";
    variant.kind = profile::GlyphKind::stroke;
    variant.advance = 700.0;
    variant.baseline = 620.0;
    geometry::StyledPath path;
    path.path.commands = {geometry::MoveTo{{200.0, 300.0}},
                          geometry::LineTo{{800.0, 300.0}}};
    path.paint.stroke = geometry::StrokeStyle{geometry::Color{20U, 20U, 20U, 255U},
        20.0, geometry::StrokeLineCap::butt, geometry::StrokeLineJoin::bevel, 4.0};
    variant.paths.push_back(path);
    const profile::ProfileMetrics metrics{1000U, 800.0, 500.0, 700.0, 200.0};
    canvas.set_glyph(metrics, QStringLiteral("a"), variant);
    canvas.set_tool(ui::GlyphCanvasTool::pen);
    canvas.fit_to_contents();
    canvas.show();
    QCoreApplication::processEvents();

    const auto transform = canvas.transform();
    QImage image{canvas.size(), QImage::Format_ARGB32};
    image.fill(Qt::transparent);
    canvas.render(&image);
    const auto has_color_near = [&image, &transform](const geometry::Point model_point,
                                         const auto& predicate,
                                         const int radius = 3) {
        const auto center = transform.model_to_widget(model_point);
        const int center_x = static_cast<int>(std::lround(center.x));
        const int center_y = static_cast<int>(std::lround(center.y));
        for (int y = center_y - radius; y <= center_y + radius; ++y) {
            for (int x = center_x - radius; x <= center_x + radius; ++x) {
                if (image.rect().contains(x, y) && predicate(image.pixelColor(x, y))) return true;
            }
        }
        return false;
    };

    EXPECT_TRUE(has_color_near(geometry::Point{100.0, variant.baseline}, [](const QColor color) {
        return color.red() > 150 && color.green() < 130 && color.blue() < 130;
    })) << "the active variant baseline guide should be visible at its own metric";
    EXPECT_TRUE(has_color_near(geometry::Point{500.0, 290.0}, [](const QColor color) {
        return color.red() < 100 && color.green() > 120 && color.blue() > 120;
    })) << "the styled ink bounds should be visible outside the stroke itself";
}

TEST(WidgetsTests, ApplyingPaintStylePreservesUneditedMetricPrecision)
{
    const auto loaded = load_sample_profile();
    ASSERT_TRUE(loaded);
    auto editable_profile = std::make_shared<profile::ProfileSnapshot>(*loaded);
    const auto glyph = std::ranges::find(editable_profile->glyphs, std::string{"a"},
                                         &profile::Glyph::key);
    ASSERT_NE(glyph, editable_profile->glyphs.end());
    auto variant = std::ranges::find(glyph->variants, std::string{"001"},
                                     &profile::GlyphVariant::id);
    ASSERT_NE(variant, glyph->variants.end());
    variant->advance = 512.123456789;
    variant->baseline = 799.876543219;
    variant->weight = 1.234567891;
    variant->kind = profile::GlyphKind::stroke;
    for (auto& styled_path : variant->paths) {
        styled_path.paint.fill.reset();
        styled_path.paint.stroke = geometry::StrokeStyle{geometry::Color{32U, 32U, 32U, 255U},
            24.0, geometry::StrokeLineCap::round, geometry::StrokeLineJoin::round, 4.0};
    }
    const auto expected_advance = variant->advance;
    const auto expected_baseline = variant->baseline;
    const auto expected_weight = variant->weight;

    ui::MainWindow window{{ui::ProfileChoice{QStringLiteral("Precision sample"), editable_profile}}};
    auto* canvas = window.findChild<ui::GlyphCanvas*>(QStringLiteral("glyphCanvas"));
    auto* glyph_list = window.findChild<QListWidget*>(QStringLiteral("glyphList"));
    auto* variant_list = window.findChild<QListWidget*>(QStringLiteral("variantList"));
    auto* stroke_width = window.findChild<QDoubleSpinBox*>(QStringLiteral("glyphStrokeWidthSpin"));
    auto* apply = window.findChild<QPushButton*>(QStringLiteral("applyGlyphPropertiesButton"));
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(glyph_list, nullptr);
    ASSERT_NE(variant_list, nullptr);
    ASSERT_NE(stroke_width, nullptr);
    ASSERT_NE(apply, nullptr);
    open_glyph_editor(window);
    const auto glyph_rows = glyph_list->findItems(QStringLiteral("a  "), Qt::MatchStartsWith);
    ASSERT_FALSE(glyph_rows.empty());
    glyph_list->setCurrentItem(glyph_rows.front());
    int variant_row = -1;
    for (int row = 0; row < variant_list->count(); ++row) {
        if (variant_list->item(row)->data(Qt::UserRole).toString() == QStringLiteral("001")) {
            variant_row = row;
            break;
        }
    }
    ASSERT_GE(variant_row, 0);
    variant_list->setCurrentRow(variant_row);
    ASSERT_TRUE(canvas->active_variant());
    EXPECT_DOUBLE_EQ(canvas->active_variant()->advance, expected_advance);
    EXPECT_DOUBLE_EQ(canvas->active_variant()->baseline, expected_baseline);
    EXPECT_DOUBLE_EQ(canvas->active_variant()->weight, expected_weight);

    stroke_width->setValue(stroke_width->value() + 1.0);
    apply->click();

    ASSERT_TRUE(canvas->active_variant());
    EXPECT_DOUBLE_EQ(canvas->active_variant()->advance, expected_advance);
    EXPECT_DOUBLE_EQ(canvas->active_variant()->baseline, expected_baseline);
    EXPECT_DOUBLE_EQ(canvas->active_variant()->weight, expected_weight);
}

} // namespace

int main(int argc, char** argv)
{
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    hw::test::AppDataDirectoryCleanup app_data_cleanup;
    hw::test::enable_isolated_qt_test_paths();
    const bool listing_tests = std::any_of(argv + 1, argv + argc, [](const char* argument) {
        return std::string_view{argument} == "--gtest_list_tests";
    });
    ::testing::InitGoogleTest(&argc, argv);
    if (listing_tests) {
        return RUN_ALL_TESTS();
    }
    QApplication app{argc, argv};
    hw::test::isolate_qt_test_application();
    app_data_cleanup.set_directory(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    ::testing::UnitTest::GetInstance()->listeners().Append(new hw::test::RecoveryFileCleanup);
    return RUN_ALL_TESTS();
}
