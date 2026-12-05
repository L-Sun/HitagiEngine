module;
#include "interop/gtest_macros.hpp"

export module utils_utf_test;
import std;
import utils;
import interop.gtest;

using namespace hitagi::utils;

TEST(UtfUtilsTest, RoundTripAsciiCjkAndSupplementaryEmoji) {
    // "A" (1B / 1 u16), "ミク" (6B / 2 u16), U+1F3B5 musical note (4B / 2 u16), "!" (1B / 1 u16)
    const std::string utf8 = "A\xE3\x83\x9F\xE3\x82\xAF\xF0\x9F\x8E\xB5!";
    const auto        u16  = utf8_to_utf16(utf8);
    ASSERT_EQ(u16.size(), 6u);
    EXPECT_EQ(u16[0], u'A');
    EXPECT_EQ(u16[1], u'\u30DF');
    EXPECT_EQ(u16[2], u'\u30AF');
    EXPECT_EQ(u16[3], static_cast<char16_t>(0xD83Cu));
    EXPECT_EQ(u16[4], static_cast<char16_t>(0xDFB5u));
    EXPECT_EQ(u16[5], u'!');

    const auto back = utf16_to_utf8(u16);
    EXPECT_EQ(std::string_view(back), utf8);
}

TEST(UtfUtilsTest, BidirectionalUtf8AndUtf16Offsets) {
    const std::string utf8 = "A\xE3\x83\x9F\xF0\x9F\x8E\xB5!";  // byte offsets: 0, 1, 4, 8, 9
    EXPECT_EQ(utf8_byte_offset_to_utf16(utf8, 0), 0);
    EXPECT_EQ(utf8_byte_offset_to_utf16(utf8, 1), 1);
    EXPECT_EQ(utf8_byte_offset_to_utf16(utf8, 4), 2);
    EXPECT_EQ(utf8_byte_offset_to_utf16(utf8, 8), 4);
    EXPECT_EQ(utf8_byte_offset_to_utf16(utf8, 9), 5);

    EXPECT_EQ(utf16_offset_to_utf8(utf8, 0), 0u);
    EXPECT_EQ(utf16_offset_to_utf8(utf8, 1), 1u);
    EXPECT_EQ(utf16_offset_to_utf8(utf8, 2), 4u);
    EXPECT_EQ(utf16_offset_to_utf8(utf8, 4), 8u);
    EXPECT_EQ(utf16_offset_to_utf8(utf8, 5), 9u);

    EXPECT_EQ(next_utf8_char(utf8, 0), 1u);
    EXPECT_EQ(next_utf8_char(utf8, 1), 4u);
    EXPECT_EQ(next_utf8_char(utf8, 4), 8u);
    EXPECT_EQ(prev_utf8_char(utf8, 8), 4u);
    EXPECT_EQ(prev_utf8_char(utf8, 4), 1u);
}

TEST(UtfUtilsTest, InvalidSequencesProduceReplacementCharacter) {
    std::size_t off = 0;
    // Overlong 2-byte NUL (0xC0 0x80) and unpaired surrogate in UTF-8 (0xED 0xA0 0x80)
    const std::string bad("\xC0\x80\xED\xA0\x80", 5);
    EXPECT_EQ(decode_utf8(bad, off), U'\uFFFD');
    EXPECT_EQ(off, 1u);

    const std::u16string lone_surrogate{static_cast<char16_t>(0xD800u), u'x'};
    EXPECT_EQ(std::string_view(utf16_to_utf8(lone_surrogate)), "\xEF\xBF\xBDx");
}
