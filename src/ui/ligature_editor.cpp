#include "hw/ui/ligature_editor.hpp"

#include "hw/io/svg_reader.hpp"
#include "hw/ui/localization.hpp"
#include "hw/unicode/text.hpp"

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QCoreApplication>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSignalBlocker>
#include <QUndoCommand>
#include <QUndoStack>
#include <QUuid>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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

[[nodiscard]] QString utf8_string(const std::string_view value)
{
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

[[nodiscard]] QString ui_text(const QObject& context, const char* english, const char* russian)
{
    return localize_ui_text(context, english, russian);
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

[[nodiscard]] QString color_text(const geometry::Color color)
{
    return QColor{static_cast<int>(color.red), static_cast<int>(color.green),
                  static_cast<int>(color.blue), static_cast<int>(color.alpha)}.name(QColor::HexRgb);
}

[[nodiscard]] profile::GlyphKind selected_kind(const QComboBox* selector)
{
    return static_cast<profile::GlyphKind>(selector->currentData().toInt());
}

[[nodiscard]] geometry::FillRule selected_fill_rule(const QComboBox* selector)
{
    return static_cast<geometry::FillRule>(selector->currentData().toInt());
}

[[nodiscard]] std::optional<std::vector<std::string>> parse_sequence(const QString& text)
{
    std::vector<std::string> result;
    const auto pieces = text.split(QRegularExpression{QStringLiteral("\\s+")},
                                   Qt::SkipEmptyParts);
    result.reserve(static_cast<std::size_t>(pieces.size()));
    for (const auto& piece : pieces) {
        const QByteArray bytes = piece.toUtf8();
        const auto normalized = unicode::normalize_graphemes(
            std::string_view{bytes.constData(), static_cast<std::size_t>(bytes.size())});
        if (!normalized) return std::nullopt;
        result.push_back(normalized->utf8);
    }
    return result;
}

[[nodiscard]] QString sequence_text(const std::vector<std::string>& sequence)
{
    QStringList pieces;
    pieces.reserve(static_cast<qsizetype>(sequence.size()));
    for (const auto& key : sequence) pieces.push_back(utf8_string(key));
    return pieces.join(QLatin1Char(' '));
}

[[nodiscard]] QString new_stable_id()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces).toLower();
}

} // namespace

LigatureEditorWidget::LigatureEditorWidget(
    std::shared_ptr<const profile::ProfileSnapshot> profile, QWidget* parent)
    : QWidget{parent}
{
    setObjectName(QStringLiteral("ligatureEditorWidget"));
    build_ui();
    const auto session = application::ProfileEditSession::begin(std::move(profile));
    if (!session) {
        show_message(utf8_string(session.error().message), true,
                     QString::fromLatin1(domain::error_code_name(session.error().code).data(),
                         static_cast<qsizetype>(domain::error_code_name(session.error().code).size())));
        refresh_ligatures();
        return;
    }
    session_ = *session;
    refresh_ligatures();
    if (session_->draft().ligatures.empty()) start_new_ligature();
}

profile::ProfileSnapshot LigatureEditorWidget::draft_snapshot() const
{
    return session_ ? session_->draft() : profile::ProfileSnapshot{};
}

