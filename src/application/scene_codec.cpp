#include "hw/application/scene_codec.hpp"

#include "hw/unicode/text.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace hw::application {
namespace {

using Json = nlohmann::json;
using domain::Error;
using domain::ErrorCode;
using domain::Result;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] bool valid_uuid(const std::string_view value) noexcept
{
    if (value.size() != 36U) return false;
    for (std::size_t index = 0; index < value.size(); ++index) {
        if (index == 8U || index == 13U || index == 18U || index == 23U) {
            if (value[index] != '-') return false;
        } else {
            const char character = value[index];
            if (!((character >= '0' && character <= '9') ||
                  (character >= 'a' && character <= 'f') ||
                  (character >= 'A' && character <= 'F'))) return false;
        }
    }
    return true;
}

[[nodiscard]] bool valid_sha256(const std::string_view value) noexcept
{
    return value.size() == 64U && std::ranges::all_of(value, [](const char character) {
        return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'f');
    });
}

[[nodiscard]] bool valid_stable_id(const std::string_view value) noexcept
{
    return !value.empty() && value.size() <= 64U && std::ranges::all_of(value, [](const char character) {
        return (character >= 'a' && character <= 'z') ||
               (character >= 'A' && character <= 'Z') ||
               (character >= '0' && character <= '9') || character == '-' || character == '_';
    });
}

[[nodiscard]] Json point_json(const geometry::Point point)
{
    return Json{{"x", point.x}, {"y", point.y}};
}

[[nodiscard]] Json bounds_json(const geometry::Bounds& bounds)
{
    if (bounds.empty) {
        return nullptr;
    }
    return Json{{"min_x", bounds.min_x}, {"min_y", bounds.min_y},
                {"max_x", bounds.max_x}, {"max_y", bounds.max_y}};
}

[[nodiscard]] Json color_json(const geometry::Color color)
{
    return Json::array({color.red, color.green, color.blue, color.alpha});
}

[[nodiscard]] Json path_json(const geometry::StyledPath& path)
{
    Json commands = Json::array();
    for (const auto& command : path.path.commands) {
        std::visit([&](const auto& value) {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, geometry::MoveTo>) {
                commands.push_back(Json{{"type", "move_to"}, {"point", point_json(value.point)}});
            } else if constexpr (std::is_same_v<T, geometry::LineTo>) {
                commands.push_back(Json{{"type", "line_to"}, {"point", point_json(value.point)}});
            } else if constexpr (std::is_same_v<T, geometry::QuadraticTo>) {
                commands.push_back(Json{{"type", "quadratic_to"}, {"control", point_json(value.control)},
                                        {"point", point_json(value.point)}});
            } else if constexpr (std::is_same_v<T, geometry::CubicTo>) {
                commands.push_back(Json{{"type", "cubic_to"}, {"control1", point_json(value.control1)},
                                        {"control2", point_json(value.control2)},
                                        {"point", point_json(value.point)}});
            } else {
                commands.push_back(Json{{"type", "close"}});
            }
        }, command);
    }

    Json paint{{"fill_rule", path.paint.fill_rule == geometry::FillRule::evenodd ? "evenodd" : "nonzero"}};
    if (path.paint.fill) {
        paint["fill"] = color_json(*path.paint.fill);
    }
    if (path.paint.stroke) {
        const auto& stroke = *path.paint.stroke;
        paint["stroke"] = Json{{"color", color_json(stroke.color)}, {"width", stroke.width},
                               {"line_cap", stroke.line_cap == geometry::StrokeLineCap::round ? "round" :
                                            stroke.line_cap == geometry::StrokeLineCap::square ? "square" : "butt"},
                               {"line_join", stroke.line_join == geometry::StrokeLineJoin::round ? "round" :
                                             stroke.line_join == geometry::StrokeLineJoin::bevel ? "bevel" : "miter"},
                               {"miter_limit", stroke.miter_limit}};
    }
    return Json{{"commands", std::move(commands)}, {"paint", std::move(paint)}};
}

[[nodiscard]] Json scene_json(const engine::GenerationResult& generated)
{
    Json diagnostics = Json::array();
    for (const auto& diagnostic : generated.diagnostics) {
        diagnostics.push_back(Json{
            {"code", engine::diagnostic_code_name(diagnostic.code)},
            {"severity", engine::diagnostic_severity_name(diagnostic.severity)},
            {"message", diagnostic.message},
            {"source_range", Json{{"byte_offset", diagnostic.source_range.byte_offset},
                                  {"byte_length", diagnostic.source_range.byte_length}}},
        });
    }

    Json pages = Json::array();
    for (const auto& page : generated.scene->pages) {
        Json items = Json::array();
        for (const auto& item : page.items) {
            Json paths = Json::array();
            for (const auto& path : item.paths_mm) {
                paths.push_back(path_json(path));
            }
            Json encoded_item{
                {"placement_id", std::to_string(item.placement_id)},
                {"kind", item.kind == engine::SceneItemKind::glyph ? "glyph" :
                         item.kind == engine::SceneItemKind::ligature ? "ligature" : "missing_glyph"},
                {"glyph_key", item.glyph_key},
                {"variant_id", item.variant_id},
                {"placeholder_label", item.placeholder_label},
                {"source_range", Json{{"byte_offset", item.source_range.byte_offset},
                                       {"byte_length", item.source_range.byte_length}}},
                {"baseline_mm", point_json(item.baseline_mm)},
                {"advance_mm", item.advance_mm},
                {"bounds_mm", bounds_json(item.bounds_mm)},
                {"paths_mm", std::move(paths)},
            };
            if (item.ligature_id) encoded_item["ligature_id"] = *item.ligature_id;
            items.push_back(std::move(encoded_item));
        }
        pages.push_back(Json{{"number", page.number}, {"width_mm", page.width_mm},
                             {"height_mm", page.height_mm}, {"ink_bounds_mm", bounds_json(page.ink_bounds_mm)},
                             {"items", std::move(items)}});
    }

    const auto& scene = *generated.scene;
    return Json{
        {"schema", "hwscene"},
        {"schema_version", 2},
        {"engine_algorithm_version", scene.algorithm_version},
        {"source_text", scene.source_text},
        {"profile", Json{{"id", scene.profile_id}, {"content_hash", scene.profile_content_hash}}},
        {"seed", std::to_string(scene.seed)},
        {"cursive_preset_id", scene.cursive_preset_id ? Json(*scene.cursive_preset_id) : Json(nullptr)},
        {"disclosure", scene.disclosure_text},
        {"export_allowed", generated.export_allowed},
        {"diagnostics", std::move(diagnostics)},
        {"pages", std::move(pages)},
    };
}

