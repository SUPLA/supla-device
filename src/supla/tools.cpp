// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "tools.h"
#include <string.h>
#include <supla-common/proto.h>
#include <ctype.h>
#include <limits.h>

#if defined(ARDUINO_ARCH_AVR)
#include <stdlib.h>
#else
#include <cstdlib>
#endif

#if defined(ESP8266)
#include <Esp.h>
#elif defined(ESP32) || defined(SUPLA_DEVICE_ESP32)
#include <esp_random.h>
#endif

#include <supla/log_wrapper.h>

#if __SIZEOF_DOUBLE__ == 4 || defined(SUPLA_TEST)
namespace {
// On AVR both float and double are binary32. SUPLA carries binary64 in
// little-endian order. Use at most 32-bit operations and no ABI bitfields.
constexpr uint16_t kBiasDifference = 1023 - 127;
constexpr uint32_t kSignBit = 0x80000000UL;
constexpr uint32_t kHiddenBit = 0x800000UL;
static_assert(sizeof(float) == 4, "Expected an IEEE 754 binary32 float");
}  // namespace

void float2DoublePacked(float number, uint8_t *bar, int byteOrder) {
  uint32_t bits;
  memcpy(&bits, &number, sizeof(bits));
  uint16_t exponent = (bits >> 23) & 0xff;
  uint32_t fraction = bits & (kHiddenBit - 1);
  if (exponent == 0xff) {
    exponent = 0x7ff;  // Infinity or NaN.
  } else if (exponent) {
    exponent += kBiasDifference;
  } else if (fraction) {
    // Every nonzero binary32 subnormal is normal in binary64.
    exponent = kBiasDifference + 1;
    while (!(fraction & kHiddenBit)) {
      fraction <<= 1;
      --exponent;
    }
    fraction &= kHiddenBit - 1;
  }
  const uint32_t high = (bits & kSignBit) |
                        (static_cast<uint32_t>(exponent) << 20) |
                        (fraction >> 3);
  bar[0] = bar[1] = bar[2] = 0;
  bar[3] = static_cast<uint8_t>(fraction << 5);
  memcpy(bar + 4, &high, sizeof(high));
#ifdef IEEE754_ENABLE_MSB
  if (byteOrder != LSBFIRST) {
    for (uint8_t i = 0; i < 4; ++i) {
      const auto tmp = bar[i];
      bar[i] = bar[7 - i];
      bar[7 - i] = tmp;
    }
  }
#else
  (void)byteOrder;
#endif
}

float doublePacked2float(const uint8_t *bar) {
  uint32_t high;
  memcpy(&high, bar + 4, sizeof(high));
  const uint16_t exponent = (high >> 20) & 0x7ff;
  uint32_t bits = high & kSignBit;
  uint32_t fraction = ((high & 0xfffffUL) << 3) | (bar[3] >> 5);
  bool guard = bar[3] & 0x10;
  bool sticky = (bar[3] & 0x0f) || bar[2] || bar[1] || bar[0];
  if (exponent >= kBiasDifference + 0xff) {
    bits |= 0x7f800000UL;
    if (exponent == 0x7ff && (fraction || guard || sticky)) {
      bits |= 0x400000UL;  // Preserve NaN even if only discarded bits were set.
    }
  } else if (exponent >= kBiasDifference - 23) {
    if (exponent > kBiasDifference) {
      fraction |= static_cast<uint32_t>(exponent - kBiasDifference) << 23;
    } else {
      fraction |= kHiddenBit;
      uint8_t shift = kBiasDifference + 1 - exponent;
      while (shift--) {
        sticky |= guard;
        guard = fraction & 1;
        fraction >>= 1;
      }
    }
    // Round to nearest, ties to even. Carry into the exponent is intentional.
    if (guard && (sticky || (fraction & 1))) ++fraction;
    bits |= fraction;
  }
  float result;
  memcpy(&result, &bits, sizeof(result));
  return result;
}
#endif  // __SIZEOF_DOUBLE__ == 4 || defined(SUPLA_TEST)

int64_t adjustRange(int64_t input,
    int64_t inMin,
    int64_t inMax,
    int64_t outMin,
    int64_t outMax) {
  int64_t result = (input - inMin) * (outMax - outMin) / (inMax - inMin);
  return result + outMin;
}

bool isArrayEmpty(void* array, size_t arraySize) {
  auto buf = reinterpret_cast<char *>(array);
  for (size_t i = 0; i <  arraySize; i++) {
    if (buf[i] != 0) {
      return false;
    }
  }
  return true;
}