void LigatureEditorWidget::build_ui()
{
    auto* root = new QVBoxLayout{this};
    auto* definitions = new QHBoxLayout;
    ligature_list_ = new QListWidget{this};
    ligature_list_->setObjectName(QStringLiteral("ligatureList"));
    ligature_list_->setMaximumWidth(260);
    auto* definition_buttons = new QVBoxLayout;
    auto* add_button = new QPushButton{ui_text(*this, "New ligature", "Новая лигатура"), this};
    add_button->setObjectName(QStringLiteral("newLigatureButton"));
    undo_button_ = new QPushButton{ui_text(*this, "Undo", "Отменить"), this};
    undo_button_->setObjectName(QStringLiteral("undoLigatureButton"));
    redo_button_ = new QPushButton{ui_text(*this, "Redo", "Повторить"), this};
    redo_button_->setObjectName(QStringLiteral("redoLigatureButton"));
    definition_buttons->addWidget(add_button);
    definition_buttons->addWidget(undo_button_);
    definition_buttons->addWidget(redo_button_);
    definition_buttons->addStretch(1);
    auto* list_column = new QVBoxLayout;
    list_column->addWidget(new QLabel{ui_text(*this, "Ligatures", "Лигатуры"), this});
    list_column->addWidget(ligature_list_, 1);
    list_column->addLayout(definition_buttons);
    definitions->addLayout(list_column);

    auto* editor_column = new QVBoxLayout;
    auto* identity_box = new QGroupBox{ui_text(*this, "Authored sequence", "Авторская последовательность"), this};
    auto* identity_form = new QFormLayout{identity_box};
    ligature_id_edit_ = new QLineEdit{identity_box};
    ligature_id_edit_->setObjectName(QStringLiteral("ligatureIdEdit"));
    ligature_id_edit_->setValidator(new QRegularExpressionValidator{
        QRegularExpression{QStringLiteral("[A-Za-z0-9_-]{0,64}")}, ligature_id_edit_});
    sequence_edit_ = new QLineEdit{identity_box};
    sequence_edit_->setObjectName(QStringLiteral("ligatureSequenceEdit"));
    sequence_edit_->setPlaceholderText(ui_text(*this, "a b (glyph keys separated by spaces)",
                                                "а б (ключи символов через пробел)"));
    variant_id_edit_ = new QLineEdit{identity_box};
    variant_id_edit_->setObjectName(QStringLiteral("ligatureVariantIdEdit"));
    variant_id_edit_->setValidator(new QRegularExpressionValidator{
        QRegularExpression{QStringLiteral("[A-Za-z0-9_-]{0,64}")}, variant_id_edit_});
    variant_selector_ = new QComboBox{identity_box};
    variant_selector_->setObjectName(QStringLiteral("ligatureVariantSelector"));
    add_variant_button_ = new QPushButton{ui_text(*this, "Add variant", "Добавить вариант"), identity_box};
    add_variant_button_->setObjectName(QStringLiteral("addLigatureVariantButton"));
    identity_form->addRow(ui_text(*this, "Stable ligature ID", "Стабильный ID лигатуры"), ligature_id_edit_);
    identity_form->addRow(ui_text(*this, "Glyph key sequence", "Последовательность ключей"), sequence_edit_);
    identity_form->addRow(ui_text(*this, "Stable variant ID", "Стабильный ID варианта"), variant_id_edit_);
    identity_form->addRow(ui_text(*this, "Variants", "Варианты"), variant_selector_);
    identity_form->addRow(add_variant_button_);
    editor_column->addWidget(identity_box);

    auto* canvas_tools = new QHBoxLayout;
    tool_selector_ = new QComboBox{this};
    tool_selector_->setObjectName(QStringLiteral("ligatureToolSelector"));
    tool_selector_->addItem(ui_text(*this, "Select / nodes", "Выбор / узлы"),
                            static_cast<int>(GlyphCanvasTool::select));
    tool_selector_->addItem(ui_text(*this, "Pen", "Перо"), static_cast<int>(GlyphCanvasTool::pen));
    tool_selector_->addItem(ui_text(*this, "Pan", "Перемещение"), static_cast<int>(GlyphCanvasTool::pan));
    import_button_ = new QPushButton{ui_text(*this, "Import SVG…", "Импорт SVG…"), this};
    import_button_->setObjectName(QStringLiteral("importLigatureSvgButton"));
    canvas_tools->addWidget(new QLabel{ui_text(*this, "Tool", "Инструмент"), this});
    canvas_tools->addWidget(tool_selector_);
    canvas_tools->addStretch(1);
    canvas_tools->addWidget(import_button_);
    editor_column->addLayout(canvas_tools);

    canvas_ = new GlyphCanvas{this};
    canvas_->setObjectName(QStringLiteral("ligatureCanvas"));
    editor_column->addWidget(canvas_, 1);

    auto* properties = new QGroupBox{ui_text(*this, "Variant metrics and style", "Метрики и стиль варианта"), this};
    auto* form = new QFormLayout{properties};
    advance_spin_ = new QDoubleSpinBox{properties};
    advance_spin_->setObjectName(QStringLiteral("ligatureAdvanceSpin"));
    advance_spin_->setRange(0.0, 1'000'000.0);
    advance_spin_->setDecimals(2);
    baseline_spin_ = new QDoubleSpinBox{properties};
    baseline_spin_->setObjectName(QStringLiteral("ligatureBaselineSpin"));
    baseline_spin_->setRange(0.0, 1'000'000.0);
    baseline_spin_->setDecimals(2);
    weight_spin_ = new QDoubleSpinBox{properties};
    weight_spin_->setObjectName(QStringLiteral("ligatureWeightSpin"));
    weight_spin_->setRange(0.001, 1'000'000.0);
    weight_spin_->setDecimals(3);
    kind_selector_ = new QComboBox{properties};
    kind_selector_->setObjectName(QStringLiteral("ligatureKindSelector"));
    kind_selector_->addItem(ui_text(*this, "Stroke", "Штрих"), static_cast<int>(profile::GlyphKind::stroke));
    kind_selector_->addItem(ui_text(*this, "Outline", "Контур"), static_cast<int>(profile::GlyphKind::outline));
    fill_rule_selector_ = new QComboBox{properties};
    fill_rule_selector_->setObjectName(QStringLiteral("ligatureFillRuleSelector"));
    fill_rule_selector_->addItem(ui_text(*this, "Nonzero", "Ненулевое"), static_cast<int>(geometry::FillRule::nonzero));
    fill_rule_selector_->addItem(ui_text(*this, "Even-odd", "Чётно-нечётное"), static_cast<int>(geometry::FillRule::evenodd));
    fill_color_edit_ = new QLineEdit{QStringLiteral("#202020"), properties};
    fill_color_edit_->setObjectName(QStringLiteral("ligatureFillColor"));
    fill_color_edit_->setValidator(new QRegularExpressionValidator{
        QRegularExpression{QStringLiteral("#[0-9A-Fa-f]{6}")}, fill_color_edit_});
    stroke_color_edit_ = new QLineEdit{QStringLiteral("#202020"), properties};
    stroke_color_edit_->setObjectName(QStringLiteral("ligatureStrokeColor"));
    stroke_color_edit_->setValidator(new QRegularExpressionValidator{
        QRegularExpression{QStringLiteral("#[0-9A-Fa-f]{6}")}, stroke_color_edit_});
    stroke_width_spin_ = new QDoubleSpinBox{properties};
    stroke_width_spin_->setObjectName(QStringLiteral("ligatureStrokeWidthSpin"));
    stroke_width_spin_->setRange(0.1, 1'000'000.0);
    stroke_width_spin_->setDecimals(2);
    line_cap_selector_ = new QComboBox{properties};
    line_cap_selector_->setObjectName(QStringLiteral("ligatureLineCapSelector"));
    line_cap_selector_->addItem(ui_text(*this, "Butt", "Плоский"), static_cast<int>(geometry::StrokeLineCap::butt));
    line_cap_selector_->addItem(ui_text(*this, "Round", "Круглый"), static_cast<int>(geometry::StrokeLineCap::round));
    line_cap_selector_->addItem(ui_text(*this, "Square", "Квадратный"), static_cast<int>(geometry::StrokeLineCap::square));
    line_join_selector_ = new QComboBox{properties};
    line_join_selector_->setObjectName(QStringLiteral("ligatureLineJoinSelector"));
    line_join_selector_->addItem(ui_text(*this, "Miter", "Острый"), static_cast<int>(geometry::StrokeLineJoin::miter));
    line_join_selector_->addItem(ui_text(*this, "Round", "Круглый"), static_cast<int>(geometry::StrokeLineJoin::round));
    line_join_selector_->addItem(ui_text(*this, "Bevel", "Скошенный"), static_cast<int>(geometry::StrokeLineJoin::bevel));
    form->addRow(ui_text(*this, "Advance (em units)", "Ширина (единицы em)"), advance_spin_);
    form->addRow(ui_text(*this, "Baseline (em units)", "Базовая линия (единицы em)"), baseline_spin_);
    form->addRow(ui_text(*this, "Weight", "Вес"), weight_spin_);
    form->addRow(ui_text(*this, "Kind", "Тип"), kind_selector_);
    form->addRow(ui_text(*this, "Fill rule", "Правило заливки"), fill_rule_selector_);
    form->addRow(ui_text(*this, "Fill color", "Цвет заливки"), fill_color_edit_);
    form->addRow(ui_text(*this, "Stroke color", "Цвет обводки"), stroke_color_edit_);
    form->addRow(ui_text(*this, "Stroke width", "Толщина обводки"), stroke_width_spin_);
    form->addRow(ui_text(*this, "Line cap", "Окончание линии"), line_cap_selector_);
    form->addRow(ui_text(*this, "Line join", "Соединение линий"), line_join_selector_);
    editor_column->addWidget(properties);

    apply_button_ = new QPushButton{ui_text(*this, "Apply to profile draft", "Применить к черновику профиля"), this};
    apply_button_->setObjectName(QStringLiteral("applyLigatureButton"));
    editor_column->addWidget(apply_button_);
    definitions->addLayout(editor_column, 1);
    root->addLayout(definitions, 1);

    status_label_ = new QLabel{this};
    status_label_->setObjectName(QStringLiteral("ligatureEditorStatus"));
    status_label_->setWordWrap(true);
    root->addWidget(status_label_);

    undo_stack_ = new QUndoStack{this};
    undo_stack_->setUndoLimit(kUndoCommandLimit);
    QObject::connect(add_button, &QPushButton::clicked, this,
                     [this] { start_new_ligature(); });
    QObject::connect(ligature_list_, &QListWidget::currentRowChanged, this,
                     [this](const int row) { select_ligature(row); });
    QObject::connect(variant_selector_, qOverload<int>(&QComboBox::currentIndexChanged), this,
                     [this](const int row) { select_ligature_variant(row); });
    QObject::connect(add_variant_button_, &QPushButton::clicked, this,
                     [this] { start_new_variant(); });
    QObject::connect(apply_button_, &QPushButton::clicked, this,
                     [this] { apply_ligature(); });
    QObject::connect(import_button_, &QPushButton::clicked, this,
                     [this] { import_svg_dialog(); });
    QObject::connect(undo_button_, &QPushButton::clicked, undo_stack_, &QUndoStack::undo);
    QObject::connect(redo_button_, &QPushButton::clicked, undo_stack_, &QUndoStack::redo);
    QObject::connect(undo_stack_, &QUndoStack::canUndoChanged, undo_button_, &QPushButton::setEnabled);
    QObject::connect(undo_stack_, &QUndoStack::canRedoChanged, redo_button_, &QPushButton::setEnabled);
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
    QObject::connect(stroke_width_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), this,
                     [this](const double) { update_canvas_style(); });
    QObject::connect(fill_color_edit_, &QLineEdit::textChanged, this,
                     [this](const QString&) { update_canvas_style(); });
    QObject::connect(stroke_color_edit_, &QLineEdit::textChanged, this,
                     [this](const QString&) { update_canvas_style(); });
    QObject::connect(canvas_, &GlyphCanvas::variantEdited, this,
                     [this](const QString& key, const profile::GlyphVariant& before,
                            const profile::GlyphVariant& after) {
                         on_canvas_variant_edited(key, before, after);
                     });
}