[[nodiscard]] Result<void> require_fields(const Json& value,
                                           const std::initializer_list<std::string_view> required,
                                           const std::initializer_list<std::string_view> allowed,
                                           const std::string_view context)
{
    if (!value.is_object()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " must be an object")};
    }
    for (const auto field : required) {
        if (!value.contains(field)) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                                              std::string{context} + " is missing field '" +
                                                  std::string{field} + "'")};
        }
    }
    for (auto iterator = value.begin(); iterator != value.end(); ++iterator) {
        const std::string_view key{iterator.key()};
        if (std::ranges::find(allowed, key) == allowed.end()) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                                              std::string{context} + " contains unsupported field '" +
                                                  iterator.key() + "'")};
        }
    }
    return {};
}

[[nodiscard]] Result<std::string> json_string(const Json& object, const std::string_view field,
                                               const std::string_view context)
{
    if (!object.contains(field) || !object[field].is_string()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " field '" + std::string{field} + "' must be a string")};
    }
    return object[field].get<std::string>();
}

[[nodiscard]] Result<double> json_number(const Json& object, const std::string_view field,
                                          const std::string_view context)
{
    if (!object.contains(field) || !object[field].is_number()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " field '" + std::string{field} + "' must be numeric")};
    }
    const double value = object[field].get<double>();
    if (!std::isfinite(value)) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          std::string{context} + " field '" + std::string{field} + "' is not finite")};
    }
    return value;
}

[[nodiscard]] Result<std::uint64_t> json_unsigned(const Json& object, const std::string_view field,
                                                   const std::string_view context)
{
    if (!object.contains(field) || (!object[field].is_number_unsigned() && !object[field].is_number_integer())) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " field '" + std::string{field} + "' must be an integer")};
    }
    if (object[field].is_number_integer() && object[field].get<std::int64_t>() < 0) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " field '" + std::string{field} + "' must be nonnegative")};
    }
    return object[field].get<std::uint64_t>();
}

[[nodiscard]] Result<std::size_t> json_size(const Json& object, const std::string_view field,
                                             const std::string_view context)
{
    const auto value = json_unsigned(object, field, context);
    if (!value) {
        return std::unexpected{value.error()};
    }
    if (*value > std::numeric_limits<std::size_t>::max()) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          std::string{context} + " field '" + std::string{field} + "' is too large")};
    }
    return static_cast<std::size_t>(*value);
}

[[nodiscard]] Result<std::uint64_t> decimal_string_u64(const std::string_view value,
                                                        const std::string_view context)
{
    std::uint64_t result{};
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (value.empty() || parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " must be an unsigned decimal integer")};
    }
    return result;
}

[[nodiscard]] Result<std::uint64_t> placement_id_u64(const std::string_view value,
                                                      const std::string_view context)
{
    const auto parsed = decimal_string_u64(value, context);
    if (!parsed) return std::unexpected{parsed.error()};
    if (*parsed == 0U || std::to_string(*parsed) != value) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " must be a canonical nonzero decimal ID")};
    }
    return *parsed;
}

[[nodiscard]] Result<geometry::Point> parse_point(const Json& value, const std::string_view context)
{
    if (const auto fields = require_fields(value, {"x", "y"}, {"x", "y"}, context); !fields) {
        return std::unexpected{fields.error()};
    }
    const auto x = json_number(value, "x", context);
    const auto y = json_number(value, "y", context);
    if (!x || !y) {
        return std::unexpected{!x ? x.error() : y.error()};
    }
    return geometry::Point{*x, *y};
}

[[nodiscard]] Result<geometry::Bounds> parse_bounds(const Json& value, const std::string_view context)
{
    if (value.is_null()) {
        return geometry::Bounds{};
    }
    if (const auto fields = require_fields(value, {"min_x", "min_y", "max_x", "max_y"},
                                           {"min_x", "min_y", "max_x", "max_y"}, context); !fields) {
        return std::unexpected{fields.error()};
    }
    const auto min_x = json_number(value, "min_x", context);
    const auto min_y = json_number(value, "min_y", context);
    const auto max_x = json_number(value, "max_x", context);
    const auto max_y = json_number(value, "max_y", context);
    if (!min_x || !min_y || !max_x || !max_y) {
        return std::unexpected{!min_x ? min_x.error() : (!min_y ? min_y.error() : (!max_x ? max_x.error() : max_y.error()))};
    }
    return geometry::Bounds{*min_x, *min_y, *max_x, *max_y, false};
}

[[nodiscard]] Result<engine::SourceRange> parse_source_range(const Json& value,
                                                              const std::string_view context)
{
    if (const auto fields = require_fields(value, {"byte_offset", "byte_length"},
                                           {"byte_offset", "byte_length"}, context); !fields) {
        return std::unexpected{fields.error()};
    }
    const auto offset = json_size(value, "byte_offset", context);
    const auto length = json_size(value, "byte_length", context);
    if (!offset || !length) {
        return std::unexpected{!offset ? offset.error() : length.error()};
    }
    return engine::SourceRange{*offset, *length};
}

