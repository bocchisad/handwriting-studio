#include "hw/ui/glyph_editor.hpp"

#include "hw/application/profile_edit_session.hpp"
#include "hw/io/profile_loader.hpp"
#include "hw/ui/glyph_canvas.hpp"
#include "hw/ui/ligature_editor.hpp"
#include "hw/ui/localization.hpp"
#include "hw/unicode/text.hpp"

#include <QAction>
#include <QColor>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QUndoCommand>
#include <QUndoStack>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace hw::ui {
namespace {

constexpr int kUndoCommandLimit = 256;

class LambdaUndoCommand final : public QUndoCommand {
public:
    LambdaUndoCommand(QString title, std::function<void()> undo, std::function<void()> redo)
        : QUndoCommand{std::move(title)}, undo_{std::move(undo)}, redo_{std::move(redo)}
    {
    }

    void undo() override { undo_(); }
    void redo() override { redo_(); }

private:
    std::function<void()> undo_;
    std::function<void()> redo_;
};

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
    const auto encoded = path.u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(encoded.data()),
                             static_cast<qsizetype>(encoded.size()));
}

[[nodiscard]] std::filesystem::path normalized_absolute_path(const std::filesystem::path& path)
{
    std::error_code ignored;
    const auto absolute = std::filesystem::absolute(path, ignored);
    return (ignored ? path : absolute).lexically_normal();
}

[[nodiscard]] QString utf8_string(const std::string_view value)
{
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

[[nodiscard]] QString codepoint_label(const std::string_view key)
{
    const auto decoded = unicode::decode_utf8(key);
    if (!decoded || decoded->empty()) {
        return QStringLiteral("U+????");
    }
    QString result;
    for (const auto& scalar : *decoded) {
        if (!result.isEmpty()) result += QLatin1Char(' ');
        result += QStringLiteral("U+") + QString::number(static_cast<uint>(scalar.value), 16)
                                                .toUpper().rightJustified(4, QLatin1Char('0'));
    }
    return result;
}

[[nodiscard]] QString scalar_utf8(const char32_t scalar)
{
    QString result;
    result.append(QString::fromUcs4(&scalar, 1));
    return result;
}

[[nodiscard]] std::vector<std::string> alphabet_keys(const char32_t first_lower,
                                                      const char32_t last_lower,
                                                      const char32_t first_upper,
                                                      const char32_t last_upper)
{
    std::vector<std::string> result;
    result.reserve(static_cast<std::size_t>(last_lower - first_lower + 1) * 2U);
    for (char32_t value = first_lower; value <= last_lower; ++value) {
        result.push_back(scalar_utf8(value).toUtf8().toStdString());
    }
    for (char32_t value = first_upper; value <= last_upper; ++value) {
        result.push_back(scalar_utf8(value).toUtf8().toStdString());
    }
    return result;
}

[[nodiscard]] std::vector<std::string> unique_document_keys(const QString& text)
{
    const QByteArray encoded = text.toUtf8();
    const std::string_view bytes{encoded.constData(), static_cast<std::size_t>(encoded.size())};
    const auto normalized = unicode::normalize_graphemes(bytes);
    if (!normalized) return {};

    std::vector<std::string> result;
    std::set<std::string> seen;
    std::size_t scalar_index = 0;
    while (scalar_index < normalized->scalars.size()) {
        const auto& first = normalized->scalars[scalar_index];
        const std::size_t cluster_start = first.normalized_offset;
        std::size_t cluster_end = cluster_start;
        bool visible = false;
        std::size_t next = scalar_index;
        while (next < normalized->scalars.size() &&
               normalized->scalars[next].source_offset == first.source_offset) {
            const auto& scalar = normalized->scalars[next];
            cluster_end = std::max(cluster_end, scalar.normalized_offset + scalar.normalized_length);
            visible = visible || (!unicode::is_whitespace(scalar.value) &&
                                  !unicode::is_unicode_control(scalar.value));
            ++next;
        }
        if (visible && cluster_end >= cluster_start && cluster_end <= normalized->utf8.size()) {
            const std::string key = normalized->utf8.substr(cluster_start, cluster_end - cluster_start);
            if (seen.insert(key).second) result.push_back(key);
        }
        scalar_index = next;
    }
    return result;
}

[[nodiscard]] QString target_label(const QObject& context, const char* english, const char* russian)
{
    return localize_ui_text(context, english, russian);
}

[[nodiscard]] QString profile_name(const ProfileChoice& choice)
{
    if (!choice.display_name.isEmpty()) return choice.display_name;
    if (choice.snapshot) return utf8_string(choice.snapshot->name);
    return QObject::tr("Unnamed profile");
}

[[nodiscard]] bool same_path(const std::optional<std::filesystem::path>& left,
                             const std::optional<std::filesystem::path>& right)
{
    if (left.has_value() != right.has_value()) return false;
    return !left || normalized_absolute_path(*left) == normalized_absolute_path(*right);
}

[[nodiscard]] std::optional<geometry::Color> parse_color(const QString& text)
{
    const QColor color{text.trimmed()};
    if (!color.isValid()) return std::nullopt;
    return geometry::Color{static_cast<std::uint8_t>(color.red()),
                           static_cast<std::uint8_t>(color.green()),
                           static_cast<std::uint8_t>(color.blue()),
                           static_cast<std::uint8_t>(color.alpha())};
}

[[nodiscard]] QColor qcolor(const geometry::Color color)
{
    return QColor{static_cast<int>(color.red), static_cast<int>(color.green),
                  static_cast<int>(color.blue), static_cast<int>(color.alpha)};
}

[[nodiscard]] QString color_text(const geometry::Color color)
{
    return qcolor(color).name(QColor::HexRgb);
}

} // namespace

GlyphEditorWidget::GlyphEditorWidget(std::vector<ProfileChoice> profiles, QWidget* parent)
    : QWidget{parent}, profiles_{std::move(profiles)}
{
    qRegisterMetaType<hw::ui::ProfileChoice>("hw::ui::ProfileChoice");
    build_ui();
    set_profiles(profiles_, profiles_.empty() ? -1 : 0);
}

