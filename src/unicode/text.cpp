#include "hw/unicode/text.hpp"

#include <utf8proc.h>

#include <cstdlib>
#include <limits>
#include <memory>
#include <string>
#include <utility>

namespace hw::unicode {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;

[[nodiscard]] Error invalid_utf8(std::string message)
{
    return Error{ErrorCode::invalid_utf8, std::move(message)};
}

[[nodiscard]] Error excessive_text()
{
    return Error{ErrorCode::resource_limit, "UTF-8 text exceeds the supported addressable size"};
}

[[nodiscard]] Result<std::string> map_text(const std::string_view text, const utf8proc_option_t options)
{
    if (text.empty()) {
        return std::string{};
    }
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<utf8proc_ssize_t>::max())) {
        return std::unexpected{excessive_text()};
    }
    utf8proc_uint8_t* output = nullptr;
    const auto length = utf8proc_map(
        reinterpret_cast<const utf8proc_uint8_t*>(text.data()),
        static_cast<utf8proc_ssize_t>(text.size()), &output, options);
    if (length < 0) {
        return std::unexpected{invalid_utf8("invalid UTF-8 or Unicode scalar sequence")};
    }
    std::unique_ptr<utf8proc_uint8_t, decltype(&std::free)> owned{output, &std::free};
    return std::string{reinterpret_cast<const char*>(owned.get()), static_cast<std::size_t>(length)};
}

[[nodiscard]] utf8proc_int32_t to_utf8proc(const char32_t scalar) noexcept
{
    return static_cast<utf8proc_int32_t>(scalar);
}

} // namespace

Result<std::vector<Scalar>> decode_utf8(const std::string_view text)
{
    if (text.size() > static_cast<std::size_t>(std::numeric_limits<utf8proc_ssize_t>::max())) {
        return std::unexpected{excessive_text()};
    }
    std::vector<Scalar> result;
    result.reserve(text.size());
    utf8proc_ssize_t offset = 0;
    const auto length = static_cast<utf8proc_ssize_t>(text.size());
    while (offset < length) {
        utf8proc_int32_t scalar{};
        const auto count = utf8proc_iterate(
            reinterpret_cast<const utf8proc_uint8_t*>(text.data() + offset), length - offset, &scalar);
        if (count <= 0) {
            return std::unexpected{invalid_utf8("invalid UTF-8 byte sequence")};
        }
        result.push_back(Scalar{static_cast<char32_t>(scalar), static_cast<std::size_t>(offset),
                                static_cast<std::size_t>(count), static_cast<std::size_t>(offset),
                                static_cast<std::size_t>(count)});
        offset += count;
    }
    return result;
}

Result<std::string> normalize_nfc(const std::string_view text)
{
    return map_text(text, static_cast<utf8proc_option_t>(UTF8PROC_STABLE | UTF8PROC_COMPOSE));
}

Result<std::string> case_fold(const std::string_view text)
{
    return map_text(text, static_cast<utf8proc_option_t>(
                             UTF8PROC_STABLE | UTF8PROC_COMPOSE | UTF8PROC_CASEFOLD));
}

Result<NormalizedText> normalize_graphemes(const std::string_view text)
{
    const auto decoded = decode_utf8(text);
    if (!decoded) {
        return std::unexpected{decoded.error()};
    }
    NormalizedText result;
    result.utf8.reserve(text.size());
    result.scalars.reserve(decoded->size());
    if (decoded->empty()) {
        return result;
    }

    std::size_t cluster_start = 0;
    utf8proc_int32_t grapheme_state = 0;
    for (std::size_t index = 1; index <= decoded->size(); ++index) {
        bool boundary = index == decoded->size();
        if (!boundary) {
            boundary = utf8proc_grapheme_break_stateful(
                           to_utf8proc((*decoded)[index - 1U].value),
                           to_utf8proc((*decoded)[index].value), &grapheme_state) != 0;
        }
        if (!boundary) {
            continue;
        }

        const std::size_t byte_start = (*decoded)[cluster_start].source_offset;
        const auto& last_scalar = (*decoded)[index - 1U];
        const std::size_t byte_end = last_scalar.source_offset + last_scalar.source_length;
        const auto normalized = normalize_nfc(text.substr(byte_start, byte_end - byte_start));
        if (!normalized) {
            return std::unexpected{normalized.error()};
        }
        const std::size_t normalized_start = result.utf8.size();
        result.utf8 += *normalized;
        const auto normalized_scalars = decode_utf8(*normalized);
        if (!normalized_scalars) {
            return std::unexpected{normalized_scalars.error()};
        }
        const std::size_t source_length = byte_end - byte_start;
        for (const auto& scalar : *normalized_scalars) {
            result.scalars.push_back(Scalar{scalar.value, byte_start, source_length,
                                            normalized_start + scalar.normalized_offset,
                                            scalar.normalized_length});
        }
        cluster_start = index;
        grapheme_state = 0;
    }
    return result;
}

bool is_combining_mark(const char32_t scalar) noexcept
{
    const auto category = utf8proc_category(to_utf8proc(scalar));
    return category == UTF8PROC_CATEGORY_MN || category == UTF8PROC_CATEGORY_MC ||
           category == UTF8PROC_CATEGORY_ME;
}

bool is_whitespace(const char32_t scalar) noexcept
{
    if (scalar == U'\t' || scalar == U'\n' || scalar == U'\v' || scalar == U'\f' || scalar == U'\r') {
        return true;
    }
    const auto category = utf8proc_category(to_utf8proc(scalar));
    return category == UTF8PROC_CATEGORY_ZS || category == UTF8PROC_CATEGORY_ZL ||
           category == UTF8PROC_CATEGORY_ZP;
}

bool is_rtl(const char32_t scalar) noexcept
{
    const auto* properties = utf8proc_get_property(to_utf8proc(scalar));
    if (properties == nullptr) {
        return false;
    }
    const auto bidi_class = properties->bidi_class;
    return bidi_class == UTF8PROC_BIDI_CLASS_R || bidi_class == UTF8PROC_BIDI_CLASS_AL ||
           bidi_class == UTF8PROC_BIDI_CLASS_AN;
}

bool is_unicode_control(const char32_t scalar) noexcept
{
    const auto category = utf8proc_category(to_utf8proc(scalar));
    return category == UTF8PROC_CATEGORY_CC || category == UTF8PROC_CATEGORY_CF ||
           category == UTF8PROC_CATEGORY_CS;
}

} // namespace hw::unicode
