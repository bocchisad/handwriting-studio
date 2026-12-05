#pragma once

#include "hw/application/scene_codec.hpp"
#include "hw/application/document_appearance.hpp"
#include "hw/io/archive.hpp"
#include "hw/io/profile_loader.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace hw::application {

struct ProjectSnapshot {
    std::string project_id;
    std::uint64_t revision{};
    std::string source_text;
    engine::GenerationSettings settings;
    std::shared_ptr<const profile::ProfileSnapshot> profile;
    engine::GenerationResult generation;
    // Hash of the profile used for this frozen scene. It can differ from the
    // canonicalized embedded profile's content_hash after archive round-trip.
    std::string generation_profile_content_hash;
    DocumentAppearance appearance;
};

struct ProjectLimits {
    io::ArchiveLimits archive{};
    io::LoadLimits profile{};
    std::size_t max_json_bytes{32U * 1024U * 1024U};
    std::size_t max_json_depth{64};
    std::size_t max_source_text_bytes{4U * 1024U * 1024U};
    std::size_t max_pages{100};
    std::size_t max_scene_items{1'000'000};
    std::size_t max_path_commands{10'000'000};
    double max_coordinate_abs{1'000'000.0};
};

using ProjectLoadLimits = ProjectLimits;
using ProjectSaveLimits = ProjectLimits;

[[nodiscard]] domain::Result<ProjectSnapshot> load_project(
    const std::filesystem::path& path, const ProjectLoadLimits& limits = {});

[[nodiscard]] domain::Result<void> save_project(
    const ProjectSnapshot& snapshot, const std::filesystem::path& path,
    const ProjectSaveLimits& limits = {});

[[nodiscard]] domain::Result<void> save_project_with_backup(
    const ProjectSnapshot& snapshot, const std::filesystem::path& path,
    const ProjectSaveLimits& limits = {});

} // namespace hw::application
