#pragma once

#include "hw/domain/result.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace hw::unicode {

struct Scalar {
    char32_t value{};
    std::size_t source_offset{};
    std::size_t source_length{};
    std::size_t normalized_offset{};
    std::size_t normalized_length{};
};

struct NormalizedText {
    std::string utf8;
    std::vector<Scalar> scalars;
};

[[nodiscard]] domain::Result<std::vector<Scalar>> decode_utf8(std::string_view text);
[[nodiscard]] domain::Result<std::string> normalize_nfc(std::string_view text);
[[nodiscard]] domain::Result<std::string> case_fold(std::string_view text);
[[nodiscard]] domain::Result<NormalizedText> normalize_graphemes(std::string_view text);
[[nodiscard]] bool is_combining_mark(char32_t scalar) noexcept;
[[nodiscard]] bool is_whitespace(char32_t scalar) noexcept;
[[nodiscard]] bool is_rtl(char32_t scalar) noexcept;
[[nodiscard]] bool is_unicode_control(char32_t scalar) noexcept;

} // namespace hw::unicode
