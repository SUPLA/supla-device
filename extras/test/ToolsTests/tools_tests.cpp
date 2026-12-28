// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <limits.h>
#include <gtest/gtest.h>
#include <supla-common/proto.h>
#include <supla/tools.h>

#include <cmath>
#include <cstring>
#include <limits>

TEST(ToolsTests, PackedDoublesKeepZeroSentinelsAndSpecialValues) {
  // Exercise the binary32 code path on a host with native binary64.
  static_assert(sizeof(double) == 8, "The reference uses native binary64");
  using Float = std::numeric_limits<float>;
  for (float value : {0.0f, -0.0f, -275.0f, 21.625f, Float::min(),
                      Float::denorm_min(), Float::max(), Float::infinity(),
                      -Float::infinity(), Float::quiet_NaN()}) {
    uint8_t bytes[9] = {};
    float2DoublePacked(value, bytes + 1);
    double packed;
    memcpy(&packed, bytes + 1, sizeof(packed));
    const auto decoded = doublePacked2float(bytes + 1);
    if (std::isnan(value)) {
      EXPECT_TRUE(std::isnan(packed));
      EXPECT_TRUE(std::isnan(decoded));
    } else {
      EXPECT_EQ(packed, static_cast<double>(value));
      EXPECT_EQ(std::signbit(packed), std::signbit(value));
      EXPECT_EQ(decoded, value);
      EXPECT_EQ(std::signbit(decoded), std::signbit(value));
    }
  }
}

TEST(ToolsTests, PackedDoublesRoundToNearestFloatAndPreserveNaN) {
  const double halfUlp = std::numeric_limits<float>::epsilon() / 2.0;
  const double halfMin = std::numeric_limits<float>::denorm_min() / 2.0;
  for (double value : {1.0 + halfUlp, 1.0 + 3 * halfUlp,
                       std::nextafter(1.0 + halfUlp, 2.0), -0.1, halfMin,
                       -halfMin, std::nextafter(halfMin, 1.0),
                       std::numeric_limits<double>::denorm_min(),
                       std::numeric_limits<double>::max()}) {
    uint8_t bytes[8];
    memcpy(bytes, &value, sizeof(value));
    const auto decoded = doublePacked2float(bytes);
    EXPECT_EQ(decoded, static_cast<float>(value));
    EXPECT_EQ(std::signbit(decoded), std::signbit(value));
  }
  const uint8_t nanWithLowBit[8] = {1, 0, 0, 0, 0, 0, 0xf0, 0x7f};
  EXPECT_TRUE(std::isnan(doublePacked2float(nanWithLowBit)));
}