void GlyphEditorWidget::build_ui()
{
    auto* outer_layout = new QVBoxLayout{this};
    outer_layout->setContentsMargins(0, 0, 0, 0);
    auto* scroll_area = new QScrollArea{this};
    scroll_area->setObjectName(QStringLiteral("glyphEditorScrollArea"));
    scroll_area->setSizeAdjustPolicy(QAbstractScrollArea::AdjustIgnored);
    scroll_area->setMinimumSize(0, 0);
    scroll_area->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored);
    scroll_area->setWidgetResizable(true);
    scroll_area->setFrameShape(QFrame::NoFrame);
    auto* editor_content = new QWidget;
    editor_content->setObjectName(QStringLiteral("glyphEditorContent"));
    auto* root = new QVBoxLayout{editor_content};
    root->setContentsMargins(12, 12, 12, 12);
    scroll_area->setWidget(editor_content);
    outer_layout->addWidget(scroll_area);

    auto* profile_row = new QHBoxLayout;
    auto* profile_label = new QLabel{target_label(*this, "Profile", "Профиль"), this};
    profile_selector_ = new QComboBox{this};
    profile_selector_->setObjectName(QStringLiteral("glyphEditorProfileSelector"));
    profile_selector_->setAccessibleName(profile_label->text());
    auto* open_button = new QPushButton{target_label(*this, "Open Profile…", "Открыть профиль…"), this};
    open_button->setObjectName(QStringLiteral("openProfileButton"));
    open_button->setAccessibleName(open_button->text());
    save_button_ = new QPushButton{target_label(*this, "Save", "Сохранить"), this};
    save_button_->setObjectName(QStringLiteral("saveProfileButton"));
    save_as_button_ = new QPushButton{target_label(*this, "Save As…", "Сохранить как…"), this};
    save_as_button_->setObjectName(QStringLiteral("saveProfileAsButton"));
    open_ligature_editor_button_ = new QPushButton{
        target_label(*this, "Ligatures…", "Лигатуры…"), this};
    open_ligature_editor_button_->setObjectName(QStringLiteral("openLigatureEditorButton"));
    profile_row->addWidget(profile_label);
    profile_row->addWidget(profile_selector_, 1);
    profile_row->addWidget(open_ligature_editor_button_);
    profile_row->addWidget(open_button);
    profile_row->addWidget(save_button_);
    profile_row->addWidget(save_as_button_);
    root->addLayout(profile_row);

    auto* coverage_row = new QHBoxLayout;
    auto* target_label_widget = new QLabel{target_label(*this, "Coverage target", "Цель покрытия"), this};
    coverage_target_ = new QComboBox{this};
    coverage_target_->setObjectName(QStringLiteral("glyphCoverageTarget"));
    coverage_target_->setAccessibleName(target_label_widget->text());
    coverage_target_->addItem(target_label(*this, "Profile keys", "Ключи профиля"),
                              static_cast<int>(CoverageTarget::profile_keys));
    coverage_target_->addItem(target_label(*this, "Russian alphabet", "Русский алфавит"),
                              static_cast<int>(CoverageTarget::russian_alphabet));
    coverage_target_->addItem(target_label(*this, "English alphabet", "Английский алфавит"),
                              static_cast<int>(CoverageTarget::english_alphabet));
    coverage_target_->addItem(target_label(*this, "Digits", "Цифры"),
                              static_cast<int>(CoverageTarget::digits));
    coverage_target_->addItem(target_label(*this, "Active document", "Текущий документ"),
                              static_cast<int>(CoverageTarget::document_text));
    coverage_summary_ = new QLabel{this};
    coverage_summary_->setObjectName(QStringLiteral("glyphCoverageSummary"));
    coverage_summary_->setAccessibleName(target_label(*this, "Glyph coverage", "Покрытие символов"));
    coverage_row->addWidget(target_label_widget);
    coverage_row->addWidget(coverage_target_);
    coverage_row->addStretch(1);
    coverage_row->addWidget(coverage_summary_);
    root->addLayout(coverage_row);

    auto* filter_label = new QLabel{target_label(*this, "Filter by character or code point", "Фильтр по символу или коду Unicode"), this};
    glyph_filter_ = new QLineEdit{this};
    glyph_filter_->setObjectName(QStringLiteral("glyphFilter"));
    glyph_filter_->setAccessibleName(filter_label->text());
    glyph_filter_->setPlaceholderText(target_label(*this, "Character or U+XXXX", "Символ или U+XXXX"));
    root->addWidget(filter_label);
    root->addWidget(glyph_filter_);

    auto* lists = new QHBoxLayout;
    auto* glyph_column = new QVBoxLayout;
    auto* glyph_label = new QLabel{target_label(*this, "Glyph keys", "Символы"), this};
    glyph_list_ = new QListWidget{this};
    glyph_list_->setObjectName(QStringLiteral("glyphList"));
    glyph_list_->setAccessibleName(glyph_label->text());
    glyph_column->addWidget(glyph_label);
    glyph_column->addWidget(glyph_list_);

    auto* editor_column = new QVBoxLayout;
    auto* variant_label = new QLabel{target_label(*this, "Variants", "Варианты"), this};
    variant_list_ = new QListWidget{this};
    variant_list_->setObjectName(QStringLiteral("variantList"));
    variant_list_->setAccessibleName(variant_label->text());
    variant_list_->setMaximumHeight(105);
    auto* variant_row = new QHBoxLayout;
    auto* variant_list_column = new QVBoxLayout;
    variant_list_column->addWidget(variant_label);
    variant_list_column->addWidget(variant_list_);
    auto* variant_buttons = new QVBoxLayout;
    add_variant_button_ = new QPushButton{target_label(*this, "Add Variant", "Добавить вариант"), this};
    add_variant_button_->setObjectName(QStringLiteral("addVariantButton"));
    remove_variant_button_ = new QPushButton{target_label(*this, "Remove Variant…", "Удалить вариант…"), this};
    remove_variant_button_->setObjectName(QStringLiteral("removeVariantButton"));
    undo_button_ = new QPushButton{target_label(*this, "Undo", "Отменить"), this};
    undo_button_->setObjectName(QStringLiteral("undoGlyphButton"));
    redo_button_ = new QPushButton{target_label(*this, "Redo", "Повторить"), this};
    redo_button_->setObjectName(QStringLiteral("redoGlyphButton"));
    variant_buttons->addWidget(add_variant_button_);
    variant_buttons->addWidget(remove_variant_button_);
    variant_buttons->addWidget(undo_button_);
    variant_buttons->addWidget(redo_button_);
    variant_buttons->addStretch(1);
    variant_row->addLayout(variant_list_column, 1);
    variant_row->addLayout(variant_buttons);
    editor_column->addLayout(variant_row);

    auto* tool_row = new QHBoxLayout;
    auto* tool_label = new QLabel{target_label(*this, "Tool", "Инструмент"), this};
    tool_selector_ = new QComboBox{this};
    tool_selector_->setObjectName(QStringLiteral("glyphToolSelector"));
    tool_selector_->setAccessibleName(tool_label->text());
    tool_selector_->addItem(target_label(*this, "Select / nodes", "Выбор / узлы"),
                            static_cast<int>(GlyphCanvasTool::select));
    tool_selector_->addItem(target_label(*this, "Pen", "Перо"),
                            static_cast<int>(GlyphCanvasTool::pen));
    tool_selector_->addItem(target_label(*this, "Pan", "Перемещение"),
                            static_cast<int>(GlyphCanvasTool::pan));
    auto* fit_button = new QPushButton{target_label(*this, "Fit", "По размеру"), this};
    fit_button->setObjectName(QStringLiteral("fitGlyphCanvasButton"));
    fit_button->setAccessibleName(fit_button->text());
    import_svg_button_ = new QPushButton{
        target_label(*this, "Import SVG…", "Импорт SVG…"), this};
    import_svg_button_->setObjectName(QStringLiteral("importSvgButton"));
    import_svg_button_->setAccessibleName(import_svg_button_->text());
    tool_row->addWidget(tool_label);
    tool_row->addWidget(tool_selector_);
    tool_row->addStretch(1);
    tool_row->addWidget(import_svg_button_);
    tool_row->addWidget(fit_button);
    editor_column->addLayout(tool_row);

    canvas_ = new GlyphCanvas{this};
    editor_column->addWidget(canvas_, 1);

    auto* properties = new QGroupBox{target_label(*this, "Variant metrics and paint", "Метрики и стиль варианта"), this};
    auto* property_form = new QFormLayout{properties};
    advance_spin_ = new QDoubleSpinBox{properties};
    advance_spin_->setObjectName(QStringLiteral("glyphAdvanceSpin"));
    advance_spin_->setRange(0.0, 1'000'000.0);
    advance_spin_->setDecimals(2);
    baseline_spin_ = new QDoubleSpinBox{properties};
    baseline_spin_->setObjectName(QStringLiteral("glyphBaselineSpin"));
    baseline_spin_->setRange(0.0, 1'000'000.0);
    baseline_spin_->setDecimals(2);
    kind_selector_ = new QComboBox{properties};
    kind_selector_->setObjectName(QStringLiteral("glyphKindSelector"));
    kind_selector_->addItem(target_label(*this, "Stroke", "Штрих"),
                            static_cast<int>(profile::GlyphKind::stroke));
    kind_selector_->addItem(target_label(*this, "Outline", "Контур"),
                            static_cast<int>(profile::GlyphKind::outline));
    fill_rule_selector_ = new QComboBox{properties};
    fill_rule_selector_->setObjectName(QStringLiteral("glyphFillRuleSelector"));
    fill_rule_selector_->addItem(target_label(*this, "Nonzero", "Ненулевое правило"),
                                  static_cast<int>(geometry::FillRule::nonzero));
    fill_rule_selector_->addItem(target_label(*this, "Even-odd", "Чётно-нечётное правило"),
                                  static_cast<int>(geometry::FillRule::evenodd));
    fill_color_ = new QLineEdit{QStringLiteral("#202020"), properties};
    fill_color_->setObjectName(QStringLiteral("glyphFillColor"));
    fill_color_->setValidator(new QRegularExpressionValidator{
        QRegularExpression{QStringLiteral("#[0-9A-Fa-f]{6}")}, fill_color_});
    stroke_color_ = new QLineEdit{QStringLiteral("#202020"), properties};
    stroke_color_->setObjectName(QStringLiteral("glyphStrokeColor"));
    stroke_color_->setValidator(new QRegularExpressionValidator{
        QRegularExpression{QStringLiteral("#[0-9A-Fa-f]{6}")}, stroke_color_});
    stroke_width_spin_ = new QDoubleSpinBox{properties};
    stroke_width_spin_->setObjectName(QStringLiteral("glyphStrokeWidthSpin"));
    stroke_width_spin_->setRange(0.1, 1'000'000.0);
    stroke_width_spin_->setDecimals(2);
    line_cap_selector_ = new QComboBox{properties};
    line_cap_selector_->setObjectName(QStringLiteral("glyphLineCapSelector"));
    line_cap_selector_->addItem(target_label(*this, "Butt", "Плоский"),
                                 static_cast<int>(geometry::StrokeLineCap::butt));
    line_cap_selector_->addItem(target_label(*this, "Round", "Круглый"),
                                 static_cast<int>(geometry::StrokeLineCap::round));
    line_cap_selector_->addItem(target_label(*this, "Square", "Квадратный"),
                                 static_cast<int>(geometry::StrokeLineCap::square));
    line_join_selector_ = new QComboBox{properties};
    line_join_selector_->setObjectName(QStringLiteral("glyphLineJoinSelector"));
    line_join_selector_->addItem(target_label(*this, "Miter", "Острый"),
                                  static_cast<int>(geometry::StrokeLineJoin::miter));
    line_join_selector_->addItem(target_label(*this, "Round", "Круглый"),
                                  static_cast<int>(geometry::StrokeLineJoin::round));
    line_join_selector_->addItem(target_label(*this, "Bevel", "Скошенный"),
                                  static_cast<int>(geometry::StrokeLineJoin::bevel));
    weight_spin_ = new QDoubleSpinBox{properties};
    weight_spin_->setObjectName(QStringLiteral("glyphWeightSpin"));
    weight_spin_->setRange(0.001, 1'000'000.0);
    weight_spin_->setDecimals(3);
    auto* context_group = new QWidget{properties};
    auto* context_layout = new QHBoxLayout{context_group};
    context_layout->setContentsMargins(0, 0, 0, 0);
    constexpr std::array<std::pair<const char*, const char*>, 4> context_labels{{
        {"Isolated", "Изолированный"}, {"Initial", "Начальный"},
        {"Medial", "Средний"}, {"Final", "Конечный"}}};
    constexpr std::array<const char*, 4> context_names{
        "glyphContextIsolated", "glyphContextInitial", "glyphContextMedial", "glyphContextFinal"};
    for (std::size_t index = 0; index < context_checks_.size(); ++index) {
        context_checks_[index] = new QCheckBox{
            target_label(*this, context_labels[index].first, context_labels[index].second), context_group};
        context_checks_[index]->setObjectName(QString::fromLatin1(context_names[index]));
        context_layout->addWidget(context_checks_[index]);
    }
    auto* anchors_group = new QGroupBox{
        target_label(*this, "Join anchors (em units)", "Якоря соединения (единицы em)"), properties};
    auto* anchors_form = new QFormLayout{anchors_group};
    const auto make_anchor_row = [this, anchors_group, anchors_form](const QString& prefix, const QString& checkbox_name,
                                                       const QString& x_name, const QString& y_name,
                                                       QCheckBox*& enabled, QDoubleSpinBox*& x,
                                                       QDoubleSpinBox*& y) {
        auto* row = new QWidget{anchors_group};
        auto* layout = new QHBoxLayout{row};
        layout->setContentsMargins(0, 0, 0, 0);
        enabled = new QCheckBox{target_label(*this, "Enabled", "Включён"), row};
        enabled->setObjectName(checkbox_name);
        x = new QDoubleSpinBox{row};
        x->setObjectName(x_name);
        x->setRange(-2'000'000.0, 2'000'000.0);
        x->setDecimals(2);
        y = new QDoubleSpinBox{row};
        y->setObjectName(y_name);
        y->setRange(-2'000'000.0, 2'000'000.0);
        y->setDecimals(2);
        enabled->setText(prefix + QLatin1Char(' ') + enabled->text());
        layout->addWidget(enabled);
        layout->addWidget(new QLabel{target_label(*this, "x", "x"), row});
        layout->addWidget(x);
        layout->addWidget(new QLabel{target_label(*this, "y", "y"), row});
        layout->addWidget(y);
        anchors_form->addRow(row);
    };
    make_anchor_row(target_label(*this, "Entry", "Вход"), QStringLiteral("glyphEntryAnchorEnabled"),
                    QStringLiteral("glyphEntryAnchorXSpin"), QStringLiteral("glyphEntryAnchorYSpin"),
                    entry_anchor_enabled_, entry_anchor_x_spin_, entry_anchor_y_spin_);
    make_anchor_row(target_label(*this, "Exit", "Выход"), QStringLiteral("glyphExitAnchorEnabled"),
                    QStringLiteral("glyphExitAnchorXSpin"), QStringLiteral("glyphExitAnchorYSpin"),
                    exit_anchor_enabled_, exit_anchor_x_spin_, exit_anchor_y_spin_);
    apply_properties_button_ = new QPushButton{
        target_label(*this, "Apply metrics and style", "Применить метрики и стиль"), properties};
    apply_properties_button_->setObjectName(QStringLiteral("applyGlyphPropertiesButton"));
    property_form->addRow(target_label(*this, "Advance (em units)", "Ширина (единицы em)"), advance_spin_);
    property_form->addRow(target_label(*this, "Baseline (em units)", "Базовая линия (единицы em)"), baseline_spin_);
    property_form->addRow(target_label(*this, "Kind", "Тип"), kind_selector_);
    property_form->addRow(target_label(*this, "Fill rule", "Правило заливки"), fill_rule_selector_);
    property_form->addRow(target_label(*this, "Fill color", "Цвет заливки"), fill_color_);
    property_form->addRow(target_label(*this, "Stroke color", "Цвет обводки"), stroke_color_);
    property_form->addRow(target_label(*this, "Stroke width", "Толщина обводки"), stroke_width_spin_);
    property_form->addRow(target_label(*this, "Line cap", "Окончание линии"), line_cap_selector_);
    property_form->addRow(target_label(*this, "Line join", "Соединение линий"), line_join_selector_);
    property_form->addRow(target_label(*this, "Variant weight", "Вес варианта"), weight_spin_);
    property_form->addRow(target_label(*this, "Contexts", "Контексты"), context_group);
    property_form->addRow(anchors_group);
    property_form->addRow(apply_properties_button_);
    editor_column->addWidget(properties);

    lists->addLayout(glyph_column, 1);
    lists->addLayout(editor_column, 3);
    root->addLayout(lists, 1);

    validation_state_ = new QLabel{this};
    validation_state_->setObjectName(QStringLiteral("glyphEditorStatus"));
    validation_state_->setWordWrap(true);
    validation_state_->setAccessibleName(target_label(*this, "Editor status", "Состояние редактора"));
    root->addWidget(validation_state_);

    undo_stack_ = new QUndoStack{this};
    undo_stack_->setUndoLimit(kUndoCommandLimit);
    auto* undo_action = undo_stack_->createUndoAction(this, target_label(*this, "Undo glyph edit", "Отменить изменение символа"));
    undo_action->setObjectName(QStringLiteral("glyphUndoAction"));
    undo_action->setShortcut(QKeySequence::Undo);
    undo_action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(undo_action);
    auto* redo_action = undo_stack_->createRedoAction(this, target_label(*this, "Redo glyph edit", "Повторить изменение символа"));
    redo_action->setObjectName(QStringLiteral("glyphRedoAction"));
    QList<QKeySequence> redo_shortcuts{QKeySequence::Redo};
    const QKeySequence control_y{Qt::CTRL | Qt::Key_Y};
    if (!redo_shortcuts.contains(control_y)) redo_shortcuts.push_back(control_y);
    redo_action->setShortcuts(redo_shortcuts);
    redo_action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    addAction(redo_action);

    const auto add_editor_action = [this](const QString& object_name, const QString& text,
                                          const QKeySequence& shortcut,
                                          std::function<void()> callback) {
        auto* action = new QAction{text, this};
        action->setObjectName(object_name);
        action->setShortcut(shortcut);
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        addAction(action);
        QObject::connect(action, &QAction::triggered, this,
                         [callback = std::move(callback)] { callback(); });
        return action;
    };
    add_editor_action(QStringLiteral("fitGlyphCanvasAction"),
                      target_label(*this, "Fit glyph canvas", "Вписать символ в область"),
                      QKeySequence{Qt::CTRL | Qt::Key_0},
                      [this] { canvas_->fit_to_contents(); });
    add_editor_action(QStringLiteral("importSvgAction"),
                      target_label(*this, "Import SVG", "Импортировать SVG"),
                      QKeySequence{Qt::CTRL | Qt::ALT | Qt::Key_I},
                      [this] { import_svg_dialog(); });
    add_editor_action(QStringLiteral("addGlyphVariantAction"),
                      target_label(*this, "Add glyph variant", "Добавить вариант символа"),
                      QKeySequence{Qt::CTRL | Qt::ALT | Qt::Key_N},
                      [this] { start_new_variant(); });
    add_editor_action(QStringLiteral("removeGlyphVariantAction"),
                      target_label(*this, "Remove glyph variant", "Удалить вариант символа"),
                      QKeySequence{Qt::CTRL | Qt::ALT | Qt::Key_Backspace},
                      [this] { remove_selected_variant(); });
    add_editor_action(QStringLiteral("glyphSelectToolAction"),
                      target_label(*this, "Select and edit nodes", "Выбор и редактирование узлов"),
                      QKeySequence{Qt::ALT | Qt::Key_1},
                      [this] { tool_selector_->setCurrentIndex(
                          tool_selector_->findData(static_cast<int>(GlyphCanvasTool::select))); });
    add_editor_action(QStringLiteral("glyphPenToolAction"),
                      target_label(*this, "Use pen tool", "Инструмент пера"),
                      QKeySequence{Qt::ALT | Qt::Key_2},
                      [this] { tool_selector_->setCurrentIndex(
                          tool_selector_->findData(static_cast<int>(GlyphCanvasTool::pen))); });
    add_editor_action(QStringLiteral("glyphPanToolAction"),
                      target_label(*this, "Use pan tool", "Инструмент перемещения"),
                      QKeySequence{Qt::ALT | Qt::Key_3},
                      [this] { tool_selector_->setCurrentIndex(
                          tool_selector_->findData(static_cast<int>(GlyphCanvasTool::pan))); });

    QObject::connect(profile_selector_, qOverload<int>(&QComboBox::currentIndexChanged), this,
                     [this](const int index) { select_profile(index, true); });
    QObject::connect(coverage_target_, qOverload<int>(&QComboBox::currentIndexChanged), this,
                     [this](const int) { refresh_coverage(); });
    QObject::connect(glyph_filter_, &QLineEdit::textChanged, this,
                     [this](const QString&) { refresh_coverage(); });
    QObject::connect(glyph_list_, &QListWidget::currentRowChanged, this,
                     [this](const int) { refresh_variants(); });
    QObject::connect(variant_list_, &QListWidget::currentRowChanged, this,
                     [this](const int row) { select_variant(row); });
    QObject::connect(open_button, &QPushButton::clicked, this,
                     [this] { open_profile_dialog(); });
    QObject::connect(save_button_, &QPushButton::clicked, this,
                     [this] { save_profile(false); });
    QObject::connect(save_as_button_, &QPushButton::clicked, this,
                     [this] { save_profile(true); });
    QObject::connect(open_ligature_editor_button_, &QPushButton::clicked, this,
                     [this] { open_ligature_editor(); });
    QObject::connect(add_variant_button_, &QPushButton::clicked, this,
                     [this] { start_new_variant(); });
    QObject::connect(remove_variant_button_, &QPushButton::clicked, this,
                     [this] { remove_selected_variant(); });
    QObject::connect(apply_properties_button_, &QPushButton::clicked, this,
                     [this] { apply_variant_properties(); });
    QObject::connect(undo_button_, &QPushButton::clicked, undo_stack_, &QUndoStack::undo);
    QObject::connect(redo_button_, &QPushButton::clicked, undo_stack_, &QUndoStack::redo);
    QObject::connect(undo_stack_, &QUndoStack::canUndoChanged, undo_button_, &QPushButton::setEnabled);
    QObject::connect(undo_stack_, &QUndoStack::canRedoChanged, redo_button_, &QPushButton::setEnabled);
    QObject::connect(fit_button, &QPushButton::clicked, canvas_, &GlyphCanvas::fit_to_contents);
    QObject::connect(import_svg_button_, &QPushButton::clicked, this,
                     [this] { import_svg_dialog(); });
    QObject::connect(tool_selector_, qOverload<int>(&QComboBox::currentIndexChanged), this,
                     [this](const int index) {
                         if (index >= 0) canvas_->set_tool(static_cast<GlyphCanvasTool>(tool_selector_->itemData(index).toInt()));
                     });
    QObject::connect(kind_selector_, qOverload<int>(&QComboBox::currentIndexChanged), this,
                     [this](const int) { update_canvas_style(); });
    QObject::connect(fill_rule_selector_, qOverload<int>(&QComboBox::currentIndexChanged), this,
                     [this](const int) { update_canvas_style(); });
    QObject::connect(line_cap_selector_, qOverload<int>(&QComboBox::currentIndexChanged), this,
                     [this](const int) { update_canvas_style(); });
    QObject::connect(line_join_selector_, qOverload<int>(&QComboBox::currentIndexChanged), this,
                     [this](const int) { update_canvas_style(); });
    QObject::connect(advance_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                     [this](const double) { advance_modified_ = true; });
    QObject::connect(baseline_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                     [this](const double) { baseline_modified_ = true; });
    QObject::connect(weight_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                     [this](const double) { weight_modified_ = true; });
    QObject::connect(entry_anchor_enabled_, &QCheckBox::toggled, this,
                     [this](const bool enabled) {
                         entry_anchor_x_spin_->setEnabled(enabled && edit_session_ && active_variant_);
                         entry_anchor_y_spin_->setEnabled(enabled && edit_session_ && active_variant_);
                     });
    QObject::connect(exit_anchor_enabled_, &QCheckBox::toggled, this,
                     [this](const bool enabled) {
                         exit_anchor_x_spin_->setEnabled(enabled && edit_session_ && active_variant_);
                         exit_anchor_y_spin_->setEnabled(enabled && edit_session_ && active_variant_);
                     });
    QObject::connect(stroke_width_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                     [this](const double) { update_canvas_style(); });
    QObject::connect(fill_color_, &QLineEdit::textChanged, this,
                     [this](const QString&) { update_canvas_style(); });
    QObject::connect(stroke_color_, &QLineEdit::textChanged, this,
                     [this](const QString&) { update_canvas_style(); });
    QObject::connect(canvas_, &GlyphCanvas::variantEdited, this,
                     [this](const QString& key, const profile::GlyphVariant& before,
                            const profile::GlyphVariant& after) {
                         on_canvas_variant_edited(key, before, after);
                     });
    QObject::connect(canvas_, &GlyphCanvas::validationMessage, this,
                     [this](const QString& message, const bool error) { show_message(message, error); });
}

