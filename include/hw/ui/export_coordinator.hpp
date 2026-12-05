#pragma once

#include "hw/engine/generator.hpp"
#include "hw/render/renderer.hpp"

#include <QObject>
#include <QThreadPool>

#include <cstddef>
#include <cstdint>
#include <stop_token>

namespace hw::ui {

enum class ExportFormat {
    svg,
    pdf,
    png,
};

struct ExportRequest {
    engine::GenerationResult generated;
    ExportFormat format{ExportFormat::svg};
    std::size_t page_index{};
    QString destination;
    unsigned int dpi{300U};
    render::RenderOptions options;
};

// One active export at a time. The renderer writes through QSaveFile and checks
// the stop token so cancellation never publishes a partial destination.
class ExportCoordinator final : public QObject {
    Q_OBJECT

public:
    explicit ExportCoordinator(QObject* parent = nullptr);
    ~ExportCoordinator() override;

    [[nodiscard]] bool start(ExportRequest request);
    void cancel();
    [[nodiscard]] bool is_busy() const noexcept;

signals:
    void busy_changed(bool busy);
    void export_started();
    void export_completed(const QString& destination);
    void export_failed(const QString& message);
    void export_cancelled();

private:
    void finish_export(std::uint64_t revision,
                       QString destination,
                       domain::Result<void> result);

    QThreadPool pool_;
    std::stop_source active_stop_source_;
    std::uint64_t revision_{};
    bool busy_{};
};

} // namespace hw::ui
