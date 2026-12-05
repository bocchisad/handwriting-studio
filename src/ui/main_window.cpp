#include "hw/ui/main_window.hpp"

#include "hw/application/scene_edit_session.hpp"
#include "hw/application/project_store.hpp"
#include "hw/render/renderer.hpp"
#include "hw/ui/export_coordinator.hpp"
#include "hw/ui/generation_coordinator.hpp"
#include "hw/ui/glyph_editor.hpp"
#include "hw/ui/localization.hpp"
#include "hw/ui/scene_view.hpp"
#ifdef HW_ENABLE_SCAN_IMPORT
#include "hw/ui/scan_import_coordinator.hpp"
#include "hw/ui/scan_import_dialog.hpp"
#endif

#include <QAction>
#include <QActionGroup>
#include <QColorDialog>
#include <QComboBox>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFileDialog>
#ifdef HW_ENABLE_SCAN_IMPORT
#include <QFile>
#include <QProgressDialog>
#endif
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QCoreApplication>
#include <QFrame>
#include <QListWidget>
#include <QMainWindow>
#include <QMenuBar>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QSizePolicy>
#include <QSignalBlocker>
#include <QUuid>
#include <QTimer>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <QVBoxLayout>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <utility>

namespace hw::ui {
namespace {

[[nodiscard]] QString ui_text(const QObject& context, const char* english, const char* russian)
{
    return localize_ui_text(context, english, russian);
}

[[nodiscard]] QString suffix_path(const QString& path, const QString& extension)
{
    if (path.endsWith(extension, Qt::CaseInsensitive)) {
        return path;
    }
    return path + extension;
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

[[nodiscard]] QString qstring_path(const std::filesystem::path& path)
{
    const auto utf8 = path.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(utf8.data()),
                             static_cast<qsizetype>(utf8.size()));
}

[[nodiscard]] std::filesystem::path normalized_absolute_path(const std::filesystem::path& path)
{
    std::error_code ignored;
    const auto absolute = std::filesystem::absolute(path, ignored);
    return (ignored ? path : absolute).lexically_normal();
}

[[nodiscard]] std::optional<std::uint64_t> parse_seed(const QString& text)
{
    const auto bytes = text.toUtf8();
    if (bytes.isEmpty()) {
        return std::nullopt;
    }
    std::uint64_t seed{};
    const auto parsed = std::from_chars(bytes.constData(), bytes.constData() + bytes.size(), seed);
    if (parsed.ec != std::errc{} || parsed.ptr != bytes.constData() + bytes.size()) {
        return std::nullopt;
    }
    return seed;
}

} // namespace

class MainWindow::Private final {
public:
    Private(MainWindow& main_window, std::vector<ProfileChoice> profile_choices,
            MainWindowOptions window_options)
        : owner{main_window}, profiles{std::move(profile_choices)}, options{std::move(window_options)}
    {
        if (options.app_data_directory.empty()) {
            options.app_data_directory = filesystem_path(
                QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
        }
        build_ui();
        document_settings.seed = 42U;
        document_settings.min_scale = 0.96;
        document_settings.max_scale = 1.04;
        remember_displayed_settings();
        refresh_profile();
        update_export_actions();
        update_project_actions();
        if (options.autosave_interval_ms > 0) {
            autosave_timer.setInterval(options.autosave_interval_ms);
            QObject::connect(&autosave_timer, &QTimer::timeout, &owner,
                             [this] { autosave_recovery(); });
            autosave_timer.start();
        }
        if (options.prompt_for_recovery) {
            QTimer::singleShot(0, &owner, [this] { offer_recovery(); });
        }
    }

    void build_ui()
    {
        owner.setWindowTitle(ui_text(owner, "Handwriting Studio", "Студия рукописного текста"));
        owner.resize(1280, 820);

        auto* page_toolbar = new QToolBar{&owner};
        page_toolbar->setObjectName(QStringLiteral("documentToolbar"));
        page_toolbar->setMovable(false);
        owner.addToolBar(page_toolbar);

        generate_button = new QPushButton{ui_text(owner, "Generate", "Создать предпросмотр"), &owner};
        generate_button->setObjectName(QStringLiteral("generateButton"));
        generate_button->setAccessibleName(ui_text(owner, "Generate document", "Создать документ"));
        new_variation_button = new QPushButton{ui_text(owner, "New variation", "Новый вариант"), &owner};
        new_variation_button->setObjectName(QStringLiteral("variationButton"));
        new_variation_button->setAccessibleName(ui_text(owner, "Generate new variation", "Создать новый вариант"));
        cancel_button = new QPushButton{ui_text(owner, "Cancel", "Отменить"), &owner};
        cancel_button->setObjectName(QStringLiteral("cancelGenerationButton"));
        cancel_button->setAccessibleName(ui_text(owner, "Cancel current task", "Отменить текущую задачу"));
        cancel_button->setEnabled(false);
        adjust_placement_button = new QPushButton{ui_text(owner, "Adjust placements", "Править размещение"), &owner};
        adjust_placement_button->setObjectName(QStringLiteral("adjustPlacementButton"));
        adjust_placement_button->setAccessibleName(ui_text(owner, "Adjust page placements", "Править размещение на странице"));
        adjust_placement_button->setCheckable(true);
        adjust_placement_button->setEnabled(false);
        page_toolbar->addWidget(generate_button);
        page_toolbar->addWidget(new_variation_button);
        page_toolbar->addWidget(cancel_button);
        page_toolbar->addWidget(adjust_placement_button);
        placement_selection_label = new QLabel{ui_text(owner, "No placement selected", "Размещение не выбрано"), &owner};
        placement_selection_label->setObjectName(QStringLiteral("placementSelectionLabel"));
        page_toolbar->addWidget(placement_selection_label);
        page_toolbar->addSeparator();
        auto* previous_page_action = page_toolbar->addAction(ui_text(owner, "Previous page", "Предыдущая страница"));
        previous_page_action->setObjectName(QStringLiteral("previousPageAction"));
        auto* next_page_action = page_toolbar->addAction(ui_text(owner, "Next page", "Следующая страница"));
        next_page_action->setObjectName(QStringLiteral("nextPageAction"));
        auto* fit_action = page_toolbar->addAction(ui_text(owner, "Fit page", "По размеру страницы"));
        fit_action->setObjectName(QStringLiteral("fitPageAction"));
        auto* page_number_label = new QLabel{ui_text(owner, "Page", "Страница"), &owner};
        page_number_label->setObjectName(QStringLiteral("pageNumberLabel"));
        page_toolbar->addWidget(page_number_label);
        page_number = new QSpinBox{&owner};
        page_number->setObjectName(QStringLiteral("pageNumber"));
        page_number->setAccessibleName(ui_text(owner, "Page number", "Номер страницы"));
        page_number_label->setBuddy(page_number);
        page_number->setRange(1, 1);
        page_number->setEnabled(false);
        page_toolbar->addWidget(page_number);
        page_count_label = new QLabel{QStringLiteral("/ 0"), &owner};
        page_count_label->setObjectName(QStringLiteral("pageCount"));
        page_toolbar->addWidget(page_count_label);
        zoom_out_button = new QPushButton{QStringLiteral("−"), &owner};
        zoom_out_button->setAccessibleName(ui_text(owner, "Zoom out", "Уменьшить масштаб"));
        zoom_in_button = new QPushButton{QStringLiteral("+"), &owner};
        zoom_in_button->setAccessibleName(ui_text(owner, "Zoom in", "Увеличить масштаб"));
        page_toolbar->addWidget(zoom_out_button);
        page_toolbar->addWidget(zoom_in_button);

        auto* central_tabs = new QTabWidget{&owner};
        central_tabs->setObjectName(QStringLiteral("workspaceTabs"));
        auto* document_page = new QWidget{central_tabs};
        document_page->setObjectName(QStringLiteral("documentWorkspace"));
        auto* document_page_layout = new QVBoxLayout{document_page};
        document_page_layout->setContentsMargins(0, 0, 0, 0);
        view = new SceneView{document_page};
        view->setAccessibleDescription(ui_text(owner,
            "Scroll to move the page; hold Control and use the wheel to zoom.",
            "Прокручивайте для перемещения по странице; удерживайте Control и вращайте колесо для масштаба."));
        document_page_layout->addWidget(view);
        central_tabs->addTab(document_page, ui_text(owner, "Document", "Документ"));
        glyph_editor = new GlyphEditorWidget{profiles, central_tabs};
        glyph_editor->setObjectName(QStringLiteral("glyphEditorWorkspace"));
        central_tabs->addTab(glyph_editor, ui_text(owner, "Glyph Editor", "Редактор символов"));
        owner.setCentralWidget(central_tabs);

        auto* left_dock = new QDockWidget{ui_text(owner, "Document", "Документ"), &owner};
        left_dock->setObjectName(QStringLiteral("documentDock"));
        auto* document_panel = new QWidget{left_dock};
        auto* document_layout = new QVBoxLayout{document_panel};
        auto* profile_label = new QLabel{ui_text(owner, "Profile", "Профиль"), document_panel};
        profile_selector = new QComboBox{document_panel};
        profile_selector->setObjectName(QStringLiteral("profileSelector"));
        profile_selector->setAccessibleName(profile_label->text());
        for (const auto& profile : profiles) {
            profile_selector->addItem(profile.display_name);
        }
        document_layout->addWidget(profile_label);
        document_layout->addWidget(profile_selector);
        document_layout->addWidget(new QLabel{ui_text(owner, "Text", "Текст"), document_panel});
        input = new QPlainTextEdit{document_panel};
        input->setObjectName(QStringLiteral("sourceText"));
        input->setAccessibleName(ui_text(owner, "Source text", "Исходный текст"));
        input->setPlaceholderText(ui_text(owner, "Type text to generate…", "Введите текст для генерации…"));
        input->setPlainText(QStringLiteral("hello, world!"));
        input->setTabChangesFocus(false);
        document_layout->addWidget(input, 1);
        disclosure = new QLabel{document_panel};
        disclosure->setObjectName(QStringLiteral("disclosureLabel"));
        disclosure->setWordWrap(true);
        disclosure->setAccessibleName(ui_text(owner, "Artwork disclosure", "Маркировка изображения"));
        document_layout->addWidget(disclosure);
        left_dock->setWidget(document_panel);
        owner.addDockWidget(Qt::LeftDockWidgetArea, left_dock);

        auto* right_dock = new QDockWidget{ui_text(owner, "Settings and diagnostics", "Настройки и диагностика"), &owner};
        right_dock->setObjectName(QStringLiteral("settingsDock"));
        auto* settings_panel = new QWidget{right_dock};
        settings_panel->setObjectName(QStringLiteral("settingsPanel"));
        auto* settings_layout = new QVBoxLayout{settings_panel};
        auto* page_group = new QGroupBox{ui_text(owner, "Page", "Страница"), settings_panel};
        auto* page_layout = new QFormLayout{page_group};
        page_size = new QComboBox{page_group};
        page_size->setObjectName(QStringLiteral("pageSize"));
        page_size->setAccessibleName(ui_text(owner, "Page size preset", "Формат страницы"));
        page_size->addItem(QStringLiteral("A4"), QSizeF{210.0, 297.0});
        page_size->addItem(QStringLiteral("A5"), QSizeF{148.0, 210.0});
        page_size->addItem(QStringLiteral("Letter"), QSizeF{215.9, 279.4});
        page_size->addItem(ui_text(owner, "Custom", "Произвольный"), QStringLiteral("custom"));
        page_width = new QDoubleSpinBox{page_group};
        page_width->setObjectName(QStringLiteral("pageWidthMm"));
        page_width->setAccessibleName(ui_text(owner, "Page width in millimeters", "Ширина страницы в миллиметрах"));
        page_width->setRange(20.0, 5000.0);
        page_width->setDecimals(2);
        page_width->setValue(210.0);
        page_width->setSuffix(QStringLiteral(" mm"));
        page_height = new QDoubleSpinBox{page_group};
        page_height->setObjectName(QStringLiteral("pageHeightMm"));
        page_height->setAccessibleName(ui_text(owner, "Page height in millimeters", "Высота страницы в миллиметрах"));
        page_height->setRange(20.0, 5000.0);
        page_height->setDecimals(2);
        page_height->setValue(297.0);
        page_height->setSuffix(QStringLiteral(" mm"));
        margin = new QDoubleSpinBox{page_group};
        margin->setObjectName(QStringLiteral("pageMargin"));
        margin->setAccessibleName(ui_text(owner, "Page margins in millimeters", "Поля страницы в миллиметрах"));
        margin->setRange(0.0, 10'000.0);
        margin->setDecimals(2);
        margin->setValue(15.0);
        margin->setSuffix(QStringLiteral(" mm"));
        line_height = new QDoubleSpinBox{page_group};
        line_height->setObjectName(QStringLiteral("lineHeight"));
        line_height->setAccessibleName(ui_text(owner, "Line height in millimeters", "Межстрочный интервал в миллиметрах"));
        line_height->setRange(0.1, 1000.0);
        line_height->setDecimals(2);
        line_height->setValue(15.0);
        line_height->setSuffix(QStringLiteral(" mm"));
        page_layout->addRow(ui_text(owner, "Size", "Формат"), page_size);
        page_layout->addRow(ui_text(owner, "Width", "Ширина"), page_width);
        page_layout->addRow(ui_text(owner, "Height", "Высота"), page_height);
        page_layout->addRow(ui_text(owner, "Margins", "Поля"), margin);
        page_layout->addRow(ui_text(owner, "Spacing", "Интервал"), line_height);
        page_background_style = new QComboBox{page_group};
        page_background_style->setObjectName(QStringLiteral("pageBackgroundStyle"));
        page_background_style->setAccessibleName(ui_text(owner, "Page background style", "Фон страницы"));
        page_background_style->addItem(ui_text(owner, "Blank", "Чистый лист"),
            static_cast<int>(application::PageBackgroundStyle::blank));
        page_background_style->addItem(ui_text(owner, "Ruled", "В линейку"),
            static_cast<int>(application::PageBackgroundStyle::ruled));
        page_background_style->addItem(ui_text(owner, "Grid", "В клетку"),
            static_cast<int>(application::PageBackgroundStyle::grid));
        page_background_color_button = new QPushButton{
            ui_text(owner, "Color…", "Цвет…"), page_group};
        page_background_color_button->setObjectName(QStringLiteral("pageBackgroundColorButton"));
        page_background_color_button->setAccessibleName(
            ui_text(owner, "Choose page color", "Выбрать цвет страницы"));
        set_page_background_color_button_style();
        page_layout->addRow(ui_text(owner, "Background", "Фон"), page_background_style);
        page_layout->addRow(ui_text(owner, "Page color", "Цвет листа"), page_background_color_button);
        settings_layout->addWidget(page_group);

        auto* style_group = new QGroupBox{ui_text(owner, "Style", "Стиль"), settings_panel};
        auto* style_layout = new QFormLayout{style_group};
        seed = new QLineEdit{QStringLiteral("42"), style_group};
        seed->setObjectName(QStringLiteral("generationSeed"));
        seed->setAccessibleName(ui_text(owner, "Generation seed", "Начальное число генерации"));
        seed->setValidator(new QRegularExpressionValidator{QRegularExpression{QStringLiteral("[0-9]{1,20}")}, seed});
        variation = new QDoubleSpinBox{style_group};
        variation->setObjectName(QStringLiteral("variationPercent"));
        variation->setAccessibleName(ui_text(owner, "Scale variation percent", "Вариативность размера в процентах"));
        variation->setRange(0.0, 100.0);
        variation->setDecimals(1);
        variation->setValue(4.0);
        variation->setSuffix(QStringLiteral(" %"));
        cursive_preset_selector = new QComboBox{style_group};
        cursive_preset_selector->setObjectName(QStringLiteral("cursivePresetSelector"));
        cursive_preset_selector->setAccessibleName(ui_text(owner, "Cursive preset", "Вариант письма"));
        ink_button = new QPushButton{ui_text(owner, "Choose ink color…", "Выбрать цвет…"), style_group};
        ink_button->setObjectName(QStringLiteral("inkColorButton"));
        ink_button->setAccessibleName(ui_text(owner, "Choose ink color", "Выбрать цвет чернил"));
        set_ink_button_style();
        style_layout->addRow(ui_text(owner, "Seed", "Начальное число"), seed);
        style_layout->addRow(ui_text(owner, "Scale", "Размер"), variation);
        style_layout->addRow(ui_text(owner, "Writing", "Письмо"), cursive_preset_selector);
        style_layout->addRow(ui_text(owner, "Ink", "Цвет"), ink_button);
        settings_layout->addWidget(style_group);

        auto* export_group = new QGroupBox{ui_text(owner, "Export", "Экспорт"), settings_panel};
        auto* export_layout = new QVBoxLayout{export_group};
        export_pdf_button = new QPushButton{ui_text(owner, "PDF…", "PDF…"), export_group};
        export_pdf_button->setObjectName(QStringLiteral("exportPdfButton"));
        export_pdf_button->setAccessibleName(ui_text(owner, "Export all pages to PDF", "Экспортировать все страницы в PDF"));
        export_svg_button = new QPushButton{ui_text(owner, "SVG page…", "Страница SVG…"), export_group};
        export_svg_button->setObjectName(QStringLiteral("exportSvgButton"));
        export_svg_button->setAccessibleName(ui_text(owner, "Export current page to SVG", "Экспортировать текущую страницу в SVG"));
        export_png_button = new QPushButton{ui_text(owner, "PNG page…", "Страница PNG…"), export_group};
        export_png_button->setObjectName(QStringLiteral("exportPngButton"));
        export_png_button->setAccessibleName(ui_text(owner, "Export current page to PNG", "Экспортировать текущую страницу в PNG"));
        export_layout->addWidget(export_pdf_button);
        export_layout->addWidget(export_svg_button);
        export_layout->addWidget(export_png_button);
        settings_layout->addWidget(export_group);

        auto* diagnostics_label = new QLabel{ui_text(owner, "Diagnostics", "Диагностика"), settings_panel};
        diagnostics = new QListWidget{settings_panel};
        diagnostics->setObjectName(QStringLiteral("diagnosticsList"));
        diagnostics->setAccessibleName(diagnostics_label->text());
        diagnostics->setMinimumHeight(140);
        settings_layout->addWidget(diagnostics_label);
        settings_layout->addWidget(diagnostics, 1);
        auto* settings_scroll = new QScrollArea{right_dock};
        settings_scroll->setObjectName(QStringLiteral("settingsScrollArea"));
        settings_scroll->setSizeAdjustPolicy(QAbstractScrollArea::AdjustIgnored);
        settings_scroll->setMinimumSize(0, 0);
        settings_scroll->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored);
        settings_scroll->setWidgetResizable(true);
        settings_scroll->setFrameShape(QFrame::NoFrame);
        settings_panel->setMinimumSize(0, 0);
        settings_scroll->setWidget(settings_panel);
        right_dock->setMinimumSize(0, 0);
        right_dock->setWidget(settings_scroll);
        owner.addDockWidget(Qt::RightDockWidgetArea, right_dock);
        owner.resizeDocks({right_dock}, {300}, Qt::Horizontal);

        auto* file_menu = owner.menuBar()->addMenu(ui_text(owner, "File", "Файл"));
        open_project_action = file_menu->addAction(ui_text(owner, "Open Project…", "Открыть проект…"));
        open_project_action->setObjectName(QStringLiteral("openProjectAction"));
        save_project_action = file_menu->addAction(ui_text(owner, "Save Project", "Сохранить проект"));
        save_project_action->setObjectName(QStringLiteral("saveProjectAction"));
        save_project_as_action = file_menu->addAction(ui_text(owner, "Save Project As…", "Сохранить проект как…"));
        save_project_as_action->setObjectName(QStringLiteral("saveProjectAsAction"));
        recent_project_menu = file_menu->addMenu(ui_text(owner, "Recent Projects", "Недавние проекты"));
        recent_project_menu->setObjectName(QStringLiteral("recentProjectsMenu"));
        file_menu->addSeparator();
        auto* pdf_action = file_menu->addAction(ui_text(owner, "Export PDF…", "Экспорт PDF…"));
        pdf_action->setObjectName(QStringLiteral("exportPdfAction"));
        auto* svg_action = file_menu->addAction(ui_text(owner, "Export SVG page…", "Экспорт страницы SVG…"));
        svg_action->setObjectName(QStringLiteral("exportSvgAction"));
        auto* png_action = file_menu->addAction(ui_text(owner, "Export PNG page…", "Экспорт страницы PNG…"));
        png_action->setObjectName(QStringLiteral("exportPngAction"));
        file_menu->addSeparator();
        auto* quit_action = file_menu->addAction(ui_text(owner, "Quit", "Выход"));
        open_project_action->setShortcut(QKeySequence::Open);
        save_project_action->setShortcut(QKeySequence::Save);
        save_project_as_action->setShortcut(QKeySequence::SaveAs);
        quit_action->setShortcut(QKeySequence::Quit);
        pdf_action->setShortcut(QKeySequence::Print);
        open_project_action->setStatusTip(ui_text(owner, "Open project", "Открыть проект"));
        save_project_action->setStatusTip(ui_text(owner, "Save project", "Сохранить проект"));
        save_project_as_action->setStatusTip(ui_text(owner, "Save project as", "Сохранить проект как"));
        pdf_action->setStatusTip(ui_text(owner, "Export all pages to PDF", "Экспортировать все страницы в PDF"));
        svg_action->setStatusTip(ui_text(owner, "Export current page to SVG", "Экспортировать текущую страницу в SVG"));
        png_action->setStatusTip(ui_text(owner, "Export current page to PNG", "Экспортировать текущую страницу в PNG"));
        auto* edit_menu = owner.menuBar()->addMenu(ui_text(owner, "Edit", "Правка"));
        auto* undo_action = edit_menu->addAction(ui_text(owner, "Undo", "Отменить"));
        auto* redo_action = edit_menu->addAction(ui_text(owner, "Redo", "Повторить"));
        undo_action->setShortcut(QKeySequence::Undo);
        redo_action->setShortcut(QKeySequence::Redo);
        undo_action->setShortcutContext(Qt::WidgetShortcut);
        redo_action->setShortcutContext(Qt::WidgetShortcut);
        input->addAction(undo_action);
        input->addAction(redo_action);
        edit_menu->addSeparator();
        placement_undo_action = edit_menu->addAction(ui_text(owner, "Undo placement move", "Отменить перемещение"));
        placement_undo_action->setObjectName(QStringLiteral("placementUndoAction"));
        placement_undo_action->setEnabled(false);
        placement_redo_action = edit_menu->addAction(ui_text(owner, "Redo placement move", "Повторить перемещение"));
        placement_redo_action->setObjectName(QStringLiteral("placementRedoAction"));
        placement_redo_action->setEnabled(false);
        auto* view_menu = owner.menuBar()->addMenu(ui_text(owner, "View", "Вид"));
        view_menu->addAction(left_dock->toggleViewAction());
        view_menu->addAction(right_dock->toggleViewAction());
        auto* settings_menu = owner.menuBar()->addMenu(ui_text(owner, "Settings", "Настройки"));
        settings_menu->setObjectName(QStringLiteral("settingsMenu"));
        auto* language_menu = settings_menu->addMenu(ui_text(owner, "Interface language", "Язык интерфейса"));
        language_menu->setObjectName(QStringLiteral("languageMenu"));
        auto* language_group = new QActionGroup{&owner};
        language_group->setExclusive(true);
        auto* english_language_action = language_menu->addAction(QStringLiteral("English"));
        english_language_action->setObjectName(QStringLiteral("uiLanguageEnglishAction"));
        english_language_action->setCheckable(true);
        language_group->addAction(english_language_action);
        auto* russian_language_action = language_menu->addAction(QString::fromUtf8("Русский"));
        russian_language_action->setObjectName(QStringLiteral("uiLanguageRussianAction"));
        russian_language_action->setCheckable(true);
        language_group->addAction(russian_language_action);
        english_language_action->setChecked(current_ui_language() == UiLanguage::english);
        russian_language_action->setChecked(current_ui_language() == UiLanguage::russian);
        const auto persist_language = [this](const UiLanguage language) {
            if (!save_ui_language_preference(language)) {
                QMessageBox::warning(&owner,
                    ui_text(owner, "Language preference could not be saved", "Не удалось сохранить язык"),
                    ui_text(owner, "Check that application settings are writable.",
                            "Проверьте, что настройки приложения доступны для записи."));
                return;
            }
            QMessageBox notice{&owner};
            notice.setObjectName(QStringLiteral("languageRestartNotice"));
            notice.setWindowTitle(ui_text(owner, "Language preference saved", "Язык интерфейса сохранён"));
            notice.setText(ui_text(owner,
                "Restart Handwriting Studio to apply the selected interface language.",
                "Перезапустите Студию, чтобы применить выбранный язык интерфейса."));
            notice.setStandardButtons(QMessageBox::Ok);
            notice.exec();
        };
        QObject::connect(english_language_action, &QAction::triggered, &owner,
                         [persist_language] { persist_language(UiLanguage::english); });
        QObject::connect(russian_language_action, &QAction::triggered, &owner,
                         [persist_language] { persist_language(UiLanguage::russian); });
        auto* profile_menu = owner.menuBar()->addMenu(ui_text(owner, "Profile", "Профиль"));
        auto* generate_action = profile_menu->addAction(ui_text(owner, "Generate", "Создать предпросмотр"));
        generate_action->setObjectName(QStringLiteral("generateAction"));
        generate_action->setShortcut(QKeySequence{Qt::CTRL | Qt::Key_Return});
        auto* tools_menu = owner.menuBar()->addMenu(ui_text(owner, "Tools", "Инструменты"));
        tools_menu->setObjectName(QStringLiteral("toolsMenu"));
#ifdef HW_ENABLE_SCAN_IMPORT
        auto* create_template_action = tools_menu->addAction(
            ui_text(owner, "Create scan template…", "Создать шаблон для сканирования…"));
        create_template_action->setObjectName(QStringLiteral("createTemplateAction"));
        import_scan_action = tools_menu->addAction(
            ui_text(owner, "Import scanned template…", "Импортировать отсканированный шаблон…"));
        import_scan_action->setObjectName(QStringLiteral("importScanAction"));
        QObject::connect(create_template_action, &QAction::triggered, &owner,
                         [this] { create_scan_template(); });
        QObject::connect(import_scan_action, &QAction::triggered, &owner,
                         [this] { import_scanned_template(); });
#endif
        auto* variation_action = tools_menu->addAction(ui_text(owner, "New variation", "Новый вариант"));
        variation_action->setObjectName(QStringLiteral("newVariationAction"));
        variation_action->setShortcut(QKeySequence{Qt::CTRL | Qt::SHIFT | Qt::Key_N});
        auto* help_menu = owner.menuBar()->addMenu(ui_text(owner, "Help", "Справка"));
        auto* about_action = help_menu->addAction(ui_text(owner, "About Handwriting Studio", "О Студии рукописного текста"));
        about_action->setObjectName(QStringLiteral("aboutHandwritingStudioAction"));

        QObject::connect(pdf_action, &QAction::triggered, &owner, [this] { export_pdf(); });
        QObject::connect(open_project_action, &QAction::triggered, &owner, [this] { open_project_dialog(); });
        QObject::connect(save_project_action, &QAction::triggered, &owner, [this] { save_project_action_triggered(); });
        QObject::connect(save_project_as_action, &QAction::triggered, &owner, [this] { save_project_as_dialog(); });
        QObject::connect(svg_action, &QAction::triggered, &owner, [this] { export_svg(); });
        QObject::connect(png_action, &QAction::triggered, &owner, [this] { export_png(); });
        QObject::connect(quit_action, &QAction::triggered, &owner, &QWidget::close);
        QObject::connect(undo_action, &QAction::triggered, input, &QPlainTextEdit::undo);
        QObject::connect(redo_action, &QAction::triggered, input, &QPlainTextEdit::redo);
        QObject::connect(placement_undo_action, &QAction::triggered, &owner,
                         [this] { view->undo_placement(); });
        QObject::connect(placement_redo_action, &QAction::triggered, &owner,
                         [this] { view->redo_placement(); });
        QObject::connect(generate_action, &QAction::triggered, &owner, [this] { start_generation(); });
        QObject::connect(variation_action, &QAction::triggered, &owner, [this] { start_new_variation(); });
        QObject::connect(about_action, &QAction::triggered, &owner, [this] {
            QMessageBox::about(&owner, ui_text(owner, "About Handwriting Studio", "О приложении"),
                ui_text(owner,
                    "Handwriting Studio creates digital artwork from authored profile glyphs. It is not a handwritten original.\n\n"
                    "This application uses Qt 6.12.0, dynamically linked under LGPL-3.0-only. See THIRD_PARTY_NOTICES.md and licenses/Qt/LICENSES in this app's Resources. The source-complete distribution package includes the corresponding Qt source and relinking instructions.",
                    "Студия создаёт цифровые изображения из нарисованных символов профиля. Это не оригинальная рукопись.\n\n"
                    "Приложение использует Qt 6.12.0 с динамической компоновкой по LGPL-3.0-only. Уведомления THIRD_PARTY_NOTICES.md и тексты лицензий доступны в Resources приложения. В комплект поставки с исходным кодом входят исходники Qt и инструкции по пересборке и компоновке."));
        });

        state_label = new QLabel{ui_text(owner, "Ready", "Готово"), &owner};
        state_label->setObjectName(QStringLiteral("jobState"));
        state_label->setAccessibleName(ui_text(owner, "Job status", "Состояние задачи"));
        profile_state_label = new QLabel{&owner};
        profile_state_label->setObjectName(QStringLiteral("profileState"));
        progress = new QProgressBar{&owner};
        progress->setObjectName(QStringLiteral("jobProgress"));
        progress->setRange(0, 0);
        progress->setTextVisible(false);
        progress->setAccessibleName(ui_text(owner, "Work in progress", "Выполняется задача"));
        progress->setVisible(false);
        owner.statusBar()->addPermanentWidget(progress);
        owner.statusBar()->addPermanentWidget(profile_state_label);
        owner.statusBar()->addWidget(state_label, 1);

        QObject::connect(generate_button, &QPushButton::clicked, &owner, [this] { start_generation(); });
        QObject::connect(new_variation_button, &QPushButton::clicked, &owner, [this] { start_new_variation(); });
        QObject::connect(cancel_button, &QPushButton::clicked, &owner, [this] {
            coordinator.cancel();
            exporter.cancel();
        });
        QObject::connect(zoom_in_button, &QPushButton::clicked, &owner, [this] { view->zoom_by(1.2); });
        QObject::connect(zoom_out_button, &QPushButton::clicked, &owner, [this] { view->zoom_by(1.0 / 1.2); });
        QObject::connect(previous_page_action, &QAction::triggered, &owner, [this] { change_page(-1); });
        QObject::connect(next_page_action, &QAction::triggered, &owner, [this] { change_page(1); });
        QObject::connect(fit_action, &QAction::triggered, &owner, [this] { view->fit_page(); });
        QObject::connect(ink_button, &QPushButton::clicked, &owner, [this] { choose_ink(); });
        QObject::connect(export_pdf_button, &QPushButton::clicked, &owner, [this] { export_pdf(); });
        QObject::connect(export_svg_button, &QPushButton::clicked, &owner, [this] { export_svg(); });
        QObject::connect(export_png_button, &QPushButton::clicked, &owner, [this] { export_png(); });
        QObject::connect(adjust_placement_button, &QPushButton::toggled, &owner,
                         [this](const bool enabled) { view->set_placement_adjust_mode(enabled); });
        view->set_scene_edited_callback([this](std::shared_ptr<const engine::Scene> edited_scene) {
            if (!coordinator.replace_current_scene(std::move(edited_scene))) return;
            mark_modified();
            update_export_actions();
        });
        view->set_selection_changed_callback([this](const std::optional<std::uint64_t> placement_id) {
            if (!placement_id) {
                placement_selection_label->setText(ui_text(owner, "No placement selected", "Размещение не выбрано"));
                return;
            }
            placement_selection_label->setText(ui_text(owner, "Selected placement", "Выбрано размещение") +
                QStringLiteral(" #%1").arg(static_cast<qulonglong>(*placement_id)));
        });
        view->set_undo_state_changed_callback([this](const bool can_undo, const bool can_redo) {
            placement_undo_action->setEnabled(can_undo);
            placement_redo_action->setEnabled(can_redo);
        });
        QObject::connect(profile_selector, qOverload<int>(&QComboBox::currentIndexChanged),
                         &owner, [this](const int) {
                             refresh_profile();
                             mark_modified();
                         });
        QObject::connect(glyph_editor, &GlyphEditorWidget::profileChoiceChanged, &owner,
                         [this](ProfileChoice choice) {
                             auto found = profiles.end();
                             if (choice.source_path) {
                                 const auto wanted = normalized_absolute_path(*choice.source_path);
                                 found = std::ranges::find_if(profiles, [&](const ProfileChoice& existing) {
                                     return existing.source_path &&
                                            normalized_absolute_path(*existing.source_path) == wanted;
                                 });
                             }
                             if (found == profiles.end() && choice.snapshot) {
                                 found = std::ranges::find_if(profiles, [&](const ProfileChoice& existing) {
                                     return existing.snapshot &&
                                            existing.snapshot->id == choice.snapshot->id &&
                                            existing.snapshot->revision == choice.snapshot->revision &&
                                            existing.display_name == choice.display_name;
                                 });
                             }
                             std::size_t index{};
                             if (found == profiles.end()) {
                                 profiles.push_back(std::move(choice));
                                 index = profiles.size() - 1U;
                                 profile_selector->addItem(profiles.back().display_name);
                             } else {
                                 *found = std::move(choice);
                                 index = static_cast<std::size_t>(std::distance(profiles.begin(), found));
                             }
                             profile_selector->setCurrentIndex(static_cast<int>(index));
                             refresh_profile();
                             mark_modified();
                         });
        QObject::connect(glyph_editor, &GlyphEditorWidget::profileDraftValidityChanged, &owner,
                         [this](const bool valid) {
                             profile_draft_valid = valid;
                             update_job_controls();
                         });
        QObject::connect(input, &QPlainTextEdit::textChanged, &owner, [this] {
            glyph_editor->set_document_text(input->toPlainText());
            mark_modified();
        });
        QObject::connect(page_size, qOverload<int>(&QComboBox::currentIndexChanged),
                         &owner, [this](const int index) {
                             if (index >= 0 && index < 3) {
                                 const QSizeF preset_size = page_size->itemData(index).toSizeF();
                                 const QSignalBlocker width_blocker{page_width};
                                 const QSignalBlocker height_blocker{page_height};
                                 page_width->setValue(preset_size.width());
                                 page_height->setValue(preset_size.height());
                             }
                             mark_modified();
                         });
        const auto select_custom_size = [this] {
            const int custom_index = page_size->findData(QStringLiteral("custom"));
            if (page_size->currentIndex() != custom_index) {
                const QSignalBlocker blocker{page_size};
                page_size->setCurrentIndex(custom_index);
            }
            mark_modified();
        };
        QObject::connect(page_width, qOverload<double>(&QDoubleSpinBox::valueChanged),
                         &owner, [select_custom_size](const double) { select_custom_size(); });
        QObject::connect(page_height, qOverload<double>(&QDoubleSpinBox::valueChanged),
                         &owner, [select_custom_size](const double) { select_custom_size(); });
        QObject::connect(page_background_style, qOverload<int>(&QComboBox::currentIndexChanged),
                         &owner, [this](const int) {
                             update_document_appearance();
                             mark_modified();
                         });
        QObject::connect(page_background_color_button, &QPushButton::clicked, &owner,
                         [this] { choose_page_background_color(); });
        QObject::connect(margin, qOverload<double>(&QDoubleSpinBox::valueChanged),
                         &owner, [this](const double) { mark_modified(); });
        QObject::connect(line_height, qOverload<double>(&QDoubleSpinBox::valueChanged),
                         &owner, [this](const double) { mark_modified(); });
        QObject::connect(seed, &QLineEdit::textChanged, &owner, [this] { mark_modified(); });
        QObject::connect(variation, qOverload<double>(&QDoubleSpinBox::valueChanged),
                         &owner, [this](const double) { mark_modified(); });
        QObject::connect(cursive_preset_selector, qOverload<int>(&QComboBox::currentIndexChanged),
                         &owner, [this](const int) {
                             variation->setEnabled(cursive_preset_selector->currentData().toString().isEmpty());
                             mark_modified();
                         });
        QObject::connect(page_number, qOverload<int>(&QSpinBox::valueChanged), &owner,
                         [this](const int page) {
                             if (page > 0) {
                                 view->display_page(static_cast<std::size_t>(page - 1));
                             }
                         });
        QObject::connect(&coordinator, &GenerationCoordinator::busy_changed, &owner,
                         [this](const bool) { update_job_controls(); });
        QObject::connect(&coordinator, &GenerationCoordinator::generation_started, &owner,
                         [this](const quint64 revision) {
                             state_label->setText(ui_text(owner, "Generating…", "Генерация…") +
                                                  QStringLiteral(" #%1").arg(revision));
                         });
        QObject::connect(&coordinator, &GenerationCoordinator::generation_completed, &owner,
                         [this](const quint64) {
                             show_current_result();
                             if (!restoring_project) mark_modified();
                         });
        QObject::connect(&coordinator, &GenerationCoordinator::generation_failed, &owner,
                         [this](const quint64, const QString& message) {
                             state_label->setText(ui_text(owner, "Generation failed", "Ошибка генерации"));
                             QMessageBox::warning(&owner, ui_text(owner, "Generation failed", "Ошибка генерации"), message);
                         });
        QObject::connect(&exporter, &ExportCoordinator::busy_changed, &owner,
                         [this](const bool) { update_job_controls(); });
        QObject::connect(&exporter, &ExportCoordinator::export_started, &owner, [this] {
            state_label->setText(ui_text(owner, "Exporting…", "Экспорт…"));
        });
        QObject::connect(&exporter, &ExportCoordinator::export_completed, &owner,
                         [this](const QString&) {
                             state_label->setText(ui_text(owner, "Export complete", "Экспорт завершён"));
                             owner.statusBar()->showMessage(ui_text(owner, "Export complete", "Экспорт завершён"), 5000);
                         });
        QObject::connect(&exporter, &ExportCoordinator::export_failed, &owner,
                         [this](const QString& message) {
                             state_label->setText(ui_text(owner, "Export failed", "Ошибка экспорта"));
                             QMessageBox::critical(&owner, ui_text(owner, "Export failed", "Ошибка экспорта"), message);
                         });
        QObject::connect(&exporter, &ExportCoordinator::export_cancelled, &owner, [this] {
            state_label->setText(ui_text(owner, "Export cancelled", "Экспорт отменён"));
        });
        update_recent_menu();
    }

    void refresh_profile()
    {
        const int index = profile_selector->currentIndex();
        active_profile = index >= 0 && static_cast<std::size_t>(index) < profiles.size()
                             ? profiles[static_cast<std::size_t>(index)].snapshot
                             : nullptr;
        glyph_editor->set_profiles(profiles, index);
        {
            const QSignalBlocker blocker{cursive_preset_selector};
            cursive_preset_selector->clear();
            cursive_preset_selector->addItem(ui_text(owner, "Use numeric settings", "Числовые настройки"), QString{});
            if (active_profile) {
                for (const auto& preset : active_profile->presets) {
                    cursive_preset_selector->addItem(
                        QString::fromStdString(preset.name), QString::fromStdString(preset.id));
                }
            }
            int preset_index = 0;
            if (document_settings.cursive_preset_id) {
                preset_index = cursive_preset_selector->findData(
                    QString::fromStdString(*document_settings.cursive_preset_id));
                if (preset_index < 0) {
                    document_settings.cursive_preset_id.reset();
                    preset_index = 0;
                }
            }
            cursive_preset_selector->setCurrentIndex(preset_index);
            variation->setEnabled(preset_index == 0);
        }
        const bool enabled = static_cast<bool>(active_profile);
        generate_button->setEnabled(enabled && profile_draft_valid &&
                                    !coordinator.is_busy() && !exporter.is_busy());
        new_variation_button->setEnabled(enabled && profile_draft_valid &&
                                         !coordinator.is_busy() && !exporter.is_busy());
        if (active_profile) {
            profile_state_label->setText(ui_text(owner, "Profile revision", "Ревизия профиля") +
                                         QStringLiteral(" %1 · %2")
                                             .arg(active_profile->revision)
                                             .arg(QString::fromStdString(active_profile->content_hash.substr(0, 8))));
        } else {
            profile_state_label->setText(ui_text(owner, "No profile loaded", "Профиль не загружен"));
        }
        update_project_actions();
    }

    [[nodiscard]] engine::GenerationSettings settings() const
    {
        engine::GenerationSettings value = document_settings;
        value.page_width_mm = page_width->value();
        value.page_height_mm = page_height->value();
        if (margin->value() != displayed_margin) {
            value.margin_left_mm = margin->value();
            value.margin_right_mm = margin->value();
            value.margin_top_mm = margin->value();
            value.margin_bottom_mm = margin->value();
        }
        if (line_height->value() != displayed_line_height) {
            value.line_height_mm = line_height->value();
        }
        if (seed->text() != displayed_seed) {
            value.seed = parse_seed(seed->text()).value_or(value.seed);
        }
        if (!qFuzzyCompare(variation->value() + 1.0, displayed_variation + 1.0)) {
            const double amount = variation->value() / 100.0;
            value.min_scale = std::max(0.5, 1.0 - amount);
            value.max_scale = std::min(1.5, 1.0 + amount);
        }
        const QString selected_preset = cursive_preset_selector->currentData().toString();
        value.cursive_preset_id = selected_preset.isEmpty()
            ? std::nullopt : std::optional<std::string>{selected_preset.toStdString()};
        return value;
    }

    void remember_displayed_settings()
    {
        displayed_margin = margin->value();
        displayed_line_height = line_height->value();
        displayed_seed = seed->text();
        displayed_variation = variation->value();
    }

    void mark_modified()
    {
        if (restoring_project) return;
        project_dirty = true;
        update_project_actions();
    }

    [[nodiscard]] bool can_save() const
    {
        const auto& generated = coordinator.current_result();
        if (!generated || !generated->scene || !active_profile || !profile_draft_valid ||
            coordinator.is_busy() || exporter.is_busy() ||
            generated->scene->profile_id != active_profile->id || !parse_seed(seed->text())) {
            return false;
        }
        return static_cast<bool>(engine::validate_generation_settings(settings()));
    }

    void update_project_actions()
    {
        if (open_project_action != nullptr) {
            open_project_action->setEnabled(!coordinator.is_busy() && !exporter.is_busy());
        }
        const bool enabled = can_save();
        if (save_project_action != nullptr) save_project_action->setEnabled(enabled);
        if (save_project_as_action != nullptr) save_project_as_action->setEnabled(enabled);
    }

    void save_project_action_triggered()
    {
        if (current_project_path.empty()) {
            save_project_as_dialog();
            return;
        }
        save_project_to(current_project_path);
    }

    void save_project_as_dialog()
    {
        if (!can_save()) return;
        QString path = QFileDialog::getSaveFileName(
            &owner, ui_text(owner, "Save Project As", "Сохранить проект как"), QString{},
            QStringLiteral("Handwriting Studio project (*.hwproject)"));
        if (path.isEmpty()) return;
        path = suffix_path(path, QStringLiteral(".hwproject"));
        save_project_to(std::filesystem::path{path.toStdString()});
    }

    void save_project_to(const std::filesystem::path& path)
    {
        if (!can_save()) return;
        if (normalized_absolute_path(path) == normalized_absolute_path(recovery_file_path())) {
            QMessageBox::warning(&owner, ui_text(owner, "Save failed", "Не удалось сохранить проект"),
                ui_text(owner, "The recovery file is reserved for automatic recovery.",
                        "Файл восстановления зарезервирован для автоматического сохранения."));
            return;
        }
        const bool new_project = current_project_id.empty();
        if (!new_project && current_project_revision == std::numeric_limits<std::uint64_t>::max()) {
            QMessageBox::warning(&owner, ui_text(owner, "Save failed", "Не удалось сохранить проект"),
                ui_text(owner, "The project revision limit has been reached.",
                        "Достигнут предел номера ревизии проекта."));
            return;
        }
        const std::string id = new_project
            ? QUuid::createUuid().toString(QUuid::WithoutBraces).toLower().toStdString()
            : current_project_id;
        const std::uint64_t revision = new_project ? 1U : current_project_revision + 1U;
        const auto& generated = *coordinator.current_result();
        const std::string source_text = input->toPlainText().toUtf8().toStdString();
        application::ProjectSnapshot snapshot{
            id, revision, source_text, settings(), active_profile, generated,
            generated.scene->profile_content_hash, document_appearance,
        };
        const auto saved = application::save_project_with_backup(snapshot, path);
        if (!saved) {
            QMessageBox::warning(&owner, ui_text(owner, "Save failed", "Не удалось сохранить проект"),
                QString::fromStdString(saved.error().message));
            return;
        }
        current_project_id = id;
        current_project_revision = revision;
        current_project_path = path;
        project_dirty = false;
        record_recent_project(path);
        clear_recovery_file(id, revision);
        state_label->setText(ui_text(owner, "Project saved", "Проект сохранён"));
        owner.statusBar()->showMessage(ui_text(owner, "Project saved", "Проект сохранён"), 5000);
        update_project_actions();
    }

    void open_project_dialog()
    {
        if (coordinator.is_busy() || exporter.is_busy()) return;
        const QString path = QFileDialog::getOpenFileName(
            &owner, ui_text(owner, "Open Project", "Открыть проект"), QString{},
            QStringLiteral("Handwriting Studio project (*.hwproject)"));
        if (path.isEmpty()) return;
        open_project_file(filesystem_path(path), true);
    }

    void open_project_file(const std::filesystem::path& project_path, const bool explicit_open)
    {
        if (coordinator.is_busy() || exporter.is_busy()) return;
        auto loaded = application::load_project(project_path);
        if (!loaded) {
            QMessageBox::warning(&owner, ui_text(owner, "Open failed", "Не удалось открыть проект"),
                QString::fromStdString(loaded.error().message));
            return;
        }
        if (!restore_project(std::move(*loaded), project_path, false)) {
            QMessageBox::warning(&owner, ui_text(owner, "Open failed", "Не удалось открыть проект"),
                ui_text(owner, "The current document is busy.", "Документ сейчас занят."));
            return;
        }
        if (explicit_open) record_recent_project(project_path);
    }

    [[nodiscard]] bool restore_project(application::ProjectSnapshot snapshot,
                                       const std::filesystem::path& path,
                                       const bool recovered)
    {
        if (coordinator.is_busy() || exporter.is_busy() || !snapshot.profile || !snapshot.generation.scene) {
            return false;
        }
        std::size_t profile_index = profiles.size();
        for (std::size_t index = 0; index < profiles.size(); ++index) {
            if (profiles[index].snapshot && profiles[index].snapshot->id == snapshot.profile->id &&
                profiles[index].snapshot->content_hash == snapshot.profile->content_hash) {
                profile_index = index;
                break;
            }
        }
        if (profile_index == profiles.size()) {
            profiles.push_back(ProfileChoice{QString::fromStdString(snapshot.profile->name),
                                             snapshot.profile, std::nullopt, true});
            profile_selector->addItem(profiles.back().display_name);
            profile_index = profiles.size() - 1U;
        }

        restoring_project = true;
        current_project_id = snapshot.project_id;
        current_project_revision = snapshot.revision;
        current_project_path = recovered ? std::filesystem::path{} : path;
        document_settings = snapshot.settings;
        document_appearance = snapshot.appearance;
        input->setPlainText(QString::fromUtf8(snapshot.source_text.data(),
                                              static_cast<qsizetype>(snapshot.source_text.size())));
        const QSizeF size{snapshot.settings.page_width_mm, snapshot.settings.page_height_mm};
        int size_index = page_size->findData(QVariant::fromValue(size));
        if (size_index < 0) {
            size_index = page_size->findData(QStringLiteral("custom"));
        }
        page_size->setCurrentIndex(size_index);
        page_width->setValue(size.width());
        page_height->setValue(size.height());
        page_background_style->setCurrentIndex(page_background_style->findData(
            static_cast<int>(document_appearance.background_style)));
        render_options.appearance = document_appearance;
        set_page_background_color_button_style();
        view->set_render_options(render_options);
        margin->setValue(snapshot.settings.margin_left_mm);
        line_height->setValue(snapshot.settings.line_height_mm);
        seed->setText(QString::fromStdString(std::to_string(snapshot.settings.seed)));
        const double variation_percent = std::max(1.0 - snapshot.settings.min_scale,
                                                  snapshot.settings.max_scale - 1.0) * 100.0;
        variation->setMaximum(std::max(20.0, variation_percent));
        variation->setValue(variation_percent);
        profile_selector->setCurrentIndex(static_cast<int>(profile_index));
        refresh_profile();
        remember_displayed_settings();

        const bool restored = coordinator.restore_result(std::move(snapshot.generation));
        restoring_project = false;
        if (!restored) return false;
        project_dirty = false;
        state_label->setText(recovered
            ? ui_text(owner, "Recovery restored", "Сеанс восстановлен")
            : ui_text(owner, "Project opened", "Проект открыт"));
        update_project_actions();
        return true;
    }

    [[nodiscard]] std::filesystem::path settings_file_path() const
    {
        return options.app_data_directory / "settings.ini";
    }

    [[nodiscard]] std::filesystem::path recovery_file_path() const
    {
        return options.app_data_directory / "recovery" / "last-session.hwproject";
    }

    [[nodiscard]] QStringList recent_project_paths() const
    {
        QSettings settings{qstring_path(settings_file_path()), QSettings::IniFormat};
        return settings.value(QStringLiteral("recentProjects")).toStringList();
    }

    void record_recent_project(const std::filesystem::path& path)
    {
        std::error_code error;
        std::filesystem::create_directories(options.app_data_directory, error);
        if (error) return;
        QSettings settings{qstring_path(settings_file_path()), QSettings::IniFormat};
        QStringList recent = settings.value(QStringLiteral("recentProjects")).toStringList();
        const QString normalized = qstring_path(normalized_absolute_path(path));
        recent.removeAll(normalized);
        recent.prepend(normalized);
        while (recent.size() > 10) recent.removeLast();
        settings.setValue(QStringLiteral("recentProjects"), recent);
        settings.sync();
        update_recent_menu();
    }

    void update_recent_menu()
    {
        if (recent_project_menu == nullptr) return;
        recent_project_menu->clear();
        const QStringList recent = recent_project_paths();
        if (recent.isEmpty()) {
            auto* empty = recent_project_menu->addAction(ui_text(owner, "No recent projects", "Нет недавних проектов"));
            empty->setEnabled(false);
            return;
        }
        for (qsizetype index = 0; index < recent.size(); ++index) {
            const QString stored_path = recent[index];
            QString label = QFileInfo{stored_path}.fileName();
            if (label.isEmpty()) label = stored_path;
            auto* action = recent_project_menu->addAction(label);
            action->setObjectName(QStringLiteral("recentProjectAction_%1").arg(index));
            action->setToolTip(stored_path);
            QObject::connect(action, &QAction::triggered, &owner, [this, stored_path] {
                open_project_file(filesystem_path(stored_path), true);
            });
        }
    }

    void clear_recovery_file(const std::string_view project_id, const std::uint64_t saved_revision)
    {
        const auto recovery_path = recovery_file_path();
        if (normalized_absolute_path(current_project_path) == normalized_absolute_path(recovery_path)) return;
        const auto recovery = application::load_project(recovery_path);
        if (!recovery || recovery->project_id != project_id || recovery->revision > saved_revision) return;
        std::error_code ignored;
        std::filesystem::remove(recovery_path, ignored);
    }

    void autosave_recovery()
    {
        if (!project_dirty || !can_save()) return;
        const auto recovery_path = recovery_file_path();
        if (normalized_absolute_path(current_project_path) == normalized_absolute_path(recovery_path)) return;
        std::error_code error;
        std::filesystem::create_directories(recovery_path.parent_path(), error);
        if (error) {
            owner.statusBar()->showMessage(ui_text(owner, "Recovery autosave failed", "Не удалось сохранить восстановление"), 5000);
            return;
        }
        if (!current_project_id.empty() && current_project_revision == std::numeric_limits<std::uint64_t>::max()) {
            owner.statusBar()->showMessage(ui_text(owner, "Recovery revision limit reached", "Достигнут предел ревизии восстановления"), 5000);
            return;
        }
        const std::string id = current_project_id.empty()
            ? QUuid::createUuid().toString(QUuid::WithoutBraces).toLower().toStdString()
            : current_project_id;
        const std::uint64_t revision = current_project_id.empty() ? 1U : current_project_revision + 1U;
        const auto& generated = *coordinator.current_result();
        application::ProjectSnapshot snapshot{
            id, revision, input->toPlainText().toUtf8().toStdString(), settings(), active_profile,
            generated, generated.scene->profile_content_hash, document_appearance,
        };
        const auto saved = application::save_project(snapshot, recovery_path);
        if (!saved) {
            owner.statusBar()->showMessage(ui_text(owner, "Recovery autosave failed", "Не удалось сохранить восстановление"), 5000);
            return;
        }
        current_project_id = id;
        current_project_revision = revision;
    }

    void offer_recovery()
    {
        if (!options.prompt_for_recovery) return;
        const auto recovery_path = recovery_file_path();
        if (!std::filesystem::exists(recovery_path)) return;
        auto recovery = application::load_project(recovery_path);
        if (!recovery) {
            state_label->setText(ui_text(owner, "Recovery file could not be opened", "Файл восстановления не удалось открыть"));
            return;
        }
        QMessageBox message{QMessageBox::Question,
                            ui_text(owner, "Recover session?", "Восстановить сеанс?"),
                            ui_text(owner, "A valid recovery snapshot is available.",
                                    "Найден корректный снимок для восстановления."),
                            QMessageBox::NoButton, &owner};
        auto* recover_button = message.addButton(ui_text(owner, "Recover", "Восстановить"), QMessageBox::AcceptRole);
        recover_button->setObjectName(QStringLiteral("recoverProjectButton"));
        auto* discard_button = message.addButton(ui_text(owner, "Discard", "Удалить"), QMessageBox::DestructiveRole);
        discard_button->setObjectName(QStringLiteral("discardRecoveryButton"));
        message.exec();
        if (message.clickedButton() == recover_button) {
            if (!restore_project(std::move(*recovery), recovery_path, true)) {
                state_label->setText(ui_text(owner, "Recovery could not be restored", "Не удалось восстановить сеанс"));
            }
        } else if (message.clickedButton() == discard_button) {
            std::error_code error;
            std::filesystem::remove(recovery_path, error);
            state_label->setText(error
                ? ui_text(owner, "Recovery file could not be removed", "Не удалось удалить файл восстановления")
                : ui_text(owner, "Recovery discarded", "Восстановление удалено"));
        }
    }

    void start_generation()
    {
        if (exporter.is_busy()) {
            return;
        }
        if (!profile_draft_valid) {
            owner.statusBar()->showMessage(
                ui_text(owner, "Finish or discard the empty glyph variant before generating.",
                        "Завершите или отмените пустой вариант символа перед генерацией."), 5000);
            return;
        }
        if (!active_profile) {
            QMessageBox::information(&owner, ui_text(owner, "Profile required", "Нужен профиль"),
                ui_text(owner, "Select a profile before generating.", "Перед генерацией выберите профиль."));
            return;
        }
        const auto parsed_seed = parse_seed(seed->text());
        if (!parsed_seed) {
            QMessageBox::warning(&owner, ui_text(owner, "Invalid seed", "Неверное начальное число"),
                ui_text(owner, "Seed must be an unsigned 64-bit decimal number.",
                        "Начальное число должно быть беззнаковым десятичным числом uint64."));
            return;
        }
        coordinator.request(active_profile, input->toPlainText().toUtf8().toStdString(), settings());
    }

    void start_new_variation()
    {
        const auto old_seed = parse_seed(seed->text());
        if (!old_seed || *old_seed == std::numeric_limits<std::uint64_t>::max()) {
            seed->setText(QStringLiteral("0"));
        } else {
            seed->setText(QString::number(static_cast<qulonglong>(*old_seed + 1U)));
        }
        start_generation();
    }

    [[nodiscard]] bool can_adjust_placements() const
    {
        const auto& result = coordinator.current_result();
        if (!result || !result->scene) {
            return false;
        }
        return static_cast<bool>(application::SceneEditSession::begin(result->scene));
    }

    void update_job_controls()
    {
        const bool busy = coordinator.is_busy() || exporter.is_busy();
        if (busy && adjust_placement_button->isChecked()) {
            adjust_placement_button->setChecked(false);
        }
        profile_selector->setEnabled(!busy);
        cancel_button->setEnabled(busy);
        progress->setVisible(busy);
        generate_button->setEnabled(!busy && static_cast<bool>(active_profile) && profile_draft_valid);
        new_variation_button->setEnabled(!busy && static_cast<bool>(active_profile) && profile_draft_valid);
        adjust_placement_button->setEnabled(!busy && can_adjust_placements());
        if (!busy && state_label->text().startsWith(ui_text(owner, "Generating…", "Генерация…"))) {
            state_label->setText(coordinator.current_result()
                                     ? ui_text(owner, "Previous preview retained", "Предыдущий предпросмотр сохранён")
                                     : ui_text(owner, "Ready", "Готово"));
        }
        update_export_actions();
        update_project_actions();
    }

    void show_current_result()
    {
        if (!coordinator.current_result()) {
            return;
        }
        const auto& generated = *coordinator.current_result();
        adjust_placement_button->setChecked(false);
        adjust_placement_button->setEnabled(can_adjust_placements());
        view->display_scene(generated.scene, 0U, render_options);
        page_number->setRange(1, static_cast<int>(generated.scene->pages.size()));
        page_number->setValue(1);
        page_number->setEnabled(generated.scene->pages.size() > 1U);
        page_count_label->setText(QStringLiteral("/ %1").arg(generated.scene->pages.size()));
        diagnostics->clear();
        for (const auto& diagnostic : generated.diagnostics) {
            const QString code = QString::fromUtf8(engine::diagnostic_code_name(diagnostic.code).data(),
                                                   static_cast<qsizetype>(engine::diagnostic_code_name(diagnostic.code).size()));
            const auto start = diagnostic.source_range.byte_offset;
            const auto end = start + diagnostic.source_range.byte_length;
            QString glyph_context;
            if (diagnostic.code == engine::DiagnosticCode::missing_glyph &&
                start <= generated.scene->source_text.size() &&
                diagnostic.source_range.byte_length <= generated.scene->source_text.size() - start) {
                const auto* begin = generated.scene->source_text.data() + start;
                const auto length = static_cast<qsizetype>(diagnostic.source_range.byte_length);
                const QString glyph = QString::fromUtf8(begin, length);
                const auto scalars = glyph.toUcs4();
                QStringList codepoints;
                for (const auto scalar : scalars) {
                    codepoints.push_back(QStringLiteral("U+%1")
                                             .arg(static_cast<qulonglong>(scalar), 4, 16, QChar{'0'})
                                             .toUpper());
                }
                glyph_context = QStringLiteral(" · “%1” · %2")
                                    .arg(glyph, codepoints.join(QStringLiteral(" ")));
            }
            diagnostics->addItem(QStringLiteral("%1%2 · bytes %3–%4 · %5")
                                     .arg(code, glyph_context)
                                     .arg(static_cast<qulonglong>(start))
                                     .arg(static_cast<qulonglong>(end))
                                     .arg(QString::fromStdString(diagnostic.message)));
        }
        disclosure->setText(QString::fromUtf8(generated.scene->disclosure_text.data(),
                                              static_cast<qsizetype>(generated.scene->disclosure_text.size())));
        state_label->setText(generated.export_allowed
                                 ? ui_text(owner, "Preview ready", "Предпросмотр готов")
                                 : ui_text(owner, "Preview ready · export blocked by diagnostics",
                                           "Предпросмотр готов · экспорт заблокирован диагностикой"));
        update_export_actions();
    }

    void update_export_actions()
    {
        const bool allowed = coordinator.current_result() && coordinator.current_result()->export_allowed;
        export_pdf_button->setEnabled(allowed && !coordinator.is_busy() && !exporter.is_busy());
        export_svg_button->setEnabled(allowed && !coordinator.is_busy() && !exporter.is_busy());
        export_png_button->setEnabled(allowed && !coordinator.is_busy() && !exporter.is_busy());
    }

    void change_page(const int delta)
    {
        const int maximum = page_number->maximum();
        const int next = std::clamp(page_number->value() + delta, page_number->minimum(), maximum);
        page_number->setValue(next);
    }

    void choose_ink()
    {
        const auto current = render_options.ink_override.value_or(geometry::Color{24, 36, 64, 255});
        const QColor chosen = QColorDialog::getColor(QColor{current.red, current.green, current.blue, current.alpha},
                                                     &owner,
                                                     ui_text(owner, "Choose ink color", "Выберите цвет"),
                                                     QColorDialog::ShowAlphaChannel);
        if (!chosen.isValid()) {
            return;
        }
        render_options.ink_override = geometry::Color{
            static_cast<std::uint8_t>(chosen.red()), static_cast<std::uint8_t>(chosen.green()),
            static_cast<std::uint8_t>(chosen.blue()), static_cast<std::uint8_t>(chosen.alpha())};
        set_ink_button_style();
        if (coordinator.current_result()) {
            view->set_render_options(render_options);
        }
    }

#ifdef HW_ENABLE_SCAN_IMPORT
    void create_scan_template()
    {
        if (!active_profile || !profile_draft_valid) {
            QMessageBox::information(&owner, ui_text(owner, "Profile required", "Нужен профиль"),
                ui_text(owner, "Select a valid profile draft before creating a scan template.",
                        "Перед созданием шаблона выберите корректный черновик профиля."));
            return;
        }
        ScanImportDialog::create_template_sheet(&owner, *active_profile);
    }

    void import_scanned_template()
    {
        if (!active_profile || !profile_draft_valid) {
            QMessageBox::information(&owner, ui_text(owner, "Profile required", "Нужен профиль"),
                ui_text(owner, "Select a valid profile draft before importing a scan.",
                        "Перед импортом скана выберите корректный черновик профиля."));
            return;
        }
        const QString manifest_name = QFileDialog::getOpenFileName(
            &owner, ui_text(owner, "Open template manifest", "Открыть манифест шаблона"),
            QString{}, QStringLiteral("Handwriting templates (*.hwtemplate);;JSON files (*.json)"));
        if (manifest_name.isEmpty()) return;
        const QStringList image_names = QFileDialog::getOpenFileNames(
            &owner, ui_text(owner, "Select scan pages", "Выберите страницы скана"), QString{},
            QStringLiteral("Scans (*.png *.jpg *.jpeg *.tif *.tiff)"));
        if (image_names.isEmpty()) return;
        const auto target_profile = active_profile;
        auto progress_dialog = new QProgressDialog{
            ui_text(owner, "Reading and registering scan pages…", "Чтение и регистрация страниц скана…"),
            ui_text(owner, "Cancel", "Отмена"), 0, 0, &owner};
        progress_dialog->setObjectName(QStringLiteral("scanRegistrationProgress"));
        progress_dialog->setWindowModality(Qt::WindowModal);
        progress_dialog->setMinimumDuration(0);
        progress_dialog->setAutoClose(false);
        progress_dialog->setAutoReset(false);
        QObject::connect(progress_dialog, &QProgressDialog::canceled, &scan_import_coordinator,
                         [this] {
            state_label->setText(ui_text(owner, "Cancelling scan registration…",
                                         "Отмена регистрации скана…"));
            scan_import_coordinator.cancel();
        });
        QObject::connect(&scan_import_coordinator, &ScanImportCoordinator::busy_changed,
                         progress_dialog, [this, progress_dialog](const bool busy) {
            if (busy) return;
            progress_dialog->reset();
            progress_dialog->deleteLater();
            if (import_scan_action != nullptr) import_scan_action->setEnabled(true);
        });
        import_scan_action->setEnabled(false);
        state_label->setText(ui_text(owner, "Registering scanned pages…", "Регистрация страниц скана…"));
        progress_dialog->show();
        const bool started = scan_import_coordinator.request(
            manifest_name, image_names,
            [this, target_profile](domain::Result<ScanImportResult> registered) mutable {
                if (!registered) {
                    if (registered.error().code == domain::ErrorCode::operation_cancelled) {
                        state_label->setText(ui_text(owner, "Scan registration cancelled",
                                                     "Регистрация скана отменена"));
                        return;
                    }
                    state_label->setText(ui_text(owner, "Scan registration failed",
                                                 "Ошибка регистрации скана"));
                    QMessageBox::warning(&owner,
                        ui_text(owner, "Scan registration failed", "Не удалось распознать шаблон"),
                        QString::fromStdString(registered.error().message));
                    return;
                }
                ScanImportDialog dialog{target_profile, registered->manifest, registered->batch, &owner};
                if (dialog.exec() != QDialog::Accepted) {
                    state_label->setText(ui_text(owner, "Scan review cancelled", "Проверка скана отменена"));
                    return;
                }
                auto imported = dialog.take_imported_draft();
                if (!imported || !glyph_editor->apply_imported_draft(std::move(*imported))) {
                    QMessageBox::warning(&owner,
                        ui_text(owner, "Scan import was not applied", "Импорт скана не применён"),
                        ui_text(owner, "The profile draft changed before import. Reopen the review and try again.",
                                "Черновик профиля изменился. Откройте проверку снова и повторите импорт."));
                    return;
                }
                state_label->setText(ui_text(owner,
                    "Scanned glyphs added to the profile draft · Save to keep them",
                    "Символы добавлены в черновик профиля · сохраните изменения"));
                owner.statusBar()->showMessage(ui_text(owner, "Scan batch added to the profile draft",
                                                       "Пакет сканов добавлен в черновик профиля"), 6000);
            });
        if (!started) {
            progress_dialog->reset();
            progress_dialog->deleteLater();
            import_scan_action->setEnabled(true);
            QMessageBox::warning(&owner, ui_text(owner, "Scan registration unavailable",
                                                 "Регистрация скана недоступна"),
                                 ui_text(owner, "A scan registration task is already active.",
                                         "Задача регистрации скана уже выполняется."));
        }
    }
#endif

    void set_ink_button_style()
    {
        const auto color = render_options.ink_override.value_or(geometry::Color{24, 36, 64, 255});
        ink_button->setStyleSheet(QStringLiteral("QPushButton { background-color: rgba(%1, %2, %3, %4); }")
                                      .arg(color.red).arg(color.green).arg(color.blue).arg(color.alpha));
    }

    void set_page_background_color_button_style()
    {
        const auto color = document_appearance.page_color;
        page_background_color_button->setStyleSheet(
            QStringLiteral("QPushButton { background-color: rgba(%1, %2, %3, %4); }")
                .arg(color.red).arg(color.green).arg(color.blue).arg(color.alpha));
    }

    void update_document_appearance()
    {
        const int selected_style = page_background_style->currentData().toInt();
        switch (selected_style) {
        case static_cast<int>(application::PageBackgroundStyle::blank):
            document_appearance.background_style = application::PageBackgroundStyle::blank;
            break;
        case static_cast<int>(application::PageBackgroundStyle::ruled):
            document_appearance.background_style = application::PageBackgroundStyle::ruled;
            break;
        case static_cast<int>(application::PageBackgroundStyle::grid):
            document_appearance.background_style = application::PageBackgroundStyle::grid;
            break;
        default:
            return;
        }
        render_options.appearance = document_appearance;
        view->set_render_options(render_options);
    }

    void choose_page_background_color()
    {
        const auto current = document_appearance.page_color;
        const QColor selected = QColorDialog::getColor(
            QColor{static_cast<int>(current.red), static_cast<int>(current.green),
                   static_cast<int>(current.blue), static_cast<int>(current.alpha)},
            &owner, ui_text(owner, "Choose page color", "Выберите цвет страницы"),
            QColorDialog::ShowAlphaChannel);
        if (!selected.isValid()) return;
        document_appearance.page_color = geometry::Color{
            static_cast<std::uint8_t>(selected.red()), static_cast<std::uint8_t>(selected.green()),
            static_cast<std::uint8_t>(selected.blue()), static_cast<std::uint8_t>(selected.alpha())};
        render_options.appearance = document_appearance;
        set_page_background_color_button_style();
        view->set_render_options(render_options);
        mark_modified();
    }

    void export_pdf()
    {
        if (!coordinator.current_result() || !coordinator.current_result()->export_allowed) {
            return;
        }
        QString path = QFileDialog::getSaveFileName(&owner,
            ui_text(owner, "Export PDF", "Экспорт PDF"), QString{}, QStringLiteral("PDF document (*.pdf)"));
        if (path.isEmpty()) return;
        path = suffix_path(path, QStringLiteral(".pdf"));
        start_export(ExportFormat::pdf, path);
    }

    void export_svg()
    {
        if (!coordinator.current_result() || !coordinator.current_result()->export_allowed) {
            return;
        }
        QString path = QFileDialog::getSaveFileName(&owner,
            ui_text(owner, "Export current SVG page", "Экспорт текущей страницы SVG"), QString{},
            QStringLiteral("SVG image (*.svg)"));
        if (path.isEmpty()) return;
        path = suffix_path(path, QStringLiteral(".svg"));
        start_export(ExportFormat::svg, path);
    }

    void export_png()
    {
        if (!coordinator.current_result() || !coordinator.current_result()->export_allowed) {
            return;
        }
        QString path = QFileDialog::getSaveFileName(&owner,
            ui_text(owner, "Export current PNG page", "Экспорт текущей страницы PNG"), QString{},
            QStringLiteral("PNG image (*.png)"));
        if (path.isEmpty()) return;
        path = suffix_path(path, QStringLiteral(".png"));
        start_export(ExportFormat::png, path);
    }

    void start_export(const ExportFormat format, const QString& path)
    {
        if (!coordinator.current_result() || coordinator.is_busy() || exporter.is_busy()) {
            return;
        }
        ExportRequest request;
        request.generated = *coordinator.current_result();
        request.format = format;
        request.page_index = view->current_page();
        request.destination = path;
        request.dpi = 300U;
        request.options = render_options;
        if (!exporter.start(std::move(request))) {
            QMessageBox::warning(&owner, ui_text(owner, "Export unavailable", "Экспорт недоступен"),
                ui_text(owner, "The current scene cannot be exported.", "Текущую сцену нельзя экспортировать."));
        }
    }

    MainWindow& owner;
    std::vector<ProfileChoice> profiles;
    MainWindowOptions options;
    QTimer autosave_timer;
    GenerationCoordinator coordinator;
    ExportCoordinator exporter;
#ifdef HW_ENABLE_SCAN_IMPORT
    ScanImportCoordinator scan_import_coordinator;
    QAction* import_scan_action{};
#endif
    std::shared_ptr<const profile::ProfileSnapshot> active_profile;
    bool profile_draft_valid{true};
    engine::GenerationSettings document_settings;
    double displayed_margin{};
    double displayed_line_height{};
    QString displayed_seed;
    double displayed_variation{};
    std::string current_project_id;
    std::uint64_t current_project_revision{};
    std::filesystem::path current_project_path;
    bool project_dirty{};
    bool restoring_project{};
    render::RenderOptions render_options;
    application::DocumentAppearance document_appearance;
    QComboBox* profile_selector{};
    QComboBox* cursive_preset_selector{};
    QPlainTextEdit* input{};
    SceneView* view{};
    GlyphEditorWidget* glyph_editor{};
    QComboBox* page_size{};
    QDoubleSpinBox* page_width{};
    QDoubleSpinBox* page_height{};
    QComboBox* page_background_style{};
    QPushButton* page_background_color_button{};
    QDoubleSpinBox* margin{};
    QDoubleSpinBox* line_height{};
    QLineEdit* seed{};
    QDoubleSpinBox* variation{};
    QPushButton* ink_button{};
    QPushButton* generate_button{};
    QPushButton* new_variation_button{};
    QPushButton* cancel_button{};
    QPushButton* adjust_placement_button{};
    QPushButton* zoom_in_button{};
    QPushButton* zoom_out_button{};
    QPushButton* export_pdf_button{};
    QPushButton* export_svg_button{};
    QPushButton* export_png_button{};
    QAction* open_project_action{};
    QAction* save_project_action{};
    QAction* save_project_as_action{};
    QAction* placement_undo_action{};
    QAction* placement_redo_action{};
    QMenu* recent_project_menu{};
    QSpinBox* page_number{};
    QLabel* page_count_label{};
    QLabel* disclosure{};
    QLabel* placement_selection_label{};
    QLabel* state_label{};
    QLabel* profile_state_label{};
    QProgressBar* progress{};
    QListWidget* diagnostics{};
};

MainWindow::MainWindow(std::vector<ProfileChoice> profiles, QWidget* parent, MainWindowOptions options)
    : QMainWindow{parent}, private_{std::make_unique<Private>(*this, std::move(profiles), std::move(options))}
{
}

MainWindow::~MainWindow() = default;

} // namespace hw::ui