int generateHexString(const void *input,
    char *output,
    int inputLength,
    char separator) {
  const char hexMap[] = "0123456789ABCDEF";
  int destIdx = 0;

  for (int i = 0; i < inputLength; i++) {
    if (i && separator) {
      output[destIdx++] = separator;
    }
    int high = static_cast<const uint8_t *>(input)[i] / 16;
    if (high > 15) {
      high = 15;
    }
    output[destIdx++] = hexMap[high];
    output[destIdx++] = hexMap[static_cast<const uint8_t *>(input)[i] % 16];
  }
  output[destIdx] = 0;
  return destIdx;
}

static bool hexCharToNibble(char hexChar, uint8_t *result) {
  if (hexChar >= 'A' && hexChar <= 'F') {
    *result = static_cast<uint8_t>(hexChar - 'A' + 10);
    return true;
  }
  if (hexChar >= 'a' && hexChar <= 'f') {
    *result = static_cast<uint8_t>(hexChar - 'a' + 10);
    return true;
  }
  if (hexChar >= '0' && hexChar <= '9') {
    *result = static_cast<uint8_t>(hexChar - '0');
    return true;
  }
  return false;
}

bool hexByteToInt(const char *str, uint8_t *result) {
  if (str == nullptr || result == nullptr) {
    return false;
  }

  uint8_t high = 0;
  uint8_t low = 0;
  if (!hexCharToNibble(str[0], &high) || !hexCharToNibble(str[1], &low)) {
    return false;
  }

  *result = static_cast<uint8_t>((high << 4) | low);
  return true;
}

bool hexStringToArray(const char *input, char *output, int outputLength) {
  for (int i = 0; i < outputLength; i++) {
    uint8_t value = 0;
    if (!hexByteToInt(input + 2 * i, &value)) {
      output[i] = 0;
      return false;
    }
    output[i] = static_cast<char>(value);
  }
  return true;
}

namespace {

constexpr uint32_t kNegativeInt32Limit = static_cast<uint32_t>(INT32_MAX) + 1;

bool appendDecimalDigit(uint32_t *value, uint8_t digit, uint32_t limit) {
  if (*value > (limit - digit) / 10) {
    return false;
  }
  *value = *value * 10 + digit;
  return true;
}

bool parseDecimalDigits(const char *str,
                        size_t length,
                        uint32_t limit,
                        uint32_t *value) {
  if (length == 0) {
    return false;
  }
  uint32_t result = 0;
  for (size_t i = 0; i < length; ++i) {
    if (str[i] < '0' || str[i] > '9' ||
        !appendDecimalDigit(&result, str[i] - '0', limit)) {
      return false;
    }
  }
  *value = result;
  return true;
}

int32_t signedDecimalValue(uint32_t value, bool negative) {
  if (negative && value == kNegativeInt32Limit) {
    return INT32_MIN;
  }
  return negative ? -static_cast<int32_t>(value) : static_cast<int32_t>(value);
}

bool padFraction(uint32_t *value, int digits, int precision, uint32_t limit) {
  for (; *value != 0 && digits < precision; ++digits) {
    if (!appendDecimalDigit(value, 0, limit)) {
      return false;
    }
  }
  return true;
}

}  // namespace

bool parseUInt32(const char *str, uint32_t *value, int len) {
  if (str == nullptr || value == nullptr || len < -1) {
    return false;
  }
  const size_t length = len == -1 ? strlen(str) : static_cast<size_t>(len);
  return parseDecimalDigits(str, length, UINT32_MAX, value);
}

bool parseInt32(const char *str, int32_t *value, int len) {
  if (str == nullptr || value == nullptr || len < -1) {
    return false;
  }
  size_t length = len == -1 ? strlen(str) : static_cast<size_t>(len);
  const bool negative = length > 0 && str[0] == '-';
  if (negative) {
    ++str;
    --length;
  }
  uint32_t magnitude = 0;
  const uint32_t limit = negative ? kNegativeInt32Limit : INT32_MAX;
  if (!parseDecimalDigits(str, length, limit, &magnitude)) {
    return false;
  }
  *value = signedDecimalValue(magnitude, negative);
  return true;
}

uint32_t stringToUInt(const char *str, int len) {
  uint32_t value = 0;
  if (!parseUInt32(str, &value, len)) {
    SUPLA_LOG_ERROR("stringToUInt: invalid value");
  }
  return value;
}

