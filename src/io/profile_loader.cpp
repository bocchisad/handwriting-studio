#include "hw/io/profile_loader.hpp"
#include "hw/unicode/text.hpp"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <zip.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace hw::io {
namespace {

using Json = nlohmann::json;
using domain::Error;
using domain::ErrorCode;
using domain::Result;

constexpr std::size_t kReadChunkBytes = 16U * 1024U;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] std::string with_context(const std::string_view context, const Error& error)
{
    return std::string{context} + ": " + error.message;
}

[[nodiscard]] std::string path_utf8(const std::filesystem::path& path)
{
    const auto encoded = path.generic_u8string();
    return {reinterpret_cast<const char*>(encoded.data()), encoded.size()};
}

[[nodiscard]] std::filesystem::path path_from_utf8(const std::string_view path)
{
    std::u8string encoded;
    encoded.reserve(path.size());
    for (const char value : path) {
        encoded.push_back(static_cast<char8_t>(static_cast<unsigned char>(value)));
    }
    return std::filesystem::path{encoded};
}

[[nodiscard]] Result<std::string> normalize_utf8(const std::string_view text)
{
    return unicode::normalize_nfc(text);
}

[[nodiscard]] Result<std::string> case_fold_utf8(const std::string_view text)
{
    return unicode::case_fold(text);
}

[[nodiscard]] bool safe_relative_name(const std::string_view name, const bool is_directory) noexcept
{
    if (name.empty() || name.find('\0') != std::string_view::npos || name.front() == '/' ||
        name.front() == '\\' || name.find('\\') != std::string_view::npos ||
        name.find(':') != std::string_view::npos) {
        return false;
    }
    if (name.size() >= 2U && ((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= 'a' && name[0] <= 'z')) &&
        name[1] == ':') {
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
    if (is_directory && name.back() == '/') {
        return false;
    }
    return true;
}

struct EntryInfo {
    std::string source_name;
    std::string normalized_name;
    std::string folded_name;
    std::uint64_t declared_size{};
    std::uint64_t compressed_size{};
    zip_uint64_t zip_index{};
    bool is_directory{};
};

class EntrySource {
public:
    virtual ~EntrySource() = default;
    [[nodiscard]] virtual Result<std::vector<EntryInfo>> entries(const LoadLimits& limits) = 0;
    [[nodiscard]] virtual Result<std::vector<std::byte>> read(
        const EntryInfo& entry, std::size_t max_bytes) = 0;
};

[[nodiscard]] Result<EntryInfo> make_entry_info(
    std::string source_name, const bool is_directory,
    const std::uint64_t declared_size, const std::uint64_t compressed_size)
{
    if (is_directory && !source_name.empty() && source_name.back() == '/') {
        source_name.pop_back();
    }
    if (!safe_relative_name(source_name, is_directory)) {
        return std::unexpected{make_error(ErrorCode::invalid_archive,
                                          "unsafe profile entry name: " + source_name)};
    }
    const auto normalized = normalize_utf8(source_name);
    if (!normalized) {
        return std::unexpected{normalized.error()};
    }
    const auto folded = case_fold_utf8(*normalized);
    if (!folded) {
        return std::unexpected{folded.error()};
    }
    return EntryInfo{std::move(source_name), *normalized, *folded,
                     declared_size, compressed_size, 0, is_directory};
}

class DirectorySource final : public EntrySource {
public:
    explicit DirectorySource(std::filesystem::path root) : root_(std::move(root)) {}

    [[nodiscard]] Result<std::vector<EntryInfo>> entries(const LoadLimits& limits) override
    {
        const auto root_status = std::filesystem::symlink_status(root_);
        if (std::filesystem::is_symlink(root_status) || !std::filesystem::is_directory(root_status)) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                                              "profile source must be a non-symlink directory")};
        }

        std::vector<EntryInfo> result;
        std::set<std::string> names;
        std::set<std::string> folded_names;
        std::uint64_t declared_total = 0;
        std::error_code error;
        std::filesystem::recursive_directory_iterator iterator{
            root_, std::filesystem::directory_options::none, error};
        const std::filesystem::recursive_directory_iterator end;
        if (error) {
            return std::unexpected{make_error(ErrorCode::io_error,
                                              "cannot enumerate profile directory: " + error.message())};
        }
        for (; iterator != end; iterator.increment(error)) {
            if (error) {
                return std::unexpected{make_error(ErrorCode::io_error,
                                                  "cannot enumerate profile directory: " + error.message())};
            }
            const auto status = iterator->symlink_status(error);
            if (error) {
                return std::unexpected{make_error(ErrorCode::io_error,
                                                  "cannot inspect profile entry: " + error.message())};
            }
            if (std::filesystem::is_symlink(status)) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                  "profile directory contains a symlink")};
            }
            if (std::filesystem::is_directory(status)) {
                continue;
            }
            if (!std::filesystem::is_regular_file(status)) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                  "profile directory contains a non-regular entry")};
            }
            const std::string source_name = path_utf8(std::filesystem::relative(iterator->path(), root_, error));
            if (error) {
                return std::unexpected{make_error(ErrorCode::io_error,
                                                  "cannot resolve profile entry path: " + error.message())};
            }
            const auto size = std::filesystem::file_size(iterator->path(), error);
            if (error) {
                return std::unexpected{make_error(ErrorCode::io_error,
                                                  "cannot read profile entry size: " + error.message())};
            }
            auto entry = make_entry_info(source_name, false, size, size);
            if (!entry) {
                return std::unexpected{entry.error()};
            }
            if (!names.insert(entry->normalized_name).second ||
                !folded_names.insert(entry->folded_name).second) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                  "duplicate or case-fold-colliding profile entry name")};
            }
            if (size > limits.max_entry_bytes || size > limits.max_expanded_bytes - declared_total) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "profile directory entry or total expanded size exceeds limit")};
            }
            declared_total += size;
            result.push_back(std::move(*entry));
            if (result.size() > limits.max_entries) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "profile entry count exceeds limit")};
            }
        }
        std::ranges::sort(result, {}, &EntryInfo::normalized_name);
        return result;
    }

    [[nodiscard]] Result<std::vector<std::byte>> read(
        const EntryInfo& entry, const std::size_t max_bytes) override
    {
        const auto path = root_ / path_from_utf8(entry.source_name);
        const auto status = std::filesystem::symlink_status(path);
        if (std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status)) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                                              "profile entry changed type or became a symlink")};
        }
        std::ifstream stream(path, std::ios::binary);
        if (!stream) {
            return std::unexpected{make_error(ErrorCode::io_error, "cannot open profile entry")};
        }
        std::vector<std::byte> bytes;
        bytes.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(entry.declared_size, max_bytes)));
        std::array<char, kReadChunkBytes> chunk{};
        while (stream) {
            stream.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
            const auto count = stream.gcount();
            if (count < 0) {
                return std::unexpected{make_error(ErrorCode::io_error, "failed while reading profile entry")};
            }
            const auto amount = static_cast<std::size_t>(count);
            if (amount > max_bytes - bytes.size()) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "actual profile entry bytes exceed configured limit")};
            }
            const auto* begin = reinterpret_cast<const std::byte*>(chunk.data());
            bytes.insert(bytes.end(), begin, begin + amount);
        }
        if (!stream.eof()) {
            return std::unexpected{make_error(ErrorCode::io_error, "failed while reading profile entry")};
        }
        if (bytes.size() != entry.declared_size) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                                              "profile entry size changed during read")};
        }
        return bytes;
    }

