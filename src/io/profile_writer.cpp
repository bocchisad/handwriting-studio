#include "hw/io/profile_loader.hpp"

#include "hw/unicode/text.hpp"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace hw::io {
namespace {

using Json = nlohmann::json;
using domain::Error;
using domain::ErrorCode;
using domain::Result;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] Result<std::vector<std::byte>> bytes(const std::string& value)
{
    const auto* begin = reinterpret_cast<const std::byte*>(value.data());
    return std::vector<std::byte>{begin, begin + static_cast<std::ptrdiff_t>(value.size())};
}

[[nodiscard]] std::string context_name(const profile::GlyphContext context)
{
    switch (context) {
    case profile::GlyphContext::isolated: return "isolated";
    case profile::GlyphContext::initial: return "initial";
    case profile::GlyphContext::medial: return "medial";
    case profile::GlyphContext::final: return "final";
    }
    return {};
}

[[nodiscard]] std::string color_hex(const geometry::Color color)
{
    constexpr char digits[] = "0123456789ABCDEF";
    std::string result{"#00000000"};
    const std::array<std::uint8_t, 4> components{color.red, color.green, color.blue, color.alpha};
    for (std::size_t index = 0; index < components.size(); ++index) {
        result[1U + index * 2U] = digits[components[index] >> 4U];
        result[2U + index * 2U] = digits[components[index] & 0x0fU];
    }
    return result;
}

[[nodiscard]] Result<std::string> number(const double value)
{
    if (!std::isfinite(value)) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "profile contains a non-finite path coordinate")};
    }
    std::array<char, 64> buffer{};
    const auto formatted = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value,
                                         std::chars_format::general,
                                         std::numeric_limits<double>::max_digits10);
    if (formatted.ec != std::errc{}) {
        return std::unexpected{make_error(ErrorCode::io_error, "cannot format profile path coordinate")};
    }
    return std::string{buffer.data(), formatted.ptr};
}

[[nodiscard]] Result<void> append_point(std::string& destination, const geometry::Point point)
{
    const auto x = number(point.x);
    const auto y = number(point.y);
    if (!x || !y) {
        return std::unexpected{!x ? x.error() : y.error()};
    }
    destination += *x;
    destination.push_back(' ');
    destination += *y;
    return {};
}

[[nodiscard]] Result<std::string> path_data(const geometry::Path& path)
{
    std::string result;
    for (const auto& command : path.commands) {
        if (!result.empty()) {
            result.push_back(' ');
        }
        const auto appended = std::visit([&](const auto& value) -> Result<void> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, geometry::MoveTo>) {
                result.push_back('M');
                result.push_back(' ');
                return append_point(result, value.point);
            } else if constexpr (std::is_same_v<T, geometry::LineTo>) {
                result.push_back('L');
                result.push_back(' ');
                return append_point(result, value.point);
            } else if constexpr (std::is_same_v<T, geometry::QuadraticTo>) {
                result.push_back('Q');
                result.push_back(' ');
                if (const auto control = append_point(result, value.control); !control) {
                    return control;
                }
                result.push_back(' ');
                return append_point(result, value.point);
            } else if constexpr (std::is_same_v<T, geometry::CubicTo>) {
                result.push_back('C');
                result.push_back(' ');
                if (const auto control1 = append_point(result, value.control1); !control1) {
                    return control1;
                }
                result.push_back(' ');
                if (const auto control2 = append_point(result, value.control2); !control2) {
                    return control2;
                }
                result.push_back(' ');
                return append_point(result, value.point);
            } else {
                result.push_back('Z');
                return {};
            }
        }, command);
        if (!appended) {
            return std::unexpected{appended.error()};
        }
    }
    return result;
}

[[nodiscard]] std::string line_cap_name(const geometry::StrokeLineCap cap)
{
    switch (cap) {
    case geometry::StrokeLineCap::butt: return "butt";
    case geometry::StrokeLineCap::round: return "round";
    case geometry::StrokeLineCap::square: return "square";
    }
    return "butt";
}

[[nodiscard]] std::string line_join_name(const geometry::StrokeLineJoin join)
{
    switch (join) {
    case geometry::StrokeLineJoin::miter: return "miter";
    case geometry::StrokeLineJoin::round: return "round";
    case geometry::StrokeLineJoin::bevel: return "bevel";
    }
    return "miter";
}

