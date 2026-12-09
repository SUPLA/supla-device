// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <SuplaDevice.h>
#include <channel_element_mock.h>
#include <config_mock.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <network_with_mac_mock.h>
#include <supla/device/register_device.h>
#include <supla/protocol/mqtt.h>

#include <array>
#include <string>
#include <utility>

using testing::_;
using ::testing::DoAll;
using ::testing::Return;
using ::testing::SetArrayArgument;

class MqttProcessDataTests : public ::testing::Test {
 protected:
  virtual void SetUp() {
    Supla::Channel::resetToDefaults();
  }
  virtual void TearDown() {
    Supla::Channel::resetToDefaults();
  }
};

class MqttUT : public Supla::Protocol::Mqtt {
 public:
  explicit MqttUT(SuplaDeviceClass *sdc) : Supla::Protocol::Mqtt(sdc) {
  }
  void disconnect() override {
  }
  bool iterate(uint32_t) override {
    return false;
  }
  void publishImp(const char *, const char *, int, bool) override {
  }
  bool subscribeImp(const char *, int) override { return true; }
  bool unsubscribeImp(const char *) override { return true; }

  void test_generateClientId(char result[MQTT_CLIENTID_MAX_SIZE]) {
    generateClientId(result);
  }

  char *test_getPrefix() {
    return prefix;
  }
};

TEST_F(MqttProcessDataTests, dataProcessTests) {
  SuplaDeviceClass sd;
  MqttUT mqtt(&sd);
  ConfigMock config;
  EXPECT_CALL(config, init());
  NetworkMockWithMac net;
  ChannelElementMock el1;
  ChannelElementMock el2;

  el1.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);
  el2.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);

  char cfgPrefix[] = "testowy_prefix";

  EXPECT_CALL(config, getMqttPrefix(_))
      .WillOnce(DoAll(
          SetArrayArgument<0>(cfgPrefix, cfgPrefix + strlen(cfgPrefix) + 1),
          Return(true)));
  uint8_t mac[] = {1, 2, 3, 4, 5, 0xAB};
  EXPECT_CALL(net, getMacAddr(_))
      .WillRepeatedly(DoAll(SetArrayArgument<0>(mac, mac + 6), Return(true)));

  sd.setName("My Device");

  mqtt.onInit();

  ASSERT_NE(mqtt.test_getPrefix(), nullptr);
  EXPECT_STREQ(mqtt.test_getPrefix(),
               "testowy_prefix/supla/devices/my-device-0405ab");

  char topicWrongPrefix[] = "this/is/test/prefix/channels/3/set/on";
  char topicMissingChannels[] =
      "testowy_prefix/supla/devices/my-device-0405ab/just_do_it/3/set/on";
  char topicWrongChannel[] =
      "testowy_prefix/supla/devices/my-device-0405ab/channels/3/set/on";
  char topic0setOn[] =
      "testowy_prefix/supla/devices/my-device-0405ab/channels/0/set/on";
  char topic1setOn[] =
      "testowy_prefix/supla/devices/my-device-0405ab/channels/1/set/on";
  char payload[] = "true";
  char payloadFalse[] = "false";

  EXPECT_FALSE(mqtt.processData(nullptr, nullptr));
  EXPECT_FALSE(mqtt.processData(nullptr, payload));
  EXPECT_FALSE(mqtt.processData(topicWrongPrefix, nullptr));
  EXPECT_FALSE(mqtt.processData(topicWrongPrefix, payload));
  EXPECT_FALSE(mqtt.processData(topicMissingChannels, payload));
  EXPECT_FALSE(mqtt.processData(topicWrongChannel, payload));

  EXPECT_CALL(el1, handleNewValueFromServer(_))
      .Times(1)
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(1, value->value[0]);
        EXPECT_EQ(0, value->value[1]);
        EXPECT_EQ(0, value->value[2]);
        EXPECT_EQ(0, value->value[3]);
        EXPECT_EQ(0, value->value[4]);
        EXPECT_EQ(0, value->value[5]);
        EXPECT_EQ(0, value->value[6]);
        EXPECT_EQ(0, value->value[7]);
        return 0;
      });

  EXPECT_CALL(el2, handleNewValueFromServer(_))
      .Times(1)
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(0, value->value[0]);
        EXPECT_EQ(0, value->value[1]);
        EXPECT_EQ(0, value->value[2]);
        EXPECT_EQ(0, value->value[3]);
        EXPECT_EQ(0, value->value[4]);
        EXPECT_EQ(0, value->value[5]);
        EXPECT_EQ(0, value->value[6]);
        EXPECT_EQ(0, value->value[7]);
        return 0;
      });
  EXPECT_TRUE(mqtt.processData(topic0setOn, payload));
  EXPECT_TRUE(mqtt.processData(topic1setOn, payloadFalse));
}