void LigatureEditorWidget::start_new_ligature()
{
    if (!session_) return;
    editing_existing_ = false;
    adding_variant_ = false;
    active_definition_.reset();
    active_variant_ = {};
    active_variant_.id = new_stable_id().toStdString();
    active_variant_.kind = profile::GlyphKind::stroke;
    active_variant_.advance = static_cast<double>(session_->draft().metrics.units_per_em) * 0.7;
    active_variant_.baseline = session_->draft().metrics.baseline;
    active_variant_.weight = 1.0;
    {
        const QSignalBlocker blocker{ligature_list_};
        ligature_list_->setCurrentRow(-1);
    }
    {
        const QSignalBlocker blocker{variant_selector_};
        variant_selector_->clear();
    }
    variant_selector_->setEnabled(false);
    add_variant_button_->setEnabled(false);
    ligature_id_edit_->setReadOnly(false);
    variant_id_edit_->setReadOnly(false);
    ligature_id_edit_->setText(QStringLiteral("ligature-%1").arg(new_stable_id().left(8)));
    sequence_edit_->clear();
    variant_id_edit_->setText(QStringLiteral("variant-%1").arg(new_stable_id().left(8)));
    show_active_variant();
    show_message(ui_text(*this, "Enter the ordered glyph keys, draw or import paths, then apply to the draft.",
                         "Введите ключи по порядку, нарисуйте или импортируйте контуры и примените к черновику."), false);
}

