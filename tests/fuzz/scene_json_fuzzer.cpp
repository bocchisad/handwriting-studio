#include "hw/application/scene_codec.hpp"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace {

constexpr std::size_t kMaxInputBytes = 1024U * 1024U;

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, const std::size_t size)
{
    if (size > kMaxInputBytes) return 0;

    const std::string_view json{reinterpret_cast<const char*>(data), size};
    hw::application::SceneJsonLimits limits;
    limits.max_json_bytes = kMaxInputBytes;
    limits.max_json_depth = 32U;
    limits.max_source_text_bytes = 512U * 1024U;
    limits.max_pages = 100U;
    limits.max_scene_items = 50'000U;
    limits.max_path_commands = 100'000U;
    limits.max_coordinate_abs = 1'000'000.0;
    static_cast<void>(hw::application::parse_scene_json(json, limits));
    return 0;
}
