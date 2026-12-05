#pragma once

#include "hw/application/profile_edit_session.hpp"
#include "hw/ui/profile_choice.hpp"

#include <QWidget>
#include <QPointer>

#include <array>
#include <optional>
#include <string>
#include <vector>

class QComboBox;
class QCheckBox;
class QDialog;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QUndoStack;

namespace hw::ui {

enum class CoverageTarget {
    profile_keys,
    russian_alphabet,
    english_alphabet,
    digits,
    document_text,
};

class GlyphCanvas;

class GlyphEditorWidget final : public QWidget {
    Q_OBJECT

public:
    explicit GlyphEditorWidget(std::vector<ProfileChoice> profiles, QWidget* parent = nullptr);

    void set_profiles(std::vector<ProfileChoice> profiles, int active_index);
    void set_document_text(const QString& text);
    [[nodiscard]] bool apply_imported_draft(profile::ProfileSnapshot draft);

signals:
    void profileChoiceChanged(hw::ui::ProfileChoice choice);
    void profileDraftValidityChanged(bool valid);

private:
    void build_ui();
    void refresh_coverage();
    void refresh_variants();
    void select_profile(int index, bool notify_main_window);
    void select_variant(int row);
    void open_profile_dialog();
    void import_svg_dialog();
    void open_ligature_editor();
    void save_profile(bool save_as);
    void save_profile_to(const std::filesystem::path& destination);
    void upsert_profile(ProfileChoice choice, bool select);
    void start_new_variant();
    void remove_selected_variant();
    void apply_variant_properties();
    void update_canvas_style();
    void on_canvas_variant_edited(const QString& glyph_key,
                                  const profile::GlyphVariant& before,
                                  const profile::GlyphVariant& after);
    void push_variant_edit(std::string glyph_key, std::string variant_id,
                           profile::GlyphVariant before, profile::GlyphVariant after);
    void push_new_variant(std::string glyph_key, profile::GlyphVariant variant,
                          bool creates_glyph);
    [[nodiscard]] bool apply_variant_to_session(const std::string& glyph_key,
                                               const std::string& variant_id,
                                               const profile::GlyphVariant& value);
    [[nodiscard]] bool add_variant_to_session(const std::string& glyph_key,
                                              const profile::GlyphVariant& value,
                                              bool creates_glyph);
    [[nodiscard]] bool remove_variant_from_session(const std::string& glyph_key,
                                                   const std::string& variant_id,
                                                   bool removes_glyph);
    void publish_session_snapshot();
    void show_active_variant();
    void refresh_edit_controls();
    void show_message(const QString& message, bool error, const QString& error_code = {});

    std::vector<ProfileChoice> profiles_;
    QString document_text_;
    std::optional<application::ProfileEditSession> edit_session_;
    std::optional<profile::GlyphVariant> active_variant_;
    std::optional<profile::GlyphVariant> pending_variant_;
    std::string active_glyph_key_;
    std::string pending_glyph_key_;
    std::string session_published_hash_;
    std::optional<std::filesystem::path> session_source_path_;
    bool pending_creates_glyph_{};
    bool session_publish_valid_{true};
    bool advance_modified_{};
    bool baseline_modified_{};
    bool weight_modified_{};
    QComboBox* profile_selector_{};
    QComboBox* coverage_target_{};
    QLineEdit* glyph_filter_{};
    QListWidget* glyph_list_{};
    QListWidget* variant_list_{};
    QLabel* coverage_summary_{};
    QLabel* validation_state_{};
    QPushButton* save_button_{};
    QPushButton* save_as_button_{};
    QPushButton* add_variant_button_{};
    QPushButton* remove_variant_button_{};
    QPushButton* apply_properties_button_{};
    QPushButton* import_svg_button_{};
    QPushButton* open_ligature_editor_button_{};
    QPushButton* undo_button_{};
    QPushButton* redo_button_{};
    QComboBox* tool_selector_{};
    QComboBox* kind_selector_{};
    QComboBox* fill_rule_selector_{};
    QComboBox* line_cap_selector_{};
    QComboBox* line_join_selector_{};
    QDoubleSpinBox* advance_spin_{};
    QDoubleSpinBox* baseline_spin_{};
    QDoubleSpinBox* weight_spin_{};
    QDoubleSpinBox* stroke_width_spin_{};
    std::array<QCheckBox*, 4> context_checks_{};
    QCheckBox* entry_anchor_enabled_{};
    QCheckBox* exit_anchor_enabled_{};
    QDoubleSpinBox* entry_anchor_x_spin_{};
    QDoubleSpinBox* entry_anchor_y_spin_{};
    QDoubleSpinBox* exit_anchor_x_spin_{};
    QDoubleSpinBox* exit_anchor_y_spin_{};
    QLineEdit* fill_color_{};
    QLineEdit* stroke_color_{};
    GlyphCanvas* canvas_{};
    QUndoStack* undo_stack_{};
    QPointer<QDialog> ligature_dialog_;
};

} // namespace hw::ui
