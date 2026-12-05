#include "hw/io/archive.hpp"

#include "hw/unicode/text.hpp"

#ifdef HW_ENABLE_IO_TEST_HOOKS
#include "archive_test_hooks.hpp"
#endif

#include <zip.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <new>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace hw::io {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

constexpr std::size_t kReadChunkBytes = 16U * 1024U;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] bool safe_relative_name(const std::string_view name) noexcept
{
    if (name.empty() || name.find('\0') != std::string_view::npos || name.front() == '/' ||
        name.front() == '\\' || name.find('\\') != std::string_view::npos ||
        name.find(':') != std::string_view::npos || name.back() == '/') {
        return false;
    }
    std::size_t start = 0;
    while (start < name.size()) {
        const std::size_t end = name.find('/', start);
        const std::size_t stop = end == std::string_view::npos ? name.size() : end;
        const std::string_view component = name.substr(start, stop - start);
        if (component.empty() || component == "." || component == "..") {
            return false;
        }
        start = stop + 1U;
    }
    return true;
}

[[nodiscard]] std::string path_utf8(const std::filesystem::path& path)
{
    const auto encoded = path.u8string();
    return {reinterpret_cast<const char*>(encoded.data()), encoded.size()};
}

[[nodiscard]] Result<std::string> normalized_name(const std::string_view name)
{
    if (!safe_relative_name(name)) {
        return std::unexpected{make_error(ErrorCode::invalid_archive,
                                          "unsafe archive entry name: " + std::string{name})};
    }
    return unicode::normalize_nfc(name);
}

struct ZipDeleter {
    void operator()(zip_t* archive) const noexcept
    {
        if (archive != nullptr) {
            zip_discard(archive);
        }
    }
};

struct ZipFileDeleter {
    void operator()(zip_file_t* file) const noexcept
    {
        if (file != nullptr) {
            static_cast<void>(zip_fclose(file));
        }
    }
};

class StagingFile final {
  public:
#ifdef _WIN32
    StagingFile(std::filesystem::path path, HANDLE handle)
        : path_{std::move(path)}, handle_{handle} {}
#else
    StagingFile(std::filesystem::path path, const int descriptor)
        : path_{std::move(path)}, descriptor_{descriptor} {}
#endif

    ~StagingFile() {
        close_handle();
        if (active_) {
            std::error_code ignored;
            std::filesystem::remove(path_, ignored);
        }
    }

    StagingFile(const StagingFile &) = delete;
    StagingFile &operator=(const StagingFile &) = delete;
    StagingFile(StagingFile &&other) noexcept
        : path_{std::move(other.path_)}, active_{std::exchange(other.active_, false)}
#ifdef _WIN32
          ,
          handle_{std::exchange(other.handle_, INVALID_HANDLE_VALUE)}
#else
          ,
          descriptor_{std::exchange(other.descriptor_, -1)}
#endif
    {
    }
    StagingFile &operator=(StagingFile &&) = delete;

    [[nodiscard]] const std::filesystem::path &path() const noexcept {
        return path_;
    }
    void release() noexcept {
        active_ = false;
    }

    [[nodiscard]] Result<std::uint64_t> size() const {
#ifdef _WIN32
        LARGE_INTEGER file_size{};
        if (GetFileSizeEx(handle_, &file_size) == 0 || file_size.QuadPart < 0) {
            return std::unexpected{
                make_error(ErrorCode::io_error, "cannot inspect staged file handle")};
        }
        return static_cast<std::uint64_t>(file_size.QuadPart);
#else
        struct stat info{};
        if (::fstat(descriptor_, &info) != 0 || info.st_size < 0) {
            return std::unexpected{
                make_error(ErrorCode::io_error, "cannot inspect staged file handle")};
        }
        return static_cast<std::uint64_t>(info.st_size);
#endif
    }