private:
    std::filesystem::path root_;
};

class MemorySource final : public EntrySource {
public:
    explicit MemorySource(const std::span<const ArchiveEntry> entries)
        : entries_{entries.begin(), entries.end()}
    {
    }

    [[nodiscard]] Result<std::vector<EntryInfo>> entries(const LoadLimits& limits) override
    {
        if (entries_.size() > limits.max_entries) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "profile entry count exceeds configured limit")};
        }
        std::vector<EntryInfo> result;
        std::set<std::string> names;
        std::set<std::string> folded_names;
        std::size_t expanded = 0;
        for (std::size_t index = 0; index < entries_.size(); ++index) {
            const auto& value = entries_[index];
            auto entry = make_entry_info(value.name, false, value.bytes.size(), value.bytes.size());
            if (!entry) {
                return std::unexpected{entry.error()};
            }
            if (!names.insert(entry->normalized_name).second ||
                !folded_names.insert(entry->folded_name).second) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                  "duplicate or case-fold-colliding profile entry name")};
            }
            if (value.bytes.size() > limits.max_entry_bytes ||
                value.bytes.size() > limits.max_expanded_bytes - expanded) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "profile entry or total expanded bytes exceed configured limit")};
            }
            expanded += value.bytes.size();
            entry->zip_index = static_cast<zip_uint64_t>(index);
            result.push_back(std::move(*entry));
        }
        std::ranges::sort(result, {}, &EntryInfo::normalized_name);
        return result;
    }

    [[nodiscard]] Result<std::vector<std::byte>> read(
        const EntryInfo& entry, const std::size_t max_bytes) override
    {
        const auto index = static_cast<std::size_t>(entry.zip_index);
        if (index >= entries_.size() || entries_[index].name != entry.source_name) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                                              "profile memory entry reference is invalid")};
        }
        if (entries_[index].bytes.size() > max_bytes) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "actual profile entry bytes exceed configured limit")};
        }
        return entries_[index].bytes;
    }

private:
    std::vector<ArchiveEntry> entries_;
};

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

class ZipSource final : public EntrySource {
public:
    explicit ZipSource(std::unique_ptr<zip_t, ZipDeleter> archive) : archive_(std::move(archive)) {}

    [[nodiscard]] Result<std::vector<EntryInfo>> entries(const LoadLimits& limits) override
    {
        const zip_int64_t count = zip_get_num_entries(archive_.get(), 0);
        if (count < 0) {
            return std::unexpected{make_error(ErrorCode::invalid_archive, "cannot enumerate profile archive")};
        }
        if (static_cast<std::uint64_t>(count) > limits.max_entries) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "profile archive entry count exceeds limit")};
        }

        std::vector<EntryInfo> result;
        std::set<std::string> names;
        std::set<std::string> folded_names;
        std::uint64_t declared_total = 0;
        std::uint64_t compressed_total = 0;
        for (zip_uint64_t index = 0; index < static_cast<zip_uint64_t>(count); ++index) {
            zip_stat_t stat;
            zip_stat_init(&stat);
            if (zip_stat_index(archive_.get(), index, ZIP_FL_ENC_RAW, &stat) != 0 ||
                (stat.valid & ZIP_STAT_NAME) == 0 || (stat.valid & ZIP_STAT_SIZE) == 0 ||
                (stat.valid & ZIP_STAT_COMP_SIZE) == 0) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                  "profile archive has an incomplete central directory entry")};
            }
            const std::string source_name{stat.name};
            bool is_directory = !source_name.empty() && source_name.back() == '/';
            zip_uint8_t operating_system{};
            zip_uint32_t external_attributes{};
            if (zip_file_get_external_attributes(archive_.get(), index, 0,
                                                 &operating_system, &external_attributes) == 0 &&
                operating_system == ZIP_OPSYS_UNIX) {
                constexpr zip_uint32_t type_mask = 0170000U;
                constexpr zip_uint32_t symlink_type = 0120000U;
                constexpr zip_uint32_t directory_type = 0040000U;
                constexpr zip_uint32_t regular_type = 0100000U;
                const zip_uint32_t type = (external_attributes >> 16U) & type_mask;
                if (type == symlink_type) {
                    return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                      "profile archive contains a symlink")};
                }
                if (type == directory_type) {
                    is_directory = true;
                }
                if (type != 0U && type != directory_type && type != regular_type) {
                    return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                      "profile archive contains a non-regular entry")};
                }
            }
            if (stat.encryption_method != ZIP_EM_NONE) {
                return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                                  "encrypted profile archive entries are unsupported")};
            }
            auto entry = make_entry_info(source_name, is_directory, stat.size, stat.comp_size);
            if (!entry) {
                return std::unexpected{entry.error()};
            }
            entry->zip_index = index;
            if (!names.insert(entry->normalized_name).second ||
                !folded_names.insert(entry->folded_name).second) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                  "duplicate or case-fold-colliding archive entry name")};
            }
            if (entry->declared_size > limits.max_entry_bytes ||
                entry->declared_size > limits.max_expanded_bytes - declared_total ||
                entry->compressed_size > limits.max_compressed_archive_bytes - compressed_total) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "declared profile archive size exceeds configured limit")};
            }
            declared_total += entry->declared_size;
            compressed_total += entry->compressed_size;
            result.push_back(std::move(*entry));
        }
        std::ranges::sort(result, {}, &EntryInfo::normalized_name);
        return result;
    }

    [[nodiscard]] Result<std::vector<std::byte>> read(
        const EntryInfo& entry, const std::size_t max_bytes) override
    {
        zip_file_t* raw_file = zip_fopen_index(archive_.get(), entry.zip_index, 0);
        if (raw_file == nullptr) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                                              "cannot open profile archive entry")};
        }
        std::unique_ptr<zip_file_t, ZipFileDeleter> file{raw_file};
        std::vector<std::byte> bytes;
        bytes.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(entry.declared_size, max_bytes)));
        std::array<std::byte, kReadChunkBytes> chunk{};
        while (true) {
            const zip_int64_t count = zip_fread(file.get(), chunk.data(), chunk.size());
            if (count < 0) {
                return std::unexpected{make_error(ErrorCode::invalid_archive,
                                                  "profile archive entry failed during decompression or CRC check")};
            }
            if (count == 0) {
                break;
            }
            const auto amount = static_cast<std::size_t>(count);
            if (amount > max_bytes - bytes.size()) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "actual archive entry bytes exceed configured limit")};
            }
            bytes.insert(bytes.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(amount));
        }
        if (zip_fclose(file.release()) != 0) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                                              "profile archive entry failed its final integrity check")};
        }
        if (bytes.size() != entry.declared_size) {
            return std::unexpected{make_error(ErrorCode::invalid_archive,
                                              "profile archive declared size differs from streamed bytes")};
        }
        return bytes;
    }

