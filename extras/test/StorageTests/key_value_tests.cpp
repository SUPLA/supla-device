// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <config_key_collector.h>
#include <config_mock.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <stdio.h>
#include <supla-common/proto.h>
#include <supla/storage/canonical_config.h>
#include <supla/storage/key_value.h>

#include <array>
#include <cstring>
#include <string>
#include <vector>

#include "supla/storage/config.h"

class KeyValueTest : public Supla::KeyValue {
 public:
  bool init() override {
    return true;
  };
  void removeAll() override {};
  int getBlobSizeForTest(const char *key) {
    return getBlobSize(key);
  }
};

namespace {
class CheckedRemovalConfig : public Supla::KeyValue {
 public:
  bool init() override {
    return true;
  }
  bool commit() override {
    ++commits;
    return true;
  }
  void removeAll() override {
    ++removals;
    if (!failErase) removeAllMemory();
  }
  int removals = 0;
  int commits = 0;
  bool failErase = false;
};
}  // namespace

TEST(KeyValueResetTests, CheckedRemovalHonorsExistingBackendOverride) {
  CheckedRemovalConfig config;
  const char data[32] = {42};
  ASSERT_TRUE(config.setBlob("sl-root", data, sizeof(data)));
  EXPECT_TRUE(config.removeAllChecked());
  EXPECT_EQ(config.removals, 1);
  EXPECT_EQ(config.commits, 1);
}
TEST(KeyValueResetTests, RetainedKvRecordsCannotReportSuccessfulRemoval) {
  CheckedRemovalConfig config;
  const char data[32] = {42};
  ASSERT_TRUE(config.setBlob("sl-root", data, sizeof(data)));
  config.failErase = true;
  EXPECT_FALSE(config.removeAllChecked());
  EXPECT_EQ(config.removals, 1);
  EXPECT_EQ(config.commits, 0);
}

TEST(KeyValueElementTests, isKeyEqualTest) {
  Supla::KeyValueElement kve("secret");
  EXPECT_TRUE(kve.isKeyEqual("secret"));
  EXPECT_FALSE(kve.isKeyEqual("Secret"));
  EXPECT_FALSE(kve.isKeyEqual("secret "));
  EXPECT_FALSE(kve.isKeyEqual("secr"));
  EXPECT_FALSE(kve.isKeyEqual("test"));
}

TEST(KeyValueElementTests, maxLengthKeyPreservesFixedWidthStorage) {
  Supla::KeyValueElement kve("123456789012345");

  uint8_t serializedData[SUPLA_STORAGE_KEY_SIZE + 1 + 2 + 1] = {};
  EXPECT_TRUE(kve.setUInt8(1));
  EXPECT_EQ(kve.serialize(serializedData, sizeof(serializedData)),
            sizeof(serializedData));
  EXPECT_EQ(memcmp(serializedData, "123456789012345", SUPLA_STORAGE_KEY_SIZE),
            0);
}

TEST(KeyValueElementTests, elementSequenceTest) {
  Supla::KeyValueElement kve1("1");
  EXPECT_EQ(kve1.getNext(), nullptr);

  Supla::KeyValueElement kve2("2");
  EXPECT_EQ(kve1.getNext(), nullptr);
  EXPECT_EQ(kve2.getNext(), nullptr);

  kve1.add(&kve2);
  EXPECT_EQ(kve1.getNext(), &kve2);
  EXPECT_EQ(kve2.getNext(), nullptr);

  Supla::KeyValueElement kve3("3");
  EXPECT_EQ(kve1.getNext(), &kve2);
  EXPECT_EQ(kve2.getNext(), nullptr);
  EXPECT_EQ(kve3.getNext(), nullptr);

  kve1.add(&kve3);
  EXPECT_EQ(kve1.getNext(), &kve2);
  EXPECT_EQ(kve2.getNext(), &kve3);
  EXPECT_EQ(kve3.getNext(), nullptr);

  Supla::KeyValueElement kve4("4");
  EXPECT_EQ(kve1.getNext(), &kve2);
  EXPECT_EQ(kve2.getNext(), &kve3);
  EXPECT_EQ(kve3.getNext(), nullptr);
  EXPECT_EQ(kve4.getNext(), nullptr);

  kve3.add(&kve4);
  EXPECT_EQ(kve1.getNext(), &kve2);
  EXPECT_EQ(kve2.getNext(), &kve3);
  EXPECT_EQ(kve3.getNext(), &kve4);
  EXPECT_EQ(kve4.getNext(), nullptr);
}

TEST(KeyValueElementTests, gettersOnEmptyTest) {
  Supla::KeyValueElement kve1("1");
  Supla::KeyValueElement kve2("2");
  Supla::KeyValueElement kve3("3");
  Supla::KeyValueElement kve4("4");

  uint8_t resultU8 = 1;
  int8_t result8 = 2;
  uint32_t resultU32 = 3;
  int32_t result32 = 4;

  EXPECT_FALSE(kve1.getUInt8(&resultU8));
  EXPECT_EQ(resultU8, 1);

  EXPECT_FALSE(kve1.getInt8(&result8));
  EXPECT_EQ(result8, 2);

  EXPECT_FALSE(kve1.getUInt32(&resultU32));
  EXPECT_EQ(resultU32, 3);

  EXPECT_FALSE(kve1.getInt32(&result32));
  EXPECT_EQ(result32, 4);

  char temp[10] = {};

  EXPECT_FALSE(kve2.getBlob(temp, 10));
  EXPECT_FALSE(kve3.getString(temp, 10));
}

