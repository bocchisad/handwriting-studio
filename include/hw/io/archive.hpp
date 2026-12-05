#pragma once

#include "hw/domain/result.hpp"

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace hw::io {

struct ArchiveEntry {
    std::string name;
    std::vector<std::byte> bytes;
};

struct ArchiveLimits {
    std::size_t max_compressed_bytes{128U * 1024U * 1024U};
    std::size_t max_expanded_bytes{512U * 1024U * 1024U};
    std::size_t max_entries{25'000};
    std::size_t max_entry_bytes{32U * 1024U * 1024U};
};

[[nodiscard]] domain::Result<std::vector<ArchiveEntry>> read_zip_archive(
    const std::filesystem::path& path, const ArchiveLimits& limits = {});

[[nodiscard]] domain::Result<void> write_zip_archive_atomically(
    const std::filesystem::path& path, std::span<const ArchiveEntry> entries,
    const ArchiveLimits& limits = {});

[[nodiscard]] domain::Result<void> write_bytes_atomically(
    const std::filesystem::path& path, std::span<const std::byte> bytes,
    std::size_t max_bytes);

[[nodiscard]] domain::Result<std::vector<std::byte>> read_regular_file_bounded(
    const std::filesystem::path& path, std::size_t max_bytes);

[[nodiscard]] domain::Result<void> replace_file_atomically(
    const std::filesystem::path& staged_path, const std::filesystem::path& destination);

} // namespace hw::io