private:
    std::unique_ptr<zip_t, ZipDeleter> archive_;
};

[[nodiscard]] Result<std::unique_ptr<EntrySource>> open_source(const std::filesystem::path& path,
                                                               const LoadLimits& limits)
{
    std::error_code error;
    const auto status = std::filesystem::symlink_status(path, error);
    if (error) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot inspect profile source: " + error.message())};
    }
    if (std::filesystem::is_symlink(status)) {
        return std::unexpected{make_error(ErrorCode::invalid_archive, "profile source cannot be a symlink")};
    }
    if (std::filesystem::is_directory(status)) {
        return std::unique_ptr<EntrySource>{std::make_unique<DirectorySource>(path)};
    }
    if (!std::filesystem::is_regular_file(status)) {
        return std::unexpected{make_error(ErrorCode::invalid_archive,
                                          "profile source must be a directory or regular ZIP file")};
    }
    const auto size = std::filesystem::file_size(path, error);
    if (error) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot inspect profile archive size: " + error.message())};
    }
    if (size > limits.max_compressed_archive_bytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "compressed profile archive exceeds configured limit")};
    }
    int zip_error{};
    const std::string encoded_path = path_utf8(path);
    zip_t* raw_archive = zip_open(encoded_path.c_str(), ZIP_RDONLY, &zip_error);
    if (raw_archive == nullptr) {
        return std::unexpected{make_error(ErrorCode::invalid_archive,
                                          "cannot open profile ZIP archive (libzip error " +
                                              std::to_string(zip_error) + ")")};
    }
    std::unique_ptr<zip_t, ZipDeleter> archive{raw_archive};
    std::unique_ptr<EntrySource> source = std::make_unique<ZipSource>(std::move(archive));
    return source;
}

[[nodiscard]] Result<std::vector<std::byte>> read_entry(
    EntrySource& source, const EntryInfo& entry, const LoadLimits& limits)
{
    if (entry.is_directory) {
        return std::vector<std::byte>{};
    }
    auto bytes = source.read(entry, std::min(limits.max_entry_bytes, limits.max_expanded_bytes));
    if (!bytes) {
        return std::unexpected{Error{bytes.error().code, with_context(entry.normalized_name, bytes.error())}};
    }
    return bytes;
}

[[nodiscard]] Result<std::string> bytes_as_string(const std::span<const std::byte> bytes)
{
    const std::string_view text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    const auto valid = normalize_utf8(text);
    if (!valid) {
        return std::unexpected{valid.error()};
    }
    return std::string{text};
}

[[nodiscard]] Result<void> check_json_depth(const std::string_view text, const std::size_t max_depth)
{
    bool in_string = false;
    bool escaped = false;
    std::size_t depth = 0;
    for (const char value : text) {
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (value == '\\') {
                escaped = true;
            } else if (value == '"') {
                in_string = false;
            }
            continue;
        }
        if (value == '"') {
            in_string = true;
        } else if (value == '{' || value == '[') {
            ++depth;
            if (depth > max_depth) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "JSON nesting depth exceeds configured limit")};
            }
        } else if (value == '}' || value == ']') {
            if (depth > 0) {
                --depth;
            }
        }
    }
    return {};
}

[[nodiscard]] Result<Json> parse_json(const std::span<const std::byte> bytes,
                                      const std::size_t max_depth,
                                      const std::string_view context)
{
    const auto text = bytes_as_string(bytes);
    if (!text) {
        return std::unexpected{Error{text.error().code, with_context(context, text.error())}};
    }
    if (const auto depth = check_json_depth(*text, max_depth); !depth) {
        return std::unexpected{Error{depth.error().code, with_context(context, depth.error())}};
    }

    std::vector<std::set<std::string>> object_keys;
    bool duplicate_key = false;
    try {
        const auto callback = [&](const int, const Json::parse_event_t event, Json& value) {
            if (event == Json::parse_event_t::object_start) {
                object_keys.emplace_back();
            } else if (event == Json::parse_event_t::key) {
                if (object_keys.empty() || !object_keys.back().insert(value.get<std::string>()).second) {
                    duplicate_key = true;
                }
            } else if (event == Json::parse_event_t::object_end && !object_keys.empty()) {
                object_keys.pop_back();
            }
            return true;
        };
        Json document = Json::parse(text->begin(), text->end(), callback, true, false);
        if (duplicate_key) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                                              std::string{context} + ": duplicate JSON object key")};
        }
        return document;
    } catch (const Json::exception& exception) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + ": malformed JSON: " + exception.what())};
    }
}

[[nodiscard]] bool has_only_fields(const Json& object,
                                   const std::initializer_list<std::string_view> allowed)
{
    if (!object.is_object()) {
        return false;
    }
    for (auto iterator = object.begin(); iterator != object.end(); ++iterator) {
        const std::string_view key{iterator.key()};
        if (std::ranges::find(allowed, key) == allowed.end()) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] Result<void> require_fields(const Json& object,
                                          const std::initializer_list<std::string_view> required,
                                          const std::initializer_list<std::string_view> allowed,
                                          const std::string_view context)
{
    if (!object.is_object()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " must be a JSON object")};
    }
    for (const auto key : required) {
        if (!object.contains(std::string{key})) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                                              std::string{context} + " is missing field '" +
                                                  std::string{key} + "'")};
        }
    }
    if (!has_only_fields(object, allowed)) {
        return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                          std::string{context} + " has an unknown field")};
    }
    return {};
}

[[nodiscard]] Result<std::string> json_string(const Json& object, const std::string_view key,
                                               const std::string_view context)
{
    if (!object.contains(std::string{key}) || !object[std::string{key}].is_string()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " field '" + std::string{key} + "' must be a string")};
    }
    return object[std::string{key}].get<std::string>();
}

[[nodiscard]] Result<double> json_number(const Json& object, const std::string_view key,
                                         const std::string_view context)
{
    if (!object.contains(std::string{key}) || !object[std::string{key}].is_number()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " field '" + std::string{key} + "' must be numeric")};
    }
    const double value = object[std::string{key}].get<double>();
    if (!std::isfinite(value)) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          std::string{context} + " field '" + std::string{key} + "' is not finite")};
    }
    return value;
}

[[nodiscard]] Result<std::uint64_t> json_unsigned(const Json& object, const std::string_view key,
                                                   const std::string_view context)
{
    if (!object.contains(std::string{key})) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " is missing field '" + std::string{key} + "'")};
    }
    const Json& value = object[std::string{key}];
    if (!value.is_number_integer() || value.is_number_float()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " field '" + std::string{key} + "' must be an integer")};
    }
    if (value.is_number_unsigned()) {
        return value.get<std::uint64_t>();
    }
    const auto signed_value = value.get<std::int64_t>();
    if (signed_value < 0) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          std::string{context} + " field '" + std::string{key} + "' cannot be negative")};
    }
    return static_cast<std::uint64_t>(signed_value);
}