[[nodiscard]] Result<std::string> svg_document(const profile::ProfileSnapshot& snapshot,
                                                const profile::GlyphVariant& variant)
{
    std::string result = "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " +
                         std::to_string(snapshot.metrics.units_per_em) + " " +
                         std::to_string(snapshot.metrics.units_per_em) + "\">";
    for (const auto& styled_path : variant.paths) {
        const auto data = path_data(styled_path.path);
        if (!data) {
            return std::unexpected{data.error()};
        }
        result += "<path d=\"" + *data + "\" fill=\"" +
                  (styled_path.paint.fill ? color_hex(*styled_path.paint.fill) : "none") +
                  "\" fill-rule=\"" +
                  (styled_path.paint.fill_rule == geometry::FillRule::evenodd ? "evenodd" : "nonzero") +
                  "\" stroke=\"" +
                  (styled_path.paint.stroke ? color_hex(styled_path.paint.stroke->color) : "none") + "\"";
        if (styled_path.paint.stroke) {
            const auto width = number(styled_path.paint.stroke->width);
            if (!width) {
                return std::unexpected{width.error()};
            }
            result += " stroke-width=\"" + *width + "\" stroke-linecap=\"" +
                      line_cap_name(styled_path.paint.stroke->line_cap) + "\" stroke-linejoin=\"" +
                      line_join_name(styled_path.paint.stroke->line_join) + "\"";
        }
        result += "/>";
    }
    result += "</svg>";
    return result;
}

[[nodiscard]] Result<std::string> sha256_hex(const std::span<const std::byte> input)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int digest_size = 0;
    if (EVP_Digest(input.data(), input.size(), digest.data(), &digest_size, EVP_sha256(), nullptr) != 1 ||
        digest_size != 32U) {
        return std::unexpected{make_error(ErrorCode::io_error, "OpenSSL EVP SHA-256 failed")};
    }
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(64U);
    for (unsigned int index = 0; index < digest_size; ++index) {
        result.push_back(digits[digest[index] >> 4U]);
        result.push_back(digits[digest[index] & 0x0fU]);
    }
    return result;
}

[[nodiscard]] Result<std::string> glyph_directory_name(const std::string_view key)
{
    const auto decoded = unicode::decode_utf8(key);
    if (!decoded) {
        return std::unexpected{decoded.error()};
    }
    constexpr char digits[] = "0123456789ABCDEF";
    std::string result;
    for (std::size_t index = 0; index < decoded->size(); ++index) {
        if (index != 0U) {
            result.push_back('_');
        }
        result += "U+";
        std::array<char, 8> buffer{};
        std::size_t count = 0;
        std::uint32_t value = static_cast<std::uint32_t>((*decoded)[index].value);
        do {
            buffer[count++] = digits[value & 0x0fU];
            value >>= 4U;
        } while (value != 0U);
        while (count < 4U) {
            buffer[count++] = '0';
        }
        while (count > 0U) {
            result.push_back(buffer[--count]);
        }
    }
    return result;
}

void append_json_entry(std::vector<ArchiveEntry>& entries, const std::string& name, const Json& value)
{
    const std::string encoded = value.dump();
    const auto content = bytes(encoded);
    if (content) {
        entries.push_back(ArchiveEntry{name, *content});
    }
}

[[nodiscard]] Json anchors_json(const profile::JoinAnchors& anchors)
{
    Json result = Json::object();
    const auto point_json = [](const geometry::Point point) {
        return Json::array({point.x, point.y});
    };
    if (anchors.entry) result["entry"] = point_json(*anchors.entry);
    if (anchors.exit) result["exit"] = point_json(*anchors.exit);
    return result;
}

[[nodiscard]] Json preset_json(const profile::CursivePreset& preset)
{
    return Json{
        {"id", preset.id}, {"name", preset.name},
        {"min_scale", preset.min_scale}, {"max_scale", preset.max_scale},
        {"min_shear", preset.min_shear}, {"max_shear", preset.max_shear},
        {"min_tracking_em", preset.min_tracking_em},
        {"max_tracking_em", preset.max_tracking_em},
        {"max_join_correction_em", preset.max_join_correction_em},
    };
}

} // namespace

