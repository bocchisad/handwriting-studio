#include "hw/io/template_manifest.hpp"

#include "hw/unicode/text.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace hw::io {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;
using Json = nlohmann::json;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] bool is_hex(const char value) noexcept
{
    return (value >= '0' && value <= '9') || (value >= 'a' && value <= 'f');
}

[[nodiscard]] bool valid_uuid(const std::string_view value) noexcept
{
    if (value.size() != 36U) {
        return false;
    }
    for (std::size_t index = 0; index < value.size(); ++index) {
        const bool separator = index == 8U || index == 13U || index == 18U || index == 23U;
        if (separator ? value[index] != '-' : !is_hex(value[index])) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] bool valid_sha256(const std::string_view value) noexcept
{
    return value.size() == 64U && std::ranges::all_of(value, is_hex);
}

[[nodiscard]] bool valid_stable_id(const std::string_view value) noexcept
{
    if (value.empty() || value.size() > 64U) {
        return false;
    }
    return std::ranges::all_of(value, [](const char character) {
        return (character >= 'a' && character <= 'z') ||
               (character >= 'A' && character <= 'Z') ||
               (character >= '0' && character <= '9') || character == '-' || character == '_';
    });
}

[[nodiscard]] bool valid_glyph_key(const std::string_view key)
{
    if (key.empty() || key.size() > 128U) {
        return false;
    }
    const auto decoded = unicode::decode_utf8(key);
    const auto normalized = unicode::normalize_nfc(key);
    if (!decoded || !normalized || *normalized != key || decoded->empty() || decoded->size() > 16U) {
        return false;
    }
    return std::ranges::none_of(*decoded, [](const unicode::Scalar& scalar) {
        return unicode::is_unicode_control(scalar.value) || unicode::is_whitespace(scalar.value);
    });
}

[[nodiscard]] bool finite_positive(const double value) noexcept
{
    return std::isfinite(value) && value > 0.0;
}

[[nodiscard]] bool rectangle_inside(const TemplateRectMm& rectangle,
                                    const double width, const double height) noexcept
{
    return finite_positive(rectangle.width) && finite_positive(rectangle.height) &&
           std::isfinite(rectangle.x) && std::isfinite(rectangle.y) && rectangle.x >= 0.0 &&
           rectangle.y >= 0.0 && rectangle.x + rectangle.width <= width &&
           rectangle.y + rectangle.height <= height;
}

[[nodiscard]] bool contains(const TemplateRectMm& outer, const TemplateRectMm& inner) noexcept
{
    return inner.x >= outer.x && inner.y >= outer.y &&
           inner.x + inner.width <= outer.x + outer.width &&
           inner.y + inner.height <= outer.y + outer.height;
}

[[nodiscard]] bool overlaps(const TemplateRectMm& left, const TemplateRectMm& right) noexcept
{
    return left.x < right.x + right.width && right.x < left.x + left.width &&
           left.y < right.y + right.height && right.y < left.y + left.height;
}

[[nodiscard]] TemplateRectMm marker_bounds(const TemplateMarkerManifest& marker) noexcept
{
    const double radius = marker.size_mm / 2.0;
    return TemplateRectMm{marker.center_mm.x - radius, marker.center_mm.y - radius,
                          marker.size_mm, marker.size_mm};
}

[[nodiscard]] bool json_depth_within_limit(const std::string_view text, const std::size_t limit) noexcept
{
    std::size_t depth{};
    bool in_string{};
    bool escaped{};
    for (const char character : text) {
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (character == '\\') {
                escaped = true;
            } else if (character == '"') {
                in_string = false;
            }
            continue;
        }
        if (character == '"') {
            in_string = true;
        } else if (character == '{' || character == '[') {
            ++depth;
            if (depth > limit) {
                return false;
            }
        } else if ((character == '}' || character == ']') && depth > 0U) {
            --depth;
        }
    }
    return true;
}

[[nodiscard]] bool exact_keys(const Json& value, const std::initializer_list<std::string_view> keys)
{
    if (!value.is_object() || value.size() != keys.size()) {
        return false;
    }
    return std::ranges::all_of(keys, [&value](const std::string_view key) {
        return value.contains(std::string{key});
    });
}

