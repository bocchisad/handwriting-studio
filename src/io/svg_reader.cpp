#include "hw/io/svg_reader.hpp"

#include <pugixml.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace hw::io {
namespace {

using domain::Error;
using domain::ErrorCode;
using domain::Result;
using geometry::Path;
using geometry::PathCommand;
using geometry::Point;

[[nodiscard]] Error make_error(const ErrorCode code, std::string message)
{
    return Error{code, std::move(message)};
}

[[nodiscard]] bool is_space(const char value) noexcept
{
    return value == ' ' || value == '\t' || value == '\r' || value == '\n' || value == '\f';
}

[[nodiscard]] bool is_digit(const char value) noexcept
{
    return value >= '0' && value <= '9';
}

[[nodiscard]] bool is_command_letter(const char value) noexcept
{
    return (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z');
}

[[nodiscard]] bool is_number_start(const char value) noexcept
{
    return is_digit(value) || value == '+' || value == '-' || value == '.';
}

class SvgNumberScanner {
public:
    explicit SvgNumberScanner(const std::string_view input) : input_(input) {}

    [[nodiscard]] Result<double> read_number()
    {
        const std::size_t before_whitespace = position_;
        skip_spaces();
        bool separated = separator_pending_ || position_ != before_whitespace;
        bool separated_by_comma = false;
        if (position_ < input_.size() && input_[position_] == ',') {
            if (!previous_number_) {
                return std::unexpected{parse_error("comma appears where a value is not allowed")};
            }
            separated_by_comma = true;
            separated = true;
            ++position_;
            skip_spaces();
            if (position_ == input_.size() || !is_number_start(input_[position_])) {
                return std::unexpected{parse_error("comma is not followed by a number")};
            }
        }
        if (position_ == input_.size() || !is_number_start(input_[position_])) {
            return std::unexpected{parse_error("expected a numeric value")};
        }
        if (previous_number_ && !separated && !separated_by_comma &&
            input_[position_] != '+' && input_[position_] != '-') {
            return std::unexpected{parse_error("adjacent SVG numbers require whitespace, a comma, or a sign")};
        }

        const std::size_t start = position_;
        if (input_[position_] == '+' || input_[position_] == '-') {
            ++position_;
        }
        std::size_t digits = 0;
        while (position_ < input_.size() && is_digit(input_[position_])) {
            ++position_;
            ++digits;
        }
        if (position_ < input_.size() && input_[position_] == '.') {
            ++position_;
            while (position_ < input_.size() && is_digit(input_[position_])) {
                ++position_;
                ++digits;
            }
        }
        if (digits == 0) {
            return std::unexpected{parse_error("number has no digits")};
        }
        if (position_ < input_.size() && (input_[position_] == 'e' || input_[position_] == 'E')) {
            ++position_;
            if (position_ < input_.size() && (input_[position_] == '+' || input_[position_] == '-')) {
                ++position_;
            }
            const std::size_t exponent_start = position_;
            while (position_ < input_.size() && is_digit(input_[position_])) {
                ++position_;
            }
            if (position_ == exponent_start) {
                return std::unexpected{parse_error("exponent has no digits")};
            }
        }

        const std::string_view token = input_.substr(start, position_ - start);
        const std::string token_text{token};
        std::istringstream number_stream{token_text};
        number_stream.imbue(std::locale::classic());
        double result{};
        number_stream >> std::noskipws >> result;
        const bool consumed_all = number_stream.rdbuf()->sgetc() == std::char_traits<char>::eof();
        if (number_stream.fail() || !consumed_all || !std::isfinite(result)) {
            return std::unexpected{parse_error("number is outside the supported finite range")};
        }
        previous_number_ = true;
        separator_pending_ = false;
        return result;
    }

    [[nodiscard]] Result<bool> next_is_number()
    {
        const std::size_t before_whitespace = position_;
        skip_spaces();
        if (position_ != before_whitespace && previous_number_) {
            separator_pending_ = true;
        }
        if (position_ == input_.size()) {
            return false;
        }
        if (input_[position_] == ',') {
            if (!previous_number_) {
                return std::unexpected{parse_error("comma appears where a value is not allowed")};
            }
            separator_pending_ = true;
            ++position_;
            skip_spaces();
            if (position_ == input_.size() || !is_number_start(input_[position_])) {
                return std::unexpected{parse_error("comma is not followed by a number")};
            }
        }
        return is_number_start(input_[position_]);
    }

    [[nodiscard]] Result<char> read_command()
    {
        skip_spaces();
        if (position_ == input_.size() || !is_command_letter(input_[position_])) {
            return std::unexpected{parse_error("expected an SVG path command")};
        }
        previous_number_ = false;
        separator_pending_ = false;
        return input_[position_++];
    }

    [[nodiscard]] bool at_end()
    {
        skip_spaces();
        return position_ == input_.size();
    }

private:
    [[nodiscard]] Error parse_error(std::string message) const
    {
        message += " at byte offset ";
        message += std::to_string(position_);
        return make_error(ErrorCode::parse_error, std::move(message));
    }

    void skip_spaces() noexcept
    {
        while (position_ < input_.size() && is_space(input_[position_])) {
            ++position_;
        }
    }

    std::string_view input_;
    std::size_t position_{};
    bool previous_number_{};
    bool separator_pending_{};
};

[[nodiscard]] Result<Point> read_pair(SvgNumberScanner& scanner, const Point base, const bool relative)
{
    const auto x = scanner.read_number();
    if (!x) {
        return std::unexpected{x.error()};
    }
    const auto y = scanner.read_number();
    if (!y) {
        return std::unexpected{y.error()};
    }
    if (relative) {
        return Point{base.x + *x, base.y + *y};
    }
    return Point{*x, *y};
}

[[nodiscard]] Result<Path> parse_path_data(const std::string_view data, const geometry::GeometryLimits& limits)
{
    SvgNumberScanner scanner(data);
    Path path;
    Point current{};
    std::optional<Point> subpath_start;
    char active_command{};

    while (!scanner.at_end()) {
        const auto is_number = scanner.next_is_number();
        if (!is_number) {
            return std::unexpected{is_number.error()};
        }
        if (!*is_number) {
            const auto command = scanner.read_command();
            if (!command) {
                return std::unexpected{command.error()};
            }
            active_command = *command;
        } else if (active_command == '\0') {
            return std::unexpected{make_error(ErrorCode::parse_error, "SVG path data starts without a command")};
        }

        const bool relative = active_command >= 'a' && active_command <= 'z';
        const char command = relative ? static_cast<char>(active_command - 'a' + 'A') : active_command;
        if (command == 'Z') {
            if (!subpath_start) {
                return std::unexpected{make_error(ErrorCode::invalid_geometry, "close command appears before a move")};
            }
            path.commands.emplace_back(geometry::ClosePath{});
            current = *subpath_start;
            active_command = '\0';
        } else if (command == 'M' || command == 'L') {
            const auto point = read_pair(scanner, current, relative);
            if (!point) {
                return std::unexpected{point.error()};
            }
            if (command == 'M') {
                path.commands.emplace_back(geometry::MoveTo{*point});
                subpath_start = *point;
                active_command = relative ? 'l' : 'L';
            } else {
                path.commands.emplace_back(geometry::LineTo{*point});
            }
            current = *point;
        } else if (command == 'Q') {
            const auto control = read_pair(scanner, current, relative);
            if (!control) {
                return std::unexpected{control.error()};
            }
            const auto point = read_pair(scanner, current, relative);
            if (!point) {
                return std::unexpected{point.error()};
            }
            path.commands.emplace_back(geometry::QuadraticTo{*control, *point});
            current = *point;
        } else if (command == 'C') {
            const auto control1 = read_pair(scanner, current, relative);
            if (!control1) {
                return std::unexpected{control1.error()};
            }
            const auto control2 = read_pair(scanner, current, relative);
            if (!control2) {
                return std::unexpected{control2.error()};
            }
            const auto point = read_pair(scanner, current, relative);
            if (!point) {
                return std::unexpected{point.error()};
            }
            path.commands.emplace_back(geometry::CubicTo{*control1, *control2, *point});
            current = *point;
        } else {
            std::string message{"unsupported SVG path command '"};
            message.push_back(active_command);
            message.push_back('\'');
            return std::unexpected{make_error(ErrorCode::unsupported_svg, std::move(message))};
        }

        if (path.commands.size() > limits.max_commands) {
            return std::unexpected{make_error(ErrorCode::resource_limit, "SVG path command limit exceeded")};
        }
    }

    if (const auto valid = geometry::validate_path(path, limits); !valid) {
        return std::unexpected{valid.error()};
    }
    const bool has_drawable_segment = std::ranges::any_of(path.commands, [](const PathCommand& command) {
        return !std::holds_alternative<geometry::MoveTo>(command);
    });
    if (!has_drawable_segment) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry, "SVG path contains no drawable segments")};
    }
    return path;
}