Result<std::vector<ArchiveEntry>> serialize_profile_snapshot(
    const profile::ProfileSnapshot& snapshot, const LoadLimits& limits)
{
    try {
        if (const auto valid = profile::validate_snapshot(snapshot); !valid) {
            return std::unexpected{valid.error()};
        }
        std::vector<const profile::Glyph*> glyphs;
        glyphs.reserve(snapshot.glyphs.size());
        for (const auto& glyph : snapshot.glyphs) {
            glyphs.push_back(&glyph);
        }
        std::ranges::sort(glyphs, {}, [](const profile::Glyph* glyph) -> const std::string& {
            return glyph->key;
        });

        Json glyph_keys = Json::array();
        for (const auto* glyph : glyphs) {
            const auto normalized_key = unicode::normalize_nfc(glyph->key);
            if (!normalized_key || *normalized_key != glyph->key) {
                return std::unexpected{make_error(ErrorCode::invalid_profile,
                                                  "profile glyph keys must be canonical NFC UTF-8")};
            }
            glyph_keys.push_back(glyph->key);
        }
        std::vector<const profile::CursivePreset*> presets;
        presets.reserve(snapshot.presets.size());
        for (const auto& preset : snapshot.presets) presets.push_back(&preset);
        std::ranges::sort(presets, {}, [](const profile::CursivePreset* preset) -> const std::string& {
            return preset->id;
        });
        Json preset_values = Json::array();
        for (const auto* preset : presets) preset_values.push_back(preset_json(*preset));
        Json profile_json{
            {"id", snapshot.id}, {"name", snapshot.name}, {"revision", snapshot.revision},
            {"languages", snapshot.languages},
            {"metrics", Json{{"units_per_em", snapshot.metrics.units_per_em},
                              {"baseline", snapshot.metrics.baseline},
                              {"x_height", snapshot.metrics.x_height},
                              {"ascender", snapshot.metrics.ascender},
                              {"descender", snapshot.metrics.descender}}},
            {"glyph_keys", std::move(glyph_keys)},
            {"presets", std::move(preset_values)},
        };

        std::vector<ArchiveEntry> entries;
        append_json_entry(entries, "profile.json", profile_json);
        for (const auto* glyph : glyphs) {
            const auto directory = glyph_directory_name(glyph->key);
            if (!directory) {
                return std::unexpected{directory.error()};
            }
            std::vector<const profile::GlyphVariant*> variants;
            variants.reserve(glyph->variants.size());
            for (const auto& variant : glyph->variants) {
                variants.push_back(&variant);
            }
            std::ranges::sort(variants, {}, [](const profile::GlyphVariant* variant) -> const std::string& {
                return variant->id;
            });
            Json variant_json = Json::array();
            for (std::size_t index = 0; index < variants.size(); ++index) {
                const auto* variant = variants[index];
                std::string filename = std::to_string(index + 1U);
                if (filename.size() < 3U) {
                    filename.insert(filename.begin(), 3U - filename.size(), '0');
                }
                filename += ".svg";
                Json value{{"id", variant->id}, {"file", filename},
                           {"kind", variant->kind == profile::GlyphKind::stroke ? "stroke" : "outline"},
                           {"advance", variant->advance}, {"baseline", variant->baseline},
                           {"weight", variant->weight}};
                if (!variant->contexts.empty()) {
                    Json contexts = Json::array();
                    for (const auto context : variant->contexts) {
                        contexts.push_back(context_name(context));
                    }
                    value["contexts"] = std::move(contexts);
                }
                if (variant->anchors) value["anchors"] = anchors_json(*variant->anchors);
                variant_json.push_back(std::move(value));
                const auto svg = svg_document(snapshot, *variant);
                if (!svg) {
                    return std::unexpected{svg.error()};
                }
                if (svg->size() > limits.svg.max_bytes) {
                    return std::unexpected{make_error(ErrorCode::resource_limit,
                                                      "serialized profile SVG exceeds configured byte limit")};
                }
                const auto encoded_svg = bytes(*svg);
                if (!encoded_svg) {
                    return std::unexpected{encoded_svg.error()};
                }
                entries.push_back(ArchiveEntry{"glyphs/" + *directory + "/" + filename, *encoded_svg});
            }
            append_json_entry(entries, "glyphs/" + *directory + "/metadata.json",
                              Json{{"key", glyph->key}, {"variants", std::move(variant_json)}});
        }
        std::vector<const profile::LigatureDefinition*> ligatures;
        ligatures.reserve(snapshot.ligatures.size());
        for (const auto& ligature : snapshot.ligatures) ligatures.push_back(&ligature);
        std::ranges::sort(ligatures, {}, [](const profile::LigatureDefinition* ligature) -> const std::string& {
            return ligature->id;
        });
        for (const auto* ligature : ligatures) {
            std::vector<const profile::GlyphVariant*> variants;
            variants.reserve(ligature->variants.size());
            for (const auto& variant : ligature->variants) variants.push_back(&variant);
            std::ranges::sort(variants, {}, [](const profile::GlyphVariant* variant) -> const std::string& {
                return variant->id;
            });
            Json sequence = Json::array();
            for (const auto& key : ligature->sequence) sequence.push_back(key);
            Json variant_json = Json::array();
            for (std::size_t index = 0; index < variants.size(); ++index) {
                const auto* variant = variants[index];
                std::string filename = std::to_string(index + 1U);
                if (filename.size() < 3U) filename.insert(filename.begin(), 3U - filename.size(), '0');
                filename += ".svg";
                Json value{{"id", variant->id}, {"file", filename},
                           {"kind", variant->kind == profile::GlyphKind::stroke ? "stroke" : "outline"},
                           {"advance", variant->advance}, {"baseline", variant->baseline},
                           {"weight", variant->weight}};
                if (variant->anchors) value["anchors"] = anchors_json(*variant->anchors);
                variant_json.push_back(std::move(value));
                const auto svg = svg_document(snapshot, *variant);
                if (!svg) return std::unexpected{svg.error()};
                if (svg->size() > limits.svg.max_bytes) {
                    return std::unexpected{make_error(ErrorCode::resource_limit,
                                                      "serialized ligature SVG exceeds configured byte limit")};
                }
                const auto encoded_svg = bytes(*svg);
                if (!encoded_svg) return std::unexpected{encoded_svg.error()};
                entries.push_back(ArchiveEntry{"ligatures/" + ligature->id + "/" + filename,
                                                *encoded_svg});
            }
            append_json_entry(entries, "ligatures/" + ligature->id + "/metadata.json",
                              Json{{"id", ligature->id}, {"sequence", std::move(sequence)},
                                   {"variants", std::move(variant_json)}});
        }
        std::ranges::sort(entries, {}, &ArchiveEntry::name);
        Json hashes = Json::object();
        for (const auto& entry : entries) {
            const auto hash = sha256_hex(entry.bytes);
            if (!hash) {
                return std::unexpected{hash.error()};
            }
            hashes[entry.name] = *hash;
        }
        Json manifest{{"format", "hwprofile"}, {"format_version", 2},
                      {"profile_id", snapshot.id}, {"entry_hashes", std::move(hashes)}};
        append_json_entry(entries, "manifest.json", manifest);
        if (entries.size() > limits.max_entries) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "serialized profile entry count exceeds configured limit")};
        }
        std::size_t expanded = 0;
        for (const auto& entry : entries) {
            if (entry.bytes.size() > limits.max_entry_bytes ||
                entry.bytes.size() > limits.max_expanded_bytes - expanded) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "serialized profile size exceeds configured limit")};
            }
            expanded += entry.bytes.size();
        }
        return entries;
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to serialize profile within configured limits")};
    } catch (const nlohmann::json::exception& exception) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{"cannot serialize profile JSON: "} + exception.what())};
    }
}

Result<std::shared_ptr<const profile::ProfileSnapshot>> save_profile_snapshot_atomically(
    const profile::ProfileSnapshot& snapshot,
    const std::filesystem::path& destination,
    const LoadLimits& limits)
{
    const auto entries = serialize_profile_snapshot(snapshot, limits);
    if (!entries) {
        return std::unexpected{entries.error()};
    }
    const auto canonical = load_profile_entries(*entries, limits);
    if (!canonical) {
        return std::unexpected{canonical.error()};
    }
    const ArchiveLimits archive_limits{
        .max_compressed_bytes = limits.max_compressed_archive_bytes,
        .max_expanded_bytes = limits.max_expanded_bytes,
        .max_entries = limits.max_entries,
        .max_entry_bytes = limits.max_entry_bytes,
    };
    const auto written = write_zip_archive_atomically(destination, *entries, archive_limits);
    if (!written) {
        return std::unexpected{written.error()};
    }
    return *canonical;
}

} // namespace hw::io
