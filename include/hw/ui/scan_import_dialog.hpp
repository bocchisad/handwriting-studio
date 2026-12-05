#pragma once

#include "hw/application/scan_import_session.hpp"
#include "hw/import/scan_import.hpp"
#include "hw/io/template_manifest.hpp"

#include <QDialog>

#include <memory>
#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;

namespace hw::ui {

class ScanImportDialog final : public QDialog {
    Q_OBJECT

public:
    ScanImportDialog(std::shared_ptr<const profile::ProfileSnapshot> target_profile,
                     io::TemplateManifest manifest, import::RegisteredScanBatch batch,
                     QWidget* parent = nullptr);
    ~ScanImportDialog() override;

    [[nodiscard]] const std::optional<profile::ProfileSnapshot>& imported_draft() const noexcept;
    [[nodiscard]] std::optional<profile::ProfileSnapshot> take_imported_draft();

    static void create_template_sheet(QWidget* parent,
                                      const profile::ProfileSnapshot& source_profile);

private:
    struct CellReview;

    void build_ui();
    void rebuild_cell_list();
    void select_cell(int row);
    void save_current_controls();
    void load_current_controls();
    void update_conflict_controls();
    void update_candidate_preview();
    void revectorize_current();
    void skip_current();
    void apply_reviewed_batch();
    [[nodiscard]] import::RegisteredPage* current_page() noexcept;
    [[nodiscard]] const import::RegisteredPage* current_page() const noexcept;

    std::shared_ptr<const profile::ProfileSnapshot> target_profile_;
    io::TemplateManifest manifest_;
    import::RegisteredScanBatch batch_;
    std::vector<CellReview> cells_;
    std::optional<profile::ProfileSnapshot> imported_draft_;
    int current_cell_index_{-1};
    bool loading_controls_{};
    QLabel* profile_mismatch_label_{};
    QLabel* missing_pages_label_{};
    QComboBox* page_selector_{};
    QListWidget* cell_list_{};
    QLabel* preview_{};
    QLabel* candidate_status_{};
    QLineEdit* glyph_key_{};
    QComboBox* mode_selector_{};
    QSpinBox* threshold_{};
    QDoubleSpinBox* simplification_{};
    QSpinBox* crop_x_{};
    QSpinBox* crop_y_{};
    QSpinBox* crop_width_{};
    QSpinBox* crop_height_{};
    QDoubleSpinBox* baseline_{};
    QDoubleSpinBox* advance_{};
    QCheckBox* skip_cell_{};
    QComboBox* import_action_{};
    QComboBox* existing_variant_{};
    QCheckBox* replacement_confirmed_{};
    QPushButton* revectorize_button_{};
    QPushButton* skip_button_{};
};

} // namespace hw::ui