TEST(ToolsTests, isArrayEmptyTests) {
  char buf[10] = {};
  char buf2[10] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
  char buf3[10] = {40, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  char buf4[1000] = {2};
  char buf5[1000] = {};

  EXPECT_TRUE(isArrayEmpty(buf, 10));
  buf[4] = 3;
  EXPECT_FALSE(isArrayEmpty(buf, 10));

  EXPECT_FALSE(isArrayEmpty(buf2, 10));
  EXPECT_TRUE(isArrayEmpty(buf2, 9));

  EXPECT_FALSE(isArrayEmpty(buf3, 10));
  EXPECT_FALSE(isArrayEmpty(buf3, 9));

  EXPECT_FALSE(isArrayEmpty(buf4, 1000));
  EXPECT_TRUE(isArrayEmpty(buf5, 1000));
}

TEST(ToolsTests, relayChannelNameForStaircaseTimer) {
  EXPECT_STREQ("Staircase timer",
               Supla::getRelayChannelName(SUPLA_CHANNELFNC_STAIRCASETIMER));
}

TEST(ToolsTests, adjustRangeTests) {
  EXPECT_EQ(adjustRange(10, 0, 10, 50, 100), 100);
  EXPECT_EQ(adjustRange(5, 0, 10, 50, 100), 75);
  EXPECT_EQ(adjustRange(0, 0, 10, 50, 100), 50);

  EXPECT_EQ(adjustRange(0, 0, 10, -50, -100), -50);
  EXPECT_EQ(adjustRange(0, 0, 10, -100, -50), -100);

  EXPECT_EQ(adjustRange(-5, 0, 10, 50, 100), 25);
}

TEST(ToolsTests, generateHexStringTests) {
  char buf[200];
  EXPECT_EQ(generateHexString("SUPLA", buf, 5), 10);
  EXPECT_STREQ(buf, "5355504C41");
  EXPECT_EQ(generateHexString("SUPLA", buf, 5, ':'), 14);
  EXPECT_STREQ(buf, "53:55:50:4C:41");
  EXPECT_EQ(generateHexString("", buf, 0, ':'), 0);
  EXPECT_STREQ(buf, "");
  EXPECT_EQ(generateHexString("", buf, 1, ':'), 2);
  EXPECT_STREQ(buf, "00");
}

TEST(ToolsTests, hexByteToIntTests) {
  uint8_t value = 0;

  EXPECT_TRUE(hexByteToInt("10", &value));
  EXPECT_EQ(value, 16);

  EXPECT_TRUE(hexByteToInt("A0", &value));
  EXPECT_EQ(value, 160);

  EXPECT_TRUE(hexByteToInt("a5", &value));
  EXPECT_EQ(value, 165);

  EXPECT_TRUE(hexByteToInt("05", &value));
  EXPECT_EQ(value, 5);

  EXPECT_TRUE(hexByteToInt("0a", &value));
  EXPECT_EQ(value, 10);

  EXPECT_TRUE(hexByteToInt("0A", &value));
  EXPECT_EQ(value, 10);

  EXPECT_TRUE(hexByteToInt("FF", &value));
  EXPECT_EQ(value, 255);

  EXPECT_TRUE(hexByteToInt("fF", &value));
  EXPECT_EQ(value, 255);

  EXPECT_TRUE(hexByteToInt("ff", &value));
  EXPECT_EQ(value, 255);

  EXPECT_FALSE(hexByteToInt("G0", &value));
  EXPECT_FALSE(hexByteToInt("%0", &value));
  EXPECT_FALSE(hexByteToInt("0", &value));
}

TEST(ToolsTests, hexStringToArrayTests) {
  char out[4] = {};

  EXPECT_TRUE(hexStringToArray("00010203", out, 4));
  EXPECT_EQ(static_cast<uint8_t>(out[0]), 0);
  EXPECT_EQ(static_cast<uint8_t>(out[1]), 1);
  EXPECT_EQ(static_cast<uint8_t>(out[2]), 2);
  EXPECT_EQ(static_cast<uint8_t>(out[3]), 3);

  EXPECT_FALSE(hexStringToArray("00010G03", out, 4));
  EXPECT_EQ(static_cast<uint8_t>(out[0]), 0);
  EXPECT_EQ(static_cast<uint8_t>(out[1]), 1);
  EXPECT_EQ(static_cast<uint8_t>(out[2]), 0);
}

TEST(ToolsTests, urlDecodeInplaceTests) {
  {
    char buf[] = "%61la ma+supla%1";
    EXPECT_TRUE(urlDecodeInplace(buf, sizeof(buf) - 1));
    EXPECT_STREQ(buf, "ala ma supla");
  }

  {
    char buf[] = "ala+ma+supla";
    EXPECT_TRUE(urlDecodeInplace(buf, sizeof(buf) - 1));
    EXPECT_STREQ(buf, "ala ma supla");
  }

  {
    char buf[] = "ala+ma%20supla";
    EXPECT_TRUE(urlDecodeInplace(buf, sizeof(buf) - 1));
    EXPECT_STREQ(buf, "ala ma supla");
  }

  {
    char buf[] = "ala+ma+supla";
    EXPECT_TRUE(urlDecodeInplace(buf, sizeof(buf) - 1));
    EXPECT_STREQ(buf, "ala ma supla");
  }

  {
    char buf[] = "ala+ma+supla";
    EXPECT_TRUE(urlDecodeInplace(buf, sizeof(buf) - 1));
    EXPECT_STREQ(buf, "ala ma supla");
  }

  {
    char buf[] = "ala%G0ma";
    EXPECT_FALSE(urlDecodeInplace(buf, sizeof(buf) - 1));
    EXPECT_STREQ(buf, "ala%G0ma");
  }
}

TEST(ToolsTests, urlEncodeTests) {
  {
    char input[] = "ala ma supla";
    char output[1024] = {};
    EXPECT_EQ(urlEncode(input, output, 1024), 16);
    EXPECT_STREQ(output, "ala%20ma%20supla");
  }

  {
    // unreserved chars only
    char input[] = "azAZ01234567890~.-_";
    char output[1024] = {};
    EXPECT_EQ(urlEncode(input, output, 1024), 19);
    EXPECT_STREQ(output, input);
  }

  {
    char input[] = "~@#$   +~-';][/., ala MA supla";
    char output[1024] = {};
    EXPECT_EQ(urlEncode(input, output, 1024), 62);
    EXPECT_STREQ(
        output,
        "~%40%23%24%20%20%20%2B~-%27%3B%5D%5B%2F.%2C%20ala%20MA%20supla");
  }

  {
    char input[] = "AlA  ma supla";
    char output[10] = {};
    EXPECT_EQ(urlEncode(input, output, 10), 9);
    EXPECT_STREQ(output, "AlA%20%20");
  }

  {
    char input[] = "ala 1 ma supla";
    char output[10] = {};
    EXPECT_EQ(urlEncode(input, output, 10), 7);
    EXPECT_STREQ(output, "ala%201");
  }

  {
    char input[] = "ala  ma supla";
    char output[11] = {};
    EXPECT_EQ(urlEncode(input, output, 11), 10);
    EXPECT_STREQ(output, "ala%20%20m");
  }

  {
    char input[] = "ala ma suplę";
    char output[1024] = {};
    EXPECT_EQ(urlEncode(input, output, 1024), 21);
    EXPECT_STREQ(output, "ala%20ma%20supl%C4%99");
  }

  {
    char input[] = "";
    char output[1024] = {};
    EXPECT_EQ(urlEncode(input, output, 1024), 0);
    EXPECT_STREQ(output, "");
  }
}

TEST(ToolsTests, strncmpInsensitiveTests) {
  {
    char s1[] = "ala ma supla";
    char s2[] = "test";
    EXPECT_EQ(strncmpInsensitive(s1, s2, 4), -1);
  }

  {
    char s1[] = "testujemy";
    char s2[] = "test";
    EXPECT_EQ(strncmpInsensitive(s1, s2, 4), 0);
  }

  {
    char *s1 = nullptr;
    char s2[] = "test";
    EXPECT_EQ(strncmpInsensitive(s1, s2, 4), -1);
  }

  {
    char *s1 = nullptr;
    char *s2 = nullptr;
    EXPECT_EQ(strncmpInsensitive(s1, s2, 4), 0);
  }

  {
    char s1[] = "test";
    char *s2 = nullptr;
    EXPECT_EQ(strncmpInsensitive(s1, s2, 4), 1);
  }

  {
    char s1[] = "supla testujemy";
    char s2[] = "test";
    EXPECT_EQ(strncmpInsensitive(s1 + 6, s2, 4), 0);
  }

  {
    char s1[] = "supla testujemy";
    char s2[] = "test";
    EXPECT_EQ(strncmpInsensitive(s1 + 6, s2, 5), 1);
  }

  {
    char s1[] = "Test";
    char s2[] = "test";
    EXPECT_EQ(strncmpInsensitive(s1, s2, 4), 0);
  }

  {
    char s1[] = "Test";
    char s2[] = "TEST";
    EXPECT_EQ(strncmpInsensitive(s1, s2, 4), 0);
  }

  {
    char s1[] = "Test";
    char s2[] = "teST";
    EXPECT_EQ(strncmpInsensitive(s1, s2, 4), 0);
  }

  {
    char s1[] = "test";
    char s2[] = "tESt";
    EXPECT_EQ(strncmpInsensitive(s1, s2, 4), 0);
  }

  {
    char s1[] = "123test";
    char s2[] = "123tESt";
    EXPECT_EQ(strncmpInsensitive(s1, s2, 7), 0);
  }

  {
    char s1[] = "123test";
    char s2[] = "123tESt";
    EXPECT_EQ(strncmpInsensitive(s1, s2, 8), 0);
  }

  {
    char s1[] = "123te";
    char s2[] = "123tESt";
    EXPECT_EQ(strncmpInsensitive(s1, s2, 8), -1);
  }

  {
    char s1[] = "123te";
    char s2[] = "123tESt";
    EXPECT_EQ(strncmpInsensitive(s1, s2, 5), 0);
  }

  {
    char s1[] = "this.is.a.test.WiTh.Dots.org";
    char s2[] = ".with.dots.org";
    EXPECT_EQ(strncmpInsensitive(s1 + 14, s2, 6), 0);
  }

  {
    char s1[] = "this.is.a.test.WiTh.Dots.org";
    char s2[] = ".with.dots.org";
    int size1 = strlen(s1);
    int size2 = strlen(s2);

    EXPECT_EQ(strncmpInsensitive(s1 + size1 - size2, s2, size2), 0);
  }
}

TEST(ToolsTests, floatStringToIntTests) {
  EXPECT_EQ(floatStringToInt("10", 2), 1000);
  EXPECT_EQ(floatStringToInt("3,1415", 3), 3141);
  EXPECT_EQ(floatStringToInt("3,1415", 4), 31415);
  EXPECT_EQ(floatStringToInt("-3,1415", 4), -31415);
  EXPECT_EQ(floatStringToInt("-3,1415", 3), -3141);
  EXPECT_EQ(floatStringToInt("-100", 2), -10000);
  EXPECT_EQ(floatStringToInt("-1", 1), -10);
  EXPECT_EQ(floatStringToInt("-1", 0), -1);
  EXPECT_EQ(floatStringToInt("0", 0), 0);
  EXPECT_EQ(floatStringToInt("0", 3), 0);
  EXPECT_EQ(floatStringToInt("1", 3), 1000);
}

TEST(ToolsTests, stringToIntTests) {
  EXPECT_EQ(stringToInt("10", 2), 10);
  EXPECT_EQ(stringToInt("A0", 2), 0);
  EXPECT_EQ(stringToInt("a5", 2), 0);
  EXPECT_EQ(stringToInt("-5", 1), 0);
  EXPECT_EQ(stringToInt("05"), 5);
  EXPECT_EQ(stringToInt("0-2"), 0);
  EXPECT_EQ(stringToInt("-1"), -1);
  EXPECT_EQ(stringToInt(""), 0);
  EXPECT_EQ(stringToInt("-1234.2"), 0);
  EXPECT_EQ(stringToInt("-1234"), -1234);
  EXPECT_EQ(stringToInt("1234"), 1234);
  EXPECT_EQ(stringToInt("-1-"), 0);
  EXPECT_EQ(stringToInt("2147483647"), 2147483647);
  EXPECT_EQ(stringToInt("2147483648"), 0);
  EXPECT_EQ(stringToInt("-2147483648"), INT32_MIN);
  EXPECT_EQ(stringToInt("-2147483649"), 0);
}

TEST(ToolsTests, stringToUIntTests) {
  EXPECT_EQ(stringToUInt("0"), 0U);
  EXPECT_EQ(stringToUInt("10"), 10U);
  EXPECT_EQ(stringToUInt("4294967295"), UINT32_MAX);
  EXPECT_EQ(stringToUInt("4294967296"), 0U);
  EXPECT_EQ(stringToUInt("12a3"), 0U);
}

TEST(ToolsTests, decimalParsersSeparateZeroFromInvalidInput) {
  uint32_t unsignedValue = 7;
  for (const char *str : {"", "-0", "2X3", "4294967296"}) {
    EXPECT_FALSE(parseUInt32(str, &unsignedValue)) << str;
    EXPECT_EQ(unsignedValue, 7U);
  }
  const char channel[] = {'0', '1', '/'};
  ASSERT_TRUE(parseUInt32(channel, &unsignedValue, 2));
  EXPECT_EQ(unsignedValue, 1U);
  ASSERT_TRUE(parseUInt32("4294967295", &unsignedValue));
  EXPECT_EQ(unsignedValue, UINT32_MAX);
  ASSERT_TRUE(parseUInt32("0", &unsignedValue));
  EXPECT_EQ(unsignedValue, 0U);

  int32_t signedValue = 7;
  for (const char *str : {"", "-", "2X3", "2147483648", "-2147483649"}) {
    EXPECT_FALSE(parseInt32(str, &signedValue)) << str;
    EXPECT_EQ(signedValue, 7);
  }
  ASSERT_TRUE(parseInt32("-2147483648", &signedValue));
  EXPECT_EQ(signedValue, INT32_MIN);
}

TEST(ToolsTests, fixedPointValidatesTheWholeInput) {
  int32_t value = 7;
  for (const char *str : {"", ".", "2X3", "1.23X", "1.2.3",
                          "21474836.48", "-21474836.49", "21474837"}) {
    EXPECT_FALSE(parseFixedPoint(str, 2, &value)) << str;
    EXPECT_EQ(value, 7);
  }
  ASSERT_TRUE(parseFixedPoint("0", 2, &value));
  EXPECT_EQ(value, 0);
  ASSERT_TRUE(parseFixedPoint("+1,239", 2, &value));
  EXPECT_EQ(value, 123);
  ASSERT_TRUE(parseFixedPoint("-21474836.48", 2, &value));
  EXPECT_EQ(value, INT32_MIN);
  ASSERT_TRUE(parseFixedPoint("12.34", 0, &value));
  EXPECT_EQ(value, 12);

  // Keep the permissive conversion used by the existing HTML handlers.
  EXPECT_EQ(floatStringToInt("2X3", 2), 2300);
  EXPECT_EQ(floatStringToInt("21474837", 2), 0);
}

TEST(ToolsTests, stringToColorTests) {
  uint8_t red = 0;
  uint8_t green = 0;
  uint8_t blue = 0;

  EXPECT_FALSE(stringToColor("this is not valid", &red, &green, &blue));
  EXPECT_EQ(red, 0);
  EXPECT_EQ(green, 0);
  EXPECT_EQ(blue, 0);
  EXPECT_FALSE(stringToColor("200", &red, &green, &blue));
  EXPECT_EQ(red, 0);
  EXPECT_EQ(green, 0);
  EXPECT_EQ(blue, 0);
  EXPECT_FALSE(stringToColor("10,20", &red, &green, &blue));
  EXPECT_EQ(red, 0);
  EXPECT_EQ(green, 0);
  EXPECT_EQ(blue, 0);
  EXPECT_FALSE(stringToColor("10,20 30", &red, &green, &blue));
  EXPECT_EQ(red, 0);
  EXPECT_EQ(green, 0);
  EXPECT_EQ(blue, 0);

  EXPECT_TRUE(stringToColor("10,20,30", &red, &green, &blue));
  EXPECT_EQ(red, 10);
  EXPECT_EQ(green, 20);
  EXPECT_EQ(blue, 30);

  EXPECT_FALSE(stringToColor("10,20,-30", &red, &green, &blue));
  EXPECT_EQ(red, 10);
  EXPECT_EQ(green, 20);
  EXPECT_EQ(blue, 30);

  EXPECT_FALSE(stringToColor("10,20,300", &red, &green, &blue));
  EXPECT_EQ(red, 10);
  EXPECT_EQ(green, 20);
  EXPECT_EQ(blue, 30);

  EXPECT_FALSE(stringToColor("1000,20,30", &red, &green, &blue));
  EXPECT_EQ(red, 10);
  EXPECT_EQ(green, 20);
  EXPECT_EQ(blue, 30);

  EXPECT_TRUE(stringToColor("0,0,0", &red, &green, &blue));
  EXPECT_EQ(red, 0);
  EXPECT_EQ(green, 0);
  EXPECT_EQ(blue, 0);

  EXPECT_TRUE(stringToColor("255,255,255", &red, &green, &blue));
  EXPECT_EQ(red, 255);
  EXPECT_EQ(green, 255);
  EXPECT_EQ(blue, 255);
}

TEST(ToolsTests, rssiToSignalStrengthTests) {
  EXPECT_EQ(Supla::rssiToSignalStrength(0), 100);
  EXPECT_EQ(Supla::rssiToSignalStrength(10), 100);
  EXPECT_EQ(Supla::rssiToSignalStrength(-100), 0);
  EXPECT_EQ(Supla::rssiToSignalStrength(-100000), 0);
  EXPECT_EQ(Supla::rssiToSignalStrength(-50), 100);
  EXPECT_EQ(Supla::rssiToSignalStrength(-49), 100);
  EXPECT_EQ(Supla::rssiToSignalStrength(-51), 98);
  EXPECT_EQ(Supla::rssiToSignalStrength(-75), 50);
  EXPECT_EQ(Supla::rssiToSignalStrength(-95), 10);
  EXPECT_EQ(Supla::rssiToSignalStrength(-99), 2);

  EXPECT_EQ(Supla::rssiToSignalStrength(-110, -110), 0);
  EXPECT_EQ(Supla::rssiToSignalStrength(-50, -110), 100);
  EXPECT_EQ(Supla::rssiToSignalStrength(-51, -110), 98);
  EXPECT_EQ(Supla::rssiToSignalStrength(-52, -110), 96);
  EXPECT_EQ(Supla::rssiToSignalStrength(-53, -110), 95);
  EXPECT_EQ(Supla::rssiToSignalStrength(-109, -110), 1);

  EXPECT_EQ(Supla::rssiToSignalStrength(-100, -150), 50);
}

TEST(ToolsTests, compareSemVerTests) {
  EXPECT_EQ(Supla::compareSemVer("1.0.0", "1.0.0"), 0);
  EXPECT_EQ(Supla::compareSemVer("1.0.0", "1.0.1"), -1);
  EXPECT_EQ(Supla::compareSemVer("1.0.0", "1.1.0"), -1);
  EXPECT_EQ(Supla::compareSemVer("1.0.0", "1.1.1"), -1);
  EXPECT_EQ(Supla::compareSemVer("1.0.0", "2.0.0"), -1);
  EXPECT_EQ(Supla::compareSemVer("1.0.0", "2.1.0"), -1);

  EXPECT_EQ(Supla::compareSemVer("3", "2.1.0"), 1);
  EXPECT_EQ(Supla::compareSemVer("3", "2.9999"), 1);

  EXPECT_EQ(Supla::compareSemVer("3.0.1", "3.0"), 1);
  EXPECT_EQ(Supla::compareSemVer("3.0", "3.0.1"), -1);
  EXPECT_EQ(Supla::compareSemVer("3ax0", "3ff.0.1"), -1);

  EXPECT_EQ(Supla::compareSemVer("3.02", "3.1"), 1);
  EXPECT_EQ(Supla::compareSemVer("3.01", "3.2"), -1);
  EXPECT_EQ(Supla::compareSemVer("3.0001", "3.1"), 0);

  EXPECT_EQ(Supla::compareSemVer("42", "00042"), 0);
  EXPECT_EQ(Supla::compareSemVer("42", "00042.00.0001"), -1);

  EXPECT_EQ(Supla::compareSemVer("foo", "bar"), 0);
  EXPECT_EQ(Supla::compareSemVer("foo5", "bar"), 1);

  EXPECT_EQ(Supla::compareSemVer("", "bar"), 0);
  EXPECT_EQ(Supla::compareSemVer("", ""), 0);
  EXPECT_EQ(Supla::compareSemVer("foo5", ""), 1);
  EXPECT_EQ(Supla::compareSemVer("2.12", ""), 1);
  EXPECT_EQ(Supla::compareSemVer("2.12", "\0"), 1);
  EXPECT_EQ(Supla::compareSemVer("", "2.12"), -1);
  EXPECT_EQ(Supla::compareSemVer("\0", "2.12"), -1);
  EXPECT_EQ(Supla::compareSemVer(nullptr, "2.12"), 0);
  EXPECT_EQ(Supla::compareSemVer("2.12", nullptr), 0);
  EXPECT_EQ(Supla::compareSemVer(nullptr, nullptr), 0);
  EXPECT_EQ(Supla::compareSemVer("2.1", "2.0"), 1);
}
