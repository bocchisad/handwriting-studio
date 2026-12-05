#include "hw/ui/generation_coordinator.hpp"

#include <QMetaObject>
#include <QRunnable>

#include <limits>
#include <utility>

namespace hw::ui {

GenerationCoordinator::GenerationCoordinator(QObject* parent)
    : QObject{parent}
{
    pool_.setMaxThreadCount(1);
    pool_.setExpiryTimeout(-1);
}

GenerationCoordinator::~GenerationCoordinator()
{
    active_stop_source_.request_stop();
    pending_request_.reset();
    pool_.waitForDone();
}

void GenerationCoordinator::request(std::shared_ptr<const profile::ProfileSnapshot> profile,
                                    std::string source_text,
                                    engine::GenerationSettings settings)
{
    const bool was_busy = is_busy();
    if (current_revision_ == std::numeric_limits<std::uint64_t>::max()) {
        current_revision_ = 0U;
    }
    ++current_revision_;
    if (worker_running_) {
        active_stop_source_.request_stop();
    }
    pending_request_ = application::GenerateDocumentRequest{
        current_revision_, std::move(profile), std::move(source_text), settings};
    emit generation_started(static_cast<quint64>(current_revision_));
    if (!was_busy) {
        emit busy_changed(true);
    }
    if (!worker_running_) {
        start_pending();
    }
}

bool GenerationCoordinator::restore_result(engine::GenerationResult result)
{
    if (is_busy() || !result.scene) {
        return false;
    }
    if (current_revision_ == std::numeric_limits<std::uint64_t>::max()) {
        current_revision_ = 0U;
    }
    ++current_revision_;
    current_result_ = std::move(result);
    emit generation_completed(static_cast<quint64>(current_revision_));
    return true;
}

bool GenerationCoordinator::replace_current_scene(std::shared_ptr<const engine::Scene> scene)
{
    if (!current_result_ || !scene || is_busy()) return false;
    current_result_->scene = std::move(scene);
    return true;
}

void GenerationCoordinator::cancel()
{
    if (!is_busy()) {
        return;
    }
    if (current_revision_ == std::numeric_limits<std::uint64_t>::max()) {
        current_revision_ = 0U;
    }
    ++current_revision_;
    pending_request_.reset();
    active_stop_source_.request_stop();
}

bool GenerationCoordinator::is_busy() const noexcept
{
    return worker_running_ || pending_request_.has_value();
}

std::uint64_t GenerationCoordinator::current_revision() const noexcept
{
    return current_revision_;
}

const std::optional<engine::GenerationResult>& GenerationCoordinator::current_result() const noexcept
{
    return current_result_;
}

void GenerationCoordinator::start_pending()
{
    if (worker_running_ || !pending_request_) {
        return;
    }
    auto request = std::move(*pending_request_);
    pending_request_.reset();
    active_stop_source_ = std::stop_source{};
    const auto stop_token = active_stop_source_.get_token();
    const auto revision = request.revision;
    worker_running_ = true;
    pool_.start(QRunnable::create([this, request = std::move(request), stop_token, revision]() mutable {
        auto result = application::generate_document(std::move(request), stop_token);
        QMetaObject::invokeMethod(this,
                                  [this, revision, result = std::move(result)]() mutable {
                                      finish_request(revision, std::move(result));
                                  },
                                  Qt::QueuedConnection);
    }));
}

void GenerationCoordinator::finish_request(
    const std::uint64_t revision,
    domain::Result<application::GenerateDocumentResponse> result)
{
    worker_running_ = false;
    if (revision != current_revision_) {
        emit stale_result_discarded(static_cast<quint64>(revision));
    } else if (result) {
        current_result_ = std::move(result->generated);
        emit generation_completed(static_cast<quint64>(revision));
    } else if (result.error().code != domain::ErrorCode::operation_cancelled) {
        emit generation_failed(static_cast<quint64>(revision),
                               QString::fromStdString(result.error().message));
    }

    if (pending_request_) {
        start_pending();
        return;
    }
    active_stop_source_ = std::stop_source{};
    emit busy_changed(false);
}

} // namespace hw::ui