    [[nodiscard]] Result<std::size_t> read_at(const std::uint64_t offset,
                                              const std::span<std::byte> bytes) const {
        if (bytes.empty()) {
            return 0U;
        }
#ifdef _WIN32
        if (offset > static_cast<std::uint64_t>(std::numeric_limits<LONGLONG>::max())) {
            return std::unexpected{
                make_error(ErrorCode::io_error, "staged file offset is out of range")};
        }
        LARGE_INTEGER position{};
        position.QuadPart = static_cast<LONGLONG>(offset);
        if (SetFilePointerEx(handle_, position, nullptr, FILE_BEGIN) == 0) {
            return std::unexpected{
                make_error(ErrorCode::io_error, "cannot seek staged file handle")};
        }
        const DWORD request = static_cast<DWORD>(std::min<std::size_t>(bytes.size(), MAXDWORD));
        DWORD read{};
        if (ReadFile(handle_, bytes.data(), request, &read, nullptr) == 0) {
            return std::unexpected{
                make_error(ErrorCode::io_error, "cannot read staged file handle")};
        }
        return static_cast<std::size_t>(read);
#else
        if (offset > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())) {
            return std::unexpected{
                make_error(ErrorCode::io_error, "staged file offset is out of range")};
        }
        const std::size_t request = std::min<std::size_t>(
            bytes.size(), static_cast<std::size_t>(std::numeric_limits<ssize_t>::max()));
        ssize_t read{};
        do {
            read = ::pread(descriptor_, bytes.data(), request, static_cast<off_t>(offset));
        } while (read < 0 && errno == EINTR);
        if (read < 0) {
            return std::unexpected{
                make_error(ErrorCode::io_error, "cannot read staged file handle")};
        }
        return static_cast<std::size_t>(read);
#endif
    }

    [[nodiscard]] Result<void> write_at(const std::uint64_t offset,
                                        const std::span<const std::byte> bytes) {
        std::size_t written_total = 0U;
        while (written_total < bytes.size()) {
#ifdef _WIN32
            const std::uint64_t position_value = offset + written_total;
            if (position_value > static_cast<std::uint64_t>(std::numeric_limits<LONGLONG>::max())) {
                return std::unexpected{
                    make_error(ErrorCode::io_error, "staged file offset is out of range")};
            }
            LARGE_INTEGER position{};
            position.QuadPart = static_cast<LONGLONG>(position_value);
            if (SetFilePointerEx(handle_, position, nullptr, FILE_BEGIN) == 0) {
                return std::unexpected{
                    make_error(ErrorCode::io_error, "cannot seek staged file handle")};
            }
            const DWORD request =
                static_cast<DWORD>(std::min<std::size_t>(bytes.size() - written_total, MAXDWORD));
            DWORD written{};
            if (WriteFile(handle_, bytes.data() + written_total, request, &written, nullptr) == 0 ||
                written == 0U) {
                return std::unexpected{
                    make_error(ErrorCode::io_error, "cannot write staged file handle")};
            }
            written_total += static_cast<std::size_t>(written);
#else
            const std::uint64_t position_value = offset + written_total;
            if (position_value > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())) {
                return std::unexpected{
                    make_error(ErrorCode::io_error, "staged file offset is out of range")};
            }
            const std::size_t request = std::min<std::size_t>(
                bytes.size() - written_total,
                static_cast<std::size_t>(std::numeric_limits<ssize_t>::max()));
            const ssize_t written = ::pwrite(descriptor_, bytes.data() + written_total, request,
                                             static_cast<off_t>(position_value));
            if (written < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return std::unexpected{
                    make_error(ErrorCode::io_error, "cannot write staged file handle")};
            }
            if (written == 0) {
                return std::unexpected{
                    make_error(ErrorCode::io_error, "staged file write made no progress")};
            }
            written_total += static_cast<std::size_t>(written);
#endif
        }
        return {};
    }

    [[nodiscard]] Result<void> truncate() {
#ifdef _WIN32
        LARGE_INTEGER position{};
        if (SetFilePointerEx(handle_, position, nullptr, FILE_BEGIN) == 0 ||
            SetEndOfFile(handle_) == 0) {
            return std::unexpected{
                make_error(ErrorCode::io_error, "cannot truncate staged file handle")};
        }
#else
        if (::ftruncate(descriptor_, 0) != 0) {
            return std::unexpected{
                make_error(ErrorCode::io_error, "cannot truncate staged file handle")};
        }
#endif
        return {};
    }

    [[nodiscard]] Result<void> flush() const {
#ifdef _WIN32
        if (FlushFileBuffers(handle_) == 0) {
            return std::unexpected{
                make_error(ErrorCode::io_error, "cannot flush staged file handle")};
        }
#else
        if (::fsync(descriptor_) != 0) {
            return std::unexpected{
                make_error(ErrorCode::io_error, "cannot flush staged file handle")};
        }
#endif
        return {};
    }

    [[nodiscard]] Result<bool> still_names_open_file() const {
#ifdef _WIN32
        HANDLE named_handle = CreateFileW(
            path_.c_str(), FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (named_handle == INVALID_HANDLE_VALUE) {
            return false;
        }
        BY_HANDLE_FILE_INFORMATION opened_info{};
        BY_HANDLE_FILE_INFORMATION named_info{};
        const BOOL opened_ok = GetFileInformationByHandle(handle_, &opened_info);
        const BOOL named_ok = GetFileInformationByHandle(named_handle, &named_info);
        CloseHandle(named_handle);
        if (opened_ok == 0 || named_ok == 0 ||
            (named_info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U) {
            return false;
        }
        return opened_info.dwVolumeSerialNumber == named_info.dwVolumeSerialNumber &&
               opened_info.nFileIndexHigh == named_info.nFileIndexHigh &&
               opened_info.nFileIndexLow == named_info.nFileIndexLow;
#else
        struct stat opened_info{};
        struct stat named_info{};
        if (::fstat(descriptor_, &opened_info) != 0 || ::lstat(path_.c_str(), &named_info) != 0 ||
            !S_ISREG(named_info.st_mode)) {
            return false;
        }
        return opened_info.st_dev == named_info.st_dev && opened_info.st_ino == named_info.st_ino;
#endif
    }

  private:
    void close_handle() noexcept {
#ifdef _WIN32
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
        }
#else
        if (descriptor_ >= 0) {
            static_cast<void>(::close(descriptor_));
            descriptor_ = -1;
        }
#endif
    }

    std::filesystem::path path_;
    bool active_{true};
#ifdef _WIN32
    HANDLE handle_{INVALID_HANDLE_VALUE};
#else
    int descriptor_{-1};
#endif
};