[[nodiscard]] Result<std::vector<double>> parse_number_list(const std::string_view text,
                                                             const std::size_t max_count)
{
    SvgNumberScanner scanner(text);
    std::vector<double> result;
    while (!scanner.at_end()) {
        const auto number = scanner.read_number();
        if (!number) {
            return std::unexpected{number.error()};
        }
        result.push_back(*number);
        if (result.size() > max_count) {
            return std::unexpected{make_error(ErrorCode::parse_error, "too many numbers in SVG attribute")};
        }
        const auto more = scanner.next_is_number();
        if (!more) {
            return std::unexpected{more.error()};
        }
        if (!*more && !scanner.at_end()) {
            return std::unexpected{make_error(ErrorCode::parse_error, "unexpected token in numeric SVG attribute")};
        }
    }
    return result;
}

[[nodiscard]] int hex_value(const char value) noexcept
{
    if (value >= '0' && value <= '9') {
        return value - '0';
    }
    if (value >= 'a' && value <= 'f') {
        return value - 'a' + 10;
    }
    if (value >= 'A' && value <= 'F') {
        return value - 'A' + 10;
    }
    return -1;
}

[[nodiscard]] Result<std::optional<geometry::Color>> parse_color(const std::string_view value,
                                                                  const std::string_view attribute)
{
    if (value == "none") {
        return std::optional<geometry::Color>{};
    }
    if (value.empty() || value.front() != '#' ||
        (value.size() != 4U && value.size() != 7U && value.size() != 9U)) {
        return std::unexpected{make_error(ErrorCode::unsupported_svg,
                                          "unsupported color in SVG " + std::string(attribute) + " attribute")};
    }
    if (value.size() == 4U) {
        const int red = hex_value(value[1]);
        const int green = hex_value(value[2]);
        const int blue = hex_value(value[3]);
        if (red < 0 || green < 0 || blue < 0) {
            return std::unexpected{make_error(ErrorCode::unsupported_svg, "invalid short hexadecimal SVG color")};
        }
        return std::optional{geometry::Color{
            static_cast<std::uint8_t>(red * 17),
            static_cast<std::uint8_t>(green * 17),
            static_cast<std::uint8_t>(blue * 17),
            255,
        }};
    }

    std::array<int, 8> digits{};
    for (std::size_t index = 1; index < value.size(); ++index) {
        const int digit = hex_value(value[index]);
        if (digit < 0) {
            return std::unexpected{make_error(ErrorCode::unsupported_svg, "invalid hexadecimal SVG color")};
        }
        digits[index - 1U] = digit;
    }
    const auto color_byte = [&](const std::size_t index) {
        return static_cast<std::uint8_t>(digits[index] * 16 + digits[index + 1U]);
    };
    geometry::Color color{color_byte(0), color_byte(2), color_byte(4), 255};
    if (value.size() == 9U) {
        color.alpha = color_byte(6);
    }
    return std::optional{color};
}

