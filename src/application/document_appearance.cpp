#include "hw/application/document_appearance.hpp"

#include <array>
#include <cstddef>

namespace hw::application {
namespace {

[[nodiscard]] int hex_digit(const char value) noexcept
{
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

} // namespace

std::string_view page_background_style_name(const PageBackgroundStyle style) noexcept
{
    switch (style) {
    case PageBackgroundStyle::blank: return "blank";
    case PageBackgroundStyle::ruled: return "ruled";
    case PageBackgroundStyle::grid: return "grid";
    }
    return "";
}

domain::Result<PageBackgroundStyle> parse_page_background_style(const std::string_view value)
{
    if (value == "blank") return PageBackgroundStyle::blank;
    if (value == "ruled") return PageBackgroundStyle::ruled;
    if (value == "grid") return PageBackgroundStyle::grid;
    return std::unexpected{domain::Error{domain::ErrorCode::parse_error,
        "page background style must be 'blank', 'ruled', or 'grid'"}};
}

std::string page_color_to_hex(const geometry::Color color)
{
    constexpr char digits[] = "0123456789abcdef";
    const std::array<std::uint8_t, 4> channels{color.red, color.green, color.blue, color.alpha};
    std::string result{"#"};
    result.reserve(9U);
    for (const std::uint8_t channel : channels) {
        result.push_back(digits[channel >> 4U]);
        result.push_back(digits[channel & 0x0fU]);
    }
    return result;
}

domain::Result<geometry::Color> parse_page_color(const std::string_view value)
{
    if (value.size() != 9U || value.front() != '#') {
        return std::unexpected{domain::Error{domain::ErrorCode::parse_error,
            "page color must use #RRGGBBAA notation"}};
    }
    std::array<std::uint8_t, 4> channels{};
    for (std::size_t index = 0U; index < channels.size(); ++index) {
        const int high = hex_digit(value[1U + index * 2U]);
        const int low = hex_digit(value[2U + index * 2U]);
        if (high < 0 || low < 0) {
            return std::unexpected{domain::Error{domain::ErrorCode::parse_error,
                "page color contains a non-hexadecimal digit"}};
        }
        channels[index] = static_cast<std::uint8_t>((high << 4) | low);
    }
    return geometry::Color{channels[0], channels[1], channels[2], channels[3]};
}

domain::Result<void> validate_document_appearance(const DocumentAppearance& appearance)
{
    if (page_background_style_name(appearance.background_style).empty()) {
        return std::unexpected{domain::Error{domain::ErrorCode::invalid_argument,
            "document page background style is invalid"}};
    }
    return {};
}

} // namespace hw::application