[[nodiscard]] Json rect_to_json(const TemplateRectMm& rectangle)
{
    return Json{{"x", rectangle.x}, {"y", rectangle.y},
                {"width", rectangle.width}, {"height", rectangle.height}};
}

[[nodiscard]] Json manifest_to_json(const TemplateManifest& manifest)
{
    Json pages = Json::array();
    for (const auto& page : manifest.pages) {
        Json markers = Json::array();
        for (const auto& marker : page.markers) {
            markers.push_back(Json{
                {"id", marker.id},
                {"center_mm", {{"x", marker.center_mm.x}, {"y", marker.center_mm.y}}},
                {"size_mm", marker.size_mm},
            });
        }
        Json cells = Json::array();
        for (const auto& cell : page.cells) {
            cells.push_back(Json{
                {"id", cell.id},
                {"glyph_key", cell.glyph_key},
                {"cell_rect_mm", rect_to_json(cell.cell_rect_mm)},
                {"em_rect_mm", rect_to_json(cell.em_rect_mm)},
                {"baseline_units", cell.baseline_units},
                {"advance_units", cell.advance_units},
            });
        }
        pages.push_back(Json{
            {"index", page.index}, {"width_mm", page.width_mm}, {"height_mm", page.height_mm},
            {"qr_center_mm", {{"x", page.qr_center_mm.x}, {"y", page.qr_center_mm.y}}},
            {"qr_size_mm", page.qr_size_mm},
            {"markers", std::move(markers)}, {"cells", std::move(cells)},
        });
    }
    const auto& metrics = manifest.source_metrics;
    return Json{
        {"schema_version", manifest.schema_version},
        {"template_id", manifest.template_id},
        {"source_profile", {
            {"id", manifest.source_profile_id},
            {"content_hash", manifest.source_profile_hash},
            {"metrics", {
                {"units_per_em", metrics.units_per_em},
                {"baseline", metrics.baseline},
                {"x_height", metrics.x_height},
                {"ascender", metrics.ascender},
                {"descender", metrics.descender},
            }},
        }},
        {"pages", std::move(pages)},
    };
}

[[nodiscard]] TemplateRectMm read_rect(const Json& value)
{
    if (!exact_keys(value, {"x", "y", "width", "height"})) {
        throw nlohmann::json::type_error::create(302, "rectangle has missing or unknown fields", &value);
    }
    return TemplateRectMm{value.at("x").get<double>(), value.at("y").get<double>(),
                          value.at("width").get<double>(), value.at("height").get<double>()};
}

[[nodiscard]] std::uint32_t read_uint32(const Json& value)
{
    if (!value.is_number_integer()) {
        throw nlohmann::json::type_error::create(302, "expected a nonnegative integer", &value);
    }
    const auto number = value.get<std::int64_t>();
    if (number < 0 || static_cast<std::uint64_t>(number) >
                          static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
        throw nlohmann::json::out_of_range::create(406, "integer is outside uint32 range", &value);
    }
    return static_cast<std::uint32_t>(number);
}