[[nodiscard]] Result<StagingFile> reserve_temporary_path(const std::filesystem::path &destination) {
    static std::atomic<std::uint64_t> serial{};
    auto parent = destination.parent_path();
    if (parent.empty()) {
        parent = ".";
    }
    for (int attempt = 0; attempt < 64; ++attempt) {
        const auto id = serial.fetch_add(1U, std::memory_order_relaxed);
        std::filesystem::path candidate_name{u8"."};
        candidate_name += destination.filename();
        candidate_name += std::filesystem::path{".tmp." + std::to_string(id)};
        const auto candidate = parent / candidate_name;
#ifdef _WIN32
        HANDLE handle = CreateFileW(candidate.c_str(), GENERIC_READ | GENERIC_WRITE | DELETE,
                                    FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (handle != INVALID_HANDLE_VALUE) {
            return StagingFile{candidate, handle};
        }
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) {
            return std::unexpected{
                make_error(ErrorCode::io_error, "cannot create project staging file")};
        }
#else
        int flags = O_CREAT | O_EXCL | O_RDWR;
#ifdef O_CLOEXEC
        flags |= O_CLOEXEC;
#endif
#ifdef O_NOFOLLOW
        flags |= O_NOFOLLOW;
#endif
        const int descriptor = ::open(candidate.c_str(), flags, S_IRUSR | S_IWUSR);
        if (descriptor >= 0) {
            return StagingFile{candidate, descriptor};
        }
        if (errno != EEXIST) {
            return std::unexpected{
                make_error(ErrorCode::io_error,
                           "cannot create project staging file: " +
                               std::error_code{errno, std::generic_category()}.message())};
        }
#endif
    }
    return std::unexpected{
        make_error(ErrorCode::io_error, "cannot reserve a unique project staging file")};
}

struct StagingZipSource final {
    StagingZipSource(StagingFile &staging_file, const std::size_t maximum_size)
        : file{&staging_file}, max_size{maximum_size} {
        zip_error_init(&error);
    }

    ~StagingZipSource() {
        zip_error_fini(&error);
    }

    StagingZipSource(const StagingZipSource &) = delete;
    StagingZipSource &operator=(const StagingZipSource &) = delete;

    StagingFile *file;
    std::size_t max_size;
    std::uint64_t read_offset{};
    std::uint64_t write_offset{};
    zip_error_t error{};
    bool removed{};
    bool compressed_size_limit_exceeded{};
};

void set_source_error(StagingZipSource &source, const int error_code) noexcept {
    zip_error_set(&source.error, error_code, 0);
}

