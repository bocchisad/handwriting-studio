#pragma once

#include "hw/io/archive.hpp"

#include <filesystem>

namespace hw::io::detail {

using StagingPathObserver = void (*)(const std::filesystem::path &, void *);

[[nodiscard]] domain::Result<void> write_zip_archive_atomically_with_test_hook(
    const std::filesystem::path &path, std::span<const ArchiveEntry> entries,
    const ArchiveLimits &limits, StagingPathObserver observer, void *observer_data);

[[nodiscard]] domain::Result<void>
write_bytes_atomically_with_test_hook(const std::filesystem::path &path,
                                      std::span<const std::byte> bytes, std::size_t max_bytes,
                                      StagingPathObserver observer, void *observer_data);

} // namespace hw::io::detail