[[nodiscard]] Result<geometry::Color> parse_color(const Json& value, const std::string_view context)
{
    if (!value.is_array() || value.size() != 4U) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{context} + " must be an RGBA array")};
    }
    std::array<std::uint8_t, 4> channels{};
    for (std::size_t index = 0; index < channels.size(); ++index) {
        const Json& channel = value[index];
        if ((!channel.is_number_unsigned() && !channel.is_number_integer()) ||
            (channel.is_number_integer() && channel.get<std::int64_t>() < 0)) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                                              std::string{context} + " channels must be integers in 0..255")};
        }
        const auto raw = channel.get<std::uint64_t>();
        if (raw > 255U) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                                              std::string{context} + " channels must be integers in 0..255")};
        }
        channels[index] = static_cast<std::uint8_t>(raw);
    }
    return geometry::Color{channels[0], channels[1], channels[2], channels[3]};
}

[[nodiscard]] Result<geometry::PathCommand> parse_path_command(const Json& value)
{
    const auto type = json_string(value, "type", "path command");
    if (!type) {
        return std::unexpected{type.error()};
    }
    if (*type == "move_to" || *type == "line_to") {
        if (const auto fields = require_fields(value, {"type", "point"}, {"type", "point"}, "path command"); !fields) {
            return std::unexpected{fields.error()};
        }
        auto point = parse_point(value["point"], "path command point");
        if (!point) {
            return std::unexpected{point.error()};
        }
        if (*type == "move_to") {
            return geometry::PathCommand{geometry::MoveTo{*point}};
        }
        return geometry::PathCommand{geometry::LineTo{*point}};
    }
    if (*type == "quadratic_to") {
        if (const auto fields = require_fields(value, {"type", "control", "point"},
                                               {"type", "control", "point"}, "path command"); !fields) {
            return std::unexpected{fields.error()};
        }
        auto control = parse_point(value["control"], "quadratic control");
        auto point = parse_point(value["point"], "quadratic point");
        if (!control || !point) {
            return std::unexpected{!control ? control.error() : point.error()};
        }
        return geometry::PathCommand{geometry::QuadraticTo{*control, *point}};
    }
    if (*type == "cubic_to") {
        if (const auto fields = require_fields(value, {"type", "control1", "control2", "point"},
                                               {"type", "control1", "control2", "point"}, "path command"); !fields) {
            return std::unexpected{fields.error()};
        }
        auto control1 = parse_point(value["control1"], "cubic control1");
        auto control2 = parse_point(value["control2"], "cubic control2");
        auto point = parse_point(value["point"], "cubic point");
        if (!control1 || !control2 || !point) {
            return std::unexpected{!control1 ? control1.error() : (!control2 ? control2.error() : point.error())};
        }
        return geometry::PathCommand{geometry::CubicTo{*control1, *control2, *point}};
    }
    if (*type == "close") {
        if (const auto fields = require_fields(value, {"type"}, {"type"}, "path command"); !fields) {
            return std::unexpected{fields.error()};
        }
        return geometry::PathCommand{geometry::ClosePath{}};
    }
    return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                      "unsupported scene path command type")};
}

[[nodiscard]] Result<geometry::StyledPath> parse_styled_path(const Json& value,
                                                               const SceneJsonLimits& limits)
{
    if (const auto fields = require_fields(value, {"commands", "paint"}, {"commands", "paint"}, "styled path"); !fields) {
        return std::unexpected{fields.error()};
    }
    if (!value["commands"].is_array() || value["commands"].empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry, "styled path commands must be a nonempty array")};
    }
    if (value["commands"].size() > limits.max_path_commands) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "styled path command count exceeds configured limit")};
    }
    geometry::StyledPath result;
    result.path.commands.reserve(value["commands"].size());
    for (const auto& command_json : value["commands"]) {
        auto command = parse_path_command(command_json);
        if (!command) {
            return std::unexpected{command.error()};
        }
        result.path.commands.push_back(std::move(*command));
    }
    const Json& paint = value["paint"];
    if (const auto fields = require_fields(paint, {"fill_rule"}, {"fill_rule", "fill", "stroke"}, "paint"); !fields) {
        return std::unexpected{fields.error()};
    }
    const auto fill_rule = json_string(paint, "fill_rule", "paint");
    if (!fill_rule) {
        return std::unexpected{fill_rule.error()};
    }
    if (*fill_rule == "evenodd") {
        result.paint.fill_rule = geometry::FillRule::evenodd;
    } else if (*fill_rule == "nonzero") {
        result.paint.fill_rule = geometry::FillRule::nonzero;
    } else {
        return std::unexpected{make_error(ErrorCode::parse_error, "unsupported scene fill rule")};
    }
    if (paint.contains("fill")) {
        auto fill = parse_color(paint["fill"], "paint fill");
        if (!fill) {
            return std::unexpected{fill.error()};
        }
        result.paint.fill = *fill;
    }
    if (paint.contains("stroke")) {
        const Json& stroke = paint["stroke"];
        if (const auto fields = require_fields(stroke, {"color", "width", "line_cap", "line_join", "miter_limit"},
                                               {"color", "width", "line_cap", "line_join", "miter_limit"},
                                               "paint stroke"); !fields) {
            return std::unexpected{fields.error()};
        }
        auto color = parse_color(stroke["color"], "stroke color");
        auto width = json_number(stroke, "width", "stroke");
        auto cap = json_string(stroke, "line_cap", "stroke");
        auto join = json_string(stroke, "line_join", "stroke");
        auto miter_limit = json_number(stroke, "miter_limit", "stroke");
        if (!color || !width || !cap || !join || !miter_limit) {
            return std::unexpected{!color ? color.error() : (!width ? width.error() : (!cap ? cap.error() : (!join ? join.error() : miter_limit.error())))};
        }
        geometry::StrokeStyle style{.color = *color, .width = *width, .miter_limit = *miter_limit};
        if (*cap == "butt") {
            style.line_cap = geometry::StrokeLineCap::butt;
        } else if (*cap == "round") {
            style.line_cap = geometry::StrokeLineCap::round;
        } else if (*cap == "square") {
            style.line_cap = geometry::StrokeLineCap::square;
        } else {
            return std::unexpected{make_error(ErrorCode::parse_error, "unsupported stroke line cap")};
        }
        if (*join == "miter") {
            style.line_join = geometry::StrokeLineJoin::miter;
        } else if (*join == "round") {
            style.line_join = geometry::StrokeLineJoin::round;
        } else if (*join == "bevel") {
            style.line_join = geometry::StrokeLineJoin::bevel;
        } else {
            return std::unexpected{make_error(ErrorCode::parse_error, "unsupported stroke line join")};
        }
        result.paint.stroke = style;
    }
    geometry::GeometryLimits geometry_limits;
    geometry_limits.max_commands = limits.max_path_commands;
    geometry_limits.max_coordinate_abs = limits.max_coordinate_abs;
    if (const auto valid = geometry::validate_styled_path(result, geometry_limits); !valid) {
        return std::unexpected{valid.error()};
    }
    return result;
}