[[nodiscard]] bool is_lower_sha256(const std::string_view value) noexcept
{
    return value.size() == 64U && std::ranges::all_of(value, [](const char digit) {
        return (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f');
    });
}

[[nodiscard]] std::string hex_digest(const std::span<const unsigned char> digest)
{
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(digest.size() * 2U);
    for (const unsigned char value : digest) {
        result.push_back(digits[value >> 4U]);
        result.push_back(digits[value & 0x0fU]);
    }
    return result;
}

[[nodiscard]] Result<std::string> sha256(const std::span<const std::byte> bytes)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(bytes.data(), bytes.size(), digest.data(), &digest_size, EVP_sha256(), nullptr) != 1 ||
        digest_size != 32U) {
        return std::unexpected{make_error(ErrorCode::io_error, "OpenSSL EVP SHA-256 failed")};
    }
    return hex_digest(std::span<const unsigned char>{digest.data(), digest_size});
}

class FramedDigest {
public:
    FramedDigest() : context_(EVP_MD_CTX_new())
    {
        valid_ = context_ != nullptr && EVP_DigestInit_ex(context_, EVP_sha256(), nullptr) == 1;
    }
    ~FramedDigest() { EVP_MD_CTX_free(context_); }
    FramedDigest(const FramedDigest&) = delete;
    FramedDigest& operator=(const FramedDigest&) = delete;

    [[nodiscard]] bool valid() const noexcept { return valid_; }

    [[nodiscard]] bool add(const std::string_view name, const std::span<const std::byte> bytes)
    {
        std::array<unsigned char, 8> name_length{};
        std::array<unsigned char, 8> content_length{};
        encode_length(name_length, name.size());
        encode_length(content_length, bytes.size());
        return EVP_DigestUpdate(context_, name_length.data(), name_length.size()) == 1 &&
               EVP_DigestUpdate(context_, name.data(), name.size()) == 1 &&
               EVP_DigestUpdate(context_, content_length.data(), content_length.size()) == 1 &&
               EVP_DigestUpdate(context_, bytes.data(), bytes.size()) == 1;
    }

    [[nodiscard]] Result<std::string> finish()
    {
        std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
        unsigned int digest_size = 0;
        if (!valid_ || EVP_DigestFinal_ex(context_, digest.data(), &digest_size) != 1 || digest_size != 32U) {
            return std::unexpected{make_error(ErrorCode::io_error, "OpenSSL EVP snapshot SHA-256 failed")};
        }
        return hex_digest(std::span<const unsigned char>{digest.data(), digest_size});
    }

private:
    static void encode_length(std::array<unsigned char, 8>& output, const std::size_t value)
    {
        std::uint64_t remaining = static_cast<std::uint64_t>(value);
        for (std::size_t index = output.size(); index > 0; --index) {
            output[index - 1U] = static_cast<unsigned char>(remaining & 0xffU);
            remaining >>= 8U;
        }
    }

    EVP_MD_CTX* context_{};
    bool valid_{};
};

[[nodiscard]] Result<std::vector<char32_t>> decode_scalars(const std::string_view text)
{
    const auto decoded = unicode::decode_utf8(text);
    if (!decoded) {
        return std::unexpected{decoded.error()};
    }
    std::vector<char32_t> scalars;
    scalars.reserve(decoded->size());
    for (const auto& scalar : *decoded) {
        scalars.push_back(scalar.value);
    }
    if (scalars.empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_profile, "glyph key must not be empty")};
    }
    return scalars;
}

[[nodiscard]] bool only_combining_marks(const std::string_view key)
{
    const auto scalars = decode_scalars(key);
    if (!scalars) {
        return false;
    }
    return std::ranges::all_of(*scalars, unicode::is_combining_mark);
}

[[nodiscard]] std::string glyph_directory_name(const std::string_view key)
{
    static constexpr char digits[] = "0123456789ABCDEF";
    const auto scalars = decode_scalars(key);
    std::string result;
    for (std::size_t scalar_index = 0; scalar_index < scalars->size(); ++scalar_index) {
        if (scalar_index != 0U) {
            result.push_back('_');
        }
        result += "U+";
        const auto scalar = static_cast<std::uint32_t>((*scalars)[scalar_index]);
        std::array<char, 8> buffer{};
        std::size_t count = 0;
        std::uint32_t remaining = scalar;
        do {
            buffer[count++] = digits[remaining & 0x0fU];
            remaining >>= 4U;
        } while (remaining != 0U);
        while (count < 4U) {
            buffer[count++] = '0';
        }
        while (count > 0U) {
            result.push_back(buffer[--count]);
        }
    }
    return result;
}

[[nodiscard]] Result<void> add_json_hashes(
    const Json& manifest, const std::map<std::string, EntryInfo>& entries,
    std::map<std::string, std::string>& hashes)
{
    if (!manifest.contains("entry_hashes")) {
        return {};
    }
    const auto& values = manifest["entry_hashes"];
    if (!values.is_object()) {
        return std::unexpected{make_error(ErrorCode::parse_error, "manifest entry_hashes must be an object")};
    }
    for (auto iterator = values.begin(); iterator != values.end(); ++iterator) {
        if (iterator.key() == "manifest.json") {
            return std::unexpected{make_error(ErrorCode::invalid_profile,
                                              "manifest entry_hashes cannot include manifest.json")};
        }
        const auto normalized = normalize_utf8(iterator.key());
        if (!normalized) {
            return std::unexpected{normalized.error()};
        }
        const auto found = entries.find(*normalized);
        if (found == entries.end() || found->second.is_directory) {
            return std::unexpected{make_error(ErrorCode::invalid_profile,
                                              "manifest entry_hashes references a missing entry")};
        }
        if (!iterator.value().is_string() || !is_lower_sha256(iterator.value().get<std::string>())) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                                              "manifest entry hash must be lowercase SHA-256 hex")};
        }
        if (!hashes.emplace(*normalized, iterator.value().get<std::string>()).second) {
            return std::unexpected{make_error(ErrorCode::duplicate_id,
                                              "manifest entry_hashes contains normalized-name collisions")};
        }
    }
    return {};
}

[[nodiscard]] Result<std::vector<std::string>> parse_string_array(const Json& value,
                                                                  const std::string_view context)
{
    if (!value.is_array()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " must be an array")};
    }
    std::vector<std::string> result;
    result.reserve(value.size());
    for (const auto& item : value) {
        if (!item.is_string()) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                                              std::string{context} + " entries must be strings")};
        }
        result.push_back(item.get<std::string>());
    }
    return result;
}

[[nodiscard]] Result<profile::GlyphContext> parse_context(const std::string_view value)
{
    if (value == "isolated") return profile::GlyphContext::isolated;
    if (value == "initial") return profile::GlyphContext::initial;
    if (value == "medial") return profile::GlyphContext::medial;
    if (value == "final") return profile::GlyphContext::final;
    return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                      "unsupported glyph context: " + std::string{value})};
}

