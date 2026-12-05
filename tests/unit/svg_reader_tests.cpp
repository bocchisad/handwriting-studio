#include "hw/io/svg_reader.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <locale>
#include <span>
#include <string_view>
#include <variant>

namespace hw::io {
namespace {

[[nodiscard]] std::span<const std::byte> bytes(const std::string_view text)
{
    return std::as_bytes(std::span{text.data(), text.size()});
}

class CommaDecimalFacet final : public std::numpunct<char> {
protected:
    [[nodiscard]] char do_decimal_point() const override { return ','; }
};

TEST(SvgReaderTests, ParsesSupportedRelativePathCommandsAndPaint)
{
    constexpr std::string_view svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100"><path d="m10 10 l20 0 q10 10 20 0 c5 0 10 5 10 10 z" fill="none" stroke="#23458e" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/></svg>)";

    const auto result = read_svg(bytes(svg));

    ASSERT_TRUE(result.has_value()) << result.error().message;
    ASSERT_EQ(result->paths.size(), 1U);
    EXPECT_DOUBLE_EQ(result->view_box.min_x, 0.0);
    EXPECT_DOUBLE_EQ(result->view_box.min_y, 0.0);
    EXPECT_DOUBLE_EQ(result->view_box.max_x, 100.0);
    EXPECT_DOUBLE_EQ(result->view_box.max_y, 100.0);
    const auto& path = result->paths.front();
    ASSERT_EQ(path.path.commands.size(), 5U);
    EXPECT_TRUE(std::holds_alternative<geometry::MoveTo>(path.path.commands.front()));
    EXPECT_TRUE(std::holds_alternative<geometry::ClosePath>(path.path.commands.back()));
    ASSERT_TRUE(path.paint.stroke.has_value());
    EXPECT_EQ(path.paint.stroke->color, (geometry::Color{0x23, 0x45, 0x8e, 0xff}));
    EXPECT_DOUBLE_EQ(path.paint.stroke->width, 2.0);
    EXPECT_EQ(path.paint.stroke->line_cap, geometry::StrokeLineCap::round);
    EXPECT_EQ(path.paint.stroke->line_join, geometry::StrokeLineJoin::round);
    EXPECT_FALSE(path.paint.fill.has_value());
}

TEST(SvgReaderTests, ParsesAbsoluteCommandsAndDefaultFill)
{
    constexpr std::string_view svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="-10 -20 40 50"><path d="M0 0 L10 0 Q15 5 20 0 C22 0 25 5 30 10"/></svg>)";

    const auto result = read_svg(bytes(svg));

    ASSERT_TRUE(result.has_value()) << result.error().message;
    ASSERT_EQ(result->paths.size(), 1U);
    ASSERT_TRUE(result->paths.front().paint.fill.has_value());
    EXPECT_EQ(*result->paths.front().paint.fill, (geometry::Color{0, 0, 0, 255}));
    EXPECT_FALSE(result->paths.front().paint.stroke.has_value());
}

TEST(SvgReaderTests, ParsesSignedScientificNotationIndependentOfGlobalLocale)
{
    constexpr std::string_view svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0e0 0 1e1 10"><path d="M+1.25e+0 -2.5e-1 L2.25 1.75"/></svg>)";

    const std::locale previous_locale = std::locale();
    std::locale::global(std::locale{previous_locale, new CommaDecimalFacet{}});
    const auto result = read_svg(bytes(svg));
    std::locale::global(previous_locale);

    ASSERT_TRUE(result) << result.error().message;
    ASSERT_EQ(result->paths.size(), 1U);
    const auto& commands = result->paths.front().path.commands;
    ASSERT_EQ(commands.size(), 2U);
    ASSERT_TRUE(std::holds_alternative<geometry::MoveTo>(commands[0]));
    ASSERT_TRUE(std::holds_alternative<geometry::LineTo>(commands[1]));
    EXPECT_DOUBLE_EQ(std::get<geometry::MoveTo>(commands[0]).point.x, 1.25);
    EXPECT_DOUBLE_EQ(std::get<geometry::MoveTo>(commands[0]).point.y, -0.25);
    EXPECT_DOUBLE_EQ(std::get<geometry::LineTo>(commands[1]).point.x, 2.25);
    EXPECT_DOUBLE_EQ(std::get<geometry::LineTo>(commands[1]).point.y, 1.75);
}

TEST(SvgReaderTests, RejectsPathNumbersOutsideFiniteDoubleRange)
{
    constexpr std::string_view overflow =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1e309 10"><path d="M0 0 L1 1"/></svg>)";
    constexpr std::string_view underflow =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 1e-4000 10"><path d="M0 0 L1 1"/></svg>)";

    const auto overflow_result = read_svg(bytes(overflow));
    const auto underflow_result = read_svg(bytes(underflow));

    ASSERT_FALSE(overflow_result);
    EXPECT_EQ(overflow_result.error().code, domain::ErrorCode::parse_error);
    ASSERT_FALSE(underflow_result);
    EXPECT_EQ(underflow_result.error().code, domain::ErrorCode::parse_error);
}

TEST(SvgReaderTests, PreservesMultipleSubpathsInTheirAuthoredOrder)
{
    constexpr std::string_view svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 L1 1 M2 2 L3 3"/></svg>)";
    const auto result = read_svg(bytes(svg));
    ASSERT_TRUE(result) << result.error().message;
    ASSERT_EQ(result->paths.size(), 1U);
    ASSERT_EQ(result->paths.front().path.commands.size(), 4U);
    EXPECT_TRUE(std::holds_alternative<geometry::MoveTo>(result->paths.front().path.commands[0]));
    EXPECT_TRUE(std::holds_alternative<geometry::MoveTo>(result->paths.front().path.commands[2]));
}

TEST(SvgReaderTests, ReportsMalformedXmlWithStableCode)
{
    constexpr std::string_view svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0"></svg>)";

    const auto result = read_svg(bytes(svg));

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::parse_error);
}