zip_int64_t staging_zip_source_callback(void *const user_data, void *const data,
                                        const zip_uint64_t length,
                                        const zip_source_cmd_t command) noexcept {
    auto &source = *static_cast<StagingZipSource *>(user_data);
    try {
        switch (command) {
        case ZIP_SOURCE_OPEN:
            source.read_offset = 0U;
            return 0;
        case ZIP_SOURCE_READ: {
            const auto file_size = source.file->size();
            if (!file_size) {
                set_source_error(source, ZIP_ER_READ);
                return -1;
            }
            if (source.read_offset >= *file_size || length == 0U) {
                return 0;
            }
            const std::uint64_t available = *file_size - source.read_offset;
            const std::uint64_t requested = std::min<std::uint64_t>(length, available);
            if (requested > std::numeric_limits<std::size_t>::max() ||
                requested > static_cast<std::uint64_t>(std::numeric_limits<zip_int64_t>::max())) {
                set_source_error(source, ZIP_ER_READ);
                return -1;
            }
            const auto count = static_cast<std::size_t>(requested);
            auto read = source.file->read_at(
                source.read_offset, std::span<std::byte>{static_cast<std::byte *>(data), count});
            if (!read) {
                set_source_error(source, ZIP_ER_READ);
                return -1;
            }
            source.read_offset += *read;
            return static_cast<zip_int64_t>(*read);
        }
        case ZIP_SOURCE_CLOSE:
            return 0;
        case ZIP_SOURCE_STAT: {
            if (length < sizeof(zip_stat_t)) {
                set_source_error(source, ZIP_ER_INVAL);
                return -1;
            }
            const auto file_size = source.file->size();
            if (!file_size) {
                set_source_error(source, ZIP_ER_READ);
                return -1;
            }
            auto &stat = *static_cast<zip_stat_t *>(data);
            zip_stat_init(&stat);
            stat.size = *file_size;
            stat.valid = ZIP_STAT_SIZE;
            return static_cast<zip_int64_t>(sizeof(zip_stat_t));
        }
        case ZIP_SOURCE_ERROR:
            return zip_error_to_data(&source.error, data, length);
        case ZIP_SOURCE_FREE:
            return 0;
        case ZIP_SOURCE_SEEK: {
            const auto file_size = source.file->size();
            if (!file_size ||
                *file_size > static_cast<std::uint64_t>(std::numeric_limits<zip_int64_t>::max())) {
                set_source_error(source, ZIP_ER_SEEK);
                return -1;
            }
            const zip_int64_t offset = zip_source_seek_compute_offset(
                source.read_offset, *file_size, data, length, &source.error);
            if (offset < 0) {
                return -1;
            }
            source.read_offset = static_cast<std::uint64_t>(offset);
            return 0;
        }
        case ZIP_SOURCE_TELL:
            if (source.read_offset >
                static_cast<std::uint64_t>(std::numeric_limits<zip_int64_t>::max())) {
                set_source_error(source, ZIP_ER_TELL);
                return -1;
            }
            return static_cast<zip_int64_t>(source.read_offset);
        case ZIP_SOURCE_BEGIN_WRITE: {
            const auto truncated = source.file->truncate();
            if (!truncated) {
                set_source_error(source, ZIP_ER_WRITE);
                return -1;
            }
            source.write_offset = 0U;
            source.removed = false;
            return 0;
        }
        case ZIP_SOURCE_COMMIT_WRITE: {
            const auto flushed = source.file->flush();
            if (!flushed) {
                set_source_error(source, ZIP_ER_WRITE);
                return -1;
            }
            return 0;
        }
        case ZIP_SOURCE_ROLLBACK_WRITE: {
            const auto truncated = source.file->truncate();
            if (!truncated) {
                set_source_error(source, ZIP_ER_WRITE);
                return -1;
            }
            source.write_offset = 0U;
            return 0;
        }
        case ZIP_SOURCE_WRITE: {
            if (source.write_offset > source.max_size ||
                length > source.max_size - source.write_offset) {
                source.compressed_size_limit_exceeded = true;
                set_source_error(source, ZIP_ER_WRITE);
                return -1;
            }
            if (length > std::numeric_limits<std::size_t>::max() ||
                length > static_cast<zip_uint64_t>(std::numeric_limits<zip_int64_t>::max())) {
                set_source_error(source, ZIP_ER_WRITE);
                return -1;
            }
            const auto count = static_cast<std::size_t>(length);
            auto written = source.file->write_at(
                source.write_offset,
                std::span<const std::byte>{static_cast<const std::byte *>(data), count});
            if (!written) {
                set_source_error(source, ZIP_ER_WRITE);
                return -1;
            }
            source.write_offset += length;
            return static_cast<zip_int64_t>(length);
        }
        case ZIP_SOURCE_SEEK_WRITE: {
            const auto file_size = source.file->size();
            if (!file_size ||
                *file_size > static_cast<std::uint64_t>(std::numeric_limits<zip_int64_t>::max())) {
                set_source_error(source, ZIP_ER_SEEK);
                return -1;
            }
            const zip_int64_t offset = zip_source_seek_compute_offset(
                source.write_offset, *file_size, data, length, &source.error);
            if (offset < 0) {
                return -1;
            }
            source.write_offset = static_cast<std::uint64_t>(offset);
            return 0;
        }
        case ZIP_SOURCE_TELL_WRITE:
            if (source.write_offset >
                static_cast<std::uint64_t>(std::numeric_limits<zip_int64_t>::max())) {
                set_source_error(source, ZIP_ER_TELL);
                return -1;
            }
            return static_cast<zip_int64_t>(source.write_offset);
        case ZIP_SOURCE_SUPPORTS:
            return ZIP_SOURCE_SUPPORTS_WRITABLE |
                   ZIP_SOURCE_MAKE_COMMAND_BITMASK(ZIP_SOURCE_SUPPORTS_REOPEN);
        case ZIP_SOURCE_REMOVE: {
            const auto truncated = source.file->truncate();
            if (!truncated) {
                set_source_error(source, ZIP_ER_REMOVE);
                return -1;
            }
            source.removed = true;
            return 0;
        }
        case ZIP_SOURCE_ACCEPT_EMPTY:
            return 0;
        case ZIP_SOURCE_SUPPORTS_REOPEN:
            return 1;
        default:
            set_source_error(source, ZIP_ER_OPNOTSUPP);
            return -1;
        }
    } catch (const std::bad_alloc &) {
        set_source_error(source, ZIP_ER_MEMORY);
        return -1;
    } catch (...) {
        set_source_error(source, ZIP_ER_INTERNAL);
        return -1;
    }
}