void GlyphEditorWidget::set_profiles(std::vector<ProfileChoice> profiles, const int active_index)
{
    profiles_ = std::move(profiles);
    const QSignalBlocker blocker{profile_selector_};
    profile_selector_->clear();
    for (const auto& choice : profiles_) profile_selector_->addItem(profile_name(choice));
    if (active_index >= 0 && static_cast<std::size_t>(active_index) < profiles_.size()) {
        profile_selector_->setCurrentIndex(active_index);
    } else {
        profile_selector_->setCurrentIndex(profiles_.empty() ? -1 : 0);
    }
    select_profile(profile_selector_->currentIndex(), false);
}

void GlyphEditorWidget::set_document_text(const QString& text)
{
    if (document_text_ == text) return;
    document_text_ = text;
    if (coverage_target_->currentData().toInt() == static_cast<int>(CoverageTarget::document_text)) {
        refresh_coverage();
    }
}

bool GlyphEditorWidget::apply_imported_draft(profile::ProfileSnapshot draft)
{
    if (!edit_session_ || pending_variant_ || !session_publish_valid_ ||
        draft.id != edit_session_->draft().id || draft.revision != edit_session_->base_revision()) {
        show_message(target_label(*this, "Scan import no longer matches the active profile draft",
                                  "Импорт скана больше не соответствует активному черновику профиля"), true);
        return false;
    }
    if (const auto adopted = edit_session_->replace_draft(std::move(draft)); !adopted) {
        show_message(utf8_string(adopted.error().message), true);
        return false;
    }
    active_variant_.reset();
    pending_variant_.reset();
    pending_glyph_key_.clear();
    pending_creates_glyph_ = false;
    undo_stack_->clear();
    refresh_variants();
    refresh_coverage();
    publish_session_snapshot();
    return session_publish_valid_;
}

