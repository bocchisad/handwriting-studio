#pragma once

#include "hw/geometry/geometry.hpp"

#include <cstddef>
#include <span>
#include <vector>

namespace hw::io {

struct SvgLimits {
    std::size_t max_bytes{1024U * 1024U};
    std::size_t max_xml_depth{64};
    std::size_t max_xml_nodes{100'000};
    geometry::GeometryLimits geometry{};
};

struct SvgDocument {
    geometry::Bounds view_box;
    std::vector<geometry::StyledPath> paths;
};

[[nodiscard]] domain::Result<SvgDocument> read_svg(
    std::span<const std::byte> bytes, const SvgLimits& limits = {});

} // namespace hw::io