void LigatureEditorWidget::start_new_variant()
{
    if (!session_ || !active_definition_) return;
    adding_variant_ = true;
    active_variant_ = {};
    active_variant_.id = new_stable_id().toStdString();
    active_variant_.kind = profile::GlyphKind::stroke;
    active_variant_.advance = static_cast<double>(session_->draft().metrics.units_per_em) * 0.7;
    active_variant_.baseline = session_->draft().metrics.baseline;
    active_variant_.weight = 1.0;
    {
        const QSignalBlocker blocker{variant_selector_};
        variant_selector_->setCurrentIndex(-1);
    }
    variant_id_edit_->setReadOnly(false);
    variant_id_edit_->setText(utf8_string(active_variant_.id));
    show_active_variant();
    show_message(ui_text(*this, "Draw or import paths for this new ligature variant, then apply it.",
                         "Нарисуйте или импортируйте контуры нового варианта лигатуры и примените его."), false);
}

void LigatureEditorWidget::select_ligature(const int row)
{
    if (!session_ || row < 0 || row >= ligature_list_->count()) return;
    const auto id = ligature_list_->item(row)->data(Qt::UserRole).toString().toUtf8().toStdString();
    const auto found = std::ranges::find(session_->draft().ligatures, id,
                                         &profile::LigatureDefinition::id);
    if (found == session_->draft().ligatures.end() || found->variants.empty()) return;
    active_definition_ = *found;
    editing_existing_ = true;
    adding_variant_ = false;
    ligature_id_edit_->setReadOnly(true);
    ligature_id_edit_->setText(utf8_string(found->id));
    sequence_edit_->setText(sequence_text(found->sequence));
    variant_selector_->setEnabled(true);
    add_variant_button_->setEnabled(true);
    {
        const QSignalBlocker blocker{variant_selector_};
        variant_selector_->clear();
        for (const auto& variant : found->variants) {
            variant_selector_->addItem(utf8_string(variant.id), utf8_string(variant.id));
        }
        variant_selector_->setCurrentIndex(0);
    }
    select_ligature_variant(variant_selector_->currentIndex());
}