[[nodiscard]] Result<std::set<std::size_t>> utf8_boundaries(const std::string_view text)
{
    auto decoded = unicode::decode_utf8(text);
    if (!decoded) {
        return std::unexpected{decoded.error()};
    }
    std::set<std::size_t> boundaries{0U, text.size()};
    for (const auto& scalar : *decoded) {
        boundaries.insert(scalar.source_offset);
        boundaries.insert(scalar.source_offset + scalar.source_length);
    }
    return boundaries;
}

[[nodiscard]] Result<void> validate_source_range(const engine::SourceRange range,
                                                  const std::set<std::size_t>& boundaries,
                                                  const std::size_t text_size)
{
    if (range.byte_offset > text_size || range.byte_length > text_size - range.byte_offset) {
        return std::unexpected{make_error(ErrorCode::invalid_utf8, "scene source range is outside source text")};
    }
    const std::size_t end = range.byte_offset + range.byte_length;
    if (!boundaries.contains(range.byte_offset) || !boundaries.contains(end)) {
        return std::unexpected{make_error(ErrorCode::invalid_utf8,
                                          "scene source range is not aligned to UTF-8 boundaries")};
    }
    return {};
}

[[nodiscard]] bool finite_bounds(const geometry::Bounds& bounds, const SceneJsonLimits& limits) noexcept
{
    if (bounds.empty) {
        return true;
    }
    const double values[]{bounds.min_x, bounds.min_y, bounds.max_x, bounds.max_y};
    return std::ranges::all_of(values, [&](const double value) {
               return std::isfinite(value) && std::abs(value) <= limits.max_coordinate_abs;
           }) && bounds.min_x <= bounds.max_x && bounds.min_y <= bounds.max_y;
}

[[nodiscard]] bool close_coordinate(const double first, const double second) noexcept
{
    constexpr double tolerance = 1.0e-9;
    return std::abs(first - second) <=
           tolerance * std::max({1.0, std::abs(first), std::abs(second)});
}

[[nodiscard]] bool same_bounds(const geometry::Bounds& first, const geometry::Bounds& second) noexcept
{
    if (first.empty || second.empty) {
        return first.empty == second.empty;
    }
    return close_coordinate(first.min_x, second.min_x) &&
           close_coordinate(first.min_y, second.min_y) &&
           close_coordinate(first.max_x, second.max_x) &&
           close_coordinate(first.max_y, second.max_y);
}

[[nodiscard]] geometry::Bounds combine_bounds(geometry::Bounds first,
                                               const geometry::Bounds& second) noexcept
{
    if (second.empty) {
        return first;
    }
    if (first.empty) {
        return second;
    }
    first.min_x = std::min(first.min_x, second.min_x);
    first.min_y = std::min(first.min_y, second.min_y);
    first.max_x = std::max(first.max_x, second.max_x);
    first.max_y = std::max(first.max_y, second.max_y);
    return first;
}

[[nodiscard]] bool within_page(const geometry::Bounds& bounds, const double width_mm,
                               const double height_mm) noexcept
{
    if (bounds.empty) {
        return true;
    }
    return bounds.min_x >= -1.0e-9 && bounds.min_y >= -1.0e-9 &&
           bounds.max_x <= width_mm + 1.0e-9 && bounds.max_y <= height_mm + 1.0e-9;
}