TEST(KeyValueElementTests, intTest) {
  Supla::KeyValueElement kve1("1");
  Supla::KeyValueElement kve2("2");
  Supla::KeyValueElement kve3("3");
  Supla::KeyValueElement kve4("4");

  uint8_t resultU8 = 1;
  int8_t result8 = 2;
  uint32_t resultU32 = 3;
  int32_t result32 = 4;

  // UINT 8
  EXPECT_TRUE(kve1.setUInt8(250));
  EXPECT_TRUE(kve1.getUInt8(&resultU8));
  EXPECT_EQ(resultU8, 250);

  EXPECT_FALSE(kve1.getInt8(&result8));
  EXPECT_EQ(result8, 2);

  EXPECT_FALSE(kve1.getUInt32(&resultU32));
  EXPECT_EQ(resultU32, 3);

  EXPECT_FALSE(kve1.getInt32(&result32));
  EXPECT_EQ(result32, 4);

  char temp[10] = {};

  EXPECT_FALSE(kve1.getBlob(temp, 10));
  EXPECT_FALSE(kve1.getString(temp, 10));

  EXPECT_TRUE(kve1.setUInt8(25));
  EXPECT_TRUE(kve1.getUInt8(&resultU8));
  EXPECT_EQ(resultU8, 25);

  // INT 8
  EXPECT_TRUE(kve2.setInt8(70));
  EXPECT_FALSE(kve2.getUInt8(&resultU8));
  EXPECT_EQ(resultU8, 25);

  EXPECT_TRUE(kve2.getInt8(&result8));
  EXPECT_EQ(result8, 70);

  EXPECT_FALSE(kve2.getUInt32(&resultU32));
  EXPECT_EQ(resultU32, 3);

  EXPECT_FALSE(kve2.getInt32(&result32));
  EXPECT_EQ(result32, 4);

  EXPECT_FALSE(kve2.getBlob(temp, 10));
  EXPECT_FALSE(kve2.getString(temp, 10));

  EXPECT_FALSE(kve2.setUInt8(26));
  EXPECT_FALSE(kve2.getUInt8(&resultU8));
  EXPECT_EQ(resultU8, 25);

  EXPECT_TRUE(kve2.setInt8(71));
  EXPECT_TRUE(kve2.getInt8(&result8));
  EXPECT_EQ(result8, 71);

  // UINT 32
  EXPECT_TRUE(kve3.setUInt32(12345));
  EXPECT_TRUE(kve3.getUInt32(&resultU32));
  EXPECT_EQ(resultU32, 12345);

  EXPECT_FALSE(kve3.getUInt8(&resultU8));
  EXPECT_FALSE(kve3.getInt8(&result8));
  EXPECT_FALSE(kve3.getInt32(&result32));

  EXPECT_FALSE(kve3.getBlob(temp, 10));
  EXPECT_FALSE(kve3.getString(temp, 10));

  EXPECT_FALSE(kve3.setUInt8(26));
  EXPECT_FALSE(kve3.getUInt8(&resultU8));

  EXPECT_FALSE(kve3.setInt8(71));
  EXPECT_FALSE(kve3.setBlob(temp, 10));
  EXPECT_FALSE(kve3.setString(temp));
  EXPECT_FALSE(kve3.getInt8(&result8));

  EXPECT_TRUE(kve3.setUInt32(50));
  EXPECT_TRUE(kve3.getUInt32(&resultU32));
  EXPECT_EQ(resultU32, 50);

  // INT 32
  EXPECT_TRUE(kve4.setInt32(-12345));
  EXPECT_TRUE(kve4.getInt32(&result32));
  EXPECT_EQ(result32, -12345);

  EXPECT_FALSE(kve4.getUInt8(&resultU8));
  EXPECT_FALSE(kve4.getInt8(&result8));
  EXPECT_FALSE(kve4.getUInt32(&resultU32));

  EXPECT_FALSE(kve4.getBlob(temp, 10));
  EXPECT_FALSE(kve4.getString(temp, 10));

  EXPECT_FALSE(kve4.setUInt8(26));
  EXPECT_FALSE(kve4.getUInt8(&resultU8));

  EXPECT_FALSE(kve4.setInt8(71));
  EXPECT_FALSE(kve4.getInt8(&result8));

  EXPECT_TRUE(kve4.setInt32(50));
  EXPECT_TRUE(kve4.getInt32(&result32));
  EXPECT_EQ(result32, 50);
}

TEST(KeyValueElementTests, stringTest) {
  Supla::KeyValueElement kve1("1");

  uint8_t resultU8 = 1;
  int8_t result8 = 2;
  uint32_t resultU32 = 3;
  int32_t result32 = 4;

  EXPECT_TRUE(kve1.setString("testing"));

  char temp[10] = {};

  EXPECT_FALSE(kve1.getBlob(temp, 10));
  EXPECT_TRUE(kve1.getString(temp, 10));
  EXPECT_EQ(strncmp(temp, "testing", 10), 0);

  EXPECT_FALSE(kve1.getUInt8(&resultU8));
  EXPECT_FALSE(kve1.getInt8(&result8));
  EXPECT_FALSE(kve1.getUInt32(&resultU32));
  EXPECT_FALSE(kve1.getInt32(&result32));
  EXPECT_FALSE(kve1.getBlob(temp, 10));

  EXPECT_FALSE(kve1.setUInt8(25));

  EXPECT_TRUE(kve1.setString("This is much longer string used for testing"));
  EXPECT_FALSE(kve1.getString(temp, 10));

  char temp2[100] = {};
  EXPECT_TRUE(kve1.getString(temp2, 100));
  EXPECT_EQ(strncmp(temp2, "This is much longer string used for testing", 100),
            0);
}