int32_t stringToInt(const char *str, int len) {
  int32_t value = 0;
  if (!parseInt32(str, &value, len)) {
    SUPLA_LOG_ERROR("stringToInt: invalid value");
  }
  return value;
}

bool urlDecodeInplace(char *buffer, int size) {
  auto insertPtr = buffer;
  auto parserPtr = buffer;
  auto endPtr = &buffer[size];
  while (parserPtr < endPtr && *parserPtr != '\0') {
    if (*parserPtr == '+') {
      *insertPtr = ' ';
    } else if (*parserPtr == '%') {
      parserPtr++;  // skip '%'
      if (parserPtr + 1 < endPtr) {
        uint8_t decoded = 0;
        if (!hexByteToInt(parserPtr, &decoded)) {
          return false;
        }
        *insertPtr = static_cast<char>(decoded);
        parserPtr++;  // there are 2 bytes, so we shift one here
                      // decode %HEX
      } else {
        *insertPtr = '\0';
        parserPtr = endPtr;
        // invalid character at the end of buffer - may be result of
        // limitted buffer size -> truncate it
      }
    } else {
      *insertPtr = *parserPtr;
    }
    insertPtr++;
    parserPtr++;
  }
  *insertPtr = '\0';
  return true;
}

int urlEncode(const char *input, char *output, int outputMaxSize) {
  auto parserPtr = input;
  auto outputPtr = output;
  auto lastOutputPtr = output + outputMaxSize - 1;
  while (*parserPtr && outputPtr < lastOutputPtr) {
    if ((*parserPtr >= '0' && *parserPtr <= '9')
        || (*parserPtr >= 'A' && *parserPtr <= 'Z')
        || (*parserPtr >= 'a' && *parserPtr <= 'z')
        || *parserPtr == '-'
        || *parserPtr == '_'
        || *parserPtr == '.'
        || *parserPtr == '~') {
      *outputPtr++ = *parserPtr;
    } else {
      if (outputPtr + 3 <= lastOutputPtr) {
        *outputPtr++ = '%';
        outputPtr += generateHexString(parserPtr, outputPtr, 1, 0);
      } else {
        break;
      }
    }
    parserPtr++;
  }
  *outputPtr = '\0';

  return outputPtr - output;
}

int stringAppend(char *output, const char *input, int maxSize) {
  int inputSize = strlen(input);
  if (inputSize < maxSize) {
    memcpy(output, input, inputSize);
    return inputSize;
  }
  return 0;
}

int strncmpInsensitive(const char *s1, const char *s2, int size) {
  if (s1 == s2) {
    return 0;
  }
  if (s1 == nullptr) {
    return -1;
  }
  if (s2 == nullptr) {
    return 1;
  }

  for (int i = 0; i < size; i++) {
    char c1 = s1[i];
    char c2 = s2[i];

    if (c1 >= 97 && c1 <= 122) {
      c1 -= 32;
    }

    if (c2 >= 97 && c2 <= 122) {
      c2 -= 32;
    }

    if (c1 < c2) {
      return -1;
    }

    if (c1 > c2) {
      return 1;
    }
  }

  return 0;
}

bool parseFixedPoint(const char *str, int precision, int32_t *value) {
  if (str == nullptr || value == nullptr || precision < 0) {
    return false;
  }
  const bool negative = *str == '-';
  if (*str == '-' || *str == '+') {
    ++str;
  }

  const uint32_t limit = negative ? kNegativeInt32Limit : INT32_MAX;
  uint32_t magnitude = 0;
  bool hasDigit = false;
  bool hasSeparator = false;
  int decimalPlaces = 0;
  for (; *str != '\0'; ++str) {
    if ((*str == '.' || *str == ',') && !hasSeparator) {
      hasSeparator = true;
      continue;
    }
    if (*str < '0' || *str > '9') {
      return false;
    }
    hasDigit = true;
    if (hasSeparator) {
      if (decimalPlaces == precision) {
        continue;
      }
      ++decimalPlaces;
    }
    if (!appendDecimalDigit(&magnitude, *str - '0', limit)) {
      return false;
    }
  }
  if (!hasDigit || !padFraction(&magnitude, decimalPlaces, precision, limit)) {
    return false;
  }
  *value = signedDecimalValue(magnitude, negative);
  return true;
}