[[nodiscard]] Result<void> validate_generation_result(const engine::GenerationResult& generated,
                                                       const SceneJsonLimits& limits)
{
    if (!generated.scene) {
        return std::unexpected{make_error(ErrorCode::invalid_argument, "generation result is missing its scene")};
    }
    const auto& scene = *generated.scene;
    if (scene.source_text.size() > limits.max_source_text_bytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "scene source text exceeds configured limit")};
    }
    const auto boundaries = utf8_boundaries(scene.source_text);
    if (!boundaries) {
        return std::unexpected{boundaries.error()};
    }
    if (!valid_uuid(scene.profile_id) || !valid_sha256(scene.profile_content_hash) ||
        scene.disclosure_text.empty() || scene.disclosure_text.size() > 4096U ||
        !unicode::decode_utf8(scene.disclosure_text)) {
        return std::unexpected{make_error(ErrorCode::invalid_profile,
                                          "scene profile identity or disclosure is invalid")};
    }
    if (scene.algorithm_version != 1U && scene.algorithm_version != engine::kGenerationAlgorithmVersion) {
        return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                          "unsupported scene engine algorithm version")};
    }
    if (scene.cursive_preset_id && !valid_stable_id(*scene.cursive_preset_id)) {
        return std::unexpected{make_error(ErrorCode::invalid_argument,
                                          "scene cursive preset ID is invalid")};
    }
    if (scene.pages.empty() || scene.pages.size() > limits.max_pages) {
        return std::unexpected{make_error(ErrorCode::resource_limit,
                                          "scene page count is empty or exceeds configured limit")};
    }
    std::size_t item_count = 0;
    std::size_t command_count = 0;
    std::set<std::uint64_t> placement_ids;
    bool out_of_page_ink = false;
    for (std::size_t page_index = 0; page_index < scene.pages.size(); ++page_index) {
        const auto& page = scene.pages[page_index];
        if (page.number != page_index + 1U || !std::isfinite(page.width_mm) || !std::isfinite(page.height_mm) ||
            page.width_mm <= 0.0 || page.height_mm <= 0.0 || page.width_mm > 10'000.0 || page.height_mm > 10'000.0 ||
            !finite_bounds(page.ink_bounds_mm, limits)) {
            return std::unexpected{make_error(ErrorCode::invalid_geometry, "scene page geometry is invalid")};
        }
        if (page.items.size() > limits.max_scene_items - item_count) {
            return std::unexpected{make_error(ErrorCode::resource_limit, "scene item count exceeds configured limit")};
        }
        item_count += page.items.size();
        geometry::Bounds calculated_page_bounds;
        for (const auto& item : page.items) {
            if (item.placement_id == 0U || !placement_ids.insert(item.placement_id).second) {
                return std::unexpected{make_error(ErrorCode::duplicate_id,
                                                  "scene placement IDs must be nonzero and unique")};
            }
            if (!std::isfinite(item.baseline_mm.x) || !std::isfinite(item.baseline_mm.y) ||
                std::abs(item.baseline_mm.x) > limits.max_coordinate_abs ||
                std::abs(item.baseline_mm.y) > limits.max_coordinate_abs ||
                !std::isfinite(item.advance_mm) || item.advance_mm < 0.0 ||
                item.advance_mm > limits.max_coordinate_abs || !finite_bounds(item.bounds_mm, limits)) {
                return std::unexpected{make_error(ErrorCode::invalid_geometry, "scene item geometry is invalid")};
            }
            if (const auto range = validate_source_range(item.source_range, *boundaries, scene.source_text.size()); !range) {
                return range;
            }
            geometry::Bounds calculated_item_bounds;
            if (item.kind == engine::SceneItemKind::glyph) {
                if (item.glyph_key.empty() || item.variant_id.empty() || item.paths_mm.empty() || item.ligature_id) {
                    return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                                      "glyph scene item is missing identity or paths")};
                }
            } else if (item.kind == engine::SceneItemKind::ligature) {
                if (item.glyph_key.empty() || item.variant_id.empty() || item.paths_mm.empty() ||
                    !item.ligature_id || !valid_stable_id(*item.ligature_id)) {
                    return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                                      "ligature scene item is missing identity or paths")};
                }
            } else if (item.kind == engine::SceneItemKind::missing_glyph) {
                if (item.placeholder_label.empty() || !item.paths_mm.empty() || item.ligature_id) {
                    return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                                      "missing-glyph scene item has invalid placeholder data")};
                }
            } else {
                return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                                  "unsupported scene item kind")};
            }
            for (const auto& path : item.paths_mm) {
                if (path.path.commands.size() > limits.max_path_commands - command_count) {
                    return std::unexpected{make_error(ErrorCode::resource_limit,
                                                      "scene path command count exceeds configured limit")};
                }
                command_count += path.path.commands.size();
                geometry::GeometryLimits path_limits;
                path_limits.max_commands = limits.max_path_commands;
                path_limits.max_coordinate_abs = limits.max_coordinate_abs;
                if (const auto valid = geometry::validate_styled_path(path, path_limits); !valid) {
                    return std::unexpected{valid.error()};
                }
                const auto path_bounds = geometry::styled_path_bounds(path);
                if (!path_bounds) {
                    return std::unexpected{path_bounds.error()};
                }
                calculated_item_bounds = combine_bounds(calculated_item_bounds, *path_bounds);
            }
            if (!same_bounds(item.bounds_mm, calculated_item_bounds)) {
                return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                                  "scene item bounds do not match its path geometry")};
            }
            calculated_page_bounds = combine_bounds(calculated_page_bounds, calculated_item_bounds);
            out_of_page_ink = out_of_page_ink ||
                              !within_page(calculated_item_bounds, page.width_mm, page.height_mm);
        }
        if (!same_bounds(page.ink_bounds_mm, calculated_page_bounds)) {
            return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                              "scene page bounds do not match its item geometry")};
        }
    }
    bool page_overflow_reported = false;
    for (const auto& diagnostic : generated.diagnostics) {
        if (!std::ranges::any_of(std::array{
                engine::DiagnosticCode::missing_glyph, engine::DiagnosticCode::unsupported_script,
                engine::DiagnosticCode::unsupported_control, engine::DiagnosticCode::word_split,
                engine::DiagnosticCode::page_overflow}, [&](const auto code) { return code == diagnostic.code; }) ||
            (diagnostic.severity != engine::DiagnosticSeverity::warning &&
             diagnostic.severity != engine::DiagnosticSeverity::error) ||
            !unicode::decode_utf8(diagnostic.message)) {
            return std::unexpected{make_error(ErrorCode::parse_error, "scene diagnostic is invalid")};
        }
        if (const auto range = validate_source_range(diagnostic.source_range, *boundaries, scene.source_text.size());
            !range) {
            return range;
        }
        if (diagnostic.severity == engine::DiagnosticSeverity::error && generated.export_allowed) {
            return std::unexpected{make_error(ErrorCode::invalid_argument,
                                              "scene with error diagnostics cannot allow export")};
        }
        page_overflow_reported = page_overflow_reported ||
                                 (diagnostic.code == engine::DiagnosticCode::page_overflow &&
                                  diagnostic.severity == engine::DiagnosticSeverity::error);
    }
    if (out_of_page_ink && (generated.export_allowed || !page_overflow_reported)) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry,
                                          "out-of-page ink requires a page-overflow error diagnostic")};
    }
    return {};
}