TEST(KeyValueElementTests, blobTest) {
  Supla::KeyValueElement kve1("testing");

  uint8_t resultU8 = 1;
  int8_t result8 = 2;
  uint32_t resultU32 = 3;
  int32_t result32 = 4;

  // UINT 8
  EXPECT_EQ(kve1.getBlobSize(), -1);
  EXPECT_TRUE(kve1.setBlob("testing", 4));
  EXPECT_EQ(kve1.getBlobSize(), 4);

  char temp[10] = {};

  EXPECT_FALSE(kve1.getBlob(temp, 10));
  EXPECT_FALSE(kve1.getBlob(temp, 3));
  EXPECT_FALSE(kve1.getBlob(temp, 5));
  EXPECT_TRUE(kve1.getBlob(temp, 4));
  EXPECT_EQ(strncmp(temp, "test", 4), 0);

  EXPECT_FALSE(kve1.getUInt8(&resultU8));
  EXPECT_FALSE(kve1.getInt8(&result8));
  EXPECT_FALSE(kve1.getUInt32(&resultU32));
  EXPECT_FALSE(kve1.getInt32(&result32));
  EXPECT_FALSE(kve1.getString(temp, 10));

  EXPECT_FALSE(kve1.setUInt8(25));

  EXPECT_TRUE(kve1.setBlob("1234567890", 10));
  EXPECT_EQ(kve1.getBlobSize(), 10);
  EXPECT_FALSE(kve1.getBlob(temp, 9));
  EXPECT_TRUE(kve1.getBlob(temp, 10));
  EXPECT_EQ(strncmp(temp, "1234567890", 10), 0);

  uint8_t expectedData[] = {
      't',
      'e',
      's',
      't',
      'i',
      'n',
      'g',
      '\0',
      '\0',
      '\0',
      '\0',
      '\0',
      '\0',
      '\0',
      '\0',  // key
      5,     // dataType
      10,
      0,  // size -- this part is endian dependent - test will fail if it is
          // run on machine with different endian.
      '1',
      '2',
      '3',
      '4',
      '5',
      '6',
      '7',
      '8',
      '9',
      '0'  // data
  };

  uint8_t serializedData[100] = {};
  EXPECT_TRUE(kve1.serialize(serializedData, sizeof(serializedData)));
  EXPECT_EQ(memcmp(expectedData, serializedData, sizeof(expectedData)), 0);
  EXPECT_FALSE(kve1.serialize(serializedData, 10));
}

TEST(KeyValueElementTests, blobSizeDistinguishesMissingTypeAndEmptyBlob) {
  Supla::KeyValueElement intElement("int");
  EXPECT_TRUE(intElement.setUInt8(1));
  EXPECT_EQ(intElement.getBlobSize(), -1);

  Supla::KeyValueElement emptyBlob("empty");
  EXPECT_TRUE(emptyBlob.setBlob("", 0));
  EXPECT_EQ(emptyBlob.getBlobSize(), 0);
}

TEST(KeyValueTests, integrationTest) {
  KeyValueTest kvStorage;

  uint8_t resultU8 = 1;
  int8_t result8 = 2;
  uint32_t resultU32 = 3;
  int32_t result32 = 4;
  char temp[50];

  // checks on empty storage
  EXPECT_FALSE(kvStorage.getInt8("test", &result8));
  EXPECT_FALSE(kvStorage.getUInt8("", &resultU8));
  EXPECT_FALSE(kvStorage.getInt32("test", &result32));
  EXPECT_FALSE(kvStorage.getUInt32("test", &resultU32));
  EXPECT_FALSE(kvStorage.getString("test", temp, 20));
  EXPECT_FALSE(kvStorage.getBlob("test", temp, 25));
  EXPECT_EQ(kvStorage.getBlobSizeForTest("test"), -1);

  EXPECT_TRUE(kvStorage.setString("wifissid", "MY wiFi SSID"));
  EXPECT_EQ(kvStorage.getBlobSizeForTest("wifissid"), -1);
  EXPECT_FALSE(kvStorage.getString("wifissid2", temp, 50));
  EXPECT_TRUE(kvStorage.getString("wifissid", temp, 50));
  EXPECT_STREQ(temp, "MY wiFi SSID");

  EXPECT_FALSE(kvStorage.setUInt8("wifissid", 32));
  EXPECT_TRUE(kvStorage.getString("wifissid", temp, 50));
  EXPECT_STREQ(temp, "MY wiFi SSID");

  EXPECT_TRUE(kvStorage.setString("passwd", "secret"));
  EXPECT_FALSE(kvStorage.getString("passwd", temp, 5));
  EXPECT_STREQ(temp, "MY wiFi SSID");
  EXPECT_TRUE(kvStorage.getString("passwd", temp, 50));
  EXPECT_STREQ(temp, "secret");

  EXPECT_TRUE(kvStorage.setUInt32("suplaport", 2019));
  EXPECT_EQ(kvStorage.getBlobSizeForTest("suplaport"), -1);
  EXPECT_TRUE(kvStorage.getUInt32("suplaport", &resultU32));
  EXPECT_EQ(resultU32, 2019);

  EXPECT_TRUE(kvStorage.getString("wifissid", temp, 50));
  EXPECT_STREQ(temp, "MY wiFi SSID");

  uint8_t buffer[1024] = {};
  size_t dataWritten = kvStorage.serializeToMemory(buffer, 1024);
  EXPECT_EQ(dataWritten,
            15 + 1 + 2 + 13 +     // wifissid
                15 + 1 + 2 + 7 +  // passwdf
                15 + 1 + 2 + 4);  // suplaport

  KeyValueTest kvStorageRestored;
  EXPECT_TRUE(kvStorageRestored.initFromMemory(buffer, dataWritten));

  EXPECT_TRUE(kvStorageRestored.getString("wifissid", temp, 50));
  EXPECT_STREQ(temp, "MY wiFi SSID");
  EXPECT_TRUE(kvStorageRestored.getString("passwd", temp, 50));
  EXPECT_STREQ(temp, "secret");
  EXPECT_TRUE(kvStorageRestored.getUInt32("suplaport", &resultU32));
  EXPECT_EQ(resultU32, 2019);

  uint8_t secondBuffer[1024] = {};
  size_t secondDataWritten =
      kvStorageRestored.serializeToMemory(secondBuffer, 1024);

  EXPECT_EQ(secondDataWritten, dataWritten);
  // make sure that serialized data is the same after serialization ->
  // deserialization -> serialization
  EXPECT_EQ(memcmp(buffer, secondBuffer, 1024), 0);
}

