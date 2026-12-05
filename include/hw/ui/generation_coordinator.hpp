#pragma once

#include "hw/application/document_service.hpp"

#include <QObject>
#include <QThreadPool>

#include <cstdint>
#include <memory>
#include <optional>
#include <stop_token>

namespace hw::ui {

// GUI-thread-owned coordinator. It keeps at most one running and one latest
// pending request; workers only see immutable profile/settings/text values.
class GenerationCoordinator final : public QObject {
    Q_OBJECT

public:
    explicit GenerationCoordinator(QObject* parent = nullptr);
    ~GenerationCoordinator() override;

    void request(std::shared_ptr<const profile::ProfileSnapshot> profile,
                 std::string source_text,
                 engine::GenerationSettings settings);
    [[nodiscard]] bool restore_result(engine::GenerationResult result);
    [[nodiscard]] bool replace_current_scene(std::shared_ptr<const engine::Scene> scene);
    void cancel();

    [[nodiscard]] bool is_busy() const noexcept;
    [[nodiscard]] std::uint64_t current_revision() const noexcept;
    [[nodiscard]] const std::optional<engine::GenerationResult>& current_result() const noexcept;

signals:
    void busy_changed(bool busy);
    void generation_started(quint64 revision);
    void generation_completed(quint64 revision);
    void generation_failed(quint64 revision, const QString& message);
    void stale_result_discarded(quint64 revision);

private:
    void start_pending();
    void finish_request(std::uint64_t revision,
                        domain::Result<application::GenerateDocumentResponse> result);

    QThreadPool pool_;
    std::stop_source active_stop_source_;
    std::optional<application::GenerateDocumentRequest> pending_request_;
    std::optional<engine::GenerationResult> current_result_;
    std::uint64_t current_revision_{};
    bool worker_running_{};
};

} // namespace hw::ui
