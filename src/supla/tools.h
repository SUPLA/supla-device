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
 * @param bar (array)
 *
 * @return float
 */
float doublePacked2float(uint8_t *bar);

/**
 * Adjust range from variable.
 * The calculation uses integer arithmetic 
 * and requires inMax != inMin to avoid division by zero.
 *
 * @param input
 * @param inMin
 * @param inMax
 * @param outMin
 * @param outMax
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
 * @param array
 * @param arraySize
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
 * @param input (const array)
 * @param output (array)
 * @param inputLength
 * @param separator (char)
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
 * @param str (const array)
 * @param result (array)
 *
 * @return false when input contains invalid hex characters
 */
bool hexByteToInt(const char *str, uint8_t *result);

/**
 * Converts hex string to array of bytes.
 *
 * @param input (const array)
 * @param output (array)
 * @param outputLength
 *
 * @return false when input contains invalid hex characters.
 */
bool hexStringToArray(const char *input, char *output, int outputLength);

/**
 * Strict decimal parsers. On failure, leave the output unchanged.
 * Length -1 means a null-terminated string.
 *
 * @param str (const array)
 * @param value (array)
 * @param len
 *
 * @return false when input contains invalid characters.
 */
bool parseUInt32(const char *str, uint32_t *value, int len = -1);

/**
 * Strict decimal parsers. On failure, leave the output unchanged.
 * Length -1 means a null-terminated string.
 *
 * @param str (const array)
 * @param value (array)
 * @param len
 *
 * @return false when input contains invalid characters.
 */
bool parseInt32(const char *str, int32_t *value, int len = -1);

/**
 * Accepts '.' or ',' and truncates excess fractional digits.
 *
 * @param str (const array)
 * @param precision (array)
 * @param value
 *
 * @return false when input contains invalid characters.
 */
bool parseFixedPoint(const char *str, int precision, int32_t *value);

/**
 * Converts decimal string value to unsigned integer.
 * This function return 0 on invalid input or overflow.
 *
 * @param str (const array)
 * @param len
 *
 * @return unsigned integer
 */
uint32_t stringToUInt(const char *str, int len = -1);

/**
 * Converts decimal string value to signed integer.
 * This function return 0 on invalid input or overflow.
 *
 * @param str (const array)
 * @param len
 *
 * @return signed integer
 */
int32_t stringToInt(const char *str, int len = -1);

/**
 * Converts float with the precision to signed integer.
 * If precision == 2 then "3.1415" -> 314.
 * Decimal digits are truncated rather than rounded.
 *
 * @param str (const array)
 * @param precision
 *
 * @return signed integer
 */
int32_t floatStringToInt(const char *str, int precision);

/**
 * Converts "230,12,43" string to RGB values.
 *
 * @param payload (const array)
 * @param red
 * @param green
 * @param blue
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
 * @param buffer (array)
 * @param size
 *
 * @return false when invalid hex escape is found
 */
bool urlDecodeInplace(char *buffer, int size);

/**
 * Encode url string from input to output.
 *
 * @param input (const array)
 * @param output (array)
 * @param outputMaxSize
 *
 * @return number of non-null bytes added to output
 */
int urlEncode(const char *input, char *output, int outputMaxSize);

/**
 * Copies input to output without a null terminator.
 * This works only on format ASCII and that it do case insensitive comparision.
 * Returns the number of bytes copied, or 0 if there is insufficient space.
 * 
 * @param output (array)
 * @param input (const array)
 * @param maxSize
 *
 * @return size of string or error (-1..1)
 */
int stringAppend(char *output, const char *input, int maxSize);

/**
 * Compare two character strings.
 * 
 * @param s1 (const array)
 * @param s2 (const array)
 * @param size
 *
 * @return 0 if strings is the same
 */
int strncmpInsensitive(const char *s1, const char *s2, int size);

/**
 * Do software reset device.
 * This method should be implemented in platform specific cpp file.
 */
void deviceSoftwareReset();

/**
 * Checks if a software reset be support from device.
 * Value returned by this method depends on a platform specific implementation.
 *
 * @return true or false
 */
bool isDeviceSoftwareResetSupported();

/**
 * Check if a restart has taken place recently.
 * Value returned by this method depends on a platform specific implementation.
 *
 * @return true or false
 */
bool isLastResetSoft();

/**
 * Get name of a manufacturer.
 *
 * @param id
 *
 * @return string(const char *) name of a manufacturer
 */
const char *getManufacturer(int16_t id);

namespace Supla {

/**
 * Returns the platform identifier. Returns 0 for unknown or unsupported platforms.
 * Value returned by this method depends on a platform specific implementation.
 *
 * @return platform identifier
 */
int getPlatformId();

/**
 * Returns the zero-based position of the single set bit,
 * or -1 if the input does not contain exactly one set bit.
 *
 * @param value
 *
 * @return position
 */
int getBitNumber(uint64_t value);

/**
 * Convert RSSI to signal strength: map rssi to 0..100% (rssiZero..-50).
 *
 * @param rssi
 * @param rssiZero
 *
 * @return signal strength 0..100
 */
int rssiToSignalStrength(int rssi, int rssiZero = -100);

/**
 * Check if there was a last reset power.
 * Value returned by this method depends on a platform specific implementation.
 *
 * @return true or false
 */
bool isLastResetPower();

/**
 * Get name of a relay output's function,
 * example: SUPLA_CHANNELFNC_POWERSWITCH return string "Power switch".
 *
 * @param channelFunction
 *
 * @return string(const char *) name of a relay output's function
 */
const char *getRelayChannelName(int channelFunction);

/**
 * Get name of a binary sensor's function,
 * example: SUPLA_CHANNELFNC_BINARY_SENSOR return string "Binary sensor".
 *
 * @param channelFunction
 *
 * @return string(const char *) name of a binary sensor's function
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
