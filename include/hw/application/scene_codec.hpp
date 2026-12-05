#pragma once

#include "hw/engine/generator.hpp"

#include <cstddef>
#include <string>
#include <string_view>

namespace hw::application {

struct SceneJsonLimits {
    std::size_t max_json_bytes{32U * 1024U * 1024U};
    std::size_t max_json_depth{64};
    std::size_t max_source_text_bytes{4U * 1024U * 1024U};
    std::size_t max_pages{100};
    std::size_t max_scene_items{1'000'000};
    std::size_t max_path_commands{10'000'000};
    double max_coordinate_abs{1'000'000.0};
};

[[nodiscard]] domain::Result<std::string> serialize_scene_json(
    const engine::GenerationResult& generated, const SceneJsonLimits& limits = {});

[[nodiscard]] domain::Result<engine::GenerationResult> parse_scene_json(
    std::string_view text, const SceneJsonLimits& limits = {});

} // namespace hw::application