TEST(KeyValueTests, initFromMemoryRollsBackAfterPartialParseAndCanBeRetried) {
  constexpr size_t firstRecordSize = SUPLA_STORAGE_KEY_SIZE + 1 + 2 + 1;
  constexpr size_t secondRecordHeaderAndOneByte =
      SUPLA_STORAGE_KEY_SIZE + 1 + 2 + 1;

  KeyValueTest source;
  ASSERT_TRUE(source.setUInt8("rollback_first", 11));
  ASSERT_TRUE(source.setUInt32("rollback_second", 22));

  std::array<uint8_t, 128> validBuffer = {};
  const size_t validSize =
      source.serializeToMemory(validBuffer.data(), validBuffer.size());
  ASSERT_EQ(validSize, firstRecordSize + SUPLA_STORAGE_KEY_SIZE + 1 + 2 + 4);

  std::array<uint8_t, 128> malformedBuffer = {};
  const size_t malformedSize = firstRecordSize + secondRecordHeaderAndOneByte;
  std::memcpy(malformedBuffer.data(), validBuffer.data(), malformedSize);

  KeyValueTest storage;
  EXPECT_FALSE(storage.initFromMemory(malformedBuffer.data(), malformedSize));

  uint8_t resultU8 = 0;
  uint32_t resultU32 = 0;
  EXPECT_FALSE(storage.getUInt8("rollback_first", &resultU8));
  EXPECT_FALSE(storage.getUInt32("rollback_second", &resultU32));

  EXPECT_TRUE(storage.initFromMemory(validBuffer.data(), validSize));
  EXPECT_TRUE(storage.getUInt8("rollback_first", &resultU8));
  EXPECT_EQ(resultU8, 11);
  EXPECT_TRUE(storage.getUInt32("rollback_second", &resultU32));
  EXPECT_EQ(resultU32, 22);
}

TEST(KeyValueTests, initFromMemoryRejectsUnterminatedAndZeroLengthStrings) {
  constexpr size_t firstRecordSize = SUPLA_STORAGE_KEY_SIZE + 1 + 2 + 1;
  constexpr size_t stringSizeOffset =
      firstRecordSize + SUPLA_STORAGE_KEY_SIZE + 1;

  KeyValueTest source;
  ASSERT_TRUE(source.setString("empty", ""));
  ASSERT_TRUE(source.setUInt8("first", 7));

  std::array<uint8_t, 128> validBuffer = {};
  const size_t validSize =
      source.serializeToMemory(validBuffer.data(), validBuffer.size());
  ASSERT_EQ(validSize, firstRecordSize + SUPLA_STORAGE_KEY_SIZE + 1 + 2 + 1);

  KeyValueTest storage;
  auto malformedBuffer = validBuffer;
  malformedBuffer[validSize - 1] = 'x';
  EXPECT_FALSE(storage.initFromMemory(malformedBuffer.data(), validSize));
  uint8_t firstValue = 0;
  EXPECT_FALSE(storage.getUInt8("first", &firstValue));

  malformedBuffer = validBuffer;
  malformedBuffer[stringSizeOffset] = 0;
  malformedBuffer[stringSizeOffset + 1] = 0;
  EXPECT_FALSE(storage.initFromMemory(malformedBuffer.data(), validSize));
  EXPECT_FALSE(storage.getUInt8("first", &firstValue));

  malformedBuffer = validBuffer;
  malformedBuffer[stringSizeOffset] = 2;
  EXPECT_FALSE(storage.initFromMemory(malformedBuffer.data(), validSize));
  EXPECT_FALSE(storage.getUInt8("first", &firstValue));

  ASSERT_TRUE(storage.initFromMemory(validBuffer.data(), validSize));
  char emptyValue[1] = {};
  EXPECT_TRUE(storage.getString("empty", emptyValue, sizeof(emptyValue)));
  EXPECT_STREQ(emptyValue, "");
  EXPECT_TRUE(storage.getUInt8("first", &firstValue));
  EXPECT_EQ(firstValue, 7);
}

TEST(KeyValueTests, blobAndStringAreLimitedByFormatSizeField) {
  KeyValueTest source;
  std::vector<char> blob(SUPLA_STORAGE_MAX_VALUE_SIZE + 1, 'b');
  EXPECT_FALSE(source.setBlob("too_big", blob.data(), blob.size()));
  std::string longString(SUPLA_STORAGE_MAX_VALUE_SIZE, 's');
  EXPECT_FALSE(source.setString("too_long", longString.c_str()));

  ASSERT_TRUE(source.setBlob("max_blob", blob.data(), blob.size() - 1));
  longString.pop_back();
  ASSERT_TRUE(source.setString("max_string", longString.c_str()));

  // Rejected keys must not break serialization of the rest.
  std::vector<uint8_t> buffer(256 * 1024);
  bool success = false;
  const size_t dataSize =
      source.serializeToMemory(buffer.data(), buffer.size(), &success);
  ASSERT_TRUE(success);

  KeyValueTest restored;
  ASSERT_TRUE(restored.initFromMemory(buffer.data(), dataSize));
  EXPECT_EQ(restored.getBlobSizeForTest("max_blob"),
            static_cast<int>(SUPLA_STORAGE_MAX_VALUE_SIZE));
  EXPECT_EQ(restored.getStringSize("max_string"),
            static_cast<int>(SUPLA_STORAGE_MAX_VALUE_SIZE));
  EXPECT_EQ(restored.getBlobSizeForTest("too_big"), -1);
  EXPECT_EQ(restored.getStringSize("too_long"), -1);
}

