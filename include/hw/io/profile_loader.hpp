#pragma once

#include "hw/io/archive.hpp"
#include "hw/profile/profile.hpp"
#include "hw/io/svg_reader.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

namespace hw::io {

struct LoadLimits {
    std::size_t max_compressed_archive_bytes{128U * 1024U * 1024U};
    std::size_t max_expanded_bytes{512U * 1024U * 1024U};
    std::size_t max_entries{25'000};
    std::size_t max_entry_bytes{32U * 1024U * 1024U};
    std::size_t max_json_depth{64};
    SvgLimits svg{};
};

[[nodiscard]] domain::Result<std::shared_ptr<const profile::ProfileSnapshot>> load_profile(
    const std::filesystem::path& source, const LoadLimits& limits = {});

[[nodiscard]] domain::Result<std::shared_ptr<const profile::ProfileSnapshot>> load_profile_entries(
    std::span<const ArchiveEntry> entries, const LoadLimits& limits = {});

[[nodiscard]] domain::Result<std::vector<ArchiveEntry>> serialize_profile_snapshot(
    const profile::ProfileSnapshot& snapshot, const LoadLimits& limits = {});

[[nodiscard]] domain::Result<std::shared_ptr<const profile::ProfileSnapshot>>
save_profile_snapshot_atomically(const profile::ProfileSnapshot& snapshot,
                                 const std::filesystem::path& destination,
                                 const LoadLimits& limits = {});

} // namespace hw::io