[[nodiscard]] Result<profile::CursivePreset> parse_cursive_preset(const Json& value)
{
    constexpr std::string_view context = "cursive preset";
    if (const auto fields = require_fields(
            value, {"id", "name", "min_scale", "max_scale", "min_shear", "max_shear",
                    "min_tracking_em", "max_tracking_em", "max_join_correction_em"},
            {"id", "name", "min_scale", "max_scale", "min_shear", "max_shear",
             "min_tracking_em", "max_tracking_em", "max_join_correction_em"}, context); !fields) {
        return std::unexpected{fields.error()};
    }
    const auto id = json_string(value, "id", context);
    const auto name = json_string(value, "name", context);
    const auto min_scale = json_number(value, "min_scale", context);
    const auto max_scale = json_number(value, "max_scale", context);
    const auto min_shear = json_number(value, "min_shear", context);
    const auto max_shear = json_number(value, "max_shear", context);
    const auto min_tracking = json_number(value, "min_tracking_em", context);
    const auto max_tracking = json_number(value, "max_tracking_em", context);
    const auto max_join = json_number(value, "max_join_correction_em", context);
    if (!id || !name || !min_scale || !max_scale || !min_shear || !max_shear ||
        !min_tracking || !max_tracking || !max_join) {
        if (!id) return std::unexpected{id.error()};
        if (!name) return std::unexpected{name.error()};
        if (!min_scale) return std::unexpected{min_scale.error()};
        if (!max_scale) return std::unexpected{max_scale.error()};
        if (!min_shear) return std::unexpected{min_shear.error()};
        if (!max_shear) return std::unexpected{max_shear.error()};
        if (!min_tracking) return std::unexpected{min_tracking.error()};
        if (!max_tracking) return std::unexpected{max_tracking.error()};
        return std::unexpected{max_join.error()};
    }
    return profile::CursivePreset{*id, *name, *min_scale, *max_scale, *min_shear,
                                  *max_shear, *min_tracking, *max_tracking, *max_join};
}

enum class PendingSvgTarget {
    glyph,
    ligature,
};

struct PendingSvg {
    std::string path;
    PendingSvgTarget target{PendingSvgTarget::glyph};
    std::size_t object_index{};
    std::size_t variant_index{};
};

struct ParsedVariantMetadata {
    profile::GlyphVariant variant;
    std::string file;
};

[[nodiscard]] Result<geometry::Point> parse_anchor_point(const Json& value,
                                                          const std::string_view context)
{
    if (!value.is_array() || value.size() != 2U || !value[0].is_number() || !value[1].is_number()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " anchor must be a two-number array")};
    }
    const double x = value[0].get<double>();
    const double y = value[1].get<double>();
    if (!std::isfinite(x) || !std::isfinite(y)) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          std::string{context} + " anchor coordinates must be finite")};
    }
    return geometry::Point{x, y};
}

[[nodiscard]] Result<profile::JoinAnchors> parse_join_anchors(const Json& value,
                                                               const std::string_view context)
{
    if (const auto fields = require_fields(value, {}, {"entry", "exit"}, context); !fields) {
        return std::unexpected{fields.error()};
    }
    if (!value.contains("entry") && !value.contains("exit")) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          std::string{context} + " must define entry, exit, or both")};
    }
    profile::JoinAnchors result;
    if (value.contains("entry")) {
        const auto point = parse_anchor_point(value["entry"], context);
        if (!point) return std::unexpected{point.error()};
        result.entry = *point;
    }
    if (value.contains("exit")) {
        const auto point = parse_anchor_point(value["exit"], context);
        if (!point) return std::unexpected{point.error()};
        result.exit = *point;
    }
    return result;
}

[[nodiscard]] Result<ParsedVariantMetadata> parse_variant_metadata(
    const Json& value, const EntryInfo& metadata_entry, const std::string_view variant_context,
    const bool allow_contexts, const bool allow_anchors)
{
    const auto fields = [&]() -> Result<void> {
        if (allow_contexts) {
            return require_fields(value, {"id", "file", "kind", "advance", "baseline", "weight"},
                                  {"id", "file", "kind", "advance", "baseline", "weight",
                                   "contexts", "anchors"}, variant_context);
        }
        if (allow_anchors) {
            return require_fields(value, {"id", "file", "kind", "advance", "baseline", "weight"},
                                  {"id", "file", "kind", "advance", "baseline", "weight", "anchors"},
                                  variant_context);
        }
        return require_fields(value, {"id", "file", "kind", "advance", "baseline", "weight"},
                              {"id", "file", "kind", "advance", "baseline", "weight"},
                              variant_context);
    }();
    if (!fields) {
        return std::unexpected{fields.error()};
    }
    if (value.contains("anchors") && !allow_anchors) {
        return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                          "join anchors require hwprofile format version 2")};
    }
    profile::GlyphVariant variant;
    const auto id = json_string(value, "id", metadata_entry.normalized_name);
    const auto file = json_string(value, "file", metadata_entry.normalized_name);
    const auto kind = json_string(value, "kind", metadata_entry.normalized_name);
    if (!id || !file || !kind) {
        return std::unexpected{!id ? id.error() : (!file ? file.error() : kind.error())};
    }
    if (id->empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          metadata_entry.normalized_name + " contains an empty variant id")};
    }
    if (kind == "stroke") {
        variant.kind = profile::GlyphKind::stroke;
    } else if (kind == "outline") {
        variant.kind = profile::GlyphKind::outline;
    } else {
        return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                          metadata_entry.normalized_name + " has unsupported glyph kind")};
    }
    if (file->empty() || *file == "." || *file == ".." || file->find('\0') != std::string::npos ||
        file->find('/') != std::string::npos || file->find('\\') != std::string::npos ||
        file->find(':') != std::string::npos) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          metadata_entry.normalized_name + " file must be a safe filename")};
    }
    const auto normalized_file = normalize_utf8(*file);
    if (!normalized_file) {
        return std::unexpected{make_error(ErrorCode::invalid_utf8,
                                          metadata_entry.normalized_name + " file is not valid UTF-8")};
    }
    const auto advance = json_number(value, "advance", metadata_entry.normalized_name);
    const auto baseline = json_number(value, "baseline", metadata_entry.normalized_name);
    const auto weight = json_number(value, "weight", metadata_entry.normalized_name);
    if (!advance || !baseline || !weight) {
        return std::unexpected{!advance ? advance.error() : (!baseline ? baseline.error() : weight.error())};
    }
    variant.id = *id;
    variant.advance = *advance;
    variant.baseline = *baseline;
    variant.weight = *weight;
    if (value.contains("contexts")) {
        const auto contexts = parse_string_array(value["contexts"], "variant contexts");
        if (!contexts) return std::unexpected{contexts.error()};
        for (const auto& context : *contexts) {
            const auto parsed = parse_context(context);
            if (!parsed) return std::unexpected{parsed.error()};
            variant.contexts.push_back(*parsed);
        }
    }
    if (value.contains("anchors")) {
        const auto anchors = parse_join_anchors(value["anchors"], variant_context);
        if (!anchors) return std::unexpected{anchors.error()};
        variant.anchors = *anchors;
    }
    return ParsedVariantMetadata{std::move(variant), *normalized_file};
}

[[nodiscard]] Result<std::string> referenced_svg_path(
    const ParsedVariantMetadata& parsed, const std::string& prefix,
    const LoadLimits& limits, const std::map<std::string, EntryInfo>& entries)
{
    const std::string svg_path = prefix + "/" + parsed.file;
    const auto svg_entry = entries.find(svg_path);
    if (svg_entry == entries.end() || svg_entry->second.is_directory) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          "variant references a missing SVG entry: " + svg_path)};
    }
    if (svg_entry->second.declared_size > limits.svg.max_bytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "SVG entry exceeds configured byte limit: " + svg_path)};
    }
    return svg_path;
}