[[nodiscard]] TemplateManifest parse_manifest(const Json& document)
{
    if (!exact_keys(document, {"schema_version", "template_id", "source_profile", "pages"})) {
        throw nlohmann::json::type_error::create(302, "manifest has missing or unknown fields", &document);
    }
    const auto version = read_uint32(document.at("schema_version"));
    if (version != 1U) {
        throw std::domain_error{"unsupported template manifest schema version"};
    }
    const auto& source = document.at("source_profile");
    if (!exact_keys(source, {"id", "content_hash", "metrics"})) {
        throw nlohmann::json::type_error::create(302, "source profile has missing or unknown fields", &source);
    }
    const auto& metrics = source.at("metrics");
    if (!exact_keys(metrics, {"units_per_em", "baseline", "x_height", "ascender", "descender"})) {
        throw nlohmann::json::type_error::create(302, "source metrics have missing or unknown fields", &metrics);
    }
    if (!document.at("pages").is_array()) {
        throw nlohmann::json::type_error::create(302, "pages must be an array", &document.at("pages"));
    }

    TemplateManifest manifest;
    manifest.schema_version = version;
    manifest.template_id = document.at("template_id").get<std::string>();
    manifest.source_profile_id = source.at("id").get<std::string>();
    manifest.source_profile_hash = source.at("content_hash").get<std::string>();
    manifest.source_metrics = profile::ProfileMetrics{
        read_uint32(metrics.at("units_per_em")),
        metrics.at("baseline").get<double>(), metrics.at("x_height").get<double>(),
        metrics.at("ascender").get<double>(), metrics.at("descender").get<double>(),
    };

    for (const auto& page_json : document.at("pages")) {
        if (!exact_keys(page_json, {"index", "width_mm", "height_mm", "qr_center_mm", "qr_size_mm",
                                    "markers", "cells"}) ||
            !page_json.at("markers").is_array() || !page_json.at("cells").is_array() ||
            page_json.at("markers").size() != 4U ||
            !exact_keys(page_json.at("qr_center_mm"), {"x", "y"})) {
            throw nlohmann::json::type_error::create(302, "page has invalid fields or marker count", &page_json);
        }
        TemplatePageManifest page;
        page.index = read_uint32(page_json.at("index"));
        page.width_mm = page_json.at("width_mm").get<double>();
        page.height_mm = page_json.at("height_mm").get<double>();
        page.qr_center_mm = geometry::Point{page_json.at("qr_center_mm").at("x").get<double>(),
                                             page_json.at("qr_center_mm").at("y").get<double>()};
        page.qr_size_mm = page_json.at("qr_size_mm").get<double>();
        for (std::size_t index = 0; index < page.markers.size(); ++index) {
            const auto& marker_json = page_json.at("markers").at(index);
            if (!exact_keys(marker_json, {"id", "center_mm", "size_mm"}) ||
                !exact_keys(marker_json.at("center_mm"), {"x", "y"})) {
                throw nlohmann::json::type_error::create(302, "marker has missing or unknown fields", &marker_json);
            }
            page.markers[index] = TemplateMarkerManifest{
                read_uint32(marker_json.at("id")),
                geometry::Point{marker_json.at("center_mm").at("x").get<double>(),
                                marker_json.at("center_mm").at("y").get<double>()},
                marker_json.at("size_mm").get<double>(),
            };
        }
        for (const auto& cell_json : page_json.at("cells")) {
            if (!exact_keys(cell_json, {"id", "glyph_key", "cell_rect_mm", "em_rect_mm",
                                        "baseline_units", "advance_units"})) {
                throw nlohmann::json::type_error::create(302, "cell has missing or unknown fields", &cell_json);
            }
            page.cells.push_back(TemplateCellManifest{
                cell_json.at("id").get<std::string>(), cell_json.at("glyph_key").get<std::string>(),
                read_rect(cell_json.at("cell_rect_mm")), read_rect(cell_json.at("em_rect_mm")),
                cell_json.at("baseline_units").get<double>(), cell_json.at("advance_units").get<double>(),
            });
        }
        manifest.pages.push_back(std::move(page));
    }
    return manifest;
}

[[nodiscard]] bool exact_keys_have_valid_numbers(const TemplateManifest& manifest) noexcept
{
    const auto& metrics = manifest.source_metrics;
    if (metrics.units_per_em == 0U || metrics.units_per_em > 1'000'000U ||
        !std::isfinite(metrics.baseline) || !std::isfinite(metrics.x_height) ||
        !std::isfinite(metrics.ascender) || !std::isfinite(metrics.descender)) {
        return false;
    }
    const double units = static_cast<double>(metrics.units_per_em);
    if (metrics.baseline < 0.0 || metrics.baseline > units || metrics.ascender <= 0.0 ||
        metrics.ascender > metrics.baseline || metrics.x_height <= 0.0 ||
        metrics.x_height > metrics.ascender || metrics.descender < 0.0 ||
        metrics.descender > units - metrics.baseline) {
        return false;
    }
    return true;
}