[[nodiscard]] Result<void>
write_zip_archive_to_staging_file(StagingFile &staging, const std::span<const ArchiveEntry> entries,
                                  const ArchiveLimits &limits) {
    try {
        StagingZipSource source_context{staging, limits.max_compressed_bytes};
        zip_error_t open_error{};
        zip_error_init(&open_error);
        zip_source_t *source =
            zip_source_function_create(staging_zip_source_callback, &source_context, &open_error);
        if (source == nullptr) {
            const std::string message = zip_error_strerror(&open_error);
            zip_error_fini(&open_error);
            return std::unexpected{
                make_error(ErrorCode::io_error, "cannot create ZIP staging source: " + message)};
        }
        zip_t *raw = zip_open_from_source(source, ZIP_CREATE | ZIP_TRUNCATE, &open_error);
        if (raw == nullptr) {
            zip_source_free(source);
            const std::string message = zip_error_strerror(&open_error);
            zip_error_fini(&open_error);
            return std::unexpected{make_error(
                ErrorCode::io_error, "cannot open ZIP staging handle (libzip " + message + ")")};
        }
        zip_error_fini(&open_error);
        std::unique_ptr<zip_t, ZipDeleter> archive{raw};
        for (const auto &entry : entries) {
            zip_source_t *member =
                zip_source_buffer(archive.get(), entry.bytes.data(), entry.bytes.size(), 0);
            if (member == nullptr) {
                return std::unexpected{
                    make_error(ErrorCode::io_error, "cannot allocate ZIP member source")};
            }
            if (zip_file_add(archive.get(), entry.name.c_str(), member, ZIP_FL_ENC_UTF_8) < 0) {
                zip_source_free(member);
                return std::unexpected{
                    make_error(ErrorCode::io_error, "cannot add ZIP member: " + entry.name)};
            }
        }
        if (zip_close(archive.get()) != 0) {
            const std::string message = zip_strerror(archive.get());
            if (source_context.compressed_size_limit_exceeded) {
                return std::unexpected{make_error(
                    ErrorCode::resource_limit,
                    "compressed archive exceeds configured limit")};
            }
            return std::unexpected{
                make_error(ErrorCode::io_error, "cannot finalize ZIP archive: " + message)};
        }
        archive.release();
        if (source_context.removed) {
            return std::unexpected{
                make_error(ErrorCode::invalid_archive, "an empty ZIP archive cannot be saved")};
        }
        const auto compressed_size = staging.size();
        if (!compressed_size) {
            return std::unexpected{compressed_size.error()};
        }
        if (*compressed_size > limits.max_compressed_bytes) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "compressed archive exceeds configured limit")};
        }
        return {};
    } catch (const std::bad_alloc &) {
        return std::unexpected{
            make_error(ErrorCode::resource_limit, "not enough memory while writing ZIP archive")};
    }
}

[[nodiscard]] Result<void> atomic_replace(const std::filesystem::path& staged,
                                          const std::filesystem::path& destination)
{
#ifdef _WIN32
    if (MoveFileExW(staged.c_str(), destination.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot atomically replace project file (Windows error " +
                                              std::to_string(GetLastError()) + ")")};
    }
#else
    if (::rename(staged.c_str(), destination.c_str()) != 0) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot atomically replace project file: " +
                                              std::error_code{errno, std::generic_category()}.message())};
    }
    auto parent = destination.parent_path();
    if (parent.empty()) {
        parent = ".";
    }
    const int directory = ::open(parent.c_str(), O_RDONLY);
    if (directory >= 0) {
        static_cast<void>(::fsync(directory));
        static_cast<void>(::close(directory));
    }
#endif
    return {};
}

[[nodiscard]] Result<void> validate_entries(const std::span<const ArchiveEntry> entries,
                                             const ArchiveLimits& limits)
{
    if (entries.size() > limits.max_entries) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "archive entry count exceeds configured limit")};
    }
    std::set<std::string> names;
    std::set<std::string> folded;
    std::size_t expanded = 0;
    for (const auto& entry : entries) {
        const auto normalized = normalized_name(entry.name);
        if (!normalized) {
            return std::unexpected{normalized.error()};
        }
        if (*normalized != entry.name) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                                              "archive entry names must use canonical NFC UTF-8")};
        }
        const auto folded_name = unicode::case_fold(*normalized);
        if (!folded_name) {
            return std::unexpected{folded_name.error()};
        }
        if (!names.insert(*normalized).second || !folded.insert(*folded_name).second) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                                              "duplicate or case-fold-colliding archive entry name")};
        }
        if (entry.bytes.size() > limits.max_entry_bytes ||
            entry.bytes.size() > limits.max_expanded_bytes - expanded) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "archive entry or total expanded bytes exceed configured limit")};
        }
        expanded += entry.bytes.size();
    }
    return {};
}

} // namespace