[[nodiscard]] Result<void> parse_glyph_metadata(
    EntrySource& source, const EntryInfo& metadata_entry, const std::string& glyph_key,
    const std::string& glyph_prefix, const LoadLimits& limits,
    const std::map<std::string, EntryInfo>& entries,
    profile::Glyph& glyph, std::vector<PendingSvg>& pending_svgs,
    const std::size_t glyph_index, const bool allow_anchors)
{
    const auto metadata_bytes = read_entry(source, metadata_entry, limits);
    if (!metadata_bytes) return std::unexpected{metadata_bytes.error()};
    const auto json = parse_json(*metadata_bytes, limits.max_json_depth, metadata_entry.normalized_name);
    if (!json) return std::unexpected{json.error()};
    if (const auto fields = require_fields(*json, {"key", "variants"}, {"key", "variants"},
                                           metadata_entry.normalized_name); !fields) return fields;
    const auto raw_key = json_string(*json, "key", metadata_entry.normalized_name);
    if (!raw_key) return std::unexpected{raw_key.error()};
    const auto normalized_key = normalize_utf8(*raw_key);
    if (!normalized_key) return std::unexpected{normalized_key.error()};
    if (*normalized_key != glyph_key) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          metadata_entry.normalized_name + " key does not match profile glyph_keys")};
    }
    if (!(*json)["variants"].is_array()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          metadata_entry.normalized_name + " variants must be an array")};
    }

    std::set<std::string> variant_ids;
    for (const auto& value : (*json)["variants"]) {
        const auto parsed = parse_variant_metadata(value, metadata_entry,
            metadata_entry.normalized_name + " variant", allow_anchors, allow_anchors);
        if (!parsed) return std::unexpected{parsed.error()};
        if (!variant_ids.insert(parsed->variant.id).second) {
            return std::unexpected{make_error(ErrorCode::duplicate_id,
                                              metadata_entry.normalized_name + " contains duplicate variant id")};
        }
        if (parsed->variant.advance == 0.0 && !only_combining_marks(glyph_key)) {
            return std::unexpected{make_error(ErrorCode::invalid_profile,
                                              metadata_entry.normalized_name + " zero advance requires an all-mark glyph key")};
        }
        const auto svg_path = referenced_svg_path(*parsed, glyph_prefix, limits, entries);
        if (!svg_path) return std::unexpected{svg_path.error()};
        pending_svgs.push_back(PendingSvg{*svg_path, PendingSvgTarget::glyph,
                                          glyph_index, glyph.variants.size()});
        glyph.variants.push_back(parsed->variant);
    }
    return {};
}

[[nodiscard]] Result<void> parse_ligature_metadata(
    EntrySource& source, const EntryInfo& metadata_entry, const std::string_view ligature_id,
    const LoadLimits& limits, const std::map<std::string, EntryInfo>& entries,
    profile::ProfileSnapshot& snapshot, std::vector<PendingSvg>& pending_svgs,
    std::set<std::vector<std::string>>& seen_sequences)
{
    const auto metadata_bytes = read_entry(source, metadata_entry, limits);
    if (!metadata_bytes) return std::unexpected{metadata_bytes.error()};
    const auto json = parse_json(*metadata_bytes, limits.max_json_depth, metadata_entry.normalized_name);
    if (!json) return std::unexpected{json.error()};
    if (const auto fields = require_fields(*json, {"id", "sequence", "variants"},
                                           {"id", "sequence", "variants"},
                                           metadata_entry.normalized_name); !fields) return fields;
    const auto id = json_string(*json, "id", metadata_entry.normalized_name);
    if (!id) return std::unexpected{id.error()};
    if (*id != ligature_id) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          metadata_entry.normalized_name + " ID does not match its entry path")};
    }
    const auto raw_sequence = parse_string_array((*json)["sequence"], "ligature sequence");
    if (!raw_sequence) return std::unexpected{raw_sequence.error()};
    profile::LigatureDefinition ligature;
    ligature.id = *id;
    for (const auto& raw_key : *raw_sequence) {
        const auto key = normalize_utf8(raw_key);
        if (!key) return std::unexpected{key.error()};
        ligature.sequence.push_back(*key);
    }
    if (!seen_sequences.insert(ligature.sequence).second) {
        return std::unexpected{make_error(ErrorCode::duplicate_id,
                                          "ligature sequences collide after NFC normalization")};
    }
    if (!(*json)["variants"].is_array()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          metadata_entry.normalized_name + " variants must be an array")};
    }
    const std::size_t ligature_index = snapshot.ligatures.size();
    std::set<std::string> variant_ids;
    const std::string prefix = "ligatures/" + std::string{ligature_id};
    for (const auto& value : (*json)["variants"]) {
        const auto parsed = parse_variant_metadata(value, metadata_entry,
            metadata_entry.normalized_name + " variant", false, true);
        if (!parsed) return std::unexpected{parsed.error()};
        if (!variant_ids.insert(parsed->variant.id).second) {
            return std::unexpected{make_error(ErrorCode::duplicate_id,
                                              metadata_entry.normalized_name + " contains duplicate variant id")};
        }
        const auto svg_path = referenced_svg_path(*parsed, prefix, limits, entries);
        if (!svg_path) return std::unexpected{svg_path.error()};
        pending_svgs.push_back(PendingSvg{*svg_path, PendingSvgTarget::ligature,
                                          ligature_index, ligature.variants.size()});
        ligature.variants.push_back(parsed->variant);
    }
    snapshot.ligatures.push_back(std::move(ligature));
    return {};
}

} // namespace