[[nodiscard]] Result<void> write_atomically(const std::filesystem::path& destination,
                                             const std::string_view bytes)
{
    auto parent = destination.parent_path();
    if (parent.empty()) {
        parent = ".";
    }
    std::error_code directory_error;
    const bool parent_exists = std::filesystem::exists(parent, directory_error);
    if (directory_error || !parent_exists) {
        return std::unexpected{make_error(ErrorCode::io_error, "template manifest parent directory does not exist")};
    }
    static std::atomic<std::uint64_t> serial{};
    for (unsigned attempt = 0; attempt < 64U; ++attempt) {
        std::filesystem::path staged_name{u8"."};
        staged_name += destination.filename();
        staged_name += std::filesystem::path{".tmp." + std::to_string(serial.fetch_add(1U))};
        const auto staged = parent / staged_name;
#ifdef _WIN32
        HANDLE file = CreateFileW(staged.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_TEMPORARY, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) {
                continue;
            }
            return std::unexpected{make_error(ErrorCode::io_error, "cannot create template staging file")};
        }
        std::size_t offset{};
        bool write_ok = true;
        while (offset < bytes.size()) {
            const auto chunk = static_cast<DWORD>(std::min<std::size_t>(
                bytes.size() - offset, static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
            DWORD written{};
            if (WriteFile(file, bytes.data() + offset, chunk, &written, nullptr) == 0 || written != chunk) {
                write_ok = false;
                break;
            }
            offset += written;
        }
        if (write_ok && FlushFileBuffers(file) == 0) {
            write_ok = false;
        }
        CloseHandle(file);
        if (!write_ok) {
            std::error_code ignored;
            std::filesystem::remove(staged, ignored);
            return std::unexpected{make_error(ErrorCode::io_error, "cannot flush template staging file")};
        }
        if (MoveFileExW(staged.c_str(), destination.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == 0) {
            std::error_code ignored;
            std::filesystem::remove(staged, ignored);
            return std::unexpected{make_error(ErrorCode::io_error, "cannot replace template manifest")};
        }
#else
        const int file = ::open(staged.c_str(), O_CREAT | O_EXCL | O_WRONLY, S_IRUSR | S_IWUSR);
        if (file < 0) {
            if (errno == EEXIST) {
                continue;
            }
            return std::unexpected{make_error(ErrorCode::io_error, "cannot create template staging file: " +
                                                                       std::error_code{errno, std::generic_category()}.message())};
        }
        std::size_t offset{};
        bool write_ok = true;
        while (offset < bytes.size()) {
            const auto count = ::write(file, bytes.data() + offset, bytes.size() - offset);
            if (count < 0 && errno == EINTR) {
                continue;
            }
            if (count <= 0) {
                write_ok = false;
                break;
            }
            offset += static_cast<std::size_t>(count);
        }
        if (write_ok && ::fsync(file) != 0) {
            write_ok = false;
        }
        const int close_result = ::close(file);
        if (close_result != 0) {
            write_ok = false;
        }
        if (!write_ok) {
            std::error_code ignored;
            std::filesystem::remove(staged, ignored);
            return std::unexpected{make_error(ErrorCode::io_error, "cannot flush template staging file")};
        }
        if (::rename(staged.c_str(), destination.c_str()) != 0) {
            const auto error = std::error_code{errno, std::generic_category()};
            std::error_code ignored;
            std::filesystem::remove(staged, ignored);
            return std::unexpected{make_error(ErrorCode::io_error,
                                                "cannot atomically replace template manifest: " + error.message())};
        }
        const int directory = ::open(parent.c_str(), O_RDONLY);
        if (directory >= 0) {
            static_cast<void>(::fsync(directory));
            static_cast<void>(::close(directory));
        }
#endif
        return {};
    }
    return std::unexpected{make_error(ErrorCode::io_error, "cannot reserve a unique template staging file")};
}

} // namespace

Result<void> validate_template_manifest(const TemplateManifest& manifest,
                                        const TemplateManifestLimits& limits)
{
    if (manifest.schema_version != 1U) {
        return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                          "unsupported template manifest schema version")};
    }
    const auto normalized_source_id = unicode::normalize_nfc(manifest.source_profile_id);
    if (!valid_uuid(manifest.template_id) || manifest.source_profile_id.empty() ||
        manifest.source_profile_id.size() > 128U || !valid_sha256(manifest.source_profile_hash) ||
        !normalized_source_id || *normalized_source_id != manifest.source_profile_id ||
        !exact_keys_have_valid_numbers(manifest)) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "template identity, profile hash, or source metrics are invalid")};
    }
    const auto source_id_valid = unicode::decode_utf8(manifest.source_profile_id);
    if (!source_id_valid || std::ranges::any_of(*source_id_valid, [](const unicode::Scalar& scalar) {
            return unicode::is_unicode_control(scalar.value);
        })) {
        return std::unexpected{make_error(ErrorCode::invalid_argument, "source profile ID is invalid UTF-8")};
    }
    if (manifest.pages.empty() || manifest.pages.size() > limits.max_pages || limits.max_cells == 0U ||
        limits.max_pages == 0U) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "template page count is empty or exceeds the configured limit")};
    }

    std::set<std::string> cell_ids;
    std::set<std::string> glyph_keys;
    std::size_t cell_count{};
    for (std::size_t page_index = 0; page_index < manifest.pages.size(); ++page_index) {
        const auto& page = manifest.pages[page_index];
        if (page.index != page_index || !finite_positive(page.width_mm) || !finite_positive(page.height_mm) ||
            page.width_mm > 5000.0 || page.height_mm > 5000.0 || page.cells.empty()) {
            return std::unexpected{make_error(ErrorCode::invalid_argument,
                                              "template page index, physical dimensions, or cell list is invalid")};
        }
        const TemplateRectMm qr_bounds{page.qr_center_mm.x - page.qr_size_mm / 2.0,
                                       page.qr_center_mm.y - page.qr_size_mm / 2.0,
                                       page.qr_size_mm, page.qr_size_mm};
        if (!finite_positive(page.qr_size_mm) || page.qr_size_mm > 100.0 ||
            !std::isfinite(page.qr_center_mm.x) || !std::isfinite(page.qr_center_mm.y) ||
            !rectangle_inside(qr_bounds, page.width_mm, page.height_mm)) {
            return std::unexpected{make_error(ErrorCode::invalid_argument,
                                              "template QR geometry is invalid or outside its page")};
        }
        for (std::size_t marker_index = 0; marker_index < page.markers.size(); ++marker_index) {
            const auto& marker = page.markers[marker_index];
            if (marker.id != marker_index || !finite_positive(marker.size_mm) || marker.size_mm > 100.0 ||
                !std::isfinite(marker.center_mm.x) || !std::isfinite(marker.center_mm.y) ||
                !rectangle_inside(marker_bounds(marker), page.width_mm, page.height_mm)) {
                return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                  "template registration marker is invalid or outside its page")};
            }
            if (overlaps(qr_bounds, marker_bounds(marker))) {
                return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                  "template QR overlaps a registration marker")};
            }
            for (std::size_t other = marker_index + 1U; other < page.markers.size(); ++other) {
                if (overlaps(marker_bounds(marker), marker_bounds(page.markers[other]))) {
                    return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                      "template registration markers overlap")};
                }
            }
        }
        for (const auto& cell : page.cells) {
            ++cell_count;
            if (cell_count > limits.max_cells) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "template cell count exceeds the configured limit")};
            }
            if (!valid_stable_id(cell.id) || !valid_glyph_key(cell.glyph_key)) {
                return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                  "template cell ID or glyph key is invalid")};
            }
            if (!cell_ids.insert(cell.id).second || !glyph_keys.insert(cell.glyph_key).second) {
                return std::unexpected{make_error(ErrorCode::duplicate_id,
                                                  "template cell IDs and glyph keys must be unique")};
            }
            if (!rectangle_inside(cell.cell_rect_mm, page.width_mm, page.height_mm) ||
                !rectangle_inside(cell.em_rect_mm, page.width_mm, page.height_mm) ||
                !contains(cell.cell_rect_mm, cell.em_rect_mm) || !std::isfinite(cell.baseline_units) ||
                cell.baseline_units < 0.0 || cell.baseline_units > manifest.source_metrics.units_per_em ||
                !finite_positive(cell.advance_units) ||
                cell.advance_units > static_cast<double>(manifest.source_metrics.units_per_em) * 4.0) {
                return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                  "template cell geometry or glyph metrics are invalid")};
            }
            for (const auto& marker : page.markers) {
                if (overlaps(cell.cell_rect_mm, marker_bounds(marker))) {
                    return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                      "template cell overlaps a registration marker")};
                }
            }
            if (overlaps(cell.cell_rect_mm, qr_bounds)) {
                return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                  "template cell overlaps the QR symbol")};
            }
        }
        for (std::size_t left = 0; left < page.cells.size(); ++left) {
            for (std::size_t right = left + 1U; right < page.cells.size(); ++right) {
                if (overlaps(page.cells[left].cell_rect_mm, page.cells[right].cell_rect_mm)) {
                    return std::unexpected{make_error(ErrorCode::invalid_argument,
                                                      "template cell rectangles overlap")};
                }
            }
        }
    }
    if (cell_count == 0U) {
        return std::unexpected{make_error(ErrorCode::invalid_argument, "template manifest has no cells")};
    }
    return {};
}

