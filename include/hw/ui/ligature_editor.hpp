#pragma once

#include "hw/application/profile_edit_session.hpp"
#include "hw/ui/glyph_canvas.hpp"

#include <QWidget>

#include <memory>
#include <optional>
#include <string>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QUndoStack;

namespace hw::ui {

class LigatureEditorWidget final : public QWidget {
    Q_OBJECT

public:
    explicit LigatureEditorWidget(
        std::shared_ptr<const profile::ProfileSnapshot> profile, QWidget* parent = nullptr);

    [[nodiscard]] profile::ProfileSnapshot draft_snapshot() const;

signals:
    void draftChanged();

private:
    void build_ui();
    void start_new_ligature();
    void start_new_variant();
    void select_ligature(int row);
    void select_ligature_variant(int row);
    void refresh_ligatures(const std::string& preferred_id = {},
                           const std::string& preferred_variant_id = {});
    void show_active_variant();
    void update_canvas_style();
    void on_canvas_variant_edited(const QString& key,
                                  const profile::GlyphVariant& before,
                                  const profile::GlyphVariant& after);
    void import_svg_dialog();
    void apply_ligature();
    void apply_add(profile::LigatureDefinition value);
    void apply_replace(profile::LigatureDefinition value);
    void apply_remove(std::string ligature_id);
    void show_message(const QString& message, bool error,
                      const QString& error_code = {}, const QString& source_path = {});

    std::optional<application::ProfileEditSession> session_;
    std::optional<profile::LigatureDefinition> active_definition_;
    profile::GlyphVariant active_variant_;
    bool editing_existing_{};
    bool adding_variant_{};
    QListWidget* ligature_list_{};
    QComboBox* variant_selector_{};
    QPushButton* add_variant_button_{};
    QLineEdit* ligature_id_edit_{};
    QLineEdit* sequence_edit_{};
    QLineEdit* variant_id_edit_{};
    QDoubleSpinBox* advance_spin_{};
    QDoubleSpinBox* baseline_spin_{};
    QDoubleSpinBox* weight_spin_{};
    QComboBox* kind_selector_{};
    QComboBox* fill_rule_selector_{};
    QComboBox* line_cap_selector_{};
    QComboBox* line_join_selector_{};
    QLineEdit* fill_color_edit_{};
    QLineEdit* stroke_color_edit_{};
    QDoubleSpinBox* stroke_width_spin_{};
    QComboBox* tool_selector_{};
    QPushButton* import_button_{};
    QPushButton* apply_button_{};
    QPushButton* undo_button_{};
    QPushButton* redo_button_{};
    QLabel* status_label_{};
    GlyphCanvas* canvas_{};
    QUndoStack* undo_stack_{};
};

} // namespace hw::ui
