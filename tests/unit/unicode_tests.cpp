#include "hw/unicode/text.hpp"

#include <gtest/gtest.h>

#include <string_view>

namespace {

using hw::domain::ErrorCode;
using hw::unicode::decode_utf8;
using hw::unicode::is_combining_mark;
using hw::unicode::is_rtl;
using hw::unicode::is_unicode_control;
using hw::unicode::is_whitespace;
using hw::unicode::normalize_graphemes;
using hw::unicode::normalize_nfc;

TEST(UnicodeTests, DecodesScalarsWithOriginalUtf8ByteRanges)
{
    const auto decoded = decode_utf8("aё");
    ASSERT_TRUE(decoded);
    ASSERT_EQ(decoded->size(), 2U);
    EXPECT_EQ((*decoded)[0].value, U'a');
    EXPECT_EQ((*decoded)[0].source_offset, 0U);
    EXPECT_EQ((*decoded)[0].source_length, 1U);
    EXPECT_EQ((*decoded)[1].value, U'ё');
    EXPECT_EQ((*decoded)[1].source_offset, 1U);
    EXPECT_EQ((*decoded)[1].source_length, 2U);
    EXPECT_EQ((*decoded)[1].normalized_offset, 1U);
    EXPECT_EQ((*decoded)[1].normalized_length, 2U);
}

TEST(UnicodeTests, RejectsMalformedUtf8)
{
    const std::string malformed{"\xc3\x28", 2};
    const auto decoded = decode_utf8(malformed);
    ASSERT_FALSE(decoded);
    EXPECT_EQ(decoded.error().code, ErrorCode::invalid_utf8);
}

TEST(UnicodeTests, NormalizesNfcWithoutLosingOriginalGraphemeRange)
{
    const std::string input = "xе\xcc\x88y";
    const auto normalized = normalize_graphemes(input);
    ASSERT_TRUE(normalized);
    ASSERT_EQ(normalized->scalars.size(), 3U);
    EXPECT_EQ(normalized->utf8, "xёy");
    EXPECT_EQ(normalized->scalars[0].value, U'x');
    EXPECT_EQ(normalized->scalars[1].value, U'ё');
    EXPECT_EQ(normalized->scalars[1].source_offset, 1U);
    EXPECT_EQ(normalized->scalars[1].source_length, 4U);
    EXPECT_EQ(normalized->scalars[1].normalized_offset, 1U);
    EXPECT_EQ(normalized->scalars[1].normalized_length, 2U);
    EXPECT_EQ(normalized->scalars[2].source_offset, 5U);
    EXPECT_EQ(normalized->scalars[2].source_length, 1U);
}

TEST(UnicodeTests, ExposesNfcCaseFoldWhitespaceCombiningAndBidiClassification)
{
    const auto nfc = normalize_nfc("е\xcc\x88");
    const auto folded = hw::unicode::case_fold("Straße");
    ASSERT_TRUE(nfc);
    ASSERT_TRUE(folded);
    EXPECT_EQ(*nfc, "ё");
    EXPECT_EQ(*folded, "strasse");
    EXPECT_TRUE(is_whitespace(U' '));
    EXPECT_TRUE(is_whitespace(U'\t'));
    EXPECT_TRUE(is_whitespace(U'\u00a0'));
    EXPECT_TRUE(is_combining_mark(U'\u0301'));
    EXPECT_TRUE(is_rtl(U'\u05d0'));
    EXPECT_TRUE(is_rtl(U'\u0627'));
    EXPECT_TRUE(is_unicode_control(U'\u200d'));
    EXPECT_FALSE(is_unicode_control(U'а'));
}

} // namespace