[[nodiscard]] bool only_xml_whitespace(const char* value) noexcept;

[[nodiscard]] Result<geometry::StyledPath> parse_path_node(
    const pugi::xml_node& node, const SvgLimits& limits)
{
    for (const auto child : node.children()) {
        if (child.type() == pugi::node_comment ||
            (child.type() == pugi::node_pcdata && only_xml_whitespace(child.value()))) {
            continue;
        }
        return std::unexpected{make_error(ErrorCode::unsupported_svg, "SVG path elements cannot contain child content")};
    }

    constexpr std::array<std::string_view, 7> allowed_attributes{
        "d", "fill", "fill-rule", "stroke", "stroke-width", "stroke-linecap", "stroke-linejoin"};
    for (const auto attribute : node.attributes()) {
        const std::string_view name{attribute.name()};
        if (std::ranges::find(allowed_attributes, name) == allowed_attributes.end()) {
            return std::unexpected{make_error(ErrorCode::unsupported_svg,
                                              "unsupported SVG path attribute '" + std::string(name) + "'")};
        }
    }

    const auto data_attribute = node.attribute("d");
    if (!data_attribute) {
        return std::unexpected{make_error(ErrorCode::parse_error, "SVG path element is missing its d attribute")};
    }
    const auto parsed_path = parse_path_data(data_attribute.value(), limits.geometry);
    if (!parsed_path) {
        return std::unexpected{parsed_path.error()};
    }

    geometry::Paint paint;
    const auto fill_attribute = node.attribute("fill");
    const auto fill = parse_color(fill_attribute ? fill_attribute.value() : "#000000", "fill");
    if (!fill) {
        return std::unexpected{fill.error()};
    }
    paint.fill = *fill;

    const auto fill_rule_attribute = node.attribute("fill-rule");
    if (fill_rule_attribute) {
        const std::string_view fill_rule{fill_rule_attribute.value()};
        if (fill_rule == "nonzero") {
            paint.fill_rule = geometry::FillRule::nonzero;
        } else if (fill_rule == "evenodd") {
            paint.fill_rule = geometry::FillRule::evenodd;
        } else {
            return std::unexpected{make_error(ErrorCode::unsupported_svg, "unsupported SVG fill-rule")};
        }
    }

    const auto stroke_attribute = node.attribute("stroke");
    const auto stroke = parse_color(stroke_attribute ? stroke_attribute.value() : "none", "stroke");
    if (!stroke) {
        return std::unexpected{stroke.error()};
    }
    if (*stroke) {
        double width = 1.0;
        const auto width_attribute = node.attribute("stroke-width");
        if (width_attribute) {
            const auto values = parse_number_list(width_attribute.value(), 1);
            if (!values || values->size() != 1U) {
                return std::unexpected{values ? make_error(ErrorCode::parse_error, "stroke-width must be one number")
                                             : values.error()};
            }
            width = values->front();
        }

        geometry::StrokeStyle style{.color = **stroke, .width = width};
        const auto cap_attribute = node.attribute("stroke-linecap");
        if (cap_attribute) {
            const std::string_view cap{cap_attribute.value()};
            if (cap == "butt") {
                style.line_cap = geometry::StrokeLineCap::butt;
            } else if (cap == "round") {
                style.line_cap = geometry::StrokeLineCap::round;
            } else if (cap == "square") {
                style.line_cap = geometry::StrokeLineCap::square;
            } else {
                return std::unexpected{make_error(ErrorCode::unsupported_svg, "unsupported SVG stroke-linecap")};
            }
        }
        const auto join_attribute = node.attribute("stroke-linejoin");
        if (join_attribute) {
            const std::string_view join{join_attribute.value()};
            if (join == "miter") {
                style.line_join = geometry::StrokeLineJoin::miter;
            } else if (join == "round") {
                style.line_join = geometry::StrokeLineJoin::round;
            } else if (join == "bevel") {
                style.line_join = geometry::StrokeLineJoin::bevel;
            } else {
                return std::unexpected{make_error(ErrorCode::unsupported_svg, "unsupported SVG stroke-linejoin")};
            }
        }
        paint.stroke = style;
    }

    geometry::StyledPath result{*parsed_path, paint};
    if (const auto valid = geometry::validate_styled_path(result, limits.geometry); !valid) {
        return std::unexpected{valid.error()};
    }
    return result;
}