TEST(SvgReaderTests, RejectsDoctypeAndEntityDeclarations)
{
    constexpr std::string_view svg =
        R"(<!DOCTYPE svg [<!ENTITY shape "M0 0">]><svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="&shape;"/></svg>)";

    const auto result = read_svg(bytes(svg));

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::unsupported_svg);
}

TEST(SvgReaderTests, RejectsExternalReferencesAndUnsupportedElements)
{
    constexpr std::string_view external =
        R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 L1 1" fill="url(https://example.invalid/p)"/></svg>)SVG";
    constexpr std::string_view text_element =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><text>unsafe fallback</text></svg>)";
    constexpr std::string_view nested_element =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 L1 1"><script>ignored</script></path></svg>)";
    constexpr std::string_view event_attribute =
        R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 L1 1" onclick="alert(1)"/></svg>)SVG";
    constexpr std::string_view style_attribute =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 L1 1" style="fill:red"/></svg>)";
    constexpr std::string_view wrong_namespace =
        R"(<svg xmlns="urn:unexpected" viewBox="0 0 10 10"><path d="M0 0 L1 1"/></svg>)";

    const auto external_result = read_svg(bytes(external));
    const auto element_result = read_svg(bytes(text_element));
    const auto nested_result = read_svg(bytes(nested_element));
    const auto event_result = read_svg(bytes(event_attribute));
    const auto style_result = read_svg(bytes(style_attribute));
    const auto namespace_result = read_svg(bytes(wrong_namespace));

    ASSERT_FALSE(external_result.has_value());
    EXPECT_EQ(external_result.error().code, domain::ErrorCode::unsupported_svg);
    ASSERT_FALSE(element_result.has_value());
    EXPECT_EQ(element_result.error().code, domain::ErrorCode::unsupported_svg);
    ASSERT_FALSE(nested_result.has_value());
    EXPECT_EQ(nested_result.error().code, domain::ErrorCode::unsupported_svg);
    ASSERT_FALSE(event_result.has_value());
    EXPECT_EQ(event_result.error().code, domain::ErrorCode::unsupported_svg);
    ASSERT_FALSE(style_result.has_value());
    EXPECT_EQ(style_result.error().code, domain::ErrorCode::unsupported_svg);
    ASSERT_FALSE(namespace_result.has_value());
    EXPECT_EQ(namespace_result.error().code, domain::ErrorCode::unsupported_svg);
}

TEST(SvgReaderTests, RejectsTransformsAndArcCommandsRatherThanApproximating)
{
    constexpr std::string_view transform =
        R"SVG(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path transform="scale(2)" d="M0 0 L1 1"/></svg>)SVG";
    constexpr std::string_view arc =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 A1 1 0 0 1 2 2"/></svg>)";

    const auto transform_result = read_svg(bytes(transform));
    const auto arc_result = read_svg(bytes(arc));

    ASSERT_FALSE(transform_result.has_value());
    EXPECT_EQ(transform_result.error().code, domain::ErrorCode::unsupported_svg);
    ASSERT_FALSE(arc_result.has_value());
    EXPECT_EQ(arc_result.error().code, domain::ErrorCode::unsupported_svg);
}