TEST(KeyValueTests, serializeToMemorySkipsElementsWithoutValue) {
  KeyValueTest source;
  ASSERT_TRUE(source.setUInt8("valid", 7));
  EXPECT_FALSE(source.setString("unset", nullptr));

  std::array<uint8_t, 128> buffer = {};
  bool success = false;
  const size_t dataSize =
      source.serializeToMemory(buffer.data(), buffer.size(), &success);
  EXPECT_TRUE(success);
  EXPECT_EQ(dataSize, SUPLA_STORAGE_KEY_SIZE + 1 + 2 + 1);
}

TEST(KeyValueTests, serializeToMemoryReportsIncompleteOutput) {
  KeyValueTest source;
  ASSERT_TRUE(source.setUInt8("first", 1));
  ASSERT_TRUE(source.setUInt8("second", 2));

  constexpr size_t recordSize = SUPLA_STORAGE_KEY_SIZE + 1 + 2 + 1;
  std::array<uint8_t, 128> buffer = {};

  bool success = false;
  EXPECT_EQ(source.serializeToMemory(buffer.data(), buffer.size(), &success),
            2 * recordSize);
  EXPECT_TRUE(success);

  success = true;
  EXPECT_EQ(source.serializeToMemory(buffer.data(), recordSize, &success),
            recordSize);
  EXPECT_FALSE(success);
}

TEST(KeyValueTests, initFromMemoryRejectsNonEmptyStorageWithoutClearingIt) {
  KeyValueTest source;
  ASSERT_TRUE(source.setUInt8("new_value", 22));

  std::array<uint8_t, 64> buffer = {};
  const size_t dataSize =
      source.serializeToMemory(buffer.data(), buffer.size());

  KeyValueTest storage;
  ASSERT_TRUE(storage.setUInt8("existing", 11));

  EXPECT_FALSE(storage.initFromMemory(buffer.data(), dataSize));

  uint8_t resultU8 = 0;
  EXPECT_TRUE(storage.getUInt8("existing", &resultU8));
  EXPECT_EQ(resultU8, 11);
  EXPECT_FALSE(storage.getUInt8("new_value", &resultU8));
}

TEST(KeyValueTests, blobSizeReturnsExactPayloadSize) {
  KeyValueTest kvStorage;

  EXPECT_EQ(kvStorage.getBlobSizeForTest("missing"), -1);
  EXPECT_TRUE(kvStorage.setBlob("empty", "", 0));
  EXPECT_EQ(kvStorage.getBlobSizeForTest("empty"), 0);
  EXPECT_TRUE(kvStorage.setBlob("payload", "abc", 3));
  EXPECT_EQ(kvStorage.getBlobSizeForTest("payload"), 3);
  EXPECT_TRUE(kvStorage.setString("text", "abc"));
  EXPECT_EQ(kvStorage.getBlobSizeForTest("text"), -1);
}

TEST(KeyValueTests, stringSizeIncludesTerminatorAndReportsMissingKey) {
  KeyValueTest kvStorage;

  EXPECT_EQ(kvStorage.getStringSize(nullptr), -1);
  EXPECT_EQ(kvStorage.getStringSize("missing"), -1);
  EXPECT_TRUE(kvStorage.setString("empty", ""));
  EXPECT_EQ(kvStorage.getStringSize("empty"), 1);
  EXPECT_TRUE(kvStorage.setString("payload", "abc"));
  EXPECT_EQ(kvStorage.getStringSize("payload"), 4);
  EXPECT_TRUE(kvStorage.setBlob("blob", "abc", 3));
  EXPECT_EQ(kvStorage.getStringSize("blob"), -1);
}