void GlyphEditorWidget::refresh_coverage()
{
    const QString prior_key = glyph_list_->currentItem() == nullptr
        ? QString{} : glyph_list_->currentItem()->data(Qt::UserRole).toString();
    const QSignalBlocker blocker{glyph_list_};
    glyph_list_->clear();
    std::vector<std::string> target_keys;
    const auto target = static_cast<CoverageTarget>(coverage_target_->currentData().toInt());
    const auto current_index = profile_selector_->currentIndex();
    const ProfileChoice* choice = current_index >= 0 &&
            static_cast<std::size_t>(current_index) < profiles_.size()
        ? &profiles_[static_cast<std::size_t>(current_index)] : nullptr;
    const auto snapshot = choice == nullptr ? nullptr : choice->snapshot;

    switch (target) {
    case CoverageTarget::profile_keys:
        if (snapshot) {
            target_keys.reserve(snapshot->glyphs.size());
            for (const auto& glyph : snapshot->glyphs) target_keys.push_back(glyph.key);
        }
        break;
    case CoverageTarget::russian_alphabet:
        target_keys = alphabet_keys(U'а', U'я', U'А', U'Я');
        target_keys.insert(target_keys.begin() + 6, "ё");
        target_keys.insert(target_keys.begin() + 39, "Ё");
        break;
    case CoverageTarget::english_alphabet:
        target_keys = alphabet_keys(U'a', U'z', U'A', U'Z');
        break;
    case CoverageTarget::digits:
        for (char32_t digit = U'0'; digit <= U'9'; ++digit) {
            target_keys.push_back(scalar_utf8(digit).toUtf8().toStdString());
        }
        break;
    case CoverageTarget::document_text:
        target_keys = unique_document_keys(document_text_);
        break;
    }

    std::size_t covered = 0;
    const QString filter = glyph_filter_->text().trimmed();
    for (const auto& key : target_keys) {
        const auto found = snapshot
            ? std::ranges::find(snapshot->glyphs, key, &profile::Glyph::key)
            : std::vector<profile::Glyph>::const_iterator{};
        const bool present = snapshot && found != snapshot->glyphs.end() && !found->variants.empty();
        if (present) ++covered;
        const QString character = utf8_string(key);
        const QString codepoint = codepoint_label(key);
        const QString status = present
            ? target_label(*this, "covered", "есть")
            : target_label(*this, "missing", "нет");
        const QString display = QStringLiteral("%1  %2  ·  %3").arg(character, codepoint, status);
        if (!filter.isEmpty() && !display.contains(filter, Qt::CaseInsensitive)) continue;
        auto* item = new QListWidgetItem{display, glyph_list_};
        item->setData(Qt::UserRole, character);
        item->setData(Qt::UserRole + 1, present ? QStringLiteral("covered") : QStringLiteral("missing"));
        item->setToolTip(codepoint);
    }
    int selected_row = -1;
    for (int row = 0; row < glyph_list_->count(); ++row) {
        if (!prior_key.isEmpty() && glyph_list_->item(row)->data(Qt::UserRole).toString() == prior_key) {
            selected_row = row;
            break;
        }
    }
    if (selected_row < 0 && glyph_list_->count() > 0) selected_row = 0;
    glyph_list_->setCurrentRow(selected_row);
    coverage_summary_->setText(target_label(*this, "Coverage: %1 / %2", "Покрытие: %1 / %2")
                                   .arg(covered).arg(target_keys.size()));
    refresh_variants();
}