int32_t floatStringToInt(const char *str, int precision) {
  uint32_t magnitude = 0;
  bool negative = false;
  uint32_t limit = INT32_MAX;
  int decimalPlaces = -1;
  for (int i = 0; str[i] != 0; i++) {
    if (str[i] == '-') {
      if (i != 0) {
        return 0;
      }
      negative = true;
      limit = kNegativeInt32Limit;
      continue;
    }
    if (str[i] >= '0' && str[i] <= '9') {
      if (!appendDecimalDigit(&magnitude, str[i] - '0', limit)) {
        return 0;
      }
      if (decimalPlaces >= 0) {
        decimalPlaces++;
      }
    } else if (str[i] == '.' || str[i] == ',') {
      decimalPlaces++;
    }
    if (decimalPlaces >= precision) {
      break;
    }
  }

  if (decimalPlaces < 0) {
    decimalPlaces = 0;
  }
  if (!padFraction(&magnitude, decimalPlaces, precision, limit)) {
    return 0;
  }
  return signedDecimalValue(magnitude, negative);
}

const char *getManufacturer(int16_t id) {
  switch (id) {
    case SUPLA_MFR_ACSOFTWARE: {
      return "AC SOFTWARE";
    }
    case SUPLA_MFR_TRANSCOM: {
      return "TransCom";
    }
    case SUPLA_MFR_LOGI: {
      return "Logi";
    }
    case SUPLA_MFR_ZAMEL: {
      return "Zamel";
    }
    case SUPLA_MFR_NICE: {
      return "Nice";
    }
    case SUPLA_MFR_ITEAD: {
      return "Itead";
    }
    case SUPLA_MFR_DOYLETRATT: {
      return "Doyle & Tratt";
    }
    case SUPLA_MFR_HEATPOL: {
      return "Heatpol";
    }
    case SUPLA_MFR_FAKRO: {
      return "Fakro";
    }
    case SUPLA_MFR_PEVEKO: {
      return "Peveko";
    }
    case SUPLA_MFR_WEKTA: {
      return "Wekta";
    }
    case SUPLA_MFR_STA_SYSTEM: {
      return "STA-System";
    }
    case SUPLA_MFR_DGF: {
      return "DGF";
    }
    case SUPLA_MFR_COMELIT: {
      return "Comelit";
    }
    case SUPLA_MFR_ERGO_ENERGIA: {
      return "ERGO energia";
    }
    case SUPLA_MFR_SOMEF: {
      return "Somef";
    }
    case SUPLA_MFR_AURATON: {
      return "Auraton";
    }
    case SUPLA_MFR_HPD: {
      return "HPD";
    }
  }

  return "Unknown";
}

bool stringToColor(const char *payload,
                   uint8_t *red,
                   uint8_t *green,
                   uint8_t *blue) {
#ifndef ARDUINO_ARCH_AVR
  uint8_t components[3];
  for (int i = 0; i < 3; ++i) {
    char *end = nullptr;
    const auto value = std::strtol(payload, &end, 10);
    if (end == payload || value < 0 || value > 255 ||
        *end != (i == 2 ? '\0' : ',')) {
      return false;
    }
    components[i] = static_cast<uint8_t>(value);
    payload = end;
    if (i < 2) {
      ++payload;
    }
  }

  *red = components[0];
  *green = components[1];
  *blue = components[2];

  return true;
#else
  (void)(payload);
  (void)(red);
  (void)(green);
  (void)(blue);
  return false;
#endif
}

int Supla::getBitNumber(uint64_t value) {
  if (value == 0 || (value & (value - 1)) != 0) {
    // more than 1 bit set
    return -1;
  }
  int position = 0;
  while ((value & 1) != 1) {
    value >>= 1;
    position++;
  }

  return position;
}

int Supla::rssiToSignalStrength(int rssi, int rssiZero) {
  const int rssi100Percent = -50;
  if (rssi > rssi100Percent) {
    return 100;
  } else if (rssi <= rssiZero) {
    return 0;
  }

  // map rssi to 0..100% (rssiZero..-50)
  return (rssiZero - rssi) * 100 / (rssiZero - rssi100Percent);
}

