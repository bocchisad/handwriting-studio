#pragma once

#include "hw/domain/result.hpp"
#include "hw/geometry/geometry.hpp"

#include <string>
#include <string_view>

namespace hw::application {

enum class PageBackgroundStyle {
    blank,
    ruled,
    grid,
};

struct DocumentAppearance {
    PageBackgroundStyle background_style{PageBackgroundStyle::blank};
    geometry::Color page_color{255, 255, 255, 255};
    friend bool operator==(const DocumentAppearance&, const DocumentAppearance&) = default;
};

[[nodiscard]] std::string_view page_background_style_name(PageBackgroundStyle style) noexcept;
[[nodiscard]] domain::Result<PageBackgroundStyle> parse_page_background_style(std::string_view value);
[[nodiscard]] std::string page_color_to_hex(geometry::Color color);
[[nodiscard]] domain::Result<geometry::Color> parse_page_color(std::string_view value);
[[nodiscard]] domain::Result<void> validate_document_appearance(const DocumentAppearance& appearance);

} // namespace hw::application