TEST(SvgReaderTests, RejectsMalformedPathNumbersAndMissingCoordinates)
{
    constexpr std::string_view non_finite =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 LNaN 1"/></svg>)";
    constexpr std::string_view missing_coordinate =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 C1 2 3"/></svg>)";

    const auto non_finite_result = read_svg(bytes(non_finite));
    const auto malformed_result = read_svg(bytes(missing_coordinate));

    ASSERT_FALSE(non_finite_result.has_value());
    EXPECT_EQ(non_finite_result.error().code, domain::ErrorCode::parse_error);
    ASSERT_FALSE(malformed_result.has_value());
    EXPECT_EQ(malformed_result.error().code, domain::ErrorCode::parse_error);
    EXPECT_NE(malformed_result.error().message.find("byte offset"), std::string::npos);
}

TEST(SvgReaderTests, RejectsAdjacentDecimalsWithoutASeparator)
{
    constexpr std::string_view svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 L1.2.3"/></svg>)";

    const auto result = read_svg(bytes(svg));

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::parse_error);
}

TEST(SvgReaderTests, RejectsTrailingPathTokensWithLocation)
{
    constexpr std::string_view svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 L1 1 @"/></svg>)";
    const auto result = read_svg(bytes(svg));
    ASSERT_FALSE(result);
    EXPECT_EQ(result.error().code, domain::ErrorCode::parse_error);
    EXPECT_NE(result.error().message.find("byte offset"), std::string::npos);
}

TEST(SvgReaderTests, RejectsPathsWithoutDrawableSegments)
{
    constexpr std::string_view empty =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d=""/></svg>)";
    constexpr std::string_view move_only =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M1 1"/></svg>)";

    const auto empty_result = read_svg(bytes(empty));
    const auto move_result = read_svg(bytes(move_only));

    ASSERT_FALSE(empty_result.has_value());
    EXPECT_EQ(empty_result.error().code, domain::ErrorCode::invalid_geometry) << empty_result.error().message;
    ASSERT_FALSE(move_result.has_value());
    EXPECT_EQ(move_result.error().code, domain::ErrorCode::invalid_geometry) << move_result.error().message;
}

TEST(SvgReaderTests, RejectsPathCoordinatesBeyondConfiguredLimit)
{
    constexpr std::string_view svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 L11 1"/></svg>)";
    SvgLimits limits;
    limits.geometry.max_coordinate_abs = 10.0;

    const auto result = read_svg(bytes(svg), limits);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, domain::ErrorCode::resource_limit);
}

TEST(SvgReaderTests, RejectsNonUtf8DeclarationsAndExcessiveXmlDepth)
{
    constexpr std::string_view non_utf8 =
        R"(<?xml version="1.0" encoding="UTF-16"?><svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 L1 1"/></svg>)";
    constexpr std::string_view nested =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 L1 1"/></svg>)";
    SvgLimits depth_limits;
    depth_limits.max_xml_depth = 1;
    SvgLimits node_limits;
    node_limits.max_xml_nodes = 1;

    const auto encoding_result = read_svg(bytes(non_utf8));
    const auto depth_result = read_svg(bytes(nested), depth_limits);
    const auto node_result = read_svg(bytes(nested), node_limits);

    ASSERT_FALSE(encoding_result.has_value());
    EXPECT_EQ(encoding_result.error().code, domain::ErrorCode::unsupported_svg);
    ASSERT_FALSE(depth_result.has_value());
    EXPECT_EQ(depth_result.error().code, domain::ErrorCode::resource_limit);
    ASSERT_FALSE(node_result.has_value());
    EXPECT_EQ(node_result.error().code, domain::ErrorCode::resource_limit);
}

TEST(SvgReaderTests, EnforcesSvgByteAndPathCommandLimits)
{
    constexpr std::string_view svg =
        R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10"><path d="M0 0 L1 1 L2 2"/></svg>)";
    SvgLimits byte_limits;
    byte_limits.max_bytes = svg.size() - 1U;
    SvgLimits command_limits;
    command_limits.geometry.max_commands = 2;

    const auto byte_result = read_svg(bytes(svg), byte_limits);
    const auto command_result = read_svg(bytes(svg), command_limits);

    ASSERT_FALSE(byte_result.has_value());
    EXPECT_EQ(byte_result.error().code, domain::ErrorCode::resource_limit);
    ASSERT_FALSE(command_result.has_value());
    EXPECT_EQ(command_result.error().code, domain::ErrorCode::resource_limit);
}

} // namespace
} // namespace hw::io