void GlyphEditorWidget::refresh_variants()
{
    const QString prior_variant = variant_list_->currentItem() == nullptr
        ? QString{} : variant_list_->currentItem()->data(Qt::UserRole).toString();
    const auto current_index = profile_selector_->currentIndex();
    const auto* selected_glyph = glyph_list_->currentItem();
    int selected_row = -1;
    {
        const QSignalBlocker blocker{variant_list_};
        variant_list_->clear();
        if (edit_session_ && selected_glyph != nullptr && current_index >= 0 &&
            static_cast<std::size_t>(current_index) < profiles_.size()) {
            const QByteArray key_bytes = selected_glyph->data(Qt::UserRole).toString().toUtf8();
            const std::string key{key_bytes.constData(), static_cast<std::size_t>(key_bytes.size())};
            const auto& snapshot = edit_session_->draft();
            const auto found = std::ranges::find(snapshot.glyphs, key, &profile::Glyph::key);
            int preferred_row = -1;
            if (found != snapshot.glyphs.end()) for (const auto& variant : found->variants) {
                const auto label = utf8_string(variant.id);
                auto* item = new QListWidgetItem{label, variant_list_};
                item->setData(Qt::UserRole, label);
            }
            if (pending_variant_ && pending_glyph_key_ == key) {
                auto* pending = new QListWidgetItem{
                    utf8_string(pending_variant_->id) + target_label(*this, " · pending", " · ожидает штрих"),
                    variant_list_};
                pending->setData(Qt::UserRole, utf8_string(pending_variant_->id));
            }
            if (variant_list_->count() == 0) {
                variant_list_->addItem(target_label(*this, "No variants", "Вариантов нет"));
                selected_row = 0;
            } else {
                if (active_variant_) {
                    for (int row = 0; row < variant_list_->count(); ++row) {
                        if (variant_list_->item(row)->data(Qt::UserRole).toString() ==
                            utf8_string(active_variant_->id)) {
                            preferred_row = row;
                            break;
                        }
                    }
                }
                if (preferred_row < 0 && !prior_variant.isEmpty()) {
                    for (int row = 0; row < variant_list_->count(); ++row) {
                        if (variant_list_->item(row)->data(Qt::UserRole).toString() == prior_variant) {
                            preferred_row = row;
                            break;
                        }
                    }
                }
                selected_row = preferred_row >= 0 ? preferred_row : 0;
            }
            variant_list_->setCurrentRow(selected_row);
        }
    }
    select_variant(selected_row);
}

void GlyphEditorWidget::select_profile(const int index, const bool notify_main_window)
{
    const bool has_profile = index >= 0 && static_cast<std::size_t>(index) < profiles_.size() &&
                             static_cast<bool>(profiles_[static_cast<std::size_t>(index)].snapshot);
    if (!has_profile) {
        edit_session_.reset();
        active_variant_.reset();
        pending_variant_.reset();
        pending_creates_glyph_ = false;
        pending_glyph_key_.clear();
        active_glyph_key_.clear();
        session_publish_valid_ = true;
        undo_stack_->clear();
        session_published_hash_.clear();
        session_source_path_.reset();
        refresh_coverage();
        refresh_edit_controls();
        show_message(target_label(*this, "No profile loaded", "Профиль не загружен"), true);
        return;
    }
    const auto& choice = profiles_[static_cast<std::size_t>(index)];
    const bool keep_session = edit_session_ && choice.snapshot->id == edit_session_->draft().id &&
        choice.snapshot->revision == edit_session_->base_revision() &&
        choice.snapshot->content_hash == session_published_hash_ &&
        same_path(choice.source_path, session_source_path_);
    if (!keep_session) {
        edit_session_.reset();
        const auto session = application::ProfileEditSession::begin(choice.snapshot);
        if (!session) {
            undo_stack_->clear();
            active_variant_.reset();
            pending_variant_.reset();
            show_message(utf8_string(session.error().message), true);
            refresh_coverage();
            refresh_edit_controls();
            return;
        }
        edit_session_ = *session;
        session_publish_valid_ = true;
        undo_stack_->clear();
        pending_variant_.reset();
        pending_glyph_key_.clear();
        active_variant_.reset();
        active_glyph_key_.clear();
        session_published_hash_ = choice.snapshot->content_hash;
        session_source_path_ = choice.source_path;
    }
    refresh_coverage();
    refresh_edit_controls();
    if (choice.read_only) {
        show_message(target_label(*this, "Built-in profile · read only · Save creates a user copy",
                                  "Встроенный профиль · только чтение · сохранение создаст копию"), false);
    } else {
        show_message(target_label(*this, "User profile · writable", "Пользовательский профиль · доступен для записи"), false);
    }
    if (notify_main_window) emit profileChoiceChanged(choice);
}

void GlyphEditorWidget::select_variant(const int row)
{
    const auto* glyph_item = glyph_list_->currentItem();
    if (glyph_item == nullptr || !edit_session_) {
        active_variant_.reset();
        active_glyph_key_.clear();
        show_active_variant();
        refresh_edit_controls();
        return;
    }
    const QByteArray key_bytes = glyph_item->data(Qt::UserRole).toString().toUtf8();
    active_glyph_key_.assign(key_bytes.constData(), static_cast<std::size_t>(key_bytes.size()));
    if (row < 0 || row >= variant_list_->count()) {
        active_variant_.reset();
        show_active_variant();
        refresh_edit_controls();
        return;
    }
    const QString variant_id = variant_list_->item(row)->data(Qt::UserRole).toString();
    if (variant_id.isEmpty()) {
        active_variant_.reset();
        show_active_variant();
        refresh_edit_controls();
        return;
    }
    if (pending_variant_ && active_glyph_key_ == pending_glyph_key_ &&
        utf8_string(pending_variant_->id) == variant_id) {
        active_variant_ = pending_variant_;
        show_active_variant();
        refresh_edit_controls();
        return;
    }
    const auto glyph = std::ranges::find(edit_session_->draft().glyphs, active_glyph_key_,
                                          &profile::Glyph::key);
    if (glyph != edit_session_->draft().glyphs.end()) {
        const auto found = std::ranges::find(glyph->variants, variant_id.toUtf8().toStdString(),
                                             &profile::GlyphVariant::id);
        if (found != glyph->variants.end()) active_variant_ = *found;
        else active_variant_.reset();
    } else {
        active_variant_.reset();
    }
    show_active_variant();
    refresh_edit_controls();
}

void GlyphEditorWidget::show_active_variant()
{
    profile::ProfileMetrics metrics{};
    const int index = profile_selector_->currentIndex();
    if (index >= 0 && static_cast<std::size_t>(index) < profiles_.size() &&
        profiles_[static_cast<std::size_t>(index)].snapshot) {
        metrics = profiles_[static_cast<std::size_t>(index)].snapshot->metrics;
    }
    canvas_->set_glyph(metrics, utf8_string(active_glyph_key_), active_variant_);
    canvas_->set_tool(static_cast<GlyphCanvasTool>(tool_selector_->currentData().toInt()));

    const QSignalBlocker advance_blocker{advance_spin_};
    const QSignalBlocker baseline_blocker{baseline_spin_};
    const QSignalBlocker kind_blocker{kind_selector_};
    const QSignalBlocker fill_rule_blocker{fill_rule_selector_};
    const QSignalBlocker line_cap_blocker{line_cap_selector_};
    const QSignalBlocker line_join_blocker{line_join_selector_};
    const QSignalBlocker fill_blocker{fill_color_};
    const QSignalBlocker stroke_blocker{stroke_color_};
    const QSignalBlocker width_blocker{stroke_width_spin_};
    const QSignalBlocker weight_blocker{weight_spin_};
    const QSignalBlocker entry_enabled_blocker{entry_anchor_enabled_};
    const QSignalBlocker exit_enabled_blocker{exit_anchor_enabled_};
    const QSignalBlocker entry_x_blocker{entry_anchor_x_spin_};
    const QSignalBlocker entry_y_blocker{entry_anchor_y_spin_};
    const QSignalBlocker exit_x_blocker{exit_anchor_x_spin_};
    const QSignalBlocker exit_y_blocker{exit_anchor_y_spin_};
    std::array<std::unique_ptr<QSignalBlocker>, 4> context_blockers;
    for (std::size_t index = 0; index < context_checks_.size(); ++index) {
        context_blockers[index] = std::make_unique<QSignalBlocker>(context_checks_[index]);
    }
    const double anchor_limit = static_cast<double>(metrics.units_per_em) * 2.0;
    entry_anchor_x_spin_->setRange(-anchor_limit, anchor_limit);
    entry_anchor_y_spin_->setRange(-anchor_limit, anchor_limit);
    exit_anchor_x_spin_->setRange(-anchor_limit, anchor_limit);
    exit_anchor_y_spin_->setRange(-anchor_limit, anchor_limit);
    if (active_variant_) {
        advance_spin_->setValue(active_variant_->advance);
        baseline_spin_->setValue(active_variant_->baseline);
        weight_spin_->setValue(active_variant_->weight);
        for (std::size_t index = 0; index < context_checks_.size(); ++index) {
            const auto context = static_cast<profile::GlyphContext>(index);
            context_checks_[index]->setChecked(std::ranges::find(active_variant_->contexts, context) !=
                                               active_variant_->contexts.end());
        }
        const auto anchors = active_variant_->anchors.value_or(profile::JoinAnchors{});
        entry_anchor_enabled_->setChecked(anchors.entry.has_value());
        exit_anchor_enabled_->setChecked(anchors.exit.has_value());
        entry_anchor_x_spin_->setValue(anchors.entry ? anchors.entry->x : 0.0);
        entry_anchor_y_spin_->setValue(anchors.entry ? anchors.entry->y : 0.0);
        exit_anchor_x_spin_->setValue(anchors.exit ? anchors.exit->x : 0.0);
        exit_anchor_y_spin_->setValue(anchors.exit ? anchors.exit->y : 0.0);
        kind_selector_->setCurrentIndex(kind_selector_->findData(static_cast<int>(active_variant_->kind)));
        if (!active_variant_->paths.empty()) {
            const auto& paint = active_variant_->paths.front().paint;
            fill_rule_selector_->setCurrentIndex(fill_rule_selector_->findData(
                static_cast<int>(paint.fill_rule)));
            if (paint.fill) fill_color_->setText(color_text(*paint.fill));
            if (paint.stroke) {
                stroke_color_->setText(color_text(paint.stroke->color));
                stroke_width_spin_->setValue(paint.stroke->width);
                line_cap_selector_->setCurrentIndex(line_cap_selector_->findData(
                    static_cast<int>(paint.stroke->line_cap)));
                line_join_selector_->setCurrentIndex(line_join_selector_->findData(
                    static_cast<int>(paint.stroke->line_join)));
            }
        }
    } else {
        advance_spin_->setValue(metrics.units_per_em == 0U
            ? 0.0 : static_cast<double>(metrics.units_per_em) * 0.7);
        baseline_spin_->setValue(metrics.baseline);
        weight_spin_->setValue(1.0);
        kind_selector_->setCurrentIndex(kind_selector_->findData(
            static_cast<int>(profile::GlyphKind::stroke)));
        for (auto* context : context_checks_) context->setChecked(false);
        entry_anchor_enabled_->setChecked(false);
        exit_anchor_enabled_->setChecked(false);
        entry_anchor_x_spin_->setValue(0.0);
        entry_anchor_y_spin_->setValue(0.0);
        exit_anchor_x_spin_->setValue(0.0);
        exit_anchor_y_spin_->setValue(0.0);
    }
    update_canvas_style();
    advance_modified_ = false;
    baseline_modified_ = false;
    weight_modified_ = false;
}