void LigatureEditorWidget::select_ligature_variant(const int row)
{
    if (!active_definition_ || row < 0 || row >= variant_selector_->count()) return;
    const auto id = variant_selector_->itemData(row).toString().toUtf8().toStdString();
    const auto found = std::ranges::find(active_definition_->variants, id,
                                         &profile::GlyphVariant::id);
    if (found == active_definition_->variants.end()) return;
    active_variant_ = *found;
    adding_variant_ = false;
    variant_id_edit_->setReadOnly(true);
    variant_id_edit_->setText(utf8_string(active_variant_.id));
    show_active_variant();
}

void LigatureEditorWidget::refresh_ligatures(const std::string& preferred_id,
                                             const std::string& preferred_variant_id)
{
    const QSignalBlocker blocker{ligature_list_};
    ligature_list_->clear();
    int preferred = -1;
    if (session_) {
        for (const auto& definition : session_->draft().ligatures) {
            auto* row = new QListWidgetItem{utf8_string(definition.id), ligature_list_};
            row->setData(Qt::UserRole, utf8_string(definition.id));
            if (definition.id == preferred_id) preferred = ligature_list_->row(row);
        }
    }
    if (preferred < 0 && ligature_list_->count() > 0) preferred = 0;
    ligature_list_->setCurrentRow(preferred);
    if (preferred >= 0) {
        select_ligature(preferred);
        if (!preferred_variant_id.empty()) {
            const int variant_row = variant_selector_->findData(utf8_string(preferred_variant_id));
            if (variant_row >= 0) variant_selector_->setCurrentIndex(variant_row);
        }
    } else {
        active_definition_.reset();
        variant_selector_->clear();
        variant_selector_->setEnabled(false);
        add_variant_button_->setEnabled(false);
    }
}

