// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_TOOLS_H_
#define SRC_SUPLA_TOOLS_H_

#include <stddef.h>
#include <stdint.h>
#include "definitions.h"

// Host tests compare the binary32 conversion with native binary64.
#if __SIZEOF_DOUBLE__ == 4 || defined(SUPLA_TEST)
void float2DoublePacked(float number, uint8_t *bar, int byteOrder = LSBFIRST);
float doublePacked2float(const uint8_t *bar);
#endif

int64_t adjustRange(int64_t input,
    int64_t inMin,
    int64_t inMax,
    int64_t outMin,
    int64_t outMax);

bool isArrayEmpty(void* array, size_t arraySize);

// Converts inputLength bytes from input to HEX and adds bytes separator
// if required.
// output buffor has to be at least (2 * inputLength + 1) bytes long without
// separator, or: (3 * inputLength) bytes long with separator.
// Trailing '\0' is added.
// Returns amount of non-null chars written.
int generateHexString(const void *input,
    char *output,
    int inputLength,
    char separator = 0);

// Converts hex byte string value to integer.
// Returns false when input contains invalid hex characters.
bool hexByteToInt(const char *str, uint8_t *result);

// Converts hex string to array of bytes.
// Returns false when input contains invalid hex characters.
bool hexStringToArray(const char *input, char *output, int outputLength);

// Strict decimal parsers. On failure, leave the output unchanged.
// Length -1 means a null-terminated string.
bool parseUInt32(const char *str, uint32_t *value, int len = -1);
bool parseInt32(const char *str, int32_t *value, int len = -1);
// Accepts '.' or ',' and truncates excess fractional digits.
bool parseFixedPoint(const char *str, int precision, int32_t *value);

// Legacy decimal conversions return zero on error.
uint32_t stringToUInt(const char *str, int len = -1);
int32_t stringToInt(const char *str, int len = -1);

// Legacy, permissive conversion to fixed point.
int32_t floatStringToInt(const char *str, int precision);

// Converts "230,12,43" string to RGB values. Returns false on error
bool stringToColor(const char *payload,
                   uint8_t *red,
                   uint8_t *green,
                   uint8_t *blue);

// Decode url string from buffer into buffer (inplace)
// Replace '+' with ' '.
// Replace %xy with proper byte.
// If not complete % parameter is found at the end, then it is omitted.
// Returns false when invalid hex escape is found.
bool urlDecodeInplace(char *buffer, int size);

// Encode url string from input to output
// Returns number of non-null bytes added to output
int urlEncode(const char *input, char *output, int outputMaxSize);

int stringAppend(char *output, const char *input, int maxSize);

int strncmpInsensitive(const char *s1, const char *s2, int size);

// This method should be implemented in platform specific cpp file
void deviceSoftwareReset();
bool isDeviceSoftwareResetSupported();
bool isLastResetSoft();

const char *getManufacturer(int16_t id);

namespace Supla {
int getPlatformId();
int getBitNumber(uint64_t value);
int rssiToSignalStrength(int rssi, int rssiZero = -100);
bool isLastResetPower();

const char *getRelayChannelName(int channelFunction);
const char *getBinarySensorChannelName(int channelFunction);

/**
 * Checks if current platform is little endian byte order
 *
 * @return true if current platform is little endian
 */
bool isLittleEndian();

/**
 * Compares two semantic versions
 *
 * @param sw1 Software version 1 to compare
 * @param sw2 Software version 2 to compare
 *
 * @return 1 if sw1 > sw2, 0 if sw1 == sw2, -1 if sw1 < sw2
 */
int compareSemVer(const char *sw1, const char *sw2);

/**
 * Fills buffer with random bytes
 *
 * @param buffer
 * @param size
 */
#ifndef ARDUINO_ARCH_AVR
void fillRandom(uint8_t *buffer, int size);
#endif

}  // namespace Supla


#endif  // SRC_SUPLA_TOOLS_H_