[[nodiscard]] bool only_xml_whitespace(const char* value) noexcept
{
    for (const char* cursor = value; *cursor != '\0'; ++cursor) {
        if (!is_space(*cursor)) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] Result<geometry::Bounds> parse_view_box(const char* value,
                                                      const geometry::GeometryLimits& limits)
{
    const auto numbers = parse_number_list(value, 4);
    if (!numbers) {
        return std::unexpected{numbers.error()};
    }
    if (numbers->size() != 4U || (*numbers)[2] <= 0.0 || (*numbers)[3] <= 0.0) {
        return std::unexpected{make_error(ErrorCode::parse_error, "SVG viewBox must contain finite x, y, positive width, and height")};
    }
    const double max_x = (*numbers)[0] + (*numbers)[2];
    const double max_y = (*numbers)[1] + (*numbers)[3];
    const double limit = limits.max_coordinate_abs;
    if (!std::isfinite(max_x) || !std::isfinite(max_y) || std::abs((*numbers)[0]) > limit ||
        std::abs((*numbers)[1]) > limit || std::abs(max_x) > limit || std::abs(max_y) > limit) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "SVG viewBox exceeds the coordinate limit")};
    }
    return geometry::Bounds{(*numbers)[0], (*numbers)[1], max_x, max_y, false};
}