Result<TemplateManifest> load_template_manifest(const std::filesystem::path& path,
                                                const TemplateManifestLimits& limits)
{
    std::error_code size_error;
    const auto size = std::filesystem::file_size(path, size_error);
    if (size_error) {
        return std::unexpected{make_error(ErrorCode::io_error,
                                          "cannot inspect template manifest: " + size_error.message())};
    }
    if (size > limits.max_file_bytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "template manifest exceeds the configured byte limit")};
    }
    try {
        std::ifstream input{path, std::ios::binary};
        if (!input) {
            return std::unexpected{make_error(ErrorCode::io_error, "cannot open template manifest")};
        }
        std::string content;
        content.reserve(static_cast<std::size_t>(size));
        std::array<char, 8192> buffer{};
        while (input) {
            input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
            const auto count = input.gcount();
            if (count > 0) {
                const auto amount = static_cast<std::size_t>(count);
                if (content.size() > limits.max_file_bytes ||
                    amount > limits.max_file_bytes - content.size()) {
                    return std::unexpected{make_error(ErrorCode::resource_limit,
                                                      "template manifest exceeds the configured byte limit")};
                }
                content.append(buffer.data(), amount);
            }
        }
        if (input.bad()) {
            return std::unexpected{make_error(ErrorCode::io_error, "cannot read template manifest")};
        }
        if (!json_depth_within_limit(content, limits.max_json_depth)) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "template manifest exceeds the configured JSON depth")};
        }
        const auto document = Json::parse(content);
        TemplateManifest manifest;
        try {
            manifest = parse_manifest(document);
        } catch (const std::domain_error&) {
            return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                              "unsupported template manifest schema version")};
        }
        if (const auto valid = validate_template_manifest(manifest, limits); !valid) {
            return std::unexpected{valid.error()};
        }
        return manifest;
    } catch (const nlohmann::json::exception& exception) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{"invalid template manifest JSON: "} + exception.what())};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to read template manifest")};
    }
}

Result<void> save_template_manifest_atomically(const TemplateManifest& manifest,
                                                const std::filesystem::path& path,
                                                const TemplateManifestLimits& limits)
{
    if (const auto valid = validate_template_manifest(manifest, limits); !valid) {
        return valid;
    }
    try {
        std::string encoded = manifest_to_json(manifest).dump(2);
        encoded.push_back('\n');
        if (encoded.size() > limits.max_file_bytes) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "serialized template manifest exceeds the configured byte limit")};
        }
        return write_atomically(path, encoded);
    } catch (const nlohmann::json::exception& exception) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{"cannot serialize template manifest: "} + exception.what())};
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "not enough memory to serialize template manifest")};
    }
}

} // namespace hw::io
