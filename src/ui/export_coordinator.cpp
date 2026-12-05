#include "hw/ui/export_coordinator.hpp"

#include <QMetaObject>
#include <QRunnable>

#include <utility>

namespace hw::ui {

ExportCoordinator::ExportCoordinator(QObject* parent)
    : QObject{parent}
{
    pool_.setMaxThreadCount(1);
    pool_.setExpiryTimeout(-1);
}

ExportCoordinator::~ExportCoordinator()
{
    active_stop_source_.request_stop();
    pool_.waitForDone();
}

bool ExportCoordinator::start(ExportRequest request)
{
    if (busy_ || !request.generated.scene || !request.generated.export_allowed ||
        request.destination.isEmpty()) {
        return false;
    }
    ++revision_;
    busy_ = true;
    active_stop_source_ = std::stop_source{};
    const auto stop_token = active_stop_source_.get_token();
    const auto revision = revision_;
    const QString destination = request.destination;
    emit busy_changed(true);
    emit export_started();
    pool_.start(QRunnable::create([this, request = std::move(request), stop_token,
                                   revision, destination]() mutable {
        domain::Result<void> result;
        switch (request.format) {
        case ExportFormat::svg:
            result = render::export_svg(request.generated, request.page_index,
                                        request.destination, request.options, stop_token);
            break;
        case ExportFormat::pdf:
            result = render::export_pdf(request.generated, request.destination,
                                        request.options, stop_token);
            break;
        case ExportFormat::png:
            result = render::export_png(request.generated, request.page_index,
                                        request.destination, request.dpi,
                                        request.options, stop_token);
            break;
        }
        QMetaObject::invokeMethod(this,
                                  [this, revision, destination, result = std::move(result)]() mutable {
                                      finish_export(revision, destination, std::move(result));
                                  },
                                  Qt::QueuedConnection);
    }));
    return true;
}

void ExportCoordinator::cancel()
{
    if (busy_) {
        ++revision_;
        active_stop_source_.request_stop();
    }
}

bool ExportCoordinator::is_busy() const noexcept
{
    return busy_;
}

void ExportCoordinator::finish_export(const std::uint64_t revision,
                                      QString destination,
                                      domain::Result<void> result)
{
    busy_ = false;
    active_stop_source_ = std::stop_source{};
    if (revision != revision_ || (!result && result.error().code == domain::ErrorCode::operation_cancelled)) {
        emit export_cancelled();
    } else if (result) {
        emit export_completed(destination);
    } else {
        emit export_failed(QString::fromStdString(result.error().message));
    }
    emit busy_changed(false);
}

} // namespace hw::ui