[[nodiscard]] Result<void> validate_xml_tree(const pugi::xml_document& document,
                                             const std::size_t max_depth,
                                             const std::size_t max_nodes)
{
    struct Entry {
        pugi::xml_node node;
        std::size_t depth;
    };
    std::vector<Entry> pending;
    for (const auto child : document.children()) {
        pending.push_back(Entry{child, 1});
    }
    std::size_t visited = 0;
    while (!pending.empty()) {
        const Entry entry = pending.back();
        pending.pop_back();
        if (entry.depth > max_depth) {
            return std::unexpected{make_error(ErrorCode::resource_limit, "SVG XML nesting depth exceeded")};
        }
        ++visited;
        if (visited > max_nodes) {
            return std::unexpected{make_error(ErrorCode::resource_limit, "SVG XML node limit exceeded")};
        }
        for (const auto child : entry.node.children()) {
            pending.push_back(Entry{child, entry.depth + 1U});
        }
    }
    return {};
}

[[nodiscard]] bool contains_forbidden_declaration(const std::string_view text) noexcept
{
    return text.find("<!DOCTYPE") != std::string_view::npos || text.find("<!ENTITY") != std::string_view::npos;
}

} // namespace

Result<SvgDocument> read_svg(const std::span<const std::byte> bytes, const SvgLimits& limits)
{
    if (bytes.empty()) {
        return std::unexpected{make_error(ErrorCode::parse_error, "SVG input is empty")};
    }
    if (bytes.size() > limits.max_bytes) {
        return std::unexpected{make_error(ErrorCode::resource_limit, "SVG byte limit exceeded")};
    }
    for (const std::byte value : bytes) {
        if (value == std::byte{0}) {
            return std::unexpected{make_error(ErrorCode::parse_error, "SVG input contains a NUL byte")};
        }
    }

    const std::string_view text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    if (contains_forbidden_declaration(text)) {
        return std::unexpected{make_error(ErrorCode::unsupported_svg, "DOCTYPE and entity declarations are forbidden")};
    }

    pugi::xml_document document;
    const auto parse_result = document.load_buffer(
        bytes.data(), bytes.size(), pugi::parse_default | pugi::parse_declaration, pugi::encoding_utf8);
    if (!parse_result) {
        return std::unexpected{make_error(ErrorCode::parse_error,
                                          "malformed UTF-8 SVG XML at byte offset " +
                                              std::to_string(parse_result.offset) + ": " + parse_result.description())};
    }
    if (const auto tree_valid = validate_xml_tree(document, limits.max_xml_depth, limits.max_xml_nodes); !tree_valid) {
        return std::unexpected{tree_valid.error()};
    }

    pugi::xml_node root;
    for (const auto child : document.children()) {
        if (child.type() == pugi::node_element) {
            if (root) {
                return std::unexpected{make_error(ErrorCode::parse_error, "SVG must contain exactly one root element")};
            }
            root = child;
        } else if (child.type() == pugi::node_declaration || child.type() == pugi::node_comment) {
            if (child.type() == pugi::node_declaration) {
                const auto encoding = child.attribute("encoding");
                if (encoding && std::string_view{encoding.value()} != "UTF-8" &&
                    std::string_view{encoding.value()} != "utf-8") {
                    return std::unexpected{make_error(ErrorCode::unsupported_svg, "only UTF-8 SVG XML is supported")};
                }
            }
        } else if (child.type() == pugi::node_pcdata && only_xml_whitespace(child.value())) {
            continue;
        } else {
            return std::unexpected{make_error(ErrorCode::unsupported_svg, "unsupported XML node outside SVG root")};
        }
    }

    if (!root || std::string_view{root.name()} != "svg") {
        return std::unexpected{make_error(ErrorCode::unsupported_svg, "SVG root element is missing or unsupported")};
    }
    constexpr std::array<std::string_view, 2> allowed_root_attributes{"xmlns", "viewBox"};
    for (const auto attribute : root.attributes()) {
        const std::string_view name{attribute.name()};
        if (std::ranges::find(allowed_root_attributes, name) == allowed_root_attributes.end()) {
            return std::unexpected{make_error(ErrorCode::unsupported_svg,
                                              "unsupported SVG root attribute '" + std::string(name) + "'")};
        }
    }
    if (std::string_view{root.attribute("xmlns").value()} != "http://www.w3.org/2000/svg") {
        return std::unexpected{make_error(ErrorCode::unsupported_svg, "SVG namespace is missing or unsupported")};
    }
    const auto view_box_attribute = root.attribute("viewBox");
    if (!view_box_attribute) {
        return std::unexpected{make_error(ErrorCode::parse_error, "SVG root requires a viewBox attribute")};
    }
    const auto view_box = parse_view_box(view_box_attribute.value(), limits.geometry);
    if (!view_box) {
        return std::unexpected{view_box.error()};
    }

    SvgDocument result{*view_box, {}};
    std::size_t total_commands = 0;
    for (const auto child : root.children()) {
        if (child.type() == pugi::node_comment) {
            continue;
        }
        if (child.type() == pugi::node_pcdata && only_xml_whitespace(child.value())) {
            continue;
        }
        if (child.type() != pugi::node_element || std::string_view{child.name()} != "path") {
            return std::unexpected{make_error(ErrorCode::unsupported_svg, "only path elements are supported inside SVG")};
        }
        const auto path = parse_path_node(child, limits);
        if (!path) {
            return std::unexpected{path.error()};
        }
        total_commands += path->path.commands.size();
        if (total_commands > limits.geometry.max_commands) {
            return std::unexpected{make_error(ErrorCode::resource_limit, "total SVG path command limit exceeded")};
        }
        result.paths.push_back(*path);
    }
    if (result.paths.empty()) {
        return std::unexpected{make_error(ErrorCode::invalid_geometry, "SVG contains no path artwork")};
    }
    return result;
}

} // namespace hw::io