TEST(KeyValueTests, variousKVChecks) {
  KeyValueTest kvStorage;

  EXPECT_TRUE(kvStorage.isMqttBrokerVerificationEnabled());

  int8_t result8 = {};

  EXPECT_TRUE(kvStorage.setInt8("this is too long key", 13));
  EXPECT_TRUE(kvStorage.getInt8("this is too long key", &result8));
  EXPECT_EQ(result8, 13);
  // different 15th char
  EXPECT_FALSE(kvStorage.getInt8("this is too low", &result8));

  EXPECT_TRUE(kvStorage.setEmail("this_is_mail@user.com"));
  char buf[2000] = {};
  EXPECT_TRUE(kvStorage.getEmail(buf));
  EXPECT_STREQ(buf, "this_is_mail@user.com");

  // generateGuidAndAuthkey();
  EXPECT_TRUE(kvStorage.setDeviceName("device name"));
  EXPECT_TRUE(kvStorage.setDeviceMode(Supla::DEVICE_MODE_NORMAL));
  char guid[SUPLA_GUID_SIZE] = {};
  snprintf(guid, SUPLA_GUID_SIZE, "1234567890");
  EXPECT_TRUE(kvStorage.setGUID(guid));

  EXPECT_TRUE(kvStorage.setSwUpdateServer("update.server"));
  EXPECT_TRUE(kvStorage.setSwUpdateBeta(true));
  EXPECT_TRUE(kvStorage.isSwUpdateBeta());

  EXPECT_TRUE(kvStorage.setSuplaCommProtocolEnabled(false));
  EXPECT_FALSE(kvStorage.isSuplaCommProtocolEnabled());

  EXPECT_TRUE(kvStorage.setSuplaServer("supla.server"));
  EXPECT_TRUE(kvStorage.setSuplaServerPort(1234));
  char authKey[SUPLA_AUTHKEY_SIZE] = {};
  snprintf(authKey, SUPLA_AUTHKEY_SIZE, "0987654321");
  EXPECT_TRUE(kvStorage.setAuthKey(authKey));

  EXPECT_TRUE(kvStorage.getSuplaServer(buf));
  EXPECT_STREQ(buf, "supla.server");
  EXPECT_EQ(kvStorage.getSuplaServerPort(), 1234);
  EXPECT_TRUE(kvStorage.getAuthKey(buf));
  EXPECT_STREQ(buf, "0987654321");
  EXPECT_TRUE(kvStorage.getDeviceName(buf));
  EXPECT_STREQ(buf, "device name");
  EXPECT_EQ(kvStorage.getDeviceMode(), Supla::DEVICE_MODE_NORMAL);
  EXPECT_TRUE(kvStorage.getGUID(buf));
  EXPECT_STREQ(buf, "1234567890");
  EXPECT_TRUE(kvStorage.getSwUpdateServer(buf));
  EXPECT_STREQ(buf, "update.server");

  EXPECT_TRUE(kvStorage.setMqttCommProtocolEnabled(true));
  EXPECT_TRUE(kvStorage.setMqttServer("mqtt.server"));
  EXPECT_FALSE(kvStorage.isMqttBrokerVerificationEnabled());
  EXPECT_TRUE(kvStorage.setMqttBrokerVerificationEnabled(true));
  EXPECT_TRUE(kvStorage.setMqttServerPort(42));
  EXPECT_TRUE(kvStorage.setMqttUser("mqtt user"));
  EXPECT_TRUE(kvStorage.setMqttPassword("mqtt pass"));
  EXPECT_TRUE(kvStorage.setMqttQos(2));
  EXPECT_TRUE(kvStorage.setMqttTlsEnabled(true));
  EXPECT_TRUE(kvStorage.setMqttAuthEnabled(false));
  EXPECT_TRUE(kvStorage.setMqttRetainEnabled(true));
  EXPECT_TRUE(kvStorage.setMqttPrefix("supla test"));
  EXPECT_TRUE(kvStorage.setMqttCA("mqtt CA certificate"));

  EXPECT_TRUE(kvStorage.isMqttCommProtocolEnabled());
  EXPECT_TRUE(kvStorage.isMqttTlsEnabled());
  EXPECT_TRUE(kvStorage.isMqttBrokerVerificationEnabled());
  EXPECT_TRUE(kvStorage.setMqttBrokerVerificationEnabled(false));
  EXPECT_FALSE(kvStorage.isMqttBrokerVerificationEnabled());
  EXPECT_FALSE(kvStorage.isMqttAuthEnabled());
  EXPECT_TRUE(kvStorage.isMqttRetainEnabled());

  EXPECT_TRUE(kvStorage.getMqttServer(buf));
  EXPECT_STREQ(buf, "mqtt.server");
  EXPECT_EQ(kvStorage.getMqttServerPort(), 42);
  EXPECT_TRUE(kvStorage.getMqttUser(buf));
  EXPECT_STREQ(buf, "mqtt user");
  EXPECT_TRUE(kvStorage.getMqttPassword(buf));
  EXPECT_STREQ(buf, "mqtt pass");
  EXPECT_EQ(kvStorage.getMqttQos(), 2);
  EXPECT_TRUE(kvStorage.getMqttPrefix(buf));
  EXPECT_STREQ(buf, "supla test");
  EXPECT_EQ(kvStorage.getMqttCASize(), 19);
  EXPECT_TRUE(kvStorage.getMqttCA(buf, sizeof(buf)));
  EXPECT_STREQ(buf, "mqtt CA certificate");
  EXPECT_TRUE(kvStorage.setMqttCA(""));
  EXPECT_EQ(kvStorage.getMqttCASize(), 0);

  EXPECT_TRUE(kvStorage.setWiFiSSID("ssid"));
  EXPECT_TRUE(kvStorage.setWiFiPassword("pass"));
  EXPECT_TRUE(kvStorage.setAltWiFiSSID("altssid"));
  EXPECT_TRUE(kvStorage.setAltWiFiPassword("altpass"));

  EXPECT_TRUE(kvStorage.getWiFiSSID(buf));
  EXPECT_STREQ(buf, "ssid");
  EXPECT_TRUE(kvStorage.getWiFiPassword(buf));
  EXPECT_STREQ(buf, "pass");
  EXPECT_TRUE(kvStorage.getAltWiFiSSID(buf));
  EXPECT_STREQ(buf, "altssid");
  EXPECT_TRUE(kvStorage.getAltWiFiPassword(buf));
  EXPECT_STREQ(buf, "altpass");
}