Result<std::vector<ArchiveEntry>> read_zip_archive(const std::filesystem::path& path,
                                                    const ArchiveLimits& limits)
{
    try {
        std::error_code error;
        const auto status = std::filesystem::symlink_status(path, error);
        if (error || std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status)) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                                              "archive source must be a non-symlink regular file")};
        }
        const auto size = std::filesystem::file_size(path, error);
        if (error) {
            return std::unexpected{make_error(ErrorCode::io_error,
                                              "cannot inspect archive size: " + error.message())};
        }
        if (size > limits.max_compressed_bytes) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "compressed archive exceeds configured limit")};
        }
        int zip_error{};
        zip_t* raw = zip_open(path_utf8(path).c_str(), ZIP_RDONLY, &zip_error);
        if (raw == nullptr) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                                              "cannot open ZIP archive (libzip error " +
                                                  std::to_string(zip_error) + ")")};
        }
        std::unique_ptr<zip_t, ZipDeleter> archive{raw};
        const zip_int64_t raw_count = zip_get_num_entries(archive.get(), 0);
        if (raw_count < 0 || static_cast<std::uint64_t>(raw_count) > limits.max_entries) {
            return std::unexpected{make_error(raw_count < 0 ? ErrorCode::invalid_archive : ErrorCode::resource_limit,
                                              "archive entry count is invalid or exceeds configured limit")};
        }
        std::vector<ArchiveEntry> result;
        std::set<std::string> normalized_names;
        std::set<std::string> folded_names;
        std::size_t declared_total = 0;
        std::size_t actual_total = 0;
        for (zip_uint64_t index = 0; index < static_cast<zip_uint64_t>(raw_count); ++index) {
            zip_stat_t stat;
            zip_stat_init(&stat);
            if (zip_stat_index(archive.get(), index, ZIP_FL_ENC_RAW, &stat) != 0 ||
                (stat.valid & ZIP_STAT_NAME) == 0U || (stat.valid & ZIP_STAT_SIZE) == 0U ||
                (stat.valid & ZIP_STAT_COMP_SIZE) == 0U) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                  "archive has an incomplete central-directory entry")};
            }
            const std::string name{stat.name};
            const bool is_directory = !name.empty() && name.back() == '/';
            zip_uint8_t operating_system{};
            zip_uint32_t attributes{};
            if (zip_file_get_external_attributes(archive.get(), index, 0, &operating_system, &attributes) == 0 &&
                operating_system == ZIP_OPSYS_UNIX) {
                constexpr std::uint32_t type_mask = 0170000U;
                constexpr std::uint32_t symlink_type = 0120000U;
                constexpr std::uint32_t directory_type = 0040000U;
                constexpr std::uint32_t regular_type = 0100000U;
                const std::uint32_t type = (attributes >> 16U) & type_mask;
                if (type == symlink_type ||
                    (type != 0U && type != directory_type && type != regular_type)) {
                    return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                      "archive contains a symlink or non-regular entry")};
                }
            }
            if (stat.encryption_method != ZIP_EM_NONE) {
                return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                                  "encrypted archive entries are unsupported")};
            }
            std::string checked_name = name;
            if (is_directory && !checked_name.empty()) {
                checked_name.pop_back();
            }
            const auto normalized = normalized_name(checked_name);
            if (!normalized) {
                return std::unexpected{normalized.error()};
            }
            const auto folded = unicode::case_fold(*normalized);
            if (!folded) {
                return std::unexpected{folded.error()};
            }
            if (!normalized_names.insert(*normalized).second || !folded_names.insert(*folded).second) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                  "duplicate or case-fold-colliding archive entry name")};
            }
            if (stat.size > limits.max_entry_bytes || stat.size > limits.max_expanded_bytes - declared_total ||
                stat.comp_size > limits.max_compressed_bytes) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "declared archive entry size exceeds configured limit")};
            }
            declared_total += static_cast<std::size_t>(stat.size);
            if (is_directory) {
                continue;
            }
            zip_file_t* raw_file = zip_fopen_index(archive.get(), index, 0);
            if (raw_file == nullptr) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                  "cannot open archive member")};
            }
            std::unique_ptr<zip_file_t, ZipFileDeleter> file{raw_file};
            ArchiveEntry entry{*normalized, {}};
            entry.bytes.reserve(static_cast<std::size_t>(stat.size));
            std::array<std::byte, kReadChunkBytes> chunk{};
            while (true) {
                const zip_int64_t count = zip_fread(file.get(), chunk.data(), chunk.size());
                if (count < 0) {
                    return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                      "archive member failed decompression or CRC validation")};
                }
                if (count == 0) {
                    break;
                }
                const auto amount = static_cast<std::size_t>(count);
                if (amount > limits.max_entry_bytes - entry.bytes.size() ||
                    amount > limits.max_expanded_bytes - actual_total) {
                    return std::unexpected{make_error(ErrorCode::resource_limit,
                                                      "actual archive member bytes exceed configured limits")};
                }
                entry.bytes.insert(entry.bytes.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(amount));
                actual_total += amount;
            }
            if (zip_fclose(file.release()) != 0 || entry.bytes.size() != stat.size) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                  "archive member failed its final integrity or size check")};
            }
            result.push_back(std::move(entry));
        }
        std::ranges::sort(result, {}, &ArchiveEntry::name);
        return result;
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory within configured archive limits")};
    } catch (const std::filesystem::filesystem_error& exception) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          std::string{"filesystem error while reading archive: "} + exception.what())};
    }
}