[[nodiscard]] Result<std::shared_ptr<const profile::ProfileSnapshot>> load_profile_source(
    std::unique_ptr<EntrySource> source, const LoadLimits& limits)
{
    try {
        const auto source_entries = source->entries(limits);
        if (!source_entries) {
            return std::unexpected{source_entries.error()};
        }
        std::map<std::string, EntryInfo> entries;
        for (const auto& entry : *source_entries) {
            if (!entry.is_directory) {
                entries.emplace(entry.normalized_name, entry);
            }
        }
        const auto manifest_entry = entries.find("manifest.json");
        const auto profile_entry = entries.find("profile.json");
        if (manifest_entry == entries.end() || profile_entry == entries.end()) {
            return std::unexpected{make_error(ErrorCode::invalid_profile,
                                              "profile must contain manifest.json and profile.json")};
        }
        const auto manifest_bytes = read_entry(*source, manifest_entry->second, limits);
        const auto profile_bytes = read_entry(*source, profile_entry->second, limits);
        if (!manifest_bytes || !profile_bytes) {
            return std::unexpected{!manifest_bytes ? manifest_bytes.error() : profile_bytes.error()};
        }
        const auto manifest = parse_json(*manifest_bytes, limits.max_json_depth, "manifest.json");
        const auto profile_json = parse_json(*profile_bytes, limits.max_json_depth, "profile.json");
        if (!manifest || !profile_json) {
            return std::unexpected{!manifest ? manifest.error() : profile_json.error()};
        }
        if (const auto fields = require_fields(*manifest, {"format", "format_version", "profile_id"},
                                              {"format", "format_version", "profile_id", "entry_hashes"},
                                              "manifest.json"); !fields) {
            return std::unexpected{fields.error()};
        }
        const auto format = json_string(*manifest, "format", "manifest.json");
        const auto manifest_id = json_string(*manifest, "profile_id", "manifest.json");
        const auto manifest_version = json_unsigned(*manifest, "format_version", "manifest.json");
        if (!format || !manifest_id || !manifest_version) {
            return std::unexpected{!format ? format.error() : (!manifest_id ? manifest_id.error() : manifest_version.error())};
        }
        if (*format != "hwprofile") {
            return std::unexpected{make_error(ErrorCode::invalid_profile, "manifest format must be 'hwprofile'")};
        }
        if (*manifest_version != 1U && *manifest_version != 2U) {
            return std::unexpected{make_error(ErrorCode::unsupported_feature, "unsupported hwprofile major version")};
        }
        const bool allow_v2 = *manifest_version == 2U;
        if (allow_v2) {
            if (const auto fields = require_fields(
                    *profile_json, {"id", "name", "revision", "languages", "metrics", "glyph_keys"},
                    {"id", "name", "revision", "languages", "metrics", "glyph_keys", "presets"},
                    "profile.json"); !fields) {
                return std::unexpected{fields.error()};
            }
        } else if (const auto fields = require_fields(
                       *profile_json, {"id", "name", "revision", "languages", "metrics", "glyph_keys"},
                       {"id", "name", "revision", "languages", "metrics", "glyph_keys"},
                       "profile.json"); !fields) {
            return std::unexpected{fields.error()};
        }

        profile::ProfileSnapshot snapshot;
        const auto id = json_string(*profile_json, "id", "profile.json");
        const auto name = json_string(*profile_json, "name", "profile.json");
        const auto revision = json_unsigned(*profile_json, "revision", "profile.json");
        if (!id || !name || !revision) {
            return std::unexpected{!id ? id.error() : (!name ? name.error() : revision.error())};
        }
        if (*id != *manifest_id) {
            return std::unexpected{make_error(ErrorCode::invalid_profile,
                                              "manifest profile_id does not match profile.json id")};
        }
        snapshot.id = *id;
        snapshot.name = *name;
        snapshot.revision = *revision;
        const auto languages = parse_string_array((*profile_json)["languages"], "profile languages");
        const auto raw_keys = parse_string_array((*profile_json)["glyph_keys"], "profile glyph_keys");
        if (!languages || !raw_keys) {
            return std::unexpected{!languages ? languages.error() : raw_keys.error()};
        }
        snapshot.languages = *languages;

        const Json& metrics = (*profile_json)["metrics"];
        if (const auto fields = require_fields(
                metrics, {"units_per_em", "baseline", "x_height", "ascender", "descender"},
                {"units_per_em", "baseline", "x_height", "ascender", "descender"}, "profile metrics"); !fields) {
            return std::unexpected{fields.error()};
        }
        const auto units = json_unsigned(metrics, "units_per_em", "profile metrics");
        const auto baseline = json_number(metrics, "baseline", "profile metrics");
        const auto x_height = json_number(metrics, "x_height", "profile metrics");
        const auto ascender = json_number(metrics, "ascender", "profile metrics");
        const auto descender = json_number(metrics, "descender", "profile metrics");
        if (!units || !baseline || !x_height || !ascender || !descender) {
            return std::unexpected{!units ? units.error() : (!baseline ? baseline.error() :
                    (!x_height ? x_height.error() : (!ascender ? ascender.error() : descender.error())))};
        }
        if (*units > std::numeric_limits<std::uint32_t>::max()) {
            return std::unexpected{make_error(ErrorCode::invalid_profile, "units_per_em is too large")};
        }
        snapshot.metrics = profile::ProfileMetrics{
            static_cast<std::uint32_t>(*units), *baseline, *x_height, *ascender, *descender};

        if (profile_json->contains("presets")) {
            const Json& presets = (*profile_json)["presets"];
            if (!presets.is_array()) {
                return std::unexpected{make_error(ErrorCode::parse_error,
                                                  "profile presets must be an array")};
            }
            if (presets.size() > 256U) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "profile preset count exceeds 256")};
            }
            for (const auto& value : presets) {
                const auto preset = parse_cursive_preset(value);
                if (!preset) return std::unexpected{preset.error()};
                snapshot.presets.push_back(*preset);
            }
        }

        std::set<std::string> normalized_keys;
        std::vector<std::string> key_directories;
        for (const auto& raw_key : *raw_keys) {
            const auto key = normalize_utf8(raw_key);
            if (!key) {
                return std::unexpected{key.error()};
            }
            if (key->empty()) {
                return std::unexpected{make_error(ErrorCode::invalid_profile, "glyph key must not be empty")};
            }
            if (!normalized_keys.insert(*key).second) {
                return std::unexpected{make_error(ErrorCode::duplicate_id,
                                                  "glyph keys collide after NFC normalization")};
            }
            const auto scalars = decode_scalars(*key);
            if (!scalars) {
                return std::unexpected{scalars.error()};
            }
            snapshot.glyphs.push_back(profile::Glyph{.key = *key, .variants = {}});
            key_directories.push_back(glyph_directory_name(*key));
        }

        std::map<std::string, std::string> entry_hashes;
        if (const auto hashes = add_json_hashes(*manifest, entries, entry_hashes); !hashes) {
            return std::unexpected{hashes.error()};
        }
        std::vector<PendingSvg> pending_svgs;
        std::set<std::string> allowed_glyph_entries;
        std::set<std::string> allowed_ligature_entries;
        for (std::size_t glyph_index = 0; glyph_index < snapshot.glyphs.size(); ++glyph_index) {
            const std::string prefix = "glyphs/" + key_directories[glyph_index];
            const std::string metadata_path = prefix + "/metadata.json";
            allowed_glyph_entries.insert(metadata_path);
            const auto metadata = entries.find(metadata_path);
            if (metadata == entries.end()) {
                return std::unexpected{make_error(ErrorCode::invalid_profile,
                                                  "missing glyph metadata: " + metadata_path)};
            }
            const auto pending_start = pending_svgs.size();
            const auto parsed = parse_glyph_metadata(
                *source, metadata->second, snapshot.glyphs[glyph_index].key, prefix,
                limits, entries, snapshot.glyphs[glyph_index], pending_svgs, glyph_index, allow_v2);
            if (!parsed) {
                return std::unexpected{parsed.error()};
            }
            for (std::size_t pending_index = pending_start; pending_index < pending_svgs.size(); ++pending_index) {
                allowed_glyph_entries.insert(pending_svgs[pending_index].path);
            }
        }
        if (allow_v2) {
            std::set<std::vector<std::string>> seen_sequences;
            constexpr std::string_view metadata_suffix = "/metadata.json";
            for (const auto& [entry_name, metadata_entry] : entries) {
                if (!entry_name.starts_with("ligatures/") || !entry_name.ends_with(metadata_suffix)) {
                    continue;
                }
                const std::string_view relative{entry_name};
                const auto id_start = std::string_view{"ligatures/"}.size();
                const auto id_length = relative.size() - id_start - metadata_suffix.size();
                const std::string_view ligature_id = relative.substr(id_start, id_length);
                if (ligature_id.empty() || ligature_id.find('/') != std::string_view::npos) {
                    return std::unexpected{make_error(ErrorCode::invalid_profile,
                                                      "ligature metadata must be directly under ligatures/<id>/")};
                }
                allowed_ligature_entries.insert(entry_name);
                const auto pending_start = pending_svgs.size();
                if (const auto parsed = parse_ligature_metadata(
                        *source, metadata_entry, ligature_id, limits, entries, snapshot,
                        pending_svgs, seen_sequences); !parsed) {
                    return std::unexpected{parsed.error()};
                }
                for (std::size_t pending_index = pending_start; pending_index < pending_svgs.size(); ++pending_index) {
                    allowed_ligature_entries.insert(pending_svgs[pending_index].path);
                }
            }
        }
        for (const auto& [entry_name, entry] : entries) {
            if (entry.is_directory) {
                continue;
            }
            if (entry_name.starts_with("glyphs/") && !allowed_glyph_entries.contains(entry_name)) {
                return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                                  "unreferenced or unsupported glyph entry: " + entry_name)};
            }
            if (entry_name.starts_with("ligatures/")) {
                if (!allow_v2) {
                    return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                                      "ligature entries require hwprofile format version 2")};
                }
                if (!allowed_ligature_entries.contains(entry_name)) {
                    return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                                      "unreferenced or unsupported ligature entry: " + entry_name)};
                }
                continue;
            }
            if (!entry_name.starts_with("glyphs/") && entry_name != "manifest.json" &&
                entry_name != "profile.json" && !entry_name.starts_with("source_samples/")) {
                return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                                  "unsupported profile entry: " + entry_name)};
            }
        }

        std::map<std::string, std::vector<PendingSvg>> svg_references;
        for (const auto& pending : pending_svgs) {
            svg_references[pending.path].push_back(pending);
        }
        FramedDigest snapshot_digest;
        if (!snapshot_digest.valid()) {
            return std::unexpected{make_error(ErrorCode::io_error, "cannot initialize snapshot SHA-256")};
        }
        std::uint64_t actual_total = 0;
        std::vector<std::size_t> glyph_path_commands(snapshot.glyphs.size());
        std::vector<std::size_t> ligature_path_commands(snapshot.ligatures.size());
        for (const auto& entry : *source_entries) {
            if (entry.is_directory) {
                continue;
            }
            auto bytes = read_entry(*source, entry, limits);
            if (!bytes) {
                return std::unexpected{bytes.error()};
            }
            if (bytes->size() > limits.max_expanded_bytes - actual_total) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "actual profile expanded bytes exceed configured limit")};
            }
            actual_total += bytes->size();
            if (!snapshot_digest.add(entry.normalized_name, *bytes)) {
                return std::unexpected{make_error(ErrorCode::io_error, "OpenSSL EVP snapshot digest update failed")};
            }
            const auto expected_hash = entry_hashes.find(entry.normalized_name);
            if (expected_hash != entry_hashes.end()) {
                const auto actual_hash = sha256(*bytes);
                if (!actual_hash) {
                    return std::unexpected{actual_hash.error()};
                }
                if (*actual_hash != expected_hash->second) {
                    return std::unexpected{make_error(ErrorCode::hash_mismatch,
                                                      "entry hash does not match: " + entry.normalized_name)};
                }
            }
            const auto referenced = svg_references.find(entry.normalized_name);
            if (referenced != svg_references.end()) {
                const auto svg = read_svg(*bytes, limits.svg);
                if (!svg) {
                    return std::unexpected{Error{svg.error().code,
                                                with_context(entry.normalized_name, svg.error())}};
                }
                for (const auto& reference : referenced->second) {
                    std::size_t command_count = 0;
                    for (const auto& styled_path : svg->paths) {
                        command_count += styled_path.path.commands.size();
                    }
                    if (reference.target == PendingSvgTarget::glyph) {
                        auto& glyph_commands = glyph_path_commands[reference.object_index];
                        if (glyph_commands > limits.svg.geometry.max_commands ||
                            command_count > limits.svg.geometry.max_commands - glyph_commands) {
                            return std::unexpected{make_error(ErrorCode::resource_limit,
                                                              "total glyph path command limit exceeded")};
                        }
                        glyph_commands += command_count;
                        snapshot.glyphs[reference.object_index]
                            .variants[reference.variant_index].paths = svg->paths;
                    } else {
                        auto& ligature_commands = ligature_path_commands[reference.object_index];
                        if (ligature_commands > limits.svg.geometry.max_commands ||
                            command_count > limits.svg.geometry.max_commands - ligature_commands) {
                            return std::unexpected{make_error(ErrorCode::resource_limit,
                                                              "total ligature path command limit exceeded")};
                        }
                        ligature_commands += command_count;
                        snapshot.ligatures[reference.object_index]
                            .variants[reference.variant_index].paths = svg->paths;
                    }
                }
            }
        }
        const auto content_hash = snapshot_digest.finish();
        if (!content_hash) {
            return std::unexpected{content_hash.error()};
        }
        snapshot.content_hash = *content_hash;
        std::ranges::sort(snapshot.glyphs, {}, &profile::Glyph::key);
        for (auto& glyph : snapshot.glyphs) {
            std::ranges::sort(glyph.variants, {}, &profile::GlyphVariant::id);
        }
        std::ranges::sort(snapshot.ligatures, {}, &profile::LigatureDefinition::id);
        for (auto& ligature : snapshot.ligatures) {
            std::ranges::sort(ligature.variants, {}, &profile::GlyphVariant::id);
        }
        if (const auto valid = profile::validate_snapshot(snapshot); !valid) {
            return std::unexpected{valid.error()};
        }
        return std::shared_ptr<const profile::ProfileSnapshot>{
            std::make_shared<profile::ProfileSnapshot>(std::move(snapshot))};
    } catch (const std::filesystem::filesystem_error& exception) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          std::string{"filesystem error while reading profile: "} + exception.what())};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory within the configured profile limits")};
    }
}

Result<std::shared_ptr<const profile::ProfileSnapshot>> load_profile(
    const std::filesystem::path& path, const LoadLimits& limits)
{
    try {
        auto opened = open_source(path, limits);
        if (!opened) {
            return std::unexpected{opened.error()};
        }
        return load_profile_source(std::move(*opened), limits);
    } catch (const std::filesystem::filesystem_error& exception) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          std::string{"filesystem error while reading profile: "} + exception.what())};
    }
}

Result<std::shared_ptr<const profile::ProfileSnapshot>> load_profile_entries(
    const std::span<const ArchiveEntry> entries, const LoadLimits& limits)
{
    try {
        return load_profile_source(std::make_unique<MemorySource>(entries), limits);
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory within the configured profile limits")};
    }
}

} // namespace hw::io