TEST(KeyValueTests, addEraseAddTest) {
  KeyValueTest kvStorage;

  int8_t result8 = {};
  int32_t result32 = {};

  EXPECT_TRUE(kvStorage.setInt8("key", 42));

  EXPECT_TRUE(kvStorage.getInt8("key", &result8));
  EXPECT_EQ(result8, 42);

  EXPECT_FALSE(kvStorage.setInt32("key", 5000));
  EXPECT_TRUE(kvStorage.getInt8("key", &result8));
  EXPECT_EQ(result8, 42);

  EXPECT_TRUE(kvStorage.eraseKey("key"));
  EXPECT_FALSE(kvStorage.getInt8("key", &result8));

  EXPECT_TRUE(kvStorage.setInt32("key", 5000));

  EXPECT_TRUE(kvStorage.getInt32("key", &result32));
  EXPECT_EQ(result32, 5000);

  // add 10 keys and int8 values:
  EXPECT_TRUE(kvStorage.setInt8("key1", 1));
  EXPECT_TRUE(kvStorage.setInt8("key2", 2));
  EXPECT_TRUE(kvStorage.setInt8("key3", 3));
  EXPECT_TRUE(kvStorage.setInt8("key4", 4));
  EXPECT_TRUE(kvStorage.setInt8("key5", 5));
  EXPECT_TRUE(kvStorage.setInt8("key6", 6));
  EXPECT_TRUE(kvStorage.setInt8("key7", 7));
  EXPECT_TRUE(kvStorage.setInt8("key8", 8));
  EXPECT_TRUE(kvStorage.setInt8("key9", 9));
  EXPECT_TRUE(kvStorage.setInt8("key10", 10));

  // erase in the middl
  EXPECT_TRUE(kvStorage.eraseKey("key5"));
  EXPECT_TRUE(kvStorage.setInt32("key5", 5001));

  EXPECT_TRUE(kvStorage.getInt32("key5", &result32));
  EXPECT_EQ(result32, 5001);

  // erase first and last
  EXPECT_TRUE(kvStorage.eraseKey("key1"));
  EXPECT_TRUE(kvStorage.eraseKey("key10"));

  EXPECT_FALSE(kvStorage.getInt8("key1", &result8));
  EXPECT_FALSE(kvStorage.getInt8("key10", &result8));

  EXPECT_TRUE(kvStorage.getInt8("key2", &result8));
  EXPECT_EQ(result8, 2);
  EXPECT_TRUE(kvStorage.getInt8("key3", &result8));
  EXPECT_EQ(result8, 3);
  EXPECT_TRUE(kvStorage.getInt8("key4", &result8));
  EXPECT_EQ(result8, 4);
  EXPECT_TRUE(kvStorage.getInt32("key5", &result32));
  EXPECT_EQ(result32, 5001);
  EXPECT_TRUE(kvStorage.getInt8("key6", &result8));
  EXPECT_EQ(result8, 6);
  EXPECT_TRUE(kvStorage.getInt8("key7", &result8));
  EXPECT_EQ(result8, 7);
  EXPECT_TRUE(kvStorage.getInt8("key8", &result8));
  EXPECT_EQ(result8, 8);
  EXPECT_TRUE(kvStorage.getInt8("key9", &result8));
  EXPECT_EQ(result8, 9);

  EXPECT_TRUE(kvStorage.setInt32("key100", 5000));
  EXPECT_TRUE(kvStorage.getInt32("key100", &result32));
  EXPECT_EQ(result32, 5000);
}

TEST(KeyValueTests, SerializationFailsInsteadOfSilentlyOmittingLargeElement) {
  KeyValueTest config;
  ASSERT_TRUE(config.setString("first", "small"));
  std::array<char, 100> value = {};
  ASSERT_TRUE(config.setBlob("large", value.data(), value.size()));
  std::array<uint8_t, 64> buffer = {};
  EXPECT_EQ(config.serializeToMemory(buffer.data(), buffer.size()), SIZE_MAX);
}

TEST(KeyValueIterationTests, FiltersSubstringsAndReportsAllStoredTypes) {
  KeyValueTest config;
  ASSERT_TRUE(config.setInt8("sl-i8", -12));
  ASSERT_TRUE(config.setUInt8("sl-u8", 250));
  ASSERT_TRUE(config.setInt32("sl-i32", -12345));
  ASSERT_TRUE(config.setUInt32("sl-u32", 12345));
  ASSERT_TRUE(config.setString("sl-text", "value"));
  ASSERT_TRUE(config.setBlob("12_hvac_cfg2", "abc", 3));
  using Type = Supla::ConfigValueType;
  using Result = Supla::ConfigIterationResult;
  ConfigKeyCollector found;
  EXPECT_EQ(config.forEachKey("", found.collect, &found), Result::COMPLETED);
  EXPECT_EQ(found.visits, 6);
  EXPECT_EQ(found.keys.at("sl-i8"), Type::INT8);
  EXPECT_EQ(found.keys.at("sl-u8"), Type::UINT8);
  EXPECT_EQ(found.keys.at("sl-i32"), Type::INT32);
  EXPECT_EQ(found.keys.at("sl-u32"), Type::UINT32);
  EXPECT_EQ(found.keys.at("sl-text"), Type::STRING);
  EXPECT_EQ(found.keys.at("12_hvac_cfg2"), Type::BLOB);
  for (const auto filter : {"hvac_cfg2", "hvac_", "_cfg"}) {
    ConfigKeyCollector match;
    EXPECT_EQ(config.forEachKey(filter, match.collect, &match),
              Result::COMPLETED);
    EXPECT_EQ(match.visits, 1);
    EXPECT_EQ(match.keys.begin()->first, "12_hvac_cfg2");
  }
  for (const auto filter : {"HVAC", "missing", "hvac*"}) {
    ConfigKeyCollector match;
    EXPECT_EQ(config.forEachKey(filter, match.collect, &match),
              Result::COMPLETED);
    EXPECT_EQ(match.visits, 0);
  }
}

