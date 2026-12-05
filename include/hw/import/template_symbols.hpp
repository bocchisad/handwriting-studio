#pragma once

#include "hw/domain/result.hpp"
#include "hw/io/template_manifest.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace hw::import {

struct TemplateSymbolPattern {
    std::uint32_t rows{};
    std::uint32_t columns{};
    // One byte per module: 1 is black, 0 is white.
    std::vector<std::uint8_t> modules;

    [[nodiscard]] bool is_black(std::uint32_t row, std::uint32_t column) const noexcept;
    friend bool operator==(const TemplateSymbolPattern&, const TemplateSymbolPattern&) = default;
};

struct TemplateSymbols {
    std::string qr_payload;
    TemplateSymbolPattern qr;
    std::array<TemplateSymbolPattern, 4> aruco;
};

[[nodiscard]] std::string make_template_qr_payload(
    const io::TemplateManifest& manifest, std::uint32_t page_index);

[[nodiscard]] domain::Result<TemplateSymbols> make_template_symbols(
    const io::TemplateManifest& manifest, std::uint32_t page_index);

} // namespace hw::import