void GlyphEditorWidget::refresh_edit_controls()
{
    const bool has_profile = edit_session_.has_value();
    const bool has_glyph_selection = glyph_list_->currentItem() != nullptr;
    const bool has_variant = active_variant_.has_value();
    const bool pending = pending_variant_.has_value();
    const bool session_valid = has_profile && session_publish_valid_;
    const bool draft_valid = session_valid && !pending;
    emit profileDraftValidityChanged(draft_valid);
    save_button_->setEnabled(draft_valid);
    save_as_button_->setEnabled(draft_valid);
    add_variant_button_->setEnabled(draft_valid && has_glyph_selection);
    remove_variant_button_->setText(pending
        ? target_label(*this, "Discard Pending Variant", "Отменить черновик варианта")
        : target_label(*this, "Remove Variant…", "Удалить вариант…"));
    remove_variant_button_->setEnabled(has_profile && has_variant);
    apply_properties_button_->setEnabled(session_valid && has_variant);
    open_ligature_editor_button_->setEnabled(draft_valid);
    import_svg_button_->setEnabled(session_valid && has_variant && !pending);
    for (auto* context : context_checks_) context->setEnabled(session_valid && has_variant);
    entry_anchor_enabled_->setEnabled(session_valid && has_variant);
    exit_anchor_enabled_->setEnabled(session_valid && has_variant);
    entry_anchor_x_spin_->setEnabled(session_valid && has_variant && entry_anchor_enabled_->isChecked());
    entry_anchor_y_spin_->setEnabled(session_valid && has_variant && entry_anchor_enabled_->isChecked());
    exit_anchor_x_spin_->setEnabled(session_valid && has_variant && exit_anchor_enabled_->isChecked());
    exit_anchor_y_spin_->setEnabled(session_valid && has_variant && exit_anchor_enabled_->isChecked());
    tool_selector_->setEnabled(session_valid && has_variant);
    canvas_->setEnabled(session_valid && has_variant);
    undo_button_->setEnabled(undo_stack_->canUndo());
    redo_button_->setEnabled(undo_stack_->canRedo());
}

void GlyphEditorWidget::update_canvas_style()
{
    const auto fill = parse_color(fill_color_->text());
    const auto stroke = parse_color(stroke_color_->text());
    if (!fill || !stroke) {
        canvas_->setEnabled(false);
        show_message(target_label(*this, "Enter colors as #RRGGBB.", "Введите цвета в формате #RRGGBB."), true);
        return;
    }
    GlyphDrawStyle style;
    style.kind = static_cast<profile::GlyphKind>(kind_selector_->currentData().toInt());
    style.fill = *fill;
    style.stroke = *stroke;
    style.fill_rule = static_cast<geometry::FillRule>(fill_rule_selector_->currentData().toInt());
    style.line_cap = static_cast<geometry::StrokeLineCap>(line_cap_selector_->currentData().toInt());
    style.line_join = static_cast<geometry::StrokeLineJoin>(line_join_selector_->currentData().toInt());
    style.stroke_width = stroke_width_spin_->value();
    canvas_->set_draw_style(style);
    canvas_->setEnabled(session_publish_valid_ && edit_session_.has_value() &&
                        active_variant_.has_value());
}

void GlyphEditorWidget::start_new_variant()
{
    if (!edit_session_ || pending_variant_ || glyph_list_->currentItem() == nullptr) return;
    const QByteArray key_bytes = glyph_list_->currentItem()->data(Qt::UserRole).toString().toUtf8();
    pending_glyph_key_.assign(key_bytes.constData(), static_cast<std::size_t>(key_bytes.size()));
    profile::GlyphVariant pending;
    pending.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toLower().toStdString();
    pending.kind = static_cast<profile::GlyphKind>(kind_selector_->currentData().toInt());
    pending.advance = static_cast<double>(edit_session_->draft().metrics.units_per_em) * 0.7;
    pending.baseline = edit_session_->draft().metrics.baseline;
    pending.weight = 1.0;
    pending.contexts = {profile::GlyphContext::isolated};
    pending_variant_ = std::move(pending);
    const auto glyph = std::ranges::find(edit_session_->draft().glyphs, pending_glyph_key_,
                                          &profile::Glyph::key);
    pending_creates_glyph_ = glyph == edit_session_->draft().glyphs.end();
    active_glyph_key_ = pending_glyph_key_;
    active_variant_ = pending_variant_;
    tool_selector_->setCurrentIndex(tool_selector_->findData(static_cast<int>(GlyphCanvasTool::pen)));
    refresh_variants();
    show_message(target_label(*this, "New variant is ready. Draw a path to add it to the profile.",
                              "Новый вариант готов. Нарисуйте штрих, чтобы добавить его в профиль."), false);
    refresh_edit_controls();
}

void GlyphEditorWidget::remove_selected_variant()
{
    if (pending_variant_) {
        pending_variant_.reset();
        pending_glyph_key_.clear();
        pending_creates_glyph_ = false;
        active_variant_.reset();
        refresh_variants();
        show_message(target_label(*this, "Pending variant discarded.", "Черновик варианта удалён."), false);
        return;
    }
    if (!edit_session_ || !active_variant_) return;
    QMessageBox confirmation{QMessageBox::Warning,
        target_label(*this, "Remove glyph variant", "Удалить вариант символа"),
        target_label(*this, "Remove the selected variant? This can be undone.",
                     "Удалить выбранный вариант? Действие можно отменить."),
        QMessageBox::NoButton, this};
    auto* remove_button = confirmation.addButton(
        target_label(*this, "Remove", "Удалить"), QMessageBox::AcceptRole);
    remove_button->setObjectName(QStringLiteral("confirmRemoveVariantButton"));
    confirmation.addButton(target_label(*this, "Cancel", "Отмена"), QMessageBox::RejectRole);
    confirmation.exec();
    if (confirmation.clickedButton() != remove_button) return;

    const std::string key = active_glyph_key_;
    const profile::GlyphVariant before = *active_variant_;
    const std::string id = before.id;
    undo_stack_->push(new LambdaUndoCommand{
        target_label(*this, "Remove glyph variant", "Удалить вариант символа"),
        [this, key, before] {
            if (edit_session_) {
                const auto added = edit_session_->add_variant(key, before);
                if (!added) show_message(utf8_string(added.error().message), true);
                else { active_variant_ = before; publish_session_snapshot(); }
            }
        },
        [this, key, id] { (void)remove_variant_from_session(key, id, false); }});
}

