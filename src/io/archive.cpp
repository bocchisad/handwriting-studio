#include "hw/io/archive.hpp"

#include "hw/unicode/text.hpp"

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

class TemporaryPath final {
public:
    explicit TemporaryPath(std::filesystem::path path) : path_{std::move(path)} {}
    ~TemporaryPath()
    {
        if (active_) {
            std::error_code ignored;
            std::filesystem::remove(path_, ignored);
        }
    }
    TemporaryPath(const TemporaryPath&) = delete;
    TemporaryPath& operator=(const TemporaryPath&) = delete;
    TemporaryPath(TemporaryPath&& other) noexcept
        : path_{std::move(other.path_)}, active_{std::exchange(other.active_, false)}
    {
    }
    TemporaryPath& operator=(TemporaryPath&&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }
    void release() noexcept { active_ = false; }

private:
    std::filesystem::path path_;
    bool active_{true};
};

[[nodiscard]] Result<TemporaryPath> reserve_temporary_path(const std::filesystem::path& destination)
{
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
        HANDLE handle = CreateFileW(candidate.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (handle != INVALID_HANDLE_VALUE) {
            CloseHandle(handle);
            return TemporaryPath{candidate};
        }
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) {
            return std::unexpected{make_error(ErrorCode::io_error,
                                              "cannot create project staging file")};
        }
#else
        const int descriptor = ::open(candidate.c_str(), O_CREAT | O_EXCL | O_WRONLY, S_IRUSR | S_IWUSR);
        if (descriptor >= 0) {
            static_cast<void>(::close(descriptor));
            return TemporaryPath{candidate};
        }
        if (errno != EEXIST) {
            return std::unexpected{make_error(ErrorCode::io_error,
                                              "cannot create project staging file: " +
                                                  std::error_code{errno, std::generic_category()}.message())};
        }
#endif
    }
    return std::unexpected{make_error(ErrorCode::io_error,
                                      "cannot reserve a unique project staging file")};
}

[[nodiscard]] Result<void> flush_file(const std::filesystem::path& path)
{
#ifdef _WIN32
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected{make_error(ErrorCode::io_error, "cannot open staged project for flush")};
    }
    const BOOL flushed = FlushFileBuffers(handle);
    CloseHandle(handle);
    if (flushed == 0) {
        return std::unexpected{make_error(ErrorCode::io_error, "cannot flush staged project")};
    }
#else
    const int descriptor = ::open(path.c_str(), O_RDONLY);
    if (descriptor < 0) {
        return std::unexpected{make_error(ErrorCode::io_error, "cannot open staged project for flush")};
    }
    const int result = ::fsync(descriptor);
    const int saved_errno = errno;
    static_cast<void>(::close(descriptor));
    if (result != 0) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot flush staged project: " +
                                              std::error_code{saved_errno, std::generic_category()}.message())};
    }
#endif
    return {};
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

Result<void> write_zip_archive_atomically(const std::filesystem::path& path,
                                           const std::span<const ArchiveEntry> entries,
                                           const ArchiveLimits& limits)
{
    if (const auto valid = validate_entries(entries, limits); !valid) {
        return valid;
    }
    auto staging = reserve_temporary_path(path);
    if (!staging) {
        return std::unexpected{staging.error()};
    }
    int zip_error{};
    const std::string staging_name = path_utf8(staging->path());
    zip_t* raw = zip_open(staging_name.c_str(), ZIP_CREATE | ZIP_TRUNCATE, &zip_error);
    if (raw == nullptr) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot open ZIP staging file (libzip error " +
                                              std::to_string(zip_error) + ")")};
    }
    std::unique_ptr<zip_t, ZipDeleter> archive{raw};
    for (const auto& entry : entries) {
        zip_source_t* source = zip_source_buffer(archive.get(), entry.bytes.data(), entry.bytes.size(), 0);
        if (source == nullptr) {
            return std::unexpected{make_error(ErrorCode::io_error, "cannot allocate ZIP member source")};
        }
        if (zip_file_add(archive.get(), entry.name.c_str(), source, ZIP_FL_ENC_UTF_8) < 0) {
            zip_source_free(source);
            return std::unexpected{make_error(ErrorCode::io_error,
                                              "cannot add ZIP member: " + entry.name)};
        }
    }
    if (zip_close(archive.get()) != 0) {
        return std::unexpected{make_error(ErrorCode::io_error, "cannot finalize ZIP archive")};
    }
    archive.release();
    std::error_code error;
    const auto compressed_size = std::filesystem::file_size(staging->path(), error);
    if (error) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot inspect staged archive size: " + error.message())};
    }
    if (compressed_size > limits.max_compressed_bytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "compressed archive exceeds configured limit")};
    }
    if (const auto flushed = flush_file(staging->path()); !flushed) {
        return flushed;
    }
    if (const auto replaced = atomic_replace(staging->path(), path); !replaced) {
        return replaced;
    }
    staging->release();
    return {};
}

Result<void> write_bytes_atomically(const std::filesystem::path& path,
                                    const std::span<const std::byte> bytes,
                                    const std::size_t max_bytes)
{
    if (bytes.size() > max_bytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "file bytes exceed configured limit")};
    }
    auto staging = reserve_temporary_path(path);
    if (!staging) {
        return std::unexpected{staging.error()};
    }
    std::ofstream output{staging->path(), std::ios::binary | std::ios::trunc};
    if (!output) {
        return std::unexpected{make_error(ErrorCode::io_error, "cannot open file staging path")};
    }
    std::size_t offset = 0U;
    while (offset < bytes.size()) {
        const std::size_t chunk_size = std::min(kReadChunkBytes, bytes.size() - offset);
        output.write(reinterpret_cast<const char*>(bytes.data() + offset),
                     static_cast<std::streamsize>(chunk_size));
        if (!output) {
            return std::unexpected{make_error(ErrorCode::io_error, "cannot write file staging path")};
        }
        offset += chunk_size;
    }
    output.flush();
    if (!output) {
        return std::unexpected{make_error(ErrorCode::io_error, "cannot flush file staging stream")};
    }
    output.close();
    if (output.fail()) {
        return std::unexpected{make_error(ErrorCode::io_error, "cannot close file staging stream")};
    }
    if (const auto flushed = flush_file(staging->path()); !flushed) {
        return flushed;
    }
    if (const auto replaced = atomic_replace(staging->path(), path); !replaced) {
        return replaced;
    }
    staging->release();
    return {};
}

Result<std::vector<std::byte>> read_regular_file_bounded(
    const std::filesystem::path& path, const std::size_t max_bytes)
{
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
    } catch (const std::bad_alloc&) {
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