const char *Supla::getRelayChannelName(int channelFunction) {
  switch (channelFunction) {
    case SUPLA_CHANNELFNC_POWERSWITCH: {
      return "Power switch";
    }
    case SUPLA_CHANNELFNC_LIGHTSWITCH: {
      return "Light switch";
    }
    case SUPLA_CHANNELFNC_STAIRCASETIMER: {
      return "Staircase timer";
    }
    case SUPLA_CHANNELFNC_CONTROLLINGTHEGATE: {
      return "Gate";
    }
    case SUPLA_CHANNELFNC_CONTROLLINGTHEDOORLOCK: {
      return "Door lock";
    }
    case SUPLA_CHANNELFNC_CONTROLLINGTHEGARAGEDOOR: {
      return "Garage door";
    }
    case SUPLA_CHANNELFNC_CONTROLLINGTHEGATEWAYLOCK: {
      return "Gateway lock";
    }
    case SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER: {
      return "Roller shutter";
    }
    case SUPLA_CHANNELFNC_CONTROLLINGTHEROOFWINDOW: {
      return "Roof window";
    }
    case SUPLA_CHANNELFNC_TERRACE_AWNING: {
      return "Terrace awning";
    }
    case SUPLA_CHANNELFNC_ROLLER_GARAGE_DOOR: {
      return "Roller garage door";
    }
    case SUPLA_CHANNELFNC_CURTAIN: {
      return "Curtain";
    }
    case SUPLA_CHANNELFNC_PROJECTOR_SCREEN: {
      return "Projector screen";
    }
    case SUPLA_CHANNELFNC_VERTICAL_BLIND: {
      return "Vertical blind";
    }
    case SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND: {
      return "Facade blind";
    }
    case SUPLA_CHANNELFNC_HEATORCOLDSOURCESWITCH: {
      return "Heater/cooling switch";
    }
    case SUPLA_CHANNELFNC_PUMPSWITCH: {
      return "Pump switch";
    }

    default: {
      return "Relay";
    }
  }
}

const char *Supla::getBinarySensorChannelName(int channelFunction) {
  switch (channelFunction) {
    case SUPLA_CHANNELFNC_OPENINGSENSOR_GATEWAY: {
      return "Gateway sensor";
    }
    case SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR: {
      return "Door sensor";
    }
    case SUPLA_CHANNELFNC_OPENINGSENSOR_GATE: {
      return "Gate sensor";
    }
    case SUPLA_CHANNELFNC_OPENINGSENSOR_GARAGEDOOR: {
      return "Garage door sensor";
    }
    case SUPLA_CHANNELFNC_NOLIQUIDSENSOR: {
      return "Liquid sensor";
      break;
    }
    case SUPLA_CHANNELFNC_FLOOD_SENSOR: {
      return "Flood sensor";
      break;
    }
    case SUPLA_CHANNELFNC_CONTAINER_LEVEL_SENSOR: {
      return "Container level sensor";
      break;
    }
    case SUPLA_CHANNELFNC_OPENINGSENSOR_ROLLERSHUTTER: {
      return "Roller shutter sensor";
    }
    case SUPLA_CHANNELFNC_OPENINGSENSOR_ROOFWINDOW: {
      return "Roof window sensor";
    }
    case SUPLA_CHANNELFNC_OPENINGSENSOR_WINDOW: {
      return "Window sensor";
      break;
    }
    case SUPLA_CHANNELFNC_HOTELCARDSENSOR: {
      return "Hotel card sensor";
    }
    case SUPLA_CHANNELFNC_ALARMARMAMENTSENSOR: {
      return "Alarm armament sensor";
    }
    case SUPLA_CHANNELFNC_MAILSENSOR: {
      return "Mail sensor";
    }
    case SUPLA_CHANNELFNC_MOTION_SENSOR: {
      return "Motion sensor";
    }
    case SUPLA_CHANNELFNC_BINARY_SENSOR:
    default: {
      return "Binary sensor";
    }
  }
}

bool Supla::isLittleEndian() {
    uint32_t num = 0x01020304;
    return *(reinterpret_cast<uint8_t*>(&num)) == 0x04;
}

int Supla::compareSemVer(const char *sw1, const char *sw2) {
  const char* p1 = sw1;
  const char* p2 = sw2;

  if (p1 == nullptr || p2 == nullptr) {
    return 0;
  }

  while (*p1 != '\0' || *p2 != '\0') {
    int v1 = 0;
    while (*p1 && isdigit(*p1)) {
      v1 = v1 * 10 + (*p1 - '0');
      p1++;
    }
    while (*p1 != '\0' && !isdigit(*p1)) {
      p1++;
    }

    int v2 = 0;
    while (*p2 && isdigit(*p2)) {
      v2 = v2 * 10 + (*p2 - '0');
      p2++;
    }
    while (*p2 != '\0' && !isdigit(*p2)) {
      p2++;
    }

    if (v1 > v2) return 1;
    if (v1 < v2) return -1;
  }

  return 0;
}