[[nodiscard]] Result<engine::DiagnosticCode> parse_diagnostic_code(const std::string_view value)
{
    if (value == "MISSING_GLYPH") return engine::DiagnosticCode::missing_glyph;
    if (value == "UNSUPPORTED_SCRIPT") return engine::DiagnosticCode::unsupported_script;
    if (value == "UNSUPPORTED_CONTROL") return engine::DiagnosticCode::unsupported_control;
    if (value == "WORD_SPLIT") return engine::DiagnosticCode::word_split;
    if (value == "PAGE_OVERFLOW") return engine::DiagnosticCode::page_overflow;
    return std::unexpected{make_error(ErrorCode::unsupported_feature, "unsupported scene diagnostic code")};
}

[[nodiscard]] Result<Json> parse_json_document(const std::string_view text,
                                                const SceneJsonLimits& limits)
{
    if (text.size() > limits.max_json_bytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "scene JSON exceeds configured byte limit")};
    }
    bool in_string = false;
    bool escaped = false;
    std::size_t depth = 0;
    for (const char character : text) {
        if (in_string) {
            if (escaped) escaped = false;
            else if (character == '\\') escaped = true;
            else if (character == '"') in_string = false;
        } else if (character == '"') {
            in_string = true;
        } else if (character == '{' || character == '[') {
            if (++depth > limits.max_json_depth) {
                return std::unexpected{make_error(ErrorCode::resource_limit,
                                                  "scene JSON nesting depth exceeds configured limit")};
            }
        } else if ((character == '}' || character == ']') && depth > 0U) {
            --depth;
        }
    }
    std::vector<std::set<std::string>> object_keys;
    bool duplicate_key = false;
    try {
        const auto callback = [&](const int, const Json::parse_event_t event, Json& value) {
            if (event == Json::parse_event_t::object_start) {
                object_keys.emplace_back();
            } else if (event == Json::parse_event_t::key) {
                if (object_keys.empty() || !object_keys.back().insert(value.get<std::string>()).second) {
                    duplicate_key = true;
                }
            } else if (event == Json::parse_event_t::object_end && !object_keys.empty()) {
                object_keys.pop_back();
            }
            return true;
        };
        Json parsed = Json::parse(text.begin(), text.end(), callback, true, false);
        if (duplicate_key) {
            return std::unexpected{make_error(ErrorCode::parse_error, "scene JSON contains duplicate object keys")};
        }
        return parsed;
    } catch (const Json::exception& exception) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{"malformed scene JSON: "} + exception.what())};
    }
}

} // namespace

Result<std::string> serialize_scene_json(const engine::GenerationResult& generated,
                                          const SceneJsonLimits& limits)
{
    try {
        if (const auto valid = validate_generation_result(generated, limits); !valid) {
            return std::unexpected{valid.error()};
        }
        const std::string result = scene_json(generated).dump(2);
        if (result.size() > limits.max_json_bytes) {
            return std::unexpected{make_error(ErrorCode::resource_limit, "serialized scene exceeds configured byte limit")};
        }
        return result;
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "not enough memory to serialize scene")};
    } catch (const Json::exception& exception) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{"cannot encode scene JSON: "} + exception.what())};
    }
}