void LigatureEditorWidget::show_active_variant()
{
    if (!session_) return;
    const auto& metrics = session_->draft().metrics;
    const QSignalBlocker advance_blocker{advance_spin_};
    const QSignalBlocker baseline_blocker{baseline_spin_};
    const QSignalBlocker weight_blocker{weight_spin_};
    const QSignalBlocker kind_blocker{kind_selector_};
    const QSignalBlocker fill_rule_blocker{fill_rule_selector_};
    const QSignalBlocker line_cap_blocker{line_cap_selector_};
    const QSignalBlocker line_join_blocker{line_join_selector_};
    const QSignalBlocker fill_blocker{fill_color_edit_};
    const QSignalBlocker stroke_blocker{stroke_color_edit_};
    const QSignalBlocker width_blocker{stroke_width_spin_};
    advance_spin_->setValue(active_variant_.advance);
    baseline_spin_->setValue(active_variant_.baseline);
    weight_spin_->setValue(active_variant_.weight);
    kind_selector_->setCurrentIndex(kind_selector_->findData(static_cast<int>(active_variant_.kind)));
    if (!active_variant_.paths.empty()) {
        const auto& paint = active_variant_.paths.front().paint;
        fill_rule_selector_->setCurrentIndex(fill_rule_selector_->findData(static_cast<int>(paint.fill_rule)));
        if (paint.fill) fill_color_edit_->setText(color_text(*paint.fill));
        if (paint.stroke) {
            stroke_color_edit_->setText(color_text(paint.stroke->color));
            stroke_width_spin_->setValue(paint.stroke->width);
            line_cap_selector_->setCurrentIndex(line_cap_selector_->findData(static_cast<int>(paint.stroke->line_cap)));
            line_join_selector_->setCurrentIndex(line_join_selector_->findData(static_cast<int>(paint.stroke->line_join)));
        }
    }
    canvas_->set_glyph(metrics, utf8_string(active_variant_.id), active_variant_);
    canvas_->set_tool(static_cast<GlyphCanvasTool>(tool_selector_->currentData().toInt()));
    update_canvas_style();
}

void LigatureEditorWidget::update_canvas_style()
{
    const auto fill = parse_color(fill_color_edit_->text());
    const auto stroke = parse_color(stroke_color_edit_->text());
    if (!fill || !stroke) return;
    GlyphDrawStyle style;
    style.kind = selected_kind(kind_selector_);
    style.fill = *fill;
    style.stroke = *stroke;
    style.fill_rule = selected_fill_rule(fill_rule_selector_);
    style.line_cap = static_cast<geometry::StrokeLineCap>(line_cap_selector_->currentData().toInt());
    style.line_join = static_cast<geometry::StrokeLineJoin>(line_join_selector_->currentData().toInt());
    style.stroke_width = stroke_width_spin_->value();
    canvas_->set_draw_style(style);
}

void LigatureEditorWidget::on_canvas_variant_edited(const QString&,
                                                     const profile::GlyphVariant& before,
                                                     const profile::GlyphVariant& after)
{
    if (before.id != active_variant_.id) return;
    active_variant_ = after;
    show_message(ui_text(*this, "Canvas changes are in the editor draft. Apply them to the profile draft to keep them.",
                         "Изменения холста находятся в черновике редактора. Примените их к профилю."), false);
}

