#pragma once

#include "hw/domain/result.hpp"
#include "hw/import/scan_import.hpp"
#include "hw/io/template_manifest.hpp"

#include <QObject>
#include <QThreadPool>
#include <QStringList>

#include <functional>
#include <stop_token>

namespace hw::ui {

struct ScanImportResult {
    io::TemplateManifest manifest;
    import::RegisteredScanBatch batch;
};

// Runs bounded file reads and OpenCV registration away from the GUI thread.
// Requests own their paths. The worker loads the manifest, reads scans, and delivers completion on this object's thread.
class ScanImportCoordinator final : public QObject {
    Q_OBJECT

public:
    using Completion = std::function<void(domain::Result<ScanImportResult>)>;

    explicit ScanImportCoordinator(QObject* parent = nullptr);
    ~ScanImportCoordinator() override;

    [[nodiscard]] bool request(QString manifest_path, QStringList image_paths,
                               Completion completion);
    void cancel();
    [[nodiscard]] bool is_busy() const noexcept;

signals:
    void busy_changed(bool busy);

private:
    QThreadPool pool_;
    std::stop_source stop_source_;
    Completion completion_;
    bool worker_running_{};
};

} // namespace hw::ui