Result<engine::GenerationResult> parse_scene_json(const std::string_view text,
                                                   const SceneJsonLimits& limits)
{
    try {
        const auto parsed = parse_json_document(text, limits);
        if (!parsed) {
            return std::unexpected{parsed.error()};
        }
        const Json& root = *parsed;
        if (const auto fields = require_fields(root,
                {"schema", "schema_version", "engine_algorithm_version", "source_text", "profile", "seed",
                 "disclosure", "export_allowed", "diagnostics", "pages"},
                {"schema", "schema_version", "engine_algorithm_version", "source_text", "profile", "seed",
                 "disclosure", "export_allowed", "diagnostics", "pages", "cursive_preset_id"}, "scene"); !fields) {
            return std::unexpected{fields.error()};
        }
        const auto schema = json_string(root, "schema", "scene");
        const auto schema_version = json_unsigned(root, "schema_version", "scene");
        const auto algorithm_version = json_unsigned(root, "engine_algorithm_version", "scene");
        const auto source_text = json_string(root, "source_text", "scene");
        const auto seed_string = json_string(root, "seed", "scene");
        const auto disclosure = json_string(root, "disclosure", "scene");
        if (!schema || !schema_version || !algorithm_version || !source_text || !seed_string || !disclosure) {
            return std::unexpected{!schema ? schema.error() : (!schema_version ? schema_version.error() :
                (!algorithm_version ? algorithm_version.error() : (!source_text ? source_text.error() :
                (!seed_string ? seed_string.error() : disclosure.error()))))};
        }
        if (*schema != "hwscene") {
            return std::unexpected{make_error(ErrorCode::parse_error, "scene schema must be 'hwscene'")};
        }
        if (*schema_version != 1U && *schema_version != 2U) {
            return std::unexpected{make_error(ErrorCode::unsupported_feature, "unsupported hwscene or engine version")};
        }
        if (*schema_version == 1U && (root.contains("cursive_preset_id") || *algorithm_version != 1U)) {
            return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                              "hwscene v1 requires engine algorithm version 1 and legacy fields")};
        }
        if (*schema_version == 2U &&
            (*algorithm_version != 1U && *algorithm_version != engine::kGenerationAlgorithmVersion)) {
            return std::unexpected{make_error(ErrorCode::unsupported_feature,
                                              "unsupported hwscene engine algorithm version")};
        }
        if (*schema_version == 2U && !root.contains("cursive_preset_id")) {
            return std::unexpected{make_error(ErrorCode::parse_error,
                                              "hwscene v2 is missing cursive_preset_id")};
        }
        if (!root["export_allowed"].is_boolean() || !root["diagnostics"].is_array() || !root["pages"].is_array()) {
            return std::unexpected{make_error(ErrorCode::parse_error, "scene export_allowed, diagnostics, or pages has an invalid type")};
        }
        if (root["pages"].size() > limits.max_pages) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "scene page count exceeds configured limit")};
        }
        if (root["diagnostics"].size() > limits.max_scene_items) {
            return std::unexpected{make_error(ErrorCode::resource_limit,
                                              "scene diagnostic count exceeds configured limit")};
        }
        const auto seed = decimal_string_u64(*seed_string, "scene seed");
        if (!seed) {
            return std::unexpected{seed.error()};
        }
        const Json& profile = root["profile"];
        if (const auto fields = require_fields(profile, {"id", "content_hash"}, {"id", "content_hash"}, "scene profile"); !fields) {
            return std::unexpected{fields.error()};
        }
        auto profile_id = json_string(profile, "id", "scene profile");
        auto profile_hash = json_string(profile, "content_hash", "scene profile");
        if (!profile_id || !profile_hash) {
            return std::unexpected{!profile_id ? profile_id.error() : profile_hash.error()};
        }
        if (!valid_uuid(*profile_id) || !valid_sha256(*profile_hash)) {
            return std::unexpected{make_error(ErrorCode::invalid_profile,
                                              "scene profile identity is invalid")};
        }
        if (*algorithm_version > std::numeric_limits<std::uint32_t>::max()) {
            return std::unexpected{make_error(ErrorCode::unsupported_feature, "scene engine version is too large")};
        }
        auto scene = std::make_shared<engine::Scene>();
        scene->source_text = *source_text;
        scene->profile_id = *profile_id;
        scene->profile_content_hash = *profile_hash;
        scene->seed = *seed;
        scene->algorithm_version = static_cast<std::uint32_t>(*algorithm_version);
        scene->disclosure_text = *disclosure;
        if (root.contains("cursive_preset_id") && !root["cursive_preset_id"].is_null()) {
            const auto preset_id = json_string(root, "cursive_preset_id", "scene");
            if (!preset_id || !valid_stable_id(*preset_id)) {
                return std::unexpected{!preset_id ? preset_id.error() :
                    make_error(ErrorCode::parse_error, "scene cursive_preset_id is invalid")};
            }
            scene->cursive_preset_id = *preset_id;
        }
        std::size_t item_count = 0;
        std::size_t total_commands = 0;
        std::uint64_t next_legacy_placement_id = 1U;
        for (const auto& page_json : root["pages"]) {
            if (const auto fields = require_fields(page_json, {"number", "width_mm", "height_mm", "ink_bounds_mm", "items"},
                    {"number", "width_mm", "height_mm", "ink_bounds_mm", "items"}, "scene page"); !fields) {
                return std::unexpected{fields.error()};
            }
            const auto number_value = json_size(page_json, "number", "scene page");
            const auto width = json_number(page_json, "width_mm", "scene page");
            const auto height = json_number(page_json, "height_mm", "scene page");
            const auto bounds = parse_bounds(page_json["ink_bounds_mm"], "page ink bounds");
            if (!number_value || !width || !height || !bounds || !page_json["items"].is_array()) {
                return std::unexpected{!number_value ? number_value.error() : (!width ? width.error() :
                    (!height ? height.error() : (!bounds ? bounds.error() : make_error(ErrorCode::parse_error, "scene page items must be an array"))))};
            }
            engine::Page page{*number_value, *width, *height, *bounds, {}};
            if (page_json["items"].size() > limits.max_scene_items - item_count) {
                return std::unexpected{make_error(ErrorCode::resource_limit, "scene item count exceeds configured limit")};
            }
            item_count += page_json["items"].size();
            page.items.reserve(page_json["items"].size());
            for (const auto& item_json : page_json["items"]) {
                if (*schema_version == 1U) {
                    if (const auto fields = require_fields(item_json,
                            {"kind", "glyph_key", "variant_id", "placeholder_label", "source_range", "baseline_mm",
                             "advance_mm", "bounds_mm", "paths_mm"},
                            {"kind", "glyph_key", "variant_id", "placeholder_label", "source_range", "baseline_mm",
                             "advance_mm", "bounds_mm", "paths_mm"}, "scene item"); !fields) {
                        return std::unexpected{fields.error()};
                    }
                } else if (const auto fields = require_fields(item_json,
                               {"placement_id", "kind", "glyph_key", "variant_id", "placeholder_label",
                                "source_range", "baseline_mm", "advance_mm", "bounds_mm", "paths_mm"},
                               {"placement_id", "kind", "glyph_key", "variant_id", "placeholder_label",
                                "source_range", "baseline_mm", "advance_mm", "bounds_mm", "paths_mm", "ligature_id"},
                               "scene item"); !fields) {
                    return std::unexpected{fields.error()};
                }
                const auto kind = json_string(item_json, "kind", "scene item");
                const auto glyph_key = json_string(item_json, "glyph_key", "scene item");
                const auto variant_id = json_string(item_json, "variant_id", "scene item");
                const auto placeholder = json_string(item_json, "placeholder_label", "scene item");
                const auto range = parse_source_range(item_json["source_range"], "scene item source range");
                const auto baseline = parse_point(item_json["baseline_mm"], "scene item baseline");
                const auto advance = json_number(item_json, "advance_mm", "scene item");
                const auto item_bounds = parse_bounds(item_json["bounds_mm"], "scene item bounds");
                if (!kind || !glyph_key || !variant_id || !placeholder || !range || !baseline || !advance ||
                    !item_bounds || !item_json["paths_mm"].is_array()) {
                    return std::unexpected{!kind ? kind.error() : (!glyph_key ? glyph_key.error() :
                        (!variant_id ? variant_id.error() : (!placeholder ? placeholder.error() : (!range ? range.error() :
                        (!baseline ? baseline.error() : (!advance ? advance.error() : (!item_bounds ? item_bounds.error() :
                        make_error(ErrorCode::parse_error, "scene item paths_mm must be an array"))))))))};
                }
                engine::SceneItem item;
                if (*kind == "glyph") {
                    item.kind = engine::SceneItemKind::glyph;
                } else if (*kind == "ligature" && *schema_version == 2U) {
                    item.kind = engine::SceneItemKind::ligature;
                } else if (*kind == "missing_glyph") {
                    item.kind = engine::SceneItemKind::missing_glyph;
                } else {
                    return std::unexpected{make_error(ErrorCode::unsupported_feature, "unsupported scene item kind")};
                }
                if (*schema_version == 1U) {
                    item.placement_id = next_legacy_placement_id++;
                } else {
                    const auto placement_text = json_string(item_json, "placement_id", "scene item");
                    if (!placement_text) return std::unexpected{placement_text.error()};
                    const auto placement_id = placement_id_u64(*placement_text, "scene item placement_id");
                    if (!placement_id) return std::unexpected{placement_id.error()};
                    item.placement_id = *placement_id;
                }
                if (item.kind == engine::SceneItemKind::ligature) {
                    const auto ligature_id = json_string(item_json, "ligature_id", "scene item");
                    if (!ligature_id || !valid_stable_id(*ligature_id)) {
                        return std::unexpected{!ligature_id ? ligature_id.error() :
                            make_error(ErrorCode::parse_error, "scene item ligature_id is invalid")};
                    }
                    item.ligature_id = *ligature_id;
                } else if (item_json.contains("ligature_id")) {
                    return std::unexpected{make_error(ErrorCode::parse_error,
                                                      "only ligature scene items may contain ligature_id")};
                }
                item.glyph_key = *glyph_key;
                item.variant_id = *variant_id;
                item.placeholder_label = *placeholder;
                item.source_range = *range;
                item.baseline_mm = *baseline;
                item.advance_mm = *advance;
                item.bounds_mm = *item_bounds;
                item.paths_mm.reserve(item_json["paths_mm"].size());
                for (const auto& path_json_value : item_json["paths_mm"]) {
                    auto path = parse_styled_path(path_json_value, limits);
                    if (!path) {
                        return std::unexpected{path.error()};
                    }
                    if (path->path.commands.size() > limits.max_path_commands - total_commands) {
                        return std::unexpected{make_error(ErrorCode::resource_limit,
                                                          "scene path command count exceeds configured limit")};
                    }
                    total_commands += path->path.commands.size();
                    item.paths_mm.push_back(std::move(*path));
                }
                page.items.push_back(std::move(item));
            }
            scene->pages.push_back(std::move(page));
            if (scene->pages.size() > limits.max_pages) {
                return std::unexpected{make_error(ErrorCode::resource_limit, "scene page count exceeds configured limit")};
            }
        }
        engine::GenerationResult result{scene, {}, root["export_allowed"].get<bool>()};
        result.diagnostics.reserve(root["diagnostics"].size());
        for (const auto& diagnostic_json : root["diagnostics"]) {
            if (const auto fields = require_fields(diagnostic_json, {"code", "severity", "message", "source_range"},
                    {"code", "severity", "message", "source_range"}, "scene diagnostic"); !fields) {
                return std::unexpected{fields.error()};
            }
            const auto code_text = json_string(diagnostic_json, "code", "scene diagnostic");
            const auto severity_text = json_string(diagnostic_json, "severity", "scene diagnostic");
            const auto message = json_string(diagnostic_json, "message", "scene diagnostic");
            const auto range = parse_source_range(diagnostic_json["source_range"], "diagnostic source range");
            if (!code_text || !severity_text || !message || !range) {
                return std::unexpected{!code_text ? code_text.error() : (!severity_text ? severity_text.error() :
                    (!message ? message.error() : range.error()))};
            }
            const auto code = parse_diagnostic_code(*code_text);
            if (!code) {
                return std::unexpected{code.error()};
            }
            engine::DiagnosticSeverity severity{};
            if (*severity_text == "warning") {
                severity = engine::DiagnosticSeverity::warning;
            } else if (*severity_text == "error") {
                severity = engine::DiagnosticSeverity::error;
            } else {
                return std::unexpected{make_error(ErrorCode::parse_error, "unsupported scene diagnostic severity")};
            }
            result.diagnostics.push_back(engine::Diagnostic{*code, severity, *range, *message});
        }
        if (const auto valid = validate_generation_result(result, limits); !valid) {
            return std::unexpected{valid.error()};
        }
        return result;
    } catch (const std::bad_alloc&) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "not enough memory to decode scene")};
    } catch (const Json::exception& exception) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          std::string{"invalid scene JSON value: "} + exception.what())};
    }
}

} // namespace hw::application