void LigatureEditorWidget::import_svg_dialog()
{
    if (!session_) return;
    const QString path = QFileDialog::getOpenFileName(
        this, ui_text(*this, "Import ligature SVG paths", "Импортировать SVG-контуры лигатуры"),
        QString{}, QStringLiteral("SVG files (*.svg);;All files (*)"));
    if (path.isEmpty()) return;

    QFile file{path};
    if (!file.open(QIODevice::ReadOnly)) {
        show_message(ui_text(*this, "Cannot read SVG file: %1", "Не удалось прочитать SVG-файл: %1")
                         .arg(file.errorString()), true, QStringLiteral("IO_ERROR"), path);
        return;
    }
    const io::SvgLimits limits{};
    const qsizetype cap = static_cast<qsizetype>(limits.max_bytes) + 1;
    QByteArray bytes;
    bytes.reserve(cap);
    std::array<char, 8192> chunk{};
    while (bytes.size() < cap) {
        const qsizetype request = std::min(cap - bytes.size(), static_cast<qsizetype>(chunk.size()));
        const qint64 amount = file.read(chunk.data(), static_cast<qint64>(request));
        if (amount < 0) {
            show_message(ui_text(*this, "Cannot read SVG file: %1", "Не удалось прочитать SVG-файл: %1")
                             .arg(file.errorString()), true, QStringLiteral("IO_ERROR"), path);
            return;
        }
        if (amount == 0) break;
        bytes.append(chunk.data(), static_cast<qsizetype>(amount));
    }
    const auto parsed = io::read_svg(std::span<const std::byte>{
        reinterpret_cast<const std::byte*>(bytes.constData()), static_cast<std::size_t>(bytes.size())}, limits);
    if (!parsed) {
        const auto code = domain::error_code_name(parsed.error().code);
        show_message(utf8_string(parsed.error().message), true,
                     QString::fromLatin1(code.data(), static_cast<qsizetype>(code.size())), path);
        return;
    }
    const auto& view = parsed->view_box;
    const double width = view.max_x - view.min_x;
    const double height = view.max_y - view.min_y;
    const double units = static_cast<double>(session_->draft().metrics.units_per_em);
    const double scale = units / std::max(width, height);
    const geometry::AffineTransform transform{
        scale, 0.0, 0.0, scale,
        (units - width * scale) / 2.0 - view.min_x * scale,
        (units - height * scale) / 2.0 - view.min_y * scale};
    std::vector<geometry::StyledPath> imported;
    imported.reserve(parsed->paths.size());
    for (const auto& source_path : parsed->paths) {
        const auto transformed = geometry::transform_styled_path(source_path, transform);
        if (!transformed) {
            const auto code = domain::error_code_name(transformed.error().code);
            show_message(utf8_string(transformed.error().message), true,
                         QString::fromLatin1(code.data(), static_cast<qsizetype>(code.size())), path);
            return;
        }
        imported.push_back(*transformed);
    }
    active_variant_.paths.insert(active_variant_.paths.end(), imported.begin(), imported.end());
    show_active_variant();
    show_message(ui_text(*this, "SVG paths imported into the variant draft.",
                         "SVG-контуры импортированы в черновик варианта."), false);
}

void LigatureEditorWidget::apply_ligature()
{
    if (!session_) return;
    const auto id = ligature_id_edit_->text().trimmed().toStdString();
    const auto variant_id = variant_id_edit_->text().trimmed().toStdString();
    const auto sequence = parse_sequence(sequence_edit_->text());
    if (!sequence) {
        show_message(ui_text(*this, "Ligature sequence is not valid UTF-8.",
                             "Последовательность лигатуры не является корректным UTF-8."), true,
                     QStringLiteral("INVALID_UTF8"));
        return;
    }

    profile::GlyphVariant after = active_variant_;
    after.id = variant_id;
    after.kind = selected_kind(kind_selector_);
    after.advance = advance_spin_->value();
    after.baseline = baseline_spin_->value();
    after.weight = weight_spin_->value();
    for (auto& path : after.paths) {
        path.paint.fill_rule = selected_fill_rule(fill_rule_selector_);
        if (after.kind == profile::GlyphKind::outline) {
            const auto fill = parse_color(fill_color_edit_->text());
            if (!fill) {
                show_message(ui_text(*this, "Enter colors as #RRGGBB.", "Введите цвет как #RRGGBB."), true,
                             QStringLiteral("INVALID_ARGUMENT"));
                return;
            }
            path.paint.fill = *fill;
            path.paint.stroke.reset();
        } else {
            const auto stroke = parse_color(stroke_color_edit_->text());
            if (!stroke) {
                show_message(ui_text(*this, "Enter colors as #RRGGBB.", "Введите цвет как #RRGGBB."), true,
                             QStringLiteral("INVALID_ARGUMENT"));
                return;
            }
            path.paint.fill.reset();
            path.paint.stroke = geometry::StrokeStyle{*stroke, stroke_width_spin_->value(),
                static_cast<geometry::StrokeLineCap>(line_cap_selector_->currentData().toInt()),
                static_cast<geometry::StrokeLineJoin>(line_join_selector_->currentData().toInt()), 4.0};
        }
    }
    const bool replacing = editing_existing_ && active_definition_ && active_definition_->id == id;
    profile::LigatureDefinition after_definition{id, *sequence, {after}};
    if (replacing) {
        after_definition = *active_definition_;
        after_definition.sequence = *sequence;
        if (adding_variant_) {
            after_definition.variants.push_back(after);
        } else {
            const auto selected = std::ranges::find(after_definition.variants, active_variant_.id,
                                                     &profile::GlyphVariant::id);
            if (selected == after_definition.variants.end()) {
                show_message(ui_text(*this, "The selected variant no longer exists.",
                                     "Выбранный вариант больше не существует."), true,
                             QStringLiteral("INVALID_PROFILE"));
                return;
            }
            *selected = after;
        }
    }
    application::ProfileEditSession candidate = *session_;
    const auto valid = replacing
        ? candidate.replace_ligature(id, after_definition)
        : candidate.add_ligature(after_definition);
    if (!valid) {
        const auto code = domain::error_code_name(valid.error().code);
        show_message(utf8_string(valid.error().message), true,
                     QString::fromLatin1(code.data(), static_cast<qsizetype>(code.size())));
        return;
    }

    if (replacing) {
        const auto before_definition = *active_definition_;
        undo_stack_->push(new LambdaUndoCommand{
            ui_text(*this, "Edit ligature", "Изменить лигатуру"),
            [this, before_definition] { apply_replace(before_definition); },
            [this, after_definition] { apply_replace(after_definition); }});
    } else {
        undo_stack_->push(new LambdaUndoCommand{
            ui_text(*this, "Add ligature", "Добавить лигатуру"),
            [this, id] { apply_remove(id); },
            [this, after_definition] { apply_add(after_definition); }});
    }
    active_definition_ = after_definition;
    active_variant_ = after;
    editing_existing_ = true;
    adding_variant_ = false;
    ligature_id_edit_->setReadOnly(true);
    variant_id_edit_->setReadOnly(true);
    refresh_ligatures(id, variant_id);
    show_message(ui_text(*this, "Ligature is in the profile draft. Use Save or Save As to write the profile.",
                         "Лигатура добавлена в черновик профиля. Для записи профиля используйте «Сохранить»."), false);
}