namespace {

using StagingPathObserver = void (*)(const std::filesystem::path &, void *);

Result<void> write_zip_archive_atomically_impl(const std::filesystem::path &path,
                                               const std::span<const ArchiveEntry> entries,
                                               const ArchiveLimits &limits,
                                               const StagingPathObserver observer,
                                               void *const observer_data) {
    if (const auto valid = validate_entries(entries, limits); !valid) {
        return valid;
    }
    auto staging = reserve_temporary_path(path);
    if (!staging) {
        return std::unexpected{staging.error()};
    }
    if (observer != nullptr) {
        observer(staging->path(), observer_data);
    }
    if (const auto written = write_zip_archive_to_staging_file(*staging, entries, limits);
        !written) {
        return written;
    }
    const auto still_owned = staging->still_names_open_file();
    if (!still_owned || !*still_owned) {
        return std::unexpected{
            make_error(ErrorCode::io_error, "project staging path was replaced while writing")};
    }
    if (const auto flushed = staging->flush(); !flushed) {
        return flushed;
    }
    if (const auto replaced = atomic_replace(staging->path(), path); !replaced) {
        return replaced;
    }
    staging->release();
    return {};
}

Result<void> write_bytes_atomically_impl(const std::filesystem::path &path,
                                         const std::span<const std::byte> bytes,
                                         const std::size_t max_bytes,
                                         const StagingPathObserver observer,
                                         void *const observer_data) {
    if (bytes.size() > max_bytes) {
        return std::unexpected{
            make_error(ErrorCode::resource_limit, "file bytes exceed configured limit")};
    }
    auto staging = reserve_temporary_path(path);
    if (!staging) {
        return std::unexpected{staging.error()};
    }
    if (observer != nullptr) {
        observer(staging->path(), observer_data);
    }
    if (const auto truncated = staging->truncate(); !truncated) {
        return truncated;
    }
    if (const auto written = staging->write_at(0U, bytes); !written) {
        return written;
    }
    if (const auto flushed = staging->flush(); !flushed) {
        return flushed;
    }
    const auto still_owned = staging->still_names_open_file();
    if (!still_owned || !*still_owned) {
        return std::unexpected{
            make_error(ErrorCode::io_error, "file staging path was replaced while writing")};
    }
    if (const auto replaced = atomic_replace(staging->path(), path); !replaced) {
        return replaced;
    }
    staging->release();
    return {};
}

} // namespace

Result<void> write_zip_archive_atomically(const std::filesystem::path &path,
                                          const std::span<const ArchiveEntry> entries,
                                          const ArchiveLimits &limits) {
    return write_zip_archive_atomically_impl(path, entries, limits, nullptr, nullptr);
}

Result<void> write_bytes_atomically(const std::filesystem::path &path,
                                    const std::span<const std::byte> bytes,
                                    const std::size_t max_bytes) {
    return write_bytes_atomically_impl(path, bytes, max_bytes, nullptr, nullptr);
}

#ifdef HW_ENABLE_IO_TEST_HOOKS
Result<void> detail::write_zip_archive_atomically_with_test_hook(
    const std::filesystem::path &path, const std::span<const ArchiveEntry> entries,
    const ArchiveLimits &limits, const detail::StagingPathObserver observer,
    void *const observer_data) {
    return write_zip_archive_atomically_impl(path, entries, limits, observer, observer_data);
}

Result<void> detail::write_bytes_atomically_with_test_hook(
    const std::filesystem::path &path, const std::span<const std::byte> bytes,
    const std::size_t max_bytes, const detail::StagingPathObserver observer,
    void *const observer_data) {
    return write_bytes_atomically_impl(path, bytes, max_bytes, observer, observer_data);
}
#endif

