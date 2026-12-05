#include "hw/ui/scan_import_coordinator.hpp"

#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QRunnable>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <new>
#include <string_view>
#include <utility>
#include <vector>

namespace hw::ui {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] Result<ScanImportResult> cancelled_result()
{
    return std::unexpected{make_error(ErrorCode::operation_cancelled,
                                      "scan registration was cancelled")};
}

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

[[nodiscard]] Result<ScanImportResult> read_and_register(
    const QString& manifest_path, const QStringList& image_paths,
    const std::stop_token stop_token)
{
    if (stop_token.stop_requested()) return cancelled_result();
    auto manifest = io::load_template_manifest(filesystem_path(manifest_path));
    if (!manifest) return std::unexpected{manifest.error()};
    if (stop_token.stop_requested()) return cancelled_result();
    if (image_paths.isEmpty() || image_paths.size() > static_cast<qsizetype>(manifest->pages.size())) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scan path count must match one or more template pages")};
    }

    const import::ScanImportLimits limits;
    std::size_t batch_encoded_bytes{};
    std::vector<import::ScanImage> images;
    try {
        images.reserve(static_cast<std::size_t>(image_paths.size()));
        for (const auto& image_path : image_paths) {
            if (stop_token.stop_requested()) return cancelled_result();
            const QFileInfo info{image_path};
            if (!info.exists() || info.size() <= 0) {
                return std::unexpected{make_error(ErrorCode::io_error,
                    "scan file is missing or empty: " + info.fileName().toUtf8().toStdString())};
            }
            const auto file_bytes = static_cast<std::uint64_t>(info.size());
            if (file_bytes > limits.max_encoded_bytes) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                    "scan file exceeds the 32 MiB byte limit: " + info.fileName().toUtf8().toStdString())};
            }
            if (file_bytes > static_cast<std::uint64_t>(limits.max_batch_encoded_bytes -
                                                        std::min(batch_encoded_bytes,
                                                                 limits.max_batch_encoded_bytes))) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "scan batch exceeds the 64 MiB encoded byte limit")};
            }

            QFile file{image_path};
            if (!file.open(QIODevice::ReadOnly)) {
                return std::unexpected{make_error(ErrorCode::io_error,
                    "cannot read scan file " + info.fileName().toUtf8().toStdString() + ": " +
                    file.errorString().toUtf8().toStdString())};
            }
            const qint64 read_limit = static_cast<qint64>(limits.max_encoded_bytes) + 1;
            const QByteArray encoded = file.read(read_limit);
            if (encoded.size() != info.size() || encoded.size() <= 0 ||
                static_cast<std::uint64_t>(encoded.size()) > limits.max_encoded_bytes) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                    "scan file changed while reading or exceeds the 32 MiB byte limit: " +
                    info.fileName().toUtf8().toStdString())};
            }
            const auto encoded_size = static_cast<std::size_t>(encoded.size());
            if (encoded_size > limits.max_batch_encoded_bytes - batch_encoded_bytes) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "scan batch exceeds the 64 MiB encoded byte limit")};
            }
            batch_encoded_bytes += encoded_size;
            const auto* begin = reinterpret_cast<const std::uint8_t*>(encoded.constData());
            images.push_back(import::ScanImage{
                .source_name = image_path.toUtf8().toStdString(),
                .encoded_bytes = std::vector<std::uint8_t>{begin, begin + encoded_size},
            });
        }
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to read the scan batch")};
    }

    if (stop_token.stop_requested()) return cancelled_result();
    auto registered = import::register_scan_pages(*manifest, images, limits, stop_token);
    if (!registered) return std::unexpected{registered.error()};
    return ScanImportResult{std::move(*manifest), std::move(*registered)};
}

} // namespace

ScanImportCoordinator::ScanImportCoordinator(QObject* parent)
    : QObject{parent}
{
    pool_.setMaxThreadCount(1);
    pool_.setExpiryTimeout(-1);
}

ScanImportCoordinator::~ScanImportCoordinator()
{
    cancel();
    pool_.waitForDone();
}

bool ScanImportCoordinator::request(QString manifest_path, QStringList image_paths,
                                    Completion completion)
{
    if (worker_running_ || manifest_path.isEmpty() || image_paths.isEmpty() || !completion) return false;
    stop_source_ = std::stop_source{};
    const auto stop_token = stop_source_.get_token();
    completion_ = std::move(completion);
    worker_running_ = true;
    emit busy_changed(true);
    try {
        pool_.start(QRunnable::create([this, manifest_path = std::move(manifest_path),
                                       image_paths = std::move(image_paths), stop_token]() mutable {
            auto result = read_and_register(manifest_path, image_paths, stop_token);
            if (stop_token.stop_requested()) result = cancelled_result();
            QMetaObject::invokeMethod(this,
                [this, stop_token, result = std::move(result)]() mutable {
                    worker_running_ = false;
                    stop_source_ = std::stop_source{};
                    emit busy_changed(false);
                    auto completion = std::move(completion_);
                    if (stop_token.stop_requested()) result = cancelled_result();
                    if (completion) completion(std::move(result));
                }, Qt::QueuedConnection);
        }));
    } catch (const std::bad_alloc&) {
        worker_running_ = false;
        completion_ = {};
        emit busy_changed(false);
        return false;
    }
    return true;
}

void ScanImportCoordinator::cancel()
{
    if (worker_running_) stop_source_.request_stop();
}

bool ScanImportCoordinator::is_busy() const noexcept
{
    return worker_running_;
}

} // namespace hw::ui