TEST(KeyValueIterationTests, EmptyStopAndInvalidArgumentsAreDistinct) {
  KeyValueTest config;
  ConfigKeyCollector found;
  using Result = Supla::ConfigIterationResult;
  EXPECT_EQ(config.forEachKey("", found.collect, &found), Result::COMPLETED);
  EXPECT_EQ(found.visits, 0);
  ASSERT_TRUE(config.setString("one", "value"));
  ASSERT_TRUE(config.setString("two", "value"));
  found.stopAfter = 1;
  EXPECT_EQ(config.forEachKey("", found.collect, &found), Result::STOPPED);
  EXPECT_EQ(found.visits, 1);
  EXPECT_EQ(config.forEachKey(nullptr, found.collect, &found), Result::ERROR);
  EXPECT_EQ(config.forEachKey("", nullptr, &found), Result::ERROR);
  EXPECT_EQ(
      config.forEachKey(
          "",
          [](const char *, Supla::ConfigValueType, void *) { return false; },
          nullptr),
      Result::STOPPED);
}

TEST(KeyValueIterationTests, UnsupportedBackendCannotMasqueradeAsEmptyStorage) {
  ConfigMock config;
  ConfigKeyCollector found;
  EXPECT_EQ(config.Supla::Config::forEachKey("", found.collect, &found),
            Supla::ConfigIterationResult::UNSUPPORTED);
  EXPECT_EQ(found.visits, 0);
}

namespace {
struct CommitRecord {
  uint32_t function = SUPLA_CHANNELFNC_POWERSWITCH;
  uint32_t value = 42;
};
class CommitConfig : public Supla::KeyValue {
 public:
  bool init() override {
    return true;
  }
  bool setBlob(const char *key, const char *data, size_t size) override {
    return !failBlob && KeyValue::setBlob(key, data, size);
  }
  bool setInt32(const char *key, int32_t value) override {
    return !failFunction && KeyValue::setInt32(key, value);
  }
  int getBlobSize(const char *key) override {
    ++reads;
    return KeyValue::getBlobSize(key);
  }
  bool getBlob(const char *key, char *data, size_t size) override {
    ++reads;
    return KeyValue::getBlob(key, data, size);
  }
  bool getInt32(const char *key, int32_t *value) override {
    ++reads;
    return KeyValue::getInt32(key, value);
  }
  bool commit() override {
    ++commits;
    if (failCommit) return false;
    diskSize = serializeToMemory(disk.data(), disk.size());
    return diskSize != SIZE_MAX;
  }
  void reboot() {
    removeAllMemory();
    ASSERT_TRUE(initFromMemory(disk.data(), diskSize));
  }
  bool failBlob = false;
  bool failFunction = false;
  bool failCommit = false;
  int reads = 0;
  int commits = 0;
  std::array<uint8_t, 256> disk = {};
  size_t diskSize = 0;
};
}  // namespace

TEST(CanonicalConfigTests, LegacyMigrationCommitsAndConfirmsRecord) {
  CommitConfig cfg;
  CommitRecord record;
  ASSERT_TRUE(
      Supla::StorageDetail::persistCanonicalConfig("record", record, 0));
  EXPECT_EQ(cfg.reads, 2);
  EXPECT_EQ(cfg.commits, 1);
  cfg.reboot();
  CommitRecord restored;
  ASSERT_TRUE(cfg.getBlob(
      "record", reinterpret_cast<char *>(&restored), sizeof(restored)));
  EXPECT_EQ(restored.function, record.function);
  EXPECT_EQ(restored.value, record.value);
  EXPECT_EQ(cfg.getChannelFunction(0), record.function);
}

TEST(CanonicalConfigTests, FailedWriteOrCommitHasNoRollbackAndRetrySavesAgain) {
  for (int failure = 0; failure < 3; ++failure) {
    CommitConfig cfg;
    CommitRecord record;
    cfg.failFunction = failure == 0;
    cfg.failBlob = failure == 1;
    cfg.failCommit = failure == 2;
    EXPECT_FALSE(
        Supla::StorageDetail::persistCanonicalConfig("record", record, 0));
    EXPECT_EQ(cfg.reads, 0);
    cfg.failFunction = cfg.failBlob = cfg.failCommit = false;
    const int commits = cfg.commits;
    ASSERT_TRUE(
        Supla::StorageDetail::persistCanonicalConfig("record", record, 0));
    EXPECT_EQ(cfg.commits, commits + 1);
    EXPECT_EQ(cfg.reads, 2);
    cfg.reboot();
    CommitRecord restored;
    ASSERT_TRUE(cfg.getBlob(
        "record", reinterpret_cast<char *>(&restored), sizeof(restored)));
    EXPECT_EQ(restored.value, record.value);
    EXPECT_EQ(cfg.getChannelFunction(0), record.function);
  }
}

TEST(CanonicalConfigTests, LaterCommitCanPersistPreviouslyRejectedCandidate) {
  CommitConfig cfg;
  CommitRecord record;
  cfg.failCommit = true;
  EXPECT_FALSE(
      Supla::StorageDetail::persistCanonicalConfig("record", record, 0));
  cfg.failCommit = false;
  ASSERT_TRUE(cfg.setUInt32("other", 7));
  ASSERT_TRUE(cfg.commit());
  cfg.reboot();
  CommitRecord restored;
  ASSERT_TRUE(cfg.getBlob(
      "record", reinterpret_cast<char *>(&restored), sizeof(restored)));
  EXPECT_EQ(restored.value, record.value);
}

TEST(KeyValueResetTests, KeyRemovalIsIdempotentAndRejectsInvalidKeys) {
  KeyValueTest config;
  EXPECT_FALSE(config.eraseKey(nullptr));
  EXPECT_FALSE(config.eraseKey(""));
  EXPECT_TRUE(config.eraseKey("missing"));
  ASSERT_TRUE(config.setUInt32("key", 7));
  EXPECT_TRUE(config.eraseKey("key"));
  EXPECT_TRUE(config.eraseKey("key"));
}