Result<std::vector<std::byte>> read_regular_file_bounded(const std::filesystem::path &path,
                                                         const std::size_t max_bytes) {
    try {
        std::vector<std::byte> bytes;
#ifdef _WIN32
        HANDLE raw_handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                        OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT |
                                            FILE_FLAG_SEQUENTIAL_SCAN,
                                        nullptr);
        if (raw_handle == INVALID_HANDLE_VALUE) {
            return std::unexpected{make_error(ErrorCode::io_error,
                "cannot open file for bounded reading (Windows error " +
                std::to_string(GetLastError()) + ")")};
        }
        struct HandleGuard {
            HANDLE handle;
            ~HandleGuard() { CloseHandle(handle); }
        } handle{raw_handle};
        BY_HANDLE_FILE_INFORMATION information{};
        if (GetFileInformationByHandle(handle.handle, &information) == 0) {
            return std::unexpected{make_error(ErrorCode::io_error,
                "cannot inspect file for bounded reading (Windows error " +
                std::to_string(GetLastError()) + ")")};
        }
        if ((information.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0U) {
            return std::unexpected{make_error(ErrorCode::invalid_argument,
                "bounded read target must be a regular non-symlink file")};
        }
        LARGE_INTEGER file_size{};
        if (GetFileSizeEx(handle.handle, &file_size) == 0 || file_size.QuadPart < 0) {
            return std::unexpected{make_error(ErrorCode::io_error,
                "cannot inspect bounded-read file size (Windows error " +
                std::to_string(GetLastError()) + ")")};
        }
        if (static_cast<std::uint64_t>(file_size.QuadPart) > static_cast<std::uint64_t>(max_bytes)) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                "file exceeds configured byte limit")};
        }
        bytes.reserve(static_cast<std::size_t>(file_size.QuadPart));
        std::array<std::byte, kReadChunkBytes> buffer{};
        while (true) {
            DWORD read_count{};
            if (ReadFile(handle.handle, buffer.data(), static_cast<DWORD>(buffer.size()),
                         &read_count, nullptr) == 0) {
                return std::unexpected{make_error(ErrorCode::io_error,
                    "cannot read bounded file (Windows error " +
                    std::to_string(GetLastError()) + ")")};
            }
            if (read_count == 0U) break;
            const std::size_t chunk_size = static_cast<std::size_t>(read_count);
            if (chunk_size > max_bytes - bytes.size()) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                    "file grew beyond configured byte limit while reading")};
            }
            bytes.insert(bytes.end(), buffer.begin(), buffer.begin() + read_count);
        }
#else
        const int descriptor = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW);
        if (descriptor < 0) {
            return std::unexpected{make_error(ErrorCode::io_error,
                "cannot open file for bounded reading: " +
                std::error_code{errno, std::generic_category()}.message())};
        }
        struct DescriptorGuard {
            int descriptor;
            ~DescriptorGuard() { static_cast<void>(::close(descriptor)); }
        } handle{descriptor};
        struct stat information{};
        if (::fstat(handle.descriptor, &information) != 0) {
            return std::unexpected{make_error(ErrorCode::io_error,
                "cannot inspect file for bounded reading: " +
                std::error_code{errno, std::generic_category()}.message())};
        }
        if (!S_ISREG(information.st_mode)) {
            return std::unexpected{make_error(ErrorCode::invalid_argument,
                "bounded read target must be a regular non-symlink file")};
        }
        if (information.st_size < 0 || static_cast<std::uintmax_t>(information.st_size) > max_bytes) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                "file exceeds configured byte limit")};
        }
        bytes.reserve(static_cast<std::size_t>(information.st_size));
        std::array<std::byte, kReadChunkBytes> buffer{};
        while (true) {
            const ssize_t read_count = ::read(handle.descriptor, buffer.data(), buffer.size());
            if (read_count < 0) {
                if (errno == EINTR) continue;
                return std::unexpected{make_error(ErrorCode::io_error,
                    "cannot read bounded file: " +
                    std::error_code{errno, std::generic_category()}.message())};
            }
            if (read_count == 0) break;
            const std::size_t chunk_size = static_cast<std::size_t>(read_count);
            if (chunk_size > max_bytes - bytes.size()) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                    "file grew beyond configured byte limit while reading")};
            }
            bytes.insert(bytes.end(), buffer.begin(), buffer.begin() + read_count);
        }
#endif
        return bytes;
    } catch (const std::bad_alloc &) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
            "not enough memory to read bounded file")};
    }
}

Result<void> replace_file_atomically(const std::filesystem::path& staged_path,
                                    const std::filesystem::path& destination)
{
    return atomic_replace(staged_path, destination);
}

} // namespace hw::io