void GlyphEditorWidget::apply_variant_properties()
{
    if (!edit_session_ || !active_variant_) return;
    const auto fill = parse_color(fill_color_->text());
    const auto stroke = parse_color(stroke_color_->text());
    if (!fill || !stroke) {
        show_message(target_label(*this, "Enter colors as #RRGGBB.", "Введите цвета в формате #RRGGBB."), true);
        return;
    }
    profile::GlyphVariant after = *active_variant_;
    if (advance_modified_) after.advance = advance_spin_->value();
    if (baseline_modified_) after.baseline = baseline_spin_->value();
    if (weight_modified_) after.weight = weight_spin_->value();
    after.contexts.clear();
    for (std::size_t index = 0; index < context_checks_.size(); ++index) {
        if (context_checks_[index]->isChecked()) {
            after.contexts.push_back(static_cast<profile::GlyphContext>(index));
        }
    }
    profile::JoinAnchors anchors;
    if (entry_anchor_enabled_->isChecked()) {
        anchors.entry = geometry::Point{entry_anchor_x_spin_->value(), entry_anchor_y_spin_->value()};
    }
    if (exit_anchor_enabled_->isChecked()) {
        anchors.exit = geometry::Point{exit_anchor_x_spin_->value(), exit_anchor_y_spin_->value()};
    }
    after.anchors = anchors.entry || anchors.exit ? std::optional<profile::JoinAnchors>{anchors} : std::nullopt;
    after.kind = static_cast<profile::GlyphKind>(kind_selector_->currentData().toInt());
    for (auto& path : after.paths) {
        path.paint.fill_rule = static_cast<geometry::FillRule>(fill_rule_selector_->currentData().toInt());
        if (after.kind == profile::GlyphKind::outline) {
            path.paint.fill = *fill;
            path.paint.stroke.reset();
        } else {
            path.paint.fill.reset();
            path.paint.stroke = geometry::StrokeStyle{*stroke, stroke_width_spin_->value(),
                static_cast<geometry::StrokeLineCap>(line_cap_selector_->currentData().toInt()),
                static_cast<geometry::StrokeLineJoin>(line_join_selector_->currentData().toInt()), 4.0};
        }
    }
    if (pending_variant_ && pending_glyph_key_ == active_glyph_key_) {
        pending_variant_ = after;
        active_variant_ = after;
        show_active_variant();
        show_message(target_label(*this, "Pending variant properties updated.",
                                  "Параметры черновика обновлены."), false);
        return;
    }
    push_variant_edit(active_glyph_key_, after.id, *active_variant_, std::move(after));
}

void GlyphEditorWidget::on_canvas_variant_edited(const QString& glyph_key,
                                                  const profile::GlyphVariant& before,
                                                  const profile::GlyphVariant& after)
{
    const QByteArray key_bytes = glyph_key.toUtf8();
    const std::string key{key_bytes.constData(), static_cast<std::size_t>(key_bytes.size())};
    if (!edit_session_) return;
    if (pending_variant_ && pending_glyph_key_ == key && pending_variant_->id == before.id) {
        auto candidate = *edit_session_;
        const auto valid = pending_creates_glyph_
            ? candidate.add_glyph(key, after)
            : candidate.add_variant(key, after);
        if (!valid) {
            canvas_->set_glyph(edit_session_->draft().metrics, glyph_key, before);
            show_message(utf8_string(valid.error().message), true);
            return;
        }
        push_new_variant(key, after, pending_creates_glyph_);
        return;
    }
    auto candidate = *edit_session_;
    const auto valid = candidate.replace_variant(key, before.id, after);
    if (!valid) {
        canvas_->set_glyph(edit_session_->draft().metrics, glyph_key, before);
        show_message(utf8_string(valid.error().message), true);
        return;
    }
    push_variant_edit(key, before.id, before, after);
}

void GlyphEditorWidget::push_variant_edit(std::string glyph_key, std::string variant_id,
                                          profile::GlyphVariant before,
                                          profile::GlyphVariant after)
{
    if (!edit_session_) return;
    auto candidate = *edit_session_;
    const auto valid = candidate.replace_variant(glyph_key, variant_id, after);
    if (!valid) {
        show_message(utf8_string(valid.error().message), true);
        show_active_variant();
        return;
    }
    undo_stack_->push(new LambdaUndoCommand{
        target_label(*this, "Edit glyph variant", "Изменить вариант символа"),
        [this, glyph_key, variant_id, before] {
            (void)apply_variant_to_session(glyph_key, variant_id, before);
        },
        [this, glyph_key, variant_id, after] {
            (void)apply_variant_to_session(glyph_key, variant_id, after);
        }});
}

void GlyphEditorWidget::push_new_variant(std::string glyph_key,
                                         profile::GlyphVariant variant,
                                         const bool creates_glyph)
{
    const std::string variant_id = variant.id;
    undo_stack_->push(new LambdaUndoCommand{
        target_label(*this, "Add glyph variant", "Добавить вариант символа"),
        [this, glyph_key, variant_id, creates_glyph] {
            (void)remove_variant_from_session(glyph_key, variant_id, creates_glyph);
        },
        [this, glyph_key, variant, creates_glyph] {
            (void)add_variant_to_session(glyph_key, variant, creates_glyph);
        }});
}

bool GlyphEditorWidget::apply_variant_to_session(const std::string& glyph_key,
                                                  const std::string& variant_id,
                                                  const profile::GlyphVariant& value)
{
    if (!edit_session_) return false;
    const auto result = edit_session_->replace_variant(glyph_key, variant_id, value);
    if (!result) {
        show_message(utf8_string(result.error().message), true);
        return false;
    }
    if (active_glyph_key_ == glyph_key && active_variant_ && active_variant_->id == variant_id) {
        active_variant_ = value;
    }
    publish_session_snapshot();
    return true;
}

bool GlyphEditorWidget::add_variant_to_session(const std::string& glyph_key,
                                               const profile::GlyphVariant& value,
                                               const bool creates_glyph)
{
    if (!edit_session_) return false;
    const auto result = creates_glyph ? edit_session_->add_glyph(glyph_key, value)
                                     : edit_session_->add_variant(glyph_key, value);
    if (!result) {
        show_message(utf8_string(result.error().message), true);
        return false;
    }
    pending_variant_.reset();
    pending_glyph_key_.clear();
    active_glyph_key_ = glyph_key;
    active_variant_ = value;
    publish_session_snapshot();
    return true;
}

bool GlyphEditorWidget::remove_variant_from_session(const std::string& glyph_key,
                                                    const std::string& variant_id,
                                                    const bool removes_glyph)
{
    if (!edit_session_) return false;
    const auto result = removes_glyph ? edit_session_->remove_glyph(glyph_key, variant_id)
                                     : edit_session_->remove_variant(glyph_key, variant_id);
    if (!result) {
        show_message(utf8_string(result.error().message), true);
        return false;
    }
    if (active_glyph_key_ == glyph_key && active_variant_ && active_variant_->id == variant_id) {
        active_variant_.reset();
    }
    publish_session_snapshot();
    return true;
}

void GlyphEditorWidget::publish_session_snapshot()
{
    if (!edit_session_) return;
    const auto entries = io::serialize_profile_snapshot(edit_session_->draft());
    if (!entries) {
        session_publish_valid_ = false;
        show_message(utf8_string(entries.error().message), true);
        refresh_edit_controls();
        return;
    }
    const auto canonical = io::load_profile_entries(
        std::span<const io::ArchiveEntry>{entries->data(), entries->size()});
    if (!canonical) {
        session_publish_valid_ = false;
        show_message(utf8_string(canonical.error().message), true);
        refresh_edit_controls();
        return;
    }
    const int index = profile_selector_->currentIndex();
    if (index < 0 || static_cast<std::size_t>(index) >= profiles_.size()) return;
    session_publish_valid_ = true;
    profiles_[static_cast<std::size_t>(index)].snapshot = *canonical;
    session_published_hash_ = (*canonical)->content_hash;
    refresh_coverage();
    refresh_edit_controls();
    emit profileChoiceChanged(profiles_[static_cast<std::size_t>(index)]);
}

