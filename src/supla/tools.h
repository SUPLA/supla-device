// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_TOOLS_H_
#define SRC_SUPLA_TOOLS_H_

#include <stddef.h>
#include <stdint.h>
#include "definitions.h"

/**
 * The function converts a float to an 8-byte packed double representation
 * and writes it to bar.
 *
 * @param bar (buffer must be at least 8 bytes long)
 * @param byteOrder set LSBFIRST (default) or MSBFIRST
 */
void float2DoublePacked(float number, uint8_t *bar, int byteOrder = LSBFIRST);

/**
 * Converts double from packed two float to float.
 *
 * @return float
 */
float doublePacked2float(uint8_t *bar);

/**
 * Adjust range from variable.
 * The calculation uses integer arithmetic 
 * and requires inMax != inMin to avoid division by zero.
 *
 * @return outMin + (input - inMin) * (outMax - outMin) / (inMax - inMin)
 */
int64_t adjustRange(int64_t input,
    int64_t inMin,
    int64_t inMax,
    int64_t outMin,
    int64_t outMax);

/**
 * Check all bytes in the specified memory region are zero.
 *
 * @return true if array is empty
 */
bool isArrayEmpty(void* array, size_t arraySize);

/**
 * Converts inputLength bytes from input to HEX and adds bytes separator
 * if required.
 * output buffor has to be at least (2 * inputLength + 1) bytes long without
 * separator, or: (3 * inputLength) bytes long with separator.
 * Trailing '\0' is added.
 *
 * @return amount of non-null chars written
 */
int generateHexString(const void *input,
    char *output,
    int inputLength,
    char separator = 0);

/**
 * Converts hex byte string value to integer.
 *
 * @return false when input contains invalid hex characters
 */
bool hexByteToInt(const char *str, uint8_t *result);

/**
 * Converts hex string to array of bytes.
 *
 * @return false when input contains invalid hex characters.
 */
bool hexStringToArray(const char *input, char *output, int outputLength);

/**
 * Strict decimal parsers. On failure, leave the output unchanged.
 * Length -1 means a null-terminated string.
 *
 * @return false when input contains invalid characters.
 */
bool parseUInt32(const char *str, uint32_t *value, int len = -1);

/**
 * Strict decimal parsers. On failure, leave the output unchanged.
 * Length -1 means a null-terminated string.
 *
 * @return false when input contains invalid characters.
 */
bool parseInt32(const char *str, int32_t *value, int len = -1);

/**
 * Accepts '.' or ',' and truncates excess fractional digits.
 *
 * @return false when input contains invalid characters.
 */
bool parseFixedPoint(const char *str, int precision, int32_t *value);

/**
 * Converts decimal string value to unsigned integer.
 * This function return 0 on invalid input or overflow.
 *
 * @return unsigned integer
 */
uint32_t stringToUInt(const char *str, int len = -1);

/**
 * Converts decimal string value to signed integer.
 * This function return 0 on invalid input or overflow.
 *
 * @return signed integer
 */
int32_t stringToInt(const char *str, int len = -1);

/**
 * Converts float with the precision to signed integer.
 * If precision == 2 then "3.1415" -> 314.
 * Decimal digits are truncated rather than rounded.
 *
 * @return signed integer
 */
int32_t floatStringToInt(const char *str, int precision);

/**
 * Converts "230,12,43" string to RGB values.
 *
 * @return false on error
 */
bool stringToColor(const char *payload,
                   uint8_t *red,
                   uint8_t *green,
                   uint8_t *blue);

/**
 * Decode url string from buffer into buffer (inplace)
 * Replace '+' with ' '.
 * Replace %xy with proper byte.
 * If not complete % parameter is found at the end, then it is omitted.
 *
 * @return false when invalid hex escape is found
 */
bool urlDecodeInplace(char *buffer, int size);

/**
 * Encode url string from input to output.
 *
 * @return number of non-null bytes added to output
 */
int urlEncode(const char *input, char *output, int outputMaxSize);

/**
 * Copies input to output without a null terminator.
 * Returns the number of bytes copied, or 0 if there is insufficient space.
 *
 * @return size of string
 */
int stringAppend(char *output, const char *input, int maxSize);

/**
 * Compare two character strings.
 *
 * @return 0 if strings is the same
 */
int strncmpInsensitive(const char *s1, const char *s2, int size);

/**
 * Do software reset device.
 */
void deviceSoftwareReset();

/**
 * Checks support software reset from device.
 *
 * @return true if device support software reset
 */
bool isDeviceSoftwareResetSupported();

/**
 * Checks last software reset.
 *
 * @return true if device be software reset
 */
bool isLastResetSoft();

/**
 * Checks name of manufacturer.
 *
 * @return name(string) of manufacturer
 */
const char *getManufacturer(int16_t id);

namespace Supla {

/**
 * Returns the platform identifier.
 * Returns 0 for unknown or unsupported platforms.
 *
 * @return platform identifier
 */
int getPlatformId();

/**
 * Returns the zero-based position of the single set bit,
 * or -1 if the input does not contain exactly one set bit.
 *
 * @return position
 */
int getBitNumber(uint64_t value);

/**
 * Convert RSSI to signal strength.
 *
 * @return signal strength
 */
int rssiToSignalStrength(int rssi, int rssiZero = -100);

/**
 * Check last reset power.
 *
 * @return true if be last reset power
 */
bool isLastResetPower();

/**
 * Checks name of relay.
 *
 * @return name(string) of relay
 */
const char *getRelayChannelName(int channelFunction);

/**
 * Checks name of binary sensor.
 *
 * @return name(string) of binary sensor
 */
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