TEST_F(MqttProcessDataTests, rejectsOversizedAndUnterminatedInputs) {
  SuplaDeviceClass sd;
  MqttUT mqtt(&sd);
  ConfigMock config;
  EXPECT_CALL(config, init());
  NetworkMockWithMac net;
  ChannelElementMock element;
  element.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);

  EXPECT_CALL(config, getMqttPrefix(_)).WillOnce(Return(false));
  uint8_t mac[] = {1, 2, 3, 4, 5, 0xAB};
  EXPECT_CALL(net, getMacAddr(_))
      .WillRepeatedly(DoAll(SetArrayArgument<0>(mac, mac + 6), Return(true)));
  sd.setName("My Device");
  mqtt.onInit();

  const std::string topic = std::string(mqtt.test_getPrefix()) +
                            "/channels/0/set/on";
  EXPECT_CALL(element, handleNewValueFromServer(_)).Times(0);
  for (size_t length : {256, 300}) {
    const std::string oversizedTopic =
        topic + std::string(length - topic.size(), '/');
    EXPECT_FALSE(mqtt.processData(oversizedTopic.c_str(), "true"));
  }
  std::array<char, MAX_TOPIC_LEN> unterminatedTopic;
  unterminatedTopic.fill('x');
  EXPECT_FALSE(mqtt.processData(unterminatedTopic.data(), "true"));
  std::array<char, MQTT_MAX_PAYLOAD_LEN> unterminatedPayload;
  unterminatedPayload.fill('x');
  EXPECT_FALSE(mqtt.processData(topic.c_str(), unterminatedPayload.data()));
  const std::string oversizedPayload(MQTT_MAX_PAYLOAD_LEN, 'x');
  EXPECT_FALSE(mqtt.processData(topic.c_str(), oversizedPayload.c_str()));

  const std::string maxTopic = topic + std::string(255 - topic.size(), '/');
  EXPECT_TRUE(mqtt.processData(maxTopic.c_str(), "true"));
  const std::string maxPayload(MQTT_MAX_PAYLOAD_LEN - 1, 'x');
  const std::string actionTopic = std::string(mqtt.test_getPrefix()) +
                                  "/channels/0/execute_action";
  EXPECT_TRUE(mqtt.processData(actionTopic.c_str(), maxPayload.c_str()));
  testing::Mock::VerifyAndClearExpectations(&element);

  EXPECT_CALL(element, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(1, value->value[0]);
        return 0;
      });
  EXPECT_TRUE(mqtt.processData(topic.c_str(), "true"));
}

TEST_F(MqttProcessDataTests, relaySetOnTests) {
  SuplaDeviceClass sd;
  MqttUT mqtt(&sd);
  ConfigMock config;
  EXPECT_CALL(config, init());
  NetworkMockWithMac net;
  ChannelElementMock el1;

  el1.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);

  char cfgPrefix[] = "";

  EXPECT_CALL(config, getMqttPrefix(_))
      .WillOnce(DoAll(
          SetArrayArgument<0>(cfgPrefix, cfgPrefix + strlen(cfgPrefix) + 1),
          Return(true)));
  uint8_t mac[] = {1, 2, 3, 4, 5, 0xAB};
  EXPECT_CALL(net, getMacAddr(_))
      .WillRepeatedly(DoAll(SetArrayArgument<0>(mac, mac + 6), Return(true)));

  sd.setName("My Device");

  mqtt.onInit();

  ASSERT_NE(mqtt.test_getPrefix(), nullptr);
  EXPECT_STREQ(mqtt.test_getPrefix(), "supla/devices/my-device-0405ab");

  const char *topic = "supla/devices/my-device-0405ab/channels/0/set/on";
  const std::pair<const char *, int> commands[] = {
      {"true", 1}, {"1", 1}, {"YES", 1}, {"tRuE", 1},
      {"FALSE", 0}, {"0", 0}, {"No", 0},
      {"11", 0}, {"yes!", 0}, {"truest", 0}, {"", 0}};
  for (const auto &[payload, expected] : commands) {
    SCOPED_TRACE(payload);
    EXPECT_CALL(el1, handleNewValueFromServer(_))
        .WillOnce([expected](TSD_SuplaChannelNewValue *value) {
          EXPECT_EQ(expected, value->value[0]);
          for (int i = 1; i < 8; ++i) {
            EXPECT_EQ(0, value->value[i]);
          }
          return 0;
        });
    EXPECT_TRUE(mqtt.processData(topic, payload));
  }

  EXPECT_CALL(el1, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(0, value->value[0]);
        return 0;
      });
  mqtt.processRelayRequest("set/on", nullptr, &el1, el1.getChannel());

  EXPECT_CALL(el1, handleNewValueFromServer(_)).Times(0);
  const std::string prefix = "supla/devices/my-device-0405ab/channels/";
  for (const char *channel : {"abc", "0x", "-", "2147483648", "", "/0"}) {
    SCOPED_TRACE(channel);
    EXPECT_FALSE(mqtt.processData((prefix + channel + "/set/on").c_str(),
                                  "true"));
  }
}