void GlyphEditorWidget::import_svg_dialog()
{
    if (!edit_session_ || !active_variant_ || active_glyph_key_.empty()) return;
    const QString path = QFileDialog::getOpenFileName(
        this, target_label(*this, "Import SVG paths", "Импортировать контуры SVG"), QString{},
        QStringLiteral("SVG files (*.svg);;All files (*)"));
    if (path.isEmpty()) return;

    const auto show_svg_error = [this, &path](const domain::Error& error) {
        const auto code = domain::error_code_name(error.code);
        show_message(utf8_string(error.message), true,
                     QString::fromLatin1(code.data(), static_cast<qsizetype>(code.size())));
        validation_state_->setProperty("sourcePath", path);
    };

    QFile file{path};
    if (!file.open(QIODevice::ReadOnly)) {
        const QString message = target_label(*this, "Cannot read SVG file %1: %2",
                                             "Не удалось прочитать SVG-файл %1: %2")
                                    .arg(path, file.errorString());
        show_message(message, true, QStringLiteral("IO_ERROR"));
        validation_state_->setProperty("sourcePath", path);
        return;
    }

    const io::SvgLimits limits{};
    const qsizetype read_cap = static_cast<qsizetype>(limits.max_bytes) + 1;
    QByteArray bytes;
    bytes.reserve(read_cap);
    std::array<char, 8192> chunk{};
    while (bytes.size() < read_cap) {
        const qsizetype remaining = read_cap - bytes.size();
        const qsizetype request = std::min(remaining, static_cast<qsizetype>(chunk.size()));
        const qint64 amount = file.read(chunk.data(), static_cast<qint64>(request));
        if (amount < 0) {
            const QString message = target_label(*this, "Cannot read SVG file %1: %2",
                                                 "Не удалось прочитать SVG-файл %1: %2")
                                        .arg(path, file.errorString());
            show_message(message, true, QStringLiteral("IO_ERROR"));
            validation_state_->setProperty("sourcePath", path);
            return;
        }
        if (amount == 0) break;
        bytes.append(chunk.data(), static_cast<qsizetype>(amount));
    }

    const auto byte_data = reinterpret_cast<const std::byte*>(bytes.constData());
    const auto parsed = io::read_svg(
        std::span<const std::byte>{byte_data, static_cast<std::size_t>(bytes.size())}, limits);
    if (!parsed) {
        show_svg_error(parsed.error());
        return;
    }

    const auto& view_box = parsed->view_box;
    const double view_width = view_box.max_x - view_box.min_x;
    const double view_height = view_box.max_y - view_box.min_y;
    const double units_per_em = static_cast<double>(edit_session_->draft().metrics.units_per_em);
    const double scale = units_per_em / std::max(view_width, view_height);
    const double offset_x = (units_per_em - view_width * scale) / 2.0 - view_box.min_x * scale;
    const double offset_y = (units_per_em - view_height * scale) / 2.0 - view_box.min_y * scale;
    const geometry::AffineTransform transform{scale, 0.0, 0.0, scale, offset_x, offset_y};

    std::vector<geometry::StyledPath> imported_paths;
    imported_paths.reserve(parsed->paths.size());
    for (const auto& path_data : parsed->paths) {
        const auto transformed = geometry::transform_styled_path(path_data, transform);
        if (!transformed) {
            show_svg_error(transformed.error());
            return;
        }
        imported_paths.push_back(*transformed);
    }

    profile::GlyphVariant before = *active_variant_;
    profile::GlyphVariant after = before;
    after.paths.insert(after.paths.end(), imported_paths.begin(), imported_paths.end());
    auto candidate = *edit_session_;
    const bool is_pending = pending_variant_ && pending_glyph_key_ == active_glyph_key_;
    const auto valid = is_pending
        ? (pending_creates_glyph_ ? candidate.add_glyph(active_glyph_key_, after)
                                  : candidate.add_variant(active_glyph_key_, after))
        : candidate.replace_variant(active_glyph_key_, before.id, after);
    if (!valid) {
        show_svg_error(valid.error());
        return;
    }

    if (is_pending) {
        push_new_variant(active_glyph_key_, std::move(after), pending_creates_glyph_);
    } else {
        push_variant_edit(active_glyph_key_, before.id, std::move(before), std::move(after));
    }
    show_message(target_label(*this, "SVG paths imported", "Контуры SVG импортированы"), false);
}

void GlyphEditorWidget::open_ligature_editor()
{
    if (!edit_session_ || !session_publish_valid_) return;
    if (ligature_dialog_) {
        ligature_dialog_->show();
        ligature_dialog_->raise();
        ligature_dialog_->activateWindow();
        return;
    }

    auto* dialog = new QDialog{this};
    dialog->setObjectName(QStringLiteral("ligatureEditorDialog"));
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(target_label(*this, "Ligature Editor", "Редактор лигатур"));
    dialog->resize(920, 760);
    ligature_dialog_ = dialog;
    QObject::connect(dialog, &QObject::destroyed, this, [this] { ligature_dialog_ = nullptr; });

    auto* layout = new QVBoxLayout{dialog};
    auto* editor = new LigatureEditorWidget(
        std::make_shared<const profile::ProfileSnapshot>(edit_session_->draft()), dialog);
    layout->addWidget(editor, 1);
    auto* buttons = new QDialogButtonBox{dialog};
    auto* accept = buttons->addButton(target_label(*this, "Close", "Закрыть"),
                                      QDialogButtonBox::AcceptRole);
    accept->setObjectName(QStringLiteral("acceptLigatureDraftButton"));
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    QObject::connect(editor, &LigatureEditorWidget::draftChanged, this, [this, editor] {
        auto snapshot = std::make_shared<const profile::ProfileSnapshot>(editor->draft_snapshot());
        auto replacement = application::ProfileEditSession::begin(snapshot);
        if (!replacement) {
            const auto code = domain::error_code_name(replacement.error().code);
            show_message(utf8_string(replacement.error().message), true,
                         QString::fromLatin1(code.data(), static_cast<qsizetype>(code.size())));
            session_publish_valid_ = false;
            refresh_edit_controls();
            return;
        }
        edit_session_ = std::move(*replacement);
        session_publish_valid_ = true;
        publish_session_snapshot();
    });
    dialog->show();
}

void GlyphEditorWidget::open_profile_dialog()
{
    const QString path = QFileDialog::getOpenFileName(
        this, target_label(*this, "Open Profile", "Открыть профиль"), QString{},
        QStringLiteral("Handwriting Studio profile (*.hwprofile);;All files (*)"));
    if (path.isEmpty()) return;
    const auto filesystem = filesystem_path(path);
    const auto loaded = io::load_profile(filesystem);
    if (!loaded) {
        show_message(utf8_string(loaded.error().message), true);
        return;
    }
    ProfileChoice choice{utf8_string((*loaded)->name), *loaded, filesystem, false};
    upsert_profile(std::move(choice), true);
}

void GlyphEditorWidget::save_profile(const bool save_as)
{
    const auto index = profile_selector_->currentIndex();
    if (index < 0 || static_cast<std::size_t>(index) >= profiles_.size()) return;
    const auto& choice = profiles_[static_cast<std::size_t>(index)];
    if (!choice.snapshot) return;
    if (!save_as && !choice.read_only && choice.source_path) {
        save_profile_to(*choice.source_path);
        return;
    }
    const QString initial = choice.source_path
        ? qstring_path(*choice.source_path)
        : QString::fromUtf8(choice.snapshot->name.data(), static_cast<qsizetype>(choice.snapshot->name.size()));
    QString path = QFileDialog::getSaveFileName(
        this, target_label(*this, "Save Profile As", "Сохранить профиль как"), initial,
        QStringLiteral("Handwriting Studio profile (*.hwprofile)"));
    if (path.isEmpty()) return;
    if (!path.endsWith(QStringLiteral(".hwprofile"), Qt::CaseInsensitive)) path += QStringLiteral(".hwprofile");
    save_profile_to(filesystem_path(path));
}

void GlyphEditorWidget::save_profile_to(const std::filesystem::path& destination)
{
    const auto index = profile_selector_->currentIndex();
    if (index < 0 || static_cast<std::size_t>(index) >= profiles_.size()) return;
    const auto& choice = profiles_[static_cast<std::size_t>(index)];
    if (!choice.snapshot) return;
    if (pending_variant_) {
        show_message(target_label(*this, "Draw a path or discard the pending variant before saving.",
                                  "Нарисуйте штрих или удалите черновик перед сохранением."), true);
        return;
    }
    const auto normalized_destination = normalized_absolute_path(destination);
    for (const auto& existing : profiles_) {
        if (existing.read_only && existing.source_path &&
            normalized_absolute_path(*existing.source_path) == normalized_destination) {
            show_message(target_label(*this, "A built-in profile cannot be overwritten.",
                                      "Встроенный профиль нельзя перезаписать."), true);
            return;
        }
    }
    const auto session = edit_session_
        ? domain::Result<application::ProfileEditSession>{*edit_session_}
        : application::ProfileEditSession::begin(choice.snapshot);
    if (!session) {
        show_message(utf8_string(session.error().message), true);
        return;
    }
    const auto next = session->next_revision();
    if (!next) {
        show_message(utf8_string(next.error().message), true);
        return;
    }
    const auto saved = io::save_profile_snapshot_atomically(*next, destination);
    if (!saved) {
        show_message(utf8_string(saved.error().message), true);
        return;
    }
    ProfileChoice updated{utf8_string((*saved)->name), *saved, destination, false};
    upsert_profile(std::move(updated), true);
    undo_stack_->setClean();
    show_message(target_label(*this, "Profile saved", "Профиль сохранён"), false);
}

void GlyphEditorWidget::upsert_profile(ProfileChoice choice, const bool select)
{
    auto found = profiles_.end();
    if (choice.source_path) {
        const auto normalized = normalized_absolute_path(*choice.source_path);
        found = std::ranges::find_if(profiles_, [&](const ProfileChoice& existing) {
            return existing.source_path && normalized_absolute_path(*existing.source_path) == normalized;
        });
    }
    if (found == profiles_.end() && choice.snapshot) {
        found = std::ranges::find_if(profiles_, [&](const ProfileChoice& existing) {
            return existing.snapshot && existing.snapshot->id == choice.snapshot->id &&
                   existing.snapshot->content_hash == choice.snapshot->content_hash;
        });
    }
    int index = -1;
    if (found == profiles_.end()) {
        profiles_.push_back(std::move(choice));
        index = static_cast<int>(profiles_.size() - 1U);
    } else {
        *found = std::move(choice);
        index = static_cast<int>(std::distance(profiles_.begin(), found));
    }
    const auto updated_profiles = profiles_;
    set_profiles(updated_profiles, select ? index : profile_selector_->currentIndex());
    if (select && index >= 0) emit profileChoiceChanged(profiles_[static_cast<std::size_t>(index)]);
}

void GlyphEditorWidget::show_message(const QString& message, const bool error,
                                     const QString& error_code)
{
    validation_state_->setText(message);
    validation_state_->setProperty("validationError", error);
    validation_state_->setProperty("errorCode", error ? error_code : QString{});
    validation_state_->setProperty("sourcePath", QString{});
    validation_state_->setStyleSheet(error ? QStringLiteral("color: #b00020;") : QString{});
}

} // namespace hw::ui