void LigatureEditorWidget::apply_add(profile::LigatureDefinition value)
{
    if (!session_) return;
    auto candidate = *session_;
    const auto added = candidate.add_ligature(value);
    if (!added) {
        const auto code = domain::error_code_name(added.error().code);
        show_message(utf8_string(added.error().message), true,
                     QString::fromLatin1(code.data(), static_cast<qsizetype>(code.size())));
        return;
    }
    session_ = std::move(candidate);
    active_definition_ = std::move(value);
    editing_existing_ = true;
    adding_variant_ = false;
    const std::string variant_id = active_definition_->variants.empty()
        ? std::string{} : active_definition_->variants.front().id;
    refresh_ligatures(active_definition_->id, variant_id);
    emit draftChanged();
}

void LigatureEditorWidget::apply_replace(profile::LigatureDefinition value)
{
    if (!session_) return;
    auto candidate = *session_;
    const auto replaced = candidate.replace_ligature(value.id, value);
    if (!replaced) {
        const auto code = domain::error_code_name(replaced.error().code);
        show_message(utf8_string(replaced.error().message), true,
                     QString::fromLatin1(code.data(), static_cast<qsizetype>(code.size())));
        return;
    }
    session_ = std::move(candidate);
    active_definition_ = std::move(value);
    editing_existing_ = true;
    adding_variant_ = false;
    const std::string variant_id = active_variant_.id;
    refresh_ligatures(active_definition_->id, variant_id);
    emit draftChanged();
}

void LigatureEditorWidget::apply_remove(std::string ligature_id)
{
    if (!session_) return;
    auto candidate = *session_;
    const auto removed = candidate.remove_ligature(ligature_id);
    if (!removed) {
        const auto code = domain::error_code_name(removed.error().code);
        show_message(utf8_string(removed.error().message), true,
                     QString::fromLatin1(code.data(), static_cast<qsizetype>(code.size())));
        return;
    }
    session_ = std::move(candidate);
    active_definition_.reset();
    emit draftChanged();
    refresh_ligatures();
}

void LigatureEditorWidget::show_message(const QString& message, const bool error,
                                        const QString& error_code, const QString& source_path)
{
    status_label_->setText(message);
    status_label_->setProperty("validationError", error);
    status_label_->setProperty("errorCode", error ? error_code : QString{});
    status_label_->setProperty("sourcePath", source_path);
    status_label_->setStyleSheet(error ? QStringLiteral("color: #b00020;") : QString{});
}

} // namespace hw::ui