TEST_F(MqttProcessDataTests, executeActionTests) {
  SuplaDeviceClass sd;
  MqttUT mqtt(&sd);
  ConfigMock config;
  EXPECT_CALL(config, init());
  NetworkMockWithMac net;
  ChannelElementMock el1;

  el1.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);

  char cfgPrefix[] = "";

  EXPECT_CALL(config, getMqttPrefix(_))
      .WillOnce(DoAll(
          SetArrayArgument<0>(cfgPrefix, cfgPrefix + strlen(cfgPrefix) + 1),
          Return(true)));
  uint8_t mac[] = {1, 2, 3, 4, 5, 0xAB};
  EXPECT_CALL(net, getMacAddr(_))
      .WillRepeatedly(DoAll(SetArrayArgument<0>(mac, mac + 6), Return(true)));

  sd.setName("My Device");

  mqtt.onInit();

  EXPECT_CALL(el1, handleNewValueFromServer(_))
      .Times(1)
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(1, value->value[0]);
        EXPECT_EQ(0, value->value[1]);
        EXPECT_EQ(0, value->value[2]);
        EXPECT_EQ(0, value->value[3]);
        EXPECT_EQ(0, value->value[4]);
        EXPECT_EQ(0, value->value[5]);
        EXPECT_EQ(0, value->value[6]);
        EXPECT_EQ(0, value->value[7]);
        return 0;
      });

  EXPECT_TRUE(mqtt.processData(
      "supla/devices/my-device-0405ab/channels/0/execute_action", "turn_on"));

  EXPECT_CALL(el1, handleNewValueFromServer(_))
      .Times(1)
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(0, value->value[0]);
        EXPECT_EQ(0, value->value[1]);
        EXPECT_EQ(0, value->value[2]);
        EXPECT_EQ(0, value->value[3]);
        EXPECT_EQ(0, value->value[4]);
        EXPECT_EQ(0, value->value[5]);
        EXPECT_EQ(0, value->value[6]);
        EXPECT_EQ(0, value->value[7]);
        return 0;
      });

  EXPECT_TRUE(mqtt.processData(
      "supla/devices/my-device-0405ab/channels/0/execute_action", "turn_Off"));

  EXPECT_CALL(el1, handleNewValueFromServer(_))
      .Times(1)
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(1, value->value[0]);
        EXPECT_EQ(0, value->value[1]);
        EXPECT_EQ(0, value->value[2]);
        EXPECT_EQ(0, value->value[3]);
        EXPECT_EQ(0, value->value[4]);
        EXPECT_EQ(0, value->value[5]);
        EXPECT_EQ(0, value->value[6]);
        EXPECT_EQ(0, value->value[7]);
        return 0;
      });

  EXPECT_TRUE(mqtt.processData(
      "supla/devices/my-device-0405ab/channels/0/execute_action", "toggle"));

  EXPECT_CALL(el1, handleNewValueFromServer(_))
      .Times(1)
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(0, value->value[0]);
        EXPECT_EQ(0, value->value[1]);
        EXPECT_EQ(0, value->value[2]);
        EXPECT_EQ(0, value->value[3]);
        EXPECT_EQ(0, value->value[4]);
        EXPECT_EQ(0, value->value[5]);
        EXPECT_EQ(0, value->value[6]);
        EXPECT_EQ(0, value->value[7]);
        return 0;
      });

  Supla::RegisterDevice::getChannelValuePtr(0)[0] = 1;
  EXPECT_TRUE(mqtt.processData(
      "supla/devices/my-device-0405ab/channels/0/execute_action", "toGGle"));

  // invalid payload - no reaction
  EXPECT_TRUE(mqtt.processData(
      "supla/devices/my-device-0405ab/channels/0/execute_action",
      "land_on_mars"));
}
