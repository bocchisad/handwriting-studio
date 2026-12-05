#include "hw/io/svg_reader.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace {

constexpr std::size_t kMaxInputBytes = 1024U * 1024U;

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, const std::size_t size)
{
    if (size > kMaxInputBytes) return 0;

    const auto bytes = std::as_bytes(std::span{data, size});
    hw::io::SvgLimits limits;
    limits.max_bytes = kMaxInputBytes;
    limits.max_xml_depth = 32U;
    limits.max_xml_nodes = 10'000U;
    limits.geometry.max_commands = 50'000U;
    limits.geometry.max_coordinate_abs = 1'000'000.0;
    static_cast<void>(hw::io::read_svg(bytes, limits));
    return 0;
}
