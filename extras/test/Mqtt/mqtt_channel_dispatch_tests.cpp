// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <SuplaDevice.h>
#include <arduino_mock.h>
#include <channel_element_mock.h>
#include <config_mock.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <network_with_mac_mock.h>
#include <output_mock.h>
#include <simple_time.h>
#include <supla/actions.h>
#include <supla/at_channel.h>
#include <supla/control/hvac_base.h>
#include <supla/control/lighting_pwm_base.h>
#include <supla/control/relay_roller_shutter_pair.h>
#include <supla/device/register_device.h>
#include <supla/protocol/mqtt.h>
#include <supla/sensor/electricity_meter.h>
#include <supla/sensor/therm_hygro_meter.h>
#include <supla/sensor/thermometer.h>
#include <supla/sensor/virtual_impulse_counter.h>
#include <supla/tools.h>

#include <array>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "../doubles/mqtt_mock.h"

using ::testing::_;
using ::testing::AllOf;
using ::testing::AtLeast;
using ::testing::DoAll;
using ::testing::HasSubstr;
using ::testing::NiceMock;
using ::testing::Not;
using ::testing::Return;
using ::testing::SetArrayArgument;
using ::testing::StrEq;
using ::testing::StrictMock;

namespace {

constexpr char kCfgPrefix[] = "prefix";
constexpr uint8_t kMac[] = {1, 2, 3, 4, 5, 0xAB};
constexpr char kExpectedPrefix[] = "prefix/supla/devices/my-device-0405ab";
constexpr char kExpectedObjectPrefix[] = "000000000000";

class MqttChannelDispatchTests : public ::testing::Test {
 protected:
  void SetUp() override {
    Supla::Channel::resetToDefaults();
  }

  void TearDown() override {
    Supla::Channel::resetToDefaults();
  }
};

class MqttTestMock : public MqttMock {
 public:
  explicit MqttTestMock(SuplaDeviceClass *sdc) : MqttMock(sdc) {
  }

  using Supla::Protocol::Mqtt::processConfigChanges;
  using Supla::Protocol::Mqtt::publishChannelAvailability;
  using Supla::Protocol::Mqtt::publishChannelSetup;
  using Supla::Protocol::Mqtt::publishDeviceStatus;
  using Supla::Protocol::Mqtt::publishHADiscovery;
  using Supla::Protocol::Mqtt::resetChannelAvailabilityCache;

  void test_setDisconnected() {
    connected = false;
  }

  void test_setChannelsCount(uint16_t count) {
    channelsCount = count;
  }
};

void initMqtt(SuplaDeviceClass &sd,
              Supla::Protocol::Mqtt &mqtt,
              const char *cfgPrefix = kCfgPrefix) {
  ConfigMock config;
  EXPECT_CALL(config, init());

  NetworkMockWithMac net;
  EXPECT_CALL(config, getMqttPrefix(_))
      .WillOnce(DoAll(
          SetArrayArgument<0>(cfgPrefix, cfgPrefix + strlen(cfgPrefix) + 1),
          Return(true)));
  EXPECT_CALL(net, getMacAddr(_))
      .WillRepeatedly(DoAll(SetArrayArgument<0>(kMac, kMac + 6), Return(true)));

  sd.setName("My Device");

  mqtt.onInit();
}

std::string expectedChannelTopic(int channel, const char *suffix) {
  return std::string(kExpectedPrefix) + "/channels/" + std::to_string(channel) +
         "/" + suffix;
}

constexpr std::array<int, 3> kDimmerActionCodes = {
    RGBW_COMMAND_TURN_ON_DIMMER,
    RGBW_COMMAND_TURN_OFF_DIMMER,
    RGBW_COMMAND_TOGGLE_DIMMER,
};
constexpr std::array<int, 3> kRgbActionCodes = {
    RGBW_COMMAND_TURN_ON_RGB,
    RGBW_COMMAND_TURN_OFF_RGB,
    RGBW_COMMAND_TOGGLE_RGB,
};

void expectLightActions(MqttTestMock &mqtt,
                        ChannelElementMock &light,
                        const char *topicSuffix,
                        const std::array<int, 3> &commandCodes) {
  const int channel = light.getChannelNumber();
  const std::string topic = expectedChannelTopic(channel, topicSuffix);
  constexpr std::array<const char *, 3> actions = {
      "TURN_ON", "TURN_OFF", "TOGGLE"};

  for (size_t i = 0; i < actions.size(); ++i) {
    SCOPED_TRACE(actions[i]);
    const int expectedCode = commandCodes[i];
    EXPECT_CALL(light, handleNewValueFromServer(_))
        .WillOnce([channel, expectedCode](TSD_SuplaChannelNewValue *value) {
          EXPECT_EQ(channel, value->ChannelNumber);
          EXPECT_EQ(expectedCode, value->value[6]);
          return 0;
        });
    EXPECT_TRUE(mqtt.processData(topic.c_str(), actions[i]));
    EXPECT_TRUE(testing::Mock::VerifyAndClearExpectations(&light));
  }
}

std::string expectedDiscoveryTopic(const char *type,
                                   int channel,
                                   int subId = 0) {
  return std::string("homeassistant/") + type + "/supla/" +
         kExpectedObjectPrefix + "_" + std::to_string(channel) + "_" +
         std::to_string(subId) + "/config";
}

void expectEmptyDiscovery(MqttTestMock &mqtt, const char *type, int channel,
                          int subId = 0) {
  EXPECT_CALL(
      mqtt,
      publishTest(
          StrEq(expectedDiscoveryTopic(type, channel, subId)), StrEq(""), 0,
          true));
}

void expectRelayDiscoveryCleanup(MqttTestMock &mqtt, int channel,
                                 const char *currentType,
                                 bool keepButton = false) {
  for (const char *type : {"cover", "light", "switch"}) {
    if (currentType == nullptr || strcmp(type, currentType) != 0) {
      expectEmptyDiscovery(mqtt, type, channel);
    }
  }
  if (!keepButton) {
    expectEmptyDiscovery(mqtt, "button", channel, 1);
  }
}

void expectEmptyState(MqttTestMock &mqtt, int channel, const char *suffix) {
  EXPECT_CALL(
      mqtt,
      publishTest(
          StrEq(expectedChannelTopic(channel, suffix)), StrEq(""), 0, true));
}

nlohmann::json baseDiscoveryPayload(int channel) {
  nlohmann::json payload{
      {"~",
       std::string(kExpectedPrefix) + "/channels/" + std::to_string(channel)},
      {"dev",
       {{"ids", "my-device-0405ab"},
        {"mf", "Unknown"},
        {"name", "My Device"},
        {"sw", ""}}},
  };
  payload["avty"] = nlohmann::json::array(
      {{{"t", std::string(kExpectedPrefix) + "/state/connected"},
        {"pl_avail", "true"},
        {"pl_not_avail", "false"}},
       {{"t",
         std::string(kExpectedPrefix) + "/channels/" + std::to_string(channel) +
             "/state/available"},
        {"pl_avail", "true"},
        {"pl_not_avail", "false"}}});
  payload["avty_mode"] = "all";
  return payload;
}

nlohmann::json sleepingDiscoveryPayload(int channel) {
  auto payload = baseDiscoveryPayload(channel);
  payload["avty"] = nlohmann::json::array(
      {{{"t",
         std::string(kExpectedPrefix) + "/channels/" + std::to_string(channel) +
             "/state/available"},
        {"pl_avail", "true"},
        {"pl_not_avail", "false"}}});
  payload.erase("avty_mode");
  return payload;
}

std::string jsonToString(const nlohmann::json &value);

std::string jsonToString(const nlohmann::json &value) {
  return value.dump();
}

std::optional<std::string> jsonFirstDiff(const nlohmann::json &expected,
                                         const nlohmann::json &actual,
                                         const std::string &path = "$") {
  if (expected.is_object() && actual.is_object()) {
    for (auto it = expected.begin(); it != expected.end(); ++it) {
      const auto &key = it.key();
      if (!actual.contains(key)) {
        return path + "." + key + " missing in actual";
      }
      auto diff = jsonFirstDiff(it.value(), actual.at(key), path + "." + key);
      if (diff.has_value()) {
        return diff;
      }
    }
    for (auto it = actual.begin(); it != actual.end(); ++it) {
      const auto &key = it.key();
      if (!expected.contains(key)) {
        return path + "." + key + " unexpected in actual";
      }
    }
    return std::nullopt;
  }

  if (expected.is_array() && actual.is_array()) {
    if (expected.size() != actual.size()) {
      return path + " size mismatch expected " +
             std::to_string(expected.size()) + " actual " +
             std::to_string(actual.size());
    }
    for (size_t i = 0; i < expected.size(); i++) {
      auto diff = jsonFirstDiff(
          expected.at(i), actual.at(i), path + "[" + std::to_string(i) + "]");
      if (diff.has_value()) {
        return diff;
      }
    }
    return std::nullopt;
  }

  if (expected == actual) {
    return std::nullopt;
  }

  if (expected.is_null() != actual.is_null() ||
      expected.is_string() != actual.is_string() ||
      expected.is_boolean() != actual.is_boolean() ||
      expected.is_number() != actual.is_number() ||
      expected.is_array() != actual.is_array() ||
      expected.is_object() != actual.is_object()) {
    return path + " type mismatch expected " + jsonToString(expected) +
           " actual " + jsonToString(actual);
  }

  return path + " expected " + jsonToString(expected) + " actual " +
         jsonToString(actual);
}

class JsonEqMatcher {
 public:
  explicit JsonEqMatcher(std::string expected_json)
      : expected_json_(std::move(expected_json)) {
  }

  bool MatchAndExplain(const std::string &arg,
                       ::testing::MatchResultListener *listener) const {
    try {
      auto actual = nlohmann::json::parse(arg);
      auto expected = nlohmann::json::parse(expected_json_);
      auto diff = jsonFirstDiff(expected, actual);
      if (!diff.has_value()) {
        return true;
      }
      *listener << diff.value();
      return false;
    } catch (const std::exception &e) {
      *listener << "json parse failed: " << e.what();
      return false;
    }
  }

  void DescribeTo(std::ostream *os) const {
    *os << "JSON payload matches expected discovery payload";
  }

  void DescribeNegationTo(std::ostream *os) const {
    *os << "JSON payload differs from expected discovery payload";
  }

 private:
  std::string expected_json_;
};

inline ::testing::PolymorphicMatcher<JsonEqMatcher> JsonEq(
    std::string expected_json) {
  return ::testing::MakePolymorphicMatcher(
      JsonEqMatcher(std::move(expected_json)));
}

void configureRelay(Supla::Channel *ch, uint32_t defaultFunction) {
  ch->setType(SUPLA_CHANNELTYPE_RELAY);
  ch->setDefaultFunction(defaultFunction);
}

void configureRollerRelay(Supla::Channel *ch, uint32_t defaultFunction) {
  ch->setType(SUPLA_CHANNELTYPE_RELAY);
  ch->setDefaultFunction(defaultFunction);
  ch->setFuncList(SUPLA_BIT_FUNC_CONTROLLINGTHEROLLERSHUTTER);
}

}  // namespace

TEST_F(MqttChannelDispatchTests, PublishesImpulseCounterStateAndDiscovery) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  Supla::Sensor::VirtualImpulseCounter counter;
  mqtt.test_setChannelsCount(255);
  const int channel = counter.getChannelNumber();
  counter.setCounter(1);
  ASSERT_TRUE(counter.setImpulsesPerUnit(600));

  const auto valueTopic = expectedChannelTopic(channel, "state/value");
  const auto discoveryTopic = expectedDiscoveryTopic("sensor", channel, 0);
  EXPECT_CALL(mqtt, publishTest(StrEq(valueTopic), StrEq("0.001"), 0, true));
  mqtt.publishChannelState(channel);

  EXPECT_CALL(mqtt,
              publishTest(StrEq(discoveryTopic),
                          AllOf(HasSubstr("\"dev\":{"),
                                HasSubstr("\"dev_cla\":\"water\""),
                                HasSubstr("\"unit_of_meas\":\"m³\""),
                                HasSubstr("\"stat_cla\":\"total_increasing\"")),
                          0,
                          true));
  mqtt.publishHADiscovery(channel);

  ASSERT_TRUE(counter.setCustomUnit("gal"));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(discoveryTopic),
                          AllOf(HasSubstr("\"unit_of_meas\":\"gal\""),
                                Not(HasSubstr("\"dev_cla\""))),
                          0,
                          true));
  mqtt.publishHADiscovery(channel);

  counter.getChannel()->setValidityTimeSec(123);
  EXPECT_CALL(mqtt, publishTest(StrEq(valueTopic), StrEq("0.001"), 0, false));
  mqtt.publishChannelState(channel);
  EXPECT_CALL(mqtt, publishTest(StrEq(discoveryTopic),
                                HasSubstr("\"expire_after\":123"), 0, true));
  mqtt.publishHADiscovery(channel);

  counter.getChannel()->setStateOnlineAndNotAvailable();
  EXPECT_CALL(mqtt, publishTest(StrEq(valueTopic), StrEq(""), 0, true));
  EXPECT_CALL(mqtt, publishTest(StrEq(discoveryTopic), StrEq(""), 0, true));
  mqtt.publishChannelState(channel);
  mqtt.publishHADiscovery(channel);
}

TEST_F(MqttChannelDispatchTests, ImpulseCounterDiscoveryEncodesJsonStrings) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt, "site\"\\");
  const char name[] = "Licznik \"garaż\"\\\t";
  const char version[] = "1\"\\\n";
  sd.setName(name);
  sd.setSwVersion(version);

  Supla::Sensor::VirtualImpulseCounter counter;
  ASSERT_TRUE(counter.setCustomUnit("\"\\m³"));
  mqtt.test_setChannelsCount(255);
  const int channel = counter.getChannelNumber();
  const std::string prefix = mqtt.getPrefix();
  const auto topic = expectedDiscoveryTopic("sensor", channel, 0);
  EXPECT_CALL(mqtt, publishTest(StrEq(topic), _, 0, true))
      .WillOnce([&](const std::string &,
                    const std::string &payload, int, bool) {
        auto config = nlohmann::json::parse(payload, nullptr, false);
        ASSERT_FALSE(config.is_discarded());
        EXPECT_EQ(config["dev"]["name"], name);
        EXPECT_EQ(config["dev"]["sw"], version);
        EXPECT_EQ(config["unit_of_meas"], "\"\\m³");
        const auto channelTopic = prefix + "/channels/" +
                                  std::to_string(channel);
        EXPECT_EQ(config["~"], channelTopic);
        ASSERT_EQ(config["avty"].size(), 2);
        EXPECT_EQ(config["avty"][0]["t"], prefix + "/state/connected");
        EXPECT_EQ(config["avty"][1]["t"], channelTopic + "/state/available");
      });
  mqtt.publishHADiscovery(channel);
}

TEST_F(MqttChannelDispatchTests, DiscoveryEscapesSharedDeviceAndTopicFields) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt, "site\"\\");
  const char name[] = "Światło \"salon\"\\\t";
  const char version[] = "1\\\n";
  sd.setName(name);
  sd.setSwVersion(version);
  mqtt.test_setChannelsCount(255);

  ChannelElementMock light;
  light.getChannel()->setType(SUPLA_CHANNELTYPE_DIMMERANDRGBLED);
  light.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_DIMMER_CCT);
  const int number = light.getChannelNumber();
  const std::string prefix = mqtt.getPrefix();
  const auto channelPath = prefix + "/channels/" + std::to_string(number);
  const auto topic = expectedDiscoveryTopic("light", number, 0);

  Supla::RegisterDevice::removeFlags(SUPLA_DEVICE_FLAG_SLEEP_MODE_ENABLED);
  for (bool sleeping : {false, true}) {
    if (sleeping) {
      Supla::RegisterDevice::addFlags(SUPLA_DEVICE_FLAG_SLEEP_MODE_ENABLED);
    }
    EXPECT_CALL(mqtt, publishTest(StrEq(topic), _, 0, true))
        .WillOnce([&](const std::string &,
                      const std::string &value,
                      int, bool) {
          auto payload = nlohmann::json::parse(value, nullptr, false);
          ASSERT_FALSE(payload.is_discarded());
          EXPECT_EQ(payload.at("dev").at("name"), name);
          EXPECT_EQ(payload.at("dev").at("sw"), version);
          EXPECT_EQ(payload.at("~").get<std::string>(), channelPath);
          auto availability = payload.at("avty");
          ASSERT_EQ(availability.size(), sleeping ? 1U : 2U);
          EXPECT_EQ(availability.back().at("t").get<std::string>(),
                    channelPath + "/state/available");
          EXPECT_EQ(payload.contains("avty_mode"), !sleeping);
          if (!sleeping) {
            EXPECT_EQ(availability.front().at("t").get<std::string>(),
                      prefix + "/state/connected");
            EXPECT_EQ(payload.at("avty_mode"), "all");
          }
          EXPECT_FALSE(payload.contains("expire_after"));
          EXPECT_EQ(payload.at("color_temp_kelvin"), true);
        });
    mqtt.publishHADiscovery(number);
  }
  Supla::RegisterDevice::removeFlags(SUPLA_DEVICE_FLAG_SLEEP_MODE_ENABLED);
}

TEST_F(MqttChannelDispatchTests, publishDeviceStatusCoversDeviceStateTopics) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(std::string(kExpectedPrefix) + "/state/connected"),
                  StrEq("true"),
                  0,
                  true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(std::string(kExpectedPrefix) + "/state/mac"),
                          StrEq(""),
                          0,
                          false));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(std::string(kExpectedPrefix) + "/state/ip"),
                          StrEq("0.0.0.0"),
                          0,
                          false));
  EXPECT_CALL(
      mqtt,
      publishTest(
          StrEq(std::string(kExpectedPrefix) + "/state/uptime"), _, 0, false));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(std::string(kExpectedPrefix) +
                                "/state/connection_uptime"),
                          _,
                          0,
                          false));
  {
    MqttDocumentationScenario scenario(
        mqtt.documentationRecorder(),
        {"device.state",
         "Device availability and connection state topics",
         "device",
         "",
         "public",
         -1,
         kExpectedPrefix});
    mqtt.publishDeviceStatus(true);
  }
}

TEST_F(MqttChannelDispatchTests, publishDeviceStatusCoversWifiSignalTopics) {
  ConfigMock config;
  EXPECT_CALL(config, init());

  NetworkMockWithMac net;
  net.setWifiState(-67, 73);
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);

  EXPECT_CALL(config, getMqttPrefix(_))
      .WillOnce(DoAll(
          SetArrayArgument<0>(kCfgPrefix, kCfgPrefix + strlen(kCfgPrefix) + 1),
          Return(true)));
  EXPECT_CALL(net, getMacAddr(_))
      .WillRepeatedly(DoAll(SetArrayArgument<0>(kMac, kMac + 6), Return(true)));

  sd.setName("My Device");
  mqtt.onInit();
  mqtt.test_setChannelsCount(255);

  EXPECT_CALL(
      mqtt,
      publishTest(
          StrEq(std::string(kExpectedPrefix) + "/state/uptime"), _, 0, false));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(std::string(kExpectedPrefix) +
                                "/state/connection_uptime"),
                          _,
                          0,
                          false));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(std::string(kExpectedPrefix) + "/state/rssi"),
                          StrEq("-67"),
                          0,
                          false));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(std::string(kExpectedPrefix) +
                                "/state/wifi_signal_strength"),
                          StrEq("73"),
                          0,
                          false));

  {
    MqttDocumentationScenario scenario(mqtt.documentationRecorder(),
                                       {"device.wifi_signal",
                                        "Wi-Fi signal diagnostic topics",
                                        "device",
                                        "",
                                        "public",
                                        -1,
                                        kExpectedPrefix});
    mqtt.publishDeviceStatus(false);
  }
}

TEST_F(MqttChannelDispatchTests, PublishesPerChannelAvailabilityForAllStates) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock channel;
  channel.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);
  mqtt.test_setChannelsCount(255);
  const int channelNumber = channel.getChannelNumber();

  MqttDocumentationScenario documentationScenario(
      mqtt.documentationRecorder(),
      {"channel.availability",
       "Per-channel MQTT availability",
       "channel",
       "",
       "public",
       channelNumber,
       kExpectedPrefix});

  const auto expectAvailability = [&](const char *payload) {
    EXPECT_CALL(mqtt,
                publishTest(StrEq(expectedChannelTopic(channelNumber,
                                                       "state/available")),
                            StrEq(payload),
                            0,
                            true));
    mqtt.publishChannelAvailability(channelNumber, true);
  };

  channel.getChannel()->setStateOnline();
  expectAvailability("true");
  channel.getChannel()->setStateOffline();
  expectAvailability("false");
  channel.getChannel()->setStateOfflineRemoteWakeupNotSupported();
  expectAvailability("false");
  channel.getChannel()->setStateFirmwareUpdateOngoing();
  expectAvailability("true");
  channel.getChannel()->setStateOnlineAndNotAvailable();
  expectAvailability("false");
}

TEST_F(MqttChannelDispatchTests,
       AvailabilityCacheSuppressesValueDuplicatesAndResetsOnReconnect) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock channel;
  channel.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);
  mqtt.test_setChannelsCount(255);
  const int channelNumber = channel.getChannelNumber();

  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(channelNumber, "state/available")),
                  StrEq("true"),
                  0,
                  true));
  mqtt.publishChannelAvailability(channelNumber);
  EXPECT_CALL(mqtt, publishTest(_, _, _, _)).Times(0);
  mqtt.publishChannelAvailability(channelNumber);

  mqtt.resetChannelAvailabilityCache();
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(channelNumber, "state/available")),
                  StrEq("true"),
                  0,
                  true));
  mqtt.publishChannelAvailability(channelNumber);
}

TEST_F(MqttChannelDispatchTests,
       OfflineChannelPublishesAvailabilityWithoutRepublishingState) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock channel;
  channel.getChannel()->setType(SUPLA_CHANNELTYPE_THERMOMETER);
  channel.getChannel()->setNewValue(21.0);
  channel.getChannel()->setStateOffline();
  mqtt.test_setChannelsCount(255);
  mqtt.setRegisteredAndReady();

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(channel.getChannelNumber(),
                                                     "state/available")),
                          StrEq("false"),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(channel.getChannelNumber(),
                                                     "state/temperature")),
                          _,
                          _,
                          _))
      .Times(0);

  mqtt.sendChannelValueChanged(channel.getChannelNumber(),
                               nullptr,
                               SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE,
                               0);
}

TEST_F(MqttChannelDispatchTests,
       SleepingDiscoveryUsesChannelAvailabilityAndConfiguredValidity) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  Supla::RegisterDevice::addFlags(SUPLA_DEVICE_FLAG_SLEEP_MODE_ENABLED);

  ChannelElementMock thermometer;
  thermometer.getChannel()->setType(SUPLA_CHANNELTYPE_THERMOMETER);
  thermometer.getChannel()->setValidityTimeSec(123);
  mqtt.test_setChannelsCount(255);

  auto payload = sleepingDiscoveryPayload(thermometer.getChannelNumber());
  payload["name"] = std::string("#") +
                    std::to_string(thermometer.getChannelNumber()) +
                    " Temperature";
  payload["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix + "_" +
                       std::to_string(thermometer.getChannelNumber()) + "_0";
  payload["dev_cla"] = "temperature";
  payload["unit_of_meas"] = "°C";
  payload["stat_cla"] = "measurement";
  payload["expire_after"] = 123;
  payload["qos"] = 0;
  payload["ret"] = false;
  payload["opt"] = false;
  payload["stat_t"] = "~/state/temperature";

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "sensor", thermometer.getChannelNumber(), 0)),
                          JsonEq(jsonToString(payload)),
                          0,
                          true));
  mqtt.publishHADiscovery(thermometer.getChannelNumber());

  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(thermometer.getChannelNumber(),
                                             "state/temperature")),
                  StrEq("21.00"),
                  0,
                  false));
  thermometer.getChannel()->setNewValue(21.0);
  mqtt.publishChannelState(thermometer.getChannelNumber());
}

TEST_F(MqttChannelDispatchTests,
       SleepingChannelOnAwakeDeviceUsesBothAvailabilitySources) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  Supla::RegisterDevice::removeFlags(SUPLA_DEVICE_FLAG_SLEEP_MODE_ENABLED);

  ChannelElementMock thermometer;
  thermometer.getChannel()->setType(SUPLA_CHANNELTYPE_THERMOMETER);
  thermometer.getChannel()->setValidityTimeSec(123);
  thermometer.getChannel()->setNewValue(21.0);
  mqtt.test_setChannelsCount(255);

  auto payload = baseDiscoveryPayload(thermometer.getChannelNumber());
  payload["name"] = std::string("#") +
                    std::to_string(thermometer.getChannelNumber()) +
                    " Temperature";
  payload["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix + "_" +
                       std::to_string(thermometer.getChannelNumber()) + "_0";
  payload["dev_cla"] = "temperature";
  payload["unit_of_meas"] = "°C";
  payload["stat_cla"] = "measurement";
  payload["expire_after"] = 123;
  payload["qos"] = 0;
  payload["ret"] = false;
  payload["opt"] = false;
  payload["stat_t"] = "~/state/temperature";

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "sensor", thermometer.getChannelNumber(), 0)),
                          JsonEq(jsonToString(payload)),
                          0,
                          true));
  mqtt.publishHADiscovery(thermometer.getChannelNumber());

  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(thermometer.getChannelNumber(),
                                             "state/temperature")),
                  StrEq("21.00"),
                  0,
                  false));
  mqtt.publishChannelState(thermometer.getChannelNumber());
}

TEST_F(MqttChannelDispatchTests,
       SleepingSetupRepublishesIdenticalStateOnEveryConnection) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  Supla::RegisterDevice::addFlags(SUPLA_DEVICE_FLAG_SLEEP_MODE_ENABLED);

  ChannelElementMock thermometer;
  thermometer.getChannel()->setType(SUPLA_CHANNELTYPE_THERMOMETER);
  thermometer.getChannel()->setValidityTimeSec(456);
  thermometer.getChannel()->setNewValue(18.5);
  mqtt.test_setChannelsCount(255);

  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(thermometer.getChannelNumber(),
                                             "state/available")),
                  StrEq("true"),
                  0,
                  true))
      .Times(2);
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "sensor", thermometer.getChannelNumber(), 0)),
                          Not(StrEq("")),
                          0,
                          true))
      .Times(2);
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(thermometer.getChannelNumber(),
                                             "state/temperature")),
                  StrEq("18.50"),
                  0,
                  false))
      .Times(2);

  mqtt.publishChannelSetup(thermometer.getChannelNumber());
  mqtt.publishChannelSetup(thermometer.getChannelNumber());
}

TEST_F(MqttChannelDispatchTests, HumidityOnlyAndInvalidComponents) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  ChannelElementMock sensor;
  auto channel = sensor.getChannel();
  channel->setType(SUPLA_CHANNELTYPE_HUMIDITYSENSOR);
  channel->setDefaultFunction(SUPLA_CHANNELFNC_HUMIDITY);
  const int number = sensor.getChannelNumber();
  mqtt.test_setChannelsCount(255);
  EXPECT_CALL(mqtt, publishTest(StrEq(expectedDiscoveryTopic("sensor", number,
                                                            0)),
                                HasSubstr("state/humidity"), 0, true));
  mqtt.publishHADiscovery(number);
  const auto humidity = expectedChannelTopic(number, "state/humidity");
  const auto temperature = expectedChannelTopic(number, "state/temperature");
  EXPECT_CALL(mqtt, publishTest(StrEq(humidity), StrEq("0.00"), 0, true));
  channel->setNewValue(-275.0, 0.0);
  mqtt.publishChannelState(number);
  expectEmptyState(mqtt, number, "state/humidity");
  channel->setNewValue(-275.0, -1.0);
  mqtt.publishChannelState(number);

  channel->setType(SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR);
  channel->setDefaultFunction(SUPLA_CHANNELFNC_HUMIDITYANDTEMPERATURE);
  expectEmptyState(mqtt, number, "state/temperature");
  EXPECT_CALL(mqtt, publishTest(StrEq(humidity), StrEq("23.50"), 0, true));
  channel->setNewValue(-275.0, 23.5);
  mqtt.publishChannelState(number);
  EXPECT_CALL(mqtt, publishTest(StrEq(temperature), StrEq("20.00"), 0, true));
  expectEmptyState(mqtt, number, "state/humidity");
  channel->setNewValue(20.0, 101.0);
  mqtt.publishChannelState(number);
  expectEmptyState(mqtt, number, "state/temperature");
  expectEmptyState(mqtt, number, "state/humidity");
  channel->setStateOnlineAndNotAvailable();
  mqtt.publishChannelState(number);
  channel->setNewValue(20.0, 55.0);
  channel->setStateFirmwareUpdateOngoing();
  EXPECT_CALL(mqtt, publishTest(StrEq(temperature), StrEq("20.00"), 0, true));
  EXPECT_CALL(mqtt, publishTest(StrEq(humidity), StrEq("55.00"), 0, true));
  mqtt.publishChannelState(number);
}

TEST_F(MqttChannelDispatchTests,
       SleepingHumidityAndBinarySensorUseValidityAndNonRetainedState) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  Supla::RegisterDevice::addFlags(SUPLA_DEVICE_FLAG_SLEEP_MODE_ENABLED);

  ChannelElementMock humidity;
  humidity.getChannel()->setType(SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR);
  humidity.getChannel()->setValidityTimeSec(789);

  ChannelElementMock binary;
  binary.getChannel()->setType(SUPLA_CHANNELTYPE_BINARYSENSOR);
  binary.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_BINARY_SENSOR);
  binary.getChannel()->setValidityTimeSec(14 * 60 * 60);
  binary.getChannel()->setNewValue(true);
  mqtt.test_setChannelsCount(255);

  const auto expectExpiringDiscovery = [&](const char *type,
                                           int channelNumber,
                                           int subId,
                                           uint32_t validityTimeSec) {
    EXPECT_CALL(
        mqtt,
        publishTest(StrEq(expectedDiscoveryTopic(type, channelNumber, subId)),
                    AllOf(HasSubstr("\"avty\""),
                          HasSubstr("\"expire_after\":" +
                                    std::to_string(validityTimeSec)),
                          Not(HasSubstr("state/connected"))),
                    0,
                    true));
  };
  expectExpiringDiscovery("sensor", humidity.getChannelNumber(), 0, 789);
  expectExpiringDiscovery("sensor", humidity.getChannelNumber(), 1, 789);
  expectExpiringDiscovery(
      "binary_sensor", binary.getChannelNumber(), 0, 14 * 60 * 60);
  mqtt.publishHADiscovery(humidity.getChannelNumber());
  mqtt.publishHADiscovery(binary.getChannelNumber());

  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(humidity.getChannelNumber(),
                                             "state/temperature")),
                  _,
                  0,
                  false));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              humidity.getChannelNumber(), "state/humidity")),
                          _,
                          0,
                          false));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(binary.getChannelNumber(),
                                                     "state")),
                          StrEq("ON"),
                          0,
                          false));
  humidity.getChannel()->setNewValue(19.0, 44.0);
  mqtt.publishChannelState(humidity.getChannelNumber());
  // Sleeping devices rely on expiration and never write retained state.
  humidity.getChannel()->setNewValue(-275.0, -1.0);
  mqtt.publishChannelState(humidity.getChannelNumber());
  mqtt.publishChannelState(binary.getChannelNumber());
}

TEST_F(MqttChannelDispatchTests,
       OnlineButUnavailableTransitionRemovesAndRestoresDiscovery) {
  SuplaDeviceClass sd;
  NiceMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  Supla::Control::RelayRollerShutterPair pair(1, 2);
  pair.getSecondaryChannel()->setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);
  const int channelNumber = pair.getSecondaryChannelNumber();
  mqtt.test_setChannelsCount(channelNumber + 1);
  mqtt.setRegisteredAndReady();

  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(channelNumber, "state/available")),
                  StrEq("true"),
                  0,
                  true));
  mqtt.publishChannelAvailability(channelNumber, true);

  pair.getSecondaryChannel()->setStateOnlineAndNotAvailable();
  EXPECT_CALL(
      mqtt,
      publishTest(
          Not(StrEq(expectedChannelTopic(channelNumber, "state/available"))),
          _,
          _,
          _))
      .Times(testing::AnyNumber());
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(channelNumber, "state/available")),
                  StrEq("false"),
                  0,
                  true));
  EXPECT_CALL(
      mqtt,
      unsubscribeTest(StrEq(expectedChannelTopic(channelNumber, "set/on"))));
  EXPECT_CALL(mqtt,
              unsubscribeTest(StrEq(expectedChannelTopic(
                  channelNumber, "set/closing_percentage"))));
  EXPECT_CALL(
      mqtt,
      unsubscribeTest(StrEq(expectedChannelTopic(channelNumber, "set/tilt"))));
  EXPECT_CALL(mqtt,
              unsubscribeTest(StrEq(
                  expectedChannelTopic(channelNumber, "execute_action"))));
  mqtt.sendChannelValueChanged(
      channelNumber,
      nullptr,
      SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE_BUT_NOT_AVAILABLE,
      0);
  testing::Mock::VerifyAndClearExpectations(&mqtt);

  pair.getSecondaryChannel()->setStateOnline();
  expectRelayDiscoveryCleanup(mqtt, channelNumber, "switch");
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(channelNumber, "state/available")),
                  StrEq("true"),
                  0,
                  true));
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedDiscoveryTopic("switch", channelNumber, 0)),
                  Not(StrEq("")),
                  0,
                  true));
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(channelNumber, "state/on")),
                  StrEq("false"),
                  0,
                  true));
  EXPECT_CALL(
      mqtt,
      subscribeTest(StrEq(expectedChannelTopic(channelNumber, "set/on")), _));
  EXPECT_CALL(
      mqtt,
      subscribeTest(
          StrEq(expectedChannelTopic(channelNumber, "execute_action")), _));
  mqtt.sendChannelValueChanged(
      channelNumber, nullptr, SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE, 0);
}

TEST_F(MqttChannelDispatchTests, PublishesSecondaryThermometerByChannelNumber) {
  class ThermometerWithSecondaryChannel : public Supla::ChannelElement {
   public:
    Supla::Channel *getSecondaryChannel() override { return &secondary; }
    const Supla::Channel *getSecondaryChannel() const override {
      return &secondary;
    }

   private:
    Supla::Channel secondary;
  };

  SuplaDeviceClass sd;
  ThermometerWithSecondaryChannel element;
  auto channel = element.getSecondaryChannel();
  channel->setType(SUPLA_CHANNELTYPE_THERMOMETER);
  channel->setDefaultFunction(SUPLA_CHANNELFNC_THERMOMETER);
  channel->setNewValue(21.5);
  const int number = channel->getChannelNumber();
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(number,
                                                     "state/temperature")),
                          StrEq("21.50"),
                          0,
                          true));
  mqtt.publishChannelState(number);

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic("sensor", number, 0)),
                          _,
                          0,
                          true))
      .WillOnce([&](const std::string &, const std::string &value, int, bool) {
        const auto json = nlohmann::json::parse(value);
        EXPECT_EQ(std::string(kExpectedPrefix) + "/channels/" +
                      std::to_string(number),
                  json.at("~").get<std::string>());
        EXPECT_EQ("~/state/temperature", json.at("stat_t").get<std::string>());
      });
  mqtt.publishHADiscovery(number);
}

TEST_F(MqttChannelDispatchTests, publishChannelStateCoversBasicTypes) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock relay;
  configureRelay(relay.getChannel(), SUPLA_CHANNELFNC_POWERSWITCH);
  relay.getChannel()->setNewValue(true);

  ChannelElementMock lightRelay;
  configureRelay(lightRelay.getChannel(), SUPLA_CHANNELFNC_LIGHTSWITCH);
  lightRelay.getChannel()->setNewValue(false);

  ChannelElementMock roller;
  configureRollerRelay(roller.getChannel(),
                       SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);

  TDSC_RollerShutterValue rollerValue = {};
  rollerValue.position = 33;
  roller.getChannel()->setNewValue(rollerValue);

  ChannelElementMock thermometer;
  thermometer.getChannel()->setType(SUPLA_CHANNELTYPE_THERMOMETER);
  thermometer.getChannel()->setNewValue(21.5);

  ChannelElementMock humidityAndTemp;
  humidityAndTemp.getChannel()->setType(
      SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR);
  humidityAndTemp.getChannel()->setNewValue(21.5, 55.0);

  ChannelElementMock dimmer;
  dimmer.getChannel()->setType(SUPLA_CHANNELTYPE_DIMMER);
  dimmer.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_DIMMER);
  dimmer.getChannel()->setNewValue(42);

  ChannelElementMock rgb;
  rgb.getChannel()->setType(SUPLA_CHANNELTYPE_RGBLEDCONTROLLER);
  rgb.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_RGBLIGHTING);
  rgb.getChannel()->setNewValue(1, 2, 3, 4, 0, 0);

  ChannelElementMock dimmerAndRgb;
  dimmerAndRgb.getChannel()->setType(SUPLA_CHANNELTYPE_DIMMERANDRGBLED);
  dimmerAndRgb.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING);
  dimmerAndRgb.getChannel()->setNewValue(5, 6, 7, 11, 8, 0);

  mqtt.test_setChannelsCount(255);

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(relay.getChannelNumber(),
                                                     "state/on")),
                          StrEq("true"),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "relay.power_switch.state",
                      "State topics for a power switch relay",
                      SUPLA_CHANNELTYPE_RELAY,
                      SUPLA_CHANNELFNC_POWERSWITCH,
                      relay.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(relay.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              lightRelay.getChannelNumber(), "state/on")),
                          StrEq("false"),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "relay.light_switch.state",
                      "State topic for a light switch relay",
                      SUPLA_CHANNELTYPE_RELAY,
                      SUPLA_CHANNELFNC_LIGHTSWITCH,
                      lightRelay.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(lightRelay.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(roller.getChannelNumber(),
                                                     "state/is_calibrating")),
                          StrEq("false"),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(roller.getChannelNumber(),
                                                     "state/shut")),
                          StrEq("33"),
                          0,
                          true));
  expectEmptyState(mqtt, roller.getChannelNumber(), "state/on");
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "roller_shutter.state",
                      "Roller shutter state topics",
                      SUPLA_CHANNELTYPE_RELAY,
                      SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER,
                      roller.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(roller.getChannelNumber());
  }

  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(thermometer.getChannelNumber(),
                                             "state/temperature")),
                  _,
                  0,
                  true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "thermometer.state",
                      "Thermometer state topics",
                      SUPLA_CHANNELTYPE_THERMOMETER,
                      SUPLA_CHANNELFNC_NONE,
                      thermometer.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(thermometer.getChannelNumber());
  }

  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(humidityAndTemp.getChannelNumber(),
                                             "state/temperature")),
                  _,
                  0,
                  true));
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(humidityAndTemp.getChannelNumber(),
                                             "state/humidity")),
                  _,
                  0,
                  true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "humidity_temperature.state",
                      "Humidity and temperature state topics",
                      SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR,
                      SUPLA_CHANNELFNC_NONE,
                      humidityAndTemp.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(humidityAndTemp.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(dimmer.getChannelNumber(),
                                                     "state/brightness")),
                          StrEq("42"),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(dimmer.getChannelNumber(),
                                                     "state/on")),
                          StrEq("true"),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "dimmer.state",
                      "Dimmer state topics",
                      SUPLA_CHANNELTYPE_DIMMER,
                      SUPLA_CHANNELFNC_DIMMER,
                      dimmer.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(dimmer.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(rgb.getChannelNumber(),
                                                     "state/color_brightness")),
                          StrEq("4"),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(rgb.getChannelNumber(),
                                                     "state/on")),
                          StrEq("true"),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(rgb.getChannelNumber(),
                                                     "state/color")),
                          StrEq("1,2,3"),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "rgb.state",
                      "RGB controller state topics",
                      SUPLA_CHANNELTYPE_RGBLEDCONTROLLER,
                      SUPLA_CHANNELFNC_RGBLIGHTING,
                      rgb.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(rgb.getChannelNumber());
  }

  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(dimmerAndRgb.getChannelNumber(),
                                             "state/brightness")),
                  StrEq("8"),
                  0,
                  true));
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(dimmerAndRgb.getChannelNumber(),
                                             "state/color_brightness")),
                  StrEq("11"),
                  0,
                  true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              dimmerAndRgb.getChannelNumber(), "state/rgb/on")),
                          StrEq("true"),
                          0,
                          true));
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(dimmerAndRgb.getChannelNumber(),
                                             "state/dimmer/on")),
                  StrEq("true"),
                  0,
                  true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              dimmerAndRgb.getChannelNumber(), "state/color")),
                          StrEq("5,6,7"),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "dimmer_rgb.state",
                      "Dimmer and RGB controller state topics",
                      SUPLA_CHANNELTYPE_DIMMERANDRGBLED,
                      SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING,
                      dimmerAndRgb.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(dimmerAndRgb.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests, publishChannelStateCoversHvacAndBinarySensor) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock hvac;
  hvac.getChannel()->setType(SUPLA_CHANNELTYPE_HVAC);
  hvac.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL);
  hvac.getChannel()->setHvacFlagHeating(true);
  hvac.getChannel()->setHvacMode(SUPLA_HVAC_MODE_HEAT_COOL);
  hvac.getChannel()->setHvacSetpointTemperatureHeat(2100);
  hvac.getChannel()->setHvacSetpointTemperatureCool(2300);

  ChannelElementMock binarySensorClosed;
  binarySensorClosed.getChannel()->setType(SUPLA_CHANNELTYPE_BINARYSENSOR);
  binarySensorClosed.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR);
  binarySensorClosed.getChannel()->setNewValue(true);

  ChannelElementMock binarySensorOpen;
  binarySensorOpen.getChannel()->setType(SUPLA_CHANNELTYPE_BINARYSENSOR);
  binarySensorOpen.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR);
  binarySensorOpen.getChannel()->setNewValue(false);

  mqtt.test_setChannelsCount(255);

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(hvac.getChannelNumber(),
                                                     "state/action")),
                          StrEq("heating"),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(hvac.getChannelNumber(),
                                                     "state/mode")),
                          StrEq("heat_cool"),
                          0,
                          true));
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(hvac.getChannelNumber(),
                                             "state/temperature_setpoint")),
                  StrEq(""),
                  0,
                  true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              hvac.getChannelNumber(),
                              "state/temperature_setpoint_heat")),
                          StrEq("21.00"),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              hvac.getChannelNumber(),
                              "state/temperature_setpoint_cool")),
                          StrEq("23.00"),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "hvac.thermostat_heat_cool.state",
                      "Basic heat-cool thermostat state topics",
                      SUPLA_CHANNELTYPE_HVAC,
                      SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL,
                      hvac.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(hvac.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              binarySensorClosed.getChannelNumber(), "state")),
                          StrEq("closed"),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "binary_sensor.door.closed_state",
                      "Closed door sensor state",
                      SUPLA_CHANNELTYPE_BINARYSENSOR,
                      SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR,
                      binarySensorClosed.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(binarySensorClosed.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              binarySensorOpen.getChannelNumber(), "state")),
                          StrEq("open"),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "binary_sensor.door.open_state",
                      "Open door sensor state",
                      SUPLA_CHANNELTYPE_BINARYSENSOR,
                      SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR,
                      binarySensorOpen.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(binarySensorOpen.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests, publishChannelStateCoversRelayVariants) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock impulseRelay;
  configureRelay(impulseRelay.getChannel(),
                 SUPLA_CHANNELFNC_CONTROLLINGTHEGATE);

  ChannelElementMock facadeBlind;
  configureRollerRelay(facadeBlind.getChannel(),
                       SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND);
  TDSC_FacadeBlindValue facadeBlindValue = {};
  facadeBlindValue.position = 40;
  facadeBlindValue.tilt = 60;
  facadeBlind.getChannel()->setNewValue(facadeBlindValue);

  ChannelElementMock binarySensor;
  binarySensor.getChannel()->setType(SUPLA_CHANNELTYPE_BINARYSENSOR);
  binarySensor.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_FLOOD_SENSOR);
  binarySensor.getChannel()->setNewValue(true);

  mqtt.test_setChannelsCount(255);

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              impulseRelay.getChannelNumber(), "state/on")),
                          StrEq("closed"),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "relay.impulse_gate.state",
                      "State topic for an impulse gate relay",
                      SUPLA_CHANNELTYPE_RELAY,
                      SUPLA_CHANNELFNC_CONTROLLINGTHEGATE,
                      impulseRelay.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(impulseRelay.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              facadeBlind.getChannelNumber(), "state/tilt")),
                          StrEq("60"),
                          0,
                          true));
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(facadeBlind.getChannelNumber(),
                                             "state/is_calibrating")),
                  StrEq("false"),
                  0,
                  true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              facadeBlind.getChannelNumber(), "state/shut")),
                          StrEq("40"),
                          0,
                          true));
  expectEmptyState(mqtt, facadeBlind.getChannelNumber(), "state/on");
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "roller_shutter.facade_blind.state",
                      "Facade blind state topics including tilt",
                      SUPLA_CHANNELTYPE_RELAY,
                      SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND,
                      facadeBlind.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(facadeBlind.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              binarySensor.getChannelNumber(), "state")),
                          StrEq("ON"),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "binary_sensor.flood.on_state",
                      "On state for an on-off binary sensor",
                      SUPLA_CHANNELTYPE_BINARYSENSOR,
                      SUPLA_CHANNELFNC_FLOOD_SENSOR,
                      binarySensor.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(binarySensor.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests, publishChannelStateCoversHvacStateVariants) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase heat(&output);
  heat.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  heat.setSubfunction(SUPLA_HVAC_SUBFUNCTION_HEAT);
  heat.getChannel()->setHvacMode(SUPLA_HVAC_MODE_HEAT);
  heat.getChannel()->setHvacSetpointTemperatureHeat(1950);

  Supla::Control::HvacBase cool(&output);
  cool.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  cool.getChannel()->setHvacFlagCoolSubfunction(
      Supla::HvacCoolSubfunctionFlag::CoolSubfunction);
  cool.getChannel()->setHvacFlagCooling(true);
  cool.getChannel()->setHvacMode(SUPLA_HVAC_MODE_COOL);
  cool.getChannel()->setHvacSetpointTemperatureCool(2300);

  Supla::Control::HvacBase heatCool(&output);
  heatCool.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL);
  heatCool.getChannel()->setHvacFlagWeeklySchedule(true);
  heatCool.getChannel()->setHvacMode(SUPLA_HVAC_MODE_HEAT);
  heatCool.getChannel()->setHvacSetpointTemperatureHeat(
      std::numeric_limits<int16_t>::min());
  heatCool.getChannel()->setHvacSetpointTemperatureCool(
      std::numeric_limits<int16_t>::min());

  mqtt.test_setChannelsCount(255);

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(heat.getChannelNumber(),
                                                     "state/action")),
                          StrEq("idle"),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(heat.getChannelNumber(),
                                                     "state/mode")),
                          StrEq("heat"),
                          0,
                          true));
  expectEmptyState(
      mqtt, heat.getChannelNumber(), "state/temperature_setpoint_heat");
  expectEmptyState(
      mqtt, heat.getChannelNumber(), "state/temperature_setpoint_cool");
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(heat.getChannelNumber(),
                                             "state/temperature_setpoint")),
                  StrEq("19.50"),
                  0,
                  true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "hvac.thermostat_heat.state",
                      "Heat thermostat state topics",
                      SUPLA_CHANNELTYPE_HVAC,
                      SUPLA_CHANNELFNC_HVAC_THERMOSTAT,
                      heat.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(heat.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(cool.getChannelNumber(),
                                                     "state/action")),
                          StrEq("cooling"),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(cool.getChannelNumber(),
                                                     "state/mode")),
                          StrEq("cool"),
                          0,
                          true));
  expectEmptyState(
      mqtt, cool.getChannelNumber(), "state/temperature_setpoint_heat");
  expectEmptyState(
      mqtt, cool.getChannelNumber(), "state/temperature_setpoint_cool");
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(cool.getChannelNumber(),
                                             "state/temperature_setpoint")),
                  StrEq("23.00"),
                  0,
                  true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "hvac.thermostat_cool.state",
                      "Cool thermostat state topics",
                      SUPLA_CHANNELTYPE_HVAC,
                      SUPLA_CHANNELFNC_HVAC_THERMOSTAT,
                      cool.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(cool.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              heatCool.getChannelNumber(), "state/action")),
                          StrEq("idle"),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(
                              heatCool.getChannelNumber(), "state/mode")),
                          StrEq("auto"),
                          0,
                          true));
  expectEmptyState(
      mqtt, heatCool.getChannelNumber(), "state/temperature_setpoint");
  expectEmptyState(
      mqtt, heatCool.getChannelNumber(), "state/temperature_setpoint_heat");
  expectEmptyState(
      mqtt, heatCool.getChannelNumber(), "state/temperature_setpoint_cool");
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "hvac.thermostat_heat_cool.auto_without_setpoints",
                      "Scheduled heat-cool thermostat without setpoints",
                      SUPLA_CHANNELTYPE_HVAC,
                      SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL,
                      heatCool.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(heatCool.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests, publishChannelStateCoversHvacOffState) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock hvac;
  hvac.getChannel()->setType(SUPLA_CHANNELTYPE_HVAC);
  hvac.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL);
  hvac.getChannel()->setHvacMode(SUPLA_HVAC_MODE_OFF);
  hvac.getChannel()->setHvacSetpointTemperatureHeat(
      std::numeric_limits<int16_t>::min());
  hvac.getChannel()->setHvacSetpointTemperatureCool(
      std::numeric_limits<int16_t>::min());

  mqtt.test_setChannelsCount(255);

  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(hvac.getChannelNumber(),
                                                     "state/action")),
                          StrEq("off"),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedChannelTopic(hvac.getChannelNumber(),
                                                     "state/mode")),
                          StrEq("off"),
                          0,
                          true));
  expectEmptyState(mqtt, hvac.getChannelNumber(), "state/temperature_setpoint");
  expectEmptyState(
      mqtt, hvac.getChannelNumber(), "state/temperature_setpoint_heat");
  expectEmptyState(
      mqtt, hvac.getChannelNumber(), "state/temperature_setpoint_cool");

  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "hvac.off.state",
                      "HVAC off action and mode state",
                      SUPLA_CHANNELTYPE_HVAC,
                      SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL,
                      hvac.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.publishChannelState(hvac.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests, publishChannelStateActionTriggerIsNoop) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock actionTrigger;
  actionTrigger.getChannel()->setType(SUPLA_CHANNELTYPE_ACTIONTRIGGER);
  actionTrigger.getChannel()->setActionTriggerCaps(SUPLA_ACTION_CAP_HOLD);

  mqtt.test_setChannelsCount(255);

  EXPECT_CALL(mqtt, publishTest(_, _, _, _)).Times(0);
  mqtt.publishChannelState(actionTrigger.getChannelNumber());
}

TEST_F(MqttChannelDispatchTests,
       publishChannelStateCleansRelayRollerShutterPairPrimaryUnusedState) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  Supla::Control::RelayRollerShutterPair pair(1, 2);
  pair.setDefaultFunction(SUPLA_CHANNELFNC_LIGHTSWITCH);
  pair.getChannel()->setNewValue(true);
  mqtt.test_setChannelsCount(255);

  const int channelNumber = pair.getChannelNumber();
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedChannelTopic(channelNumber, "state/on")),
                  StrEq("true"),
                  0,
                  true));
  expectEmptyState(mqtt, channelNumber, "state/tilt");
  expectEmptyState(mqtt, channelNumber, "state/is_calibrating");
  expectEmptyState(mqtt, channelNumber, "state/shut");

  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "relay.pair.cleanup_unused_state",
                      "Relay state with obsolete retained topic cleanup",
                      SUPLA_CHANNELTYPE_RELAY,
                      SUPLA_CHANNELFNC_LIGHTSWITCH,
                      channelNumber,
                      "mixed",
                      kExpectedPrefix);
    mqtt.publishChannelState(channelNumber);
  }
}

TEST_F(MqttChannelDispatchTests,
       publishChannelStateClearsRelayRollerShutterPairUnavailableSecondary) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  Supla::Control::RelayRollerShutterPair pair(1, 2);
  pair.getSecondaryChannel()->setStateOnlineAndNotAvailable();
  mqtt.test_setChannelsCount(255);

  const int channelNumber = pair.getSecondaryChannelNumber();
  expectEmptyState(mqtt, channelNumber, "state/on");
  expectEmptyState(mqtt, channelNumber, "state/tilt");
  expectEmptyState(mqtt, channelNumber, "state/is_calibrating");
  expectEmptyState(mqtt, channelNumber, "state/shut");

  mqtt.publishChannelState(channelNumber);
}

TEST_F(MqttChannelDispatchTests, subscribeChannelCoversControllableTypes) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock relay;
  configureRelay(relay.getChannel(), SUPLA_CHANNELFNC_POWERSWITCH);

  ChannelElementMock roller;
  configureRollerRelay(roller.getChannel(),
                       SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);

  ChannelElementMock facadeBlind;
  configureRollerRelay(facadeBlind.getChannel(),
                       SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND);

  ChannelElementMock dimmer;
  dimmer.getChannel()->setType(SUPLA_CHANNELTYPE_DIMMER);
  dimmer.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_DIMMER);

  ChannelElementMock rgb;
  rgb.getChannel()->setType(SUPLA_CHANNELTYPE_RGBLEDCONTROLLER);
  rgb.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_RGBLIGHTING);

  ChannelElementMock dimmerAndRgb;
  dimmerAndRgb.getChannel()->setType(SUPLA_CHANNELTYPE_DIMMERANDRGBLED);
  dimmerAndRgb.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING);

  ChannelElementMock hvac;
  hvac.getChannel()->setType(SUPLA_CHANNELTYPE_HVAC);
  hvac.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL);

  mqtt.test_setChannelsCount(255);

  EXPECT_CALL(
      mqtt,
      subscribeTest(
          StrEq(expectedChannelTopic(relay.getChannelNumber(), "set/on")), 0));
  EXPECT_CALL(mqtt,
              subscribeTest(StrEq(expectedChannelTopic(relay.getChannelNumber(),
                                                       "execute_action")),
                            0));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "relay.power_switch.commands",
                      "Command topics for a power switch relay",
                      SUPLA_CHANNELTYPE_RELAY,
                      SUPLA_CHANNELFNC_POWERSWITCH,
                      relay.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.subscribeChannel(relay.getChannelNumber());
  }

  EXPECT_CALL(
      mqtt,
      subscribeTest(StrEq(expectedChannelTopic(roller.getChannelNumber(),
                                               "set/closing_percentage")),
                    0));
  EXPECT_CALL(mqtt,
              subscribeTest(StrEq(expectedChannelTopic(
                                roller.getChannelNumber(), "execute_action")),
                            0));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "roller_shutter.commands",
                      "Roller shutter command topics",
                      SUPLA_CHANNELTYPE_RELAY,
                      SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER,
                      roller.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.subscribeChannel(roller.getChannelNumber());
  }

  EXPECT_CALL(
      mqtt,
      subscribeTest(StrEq(expectedChannelTopic(facadeBlind.getChannelNumber(),
                                               "set/closing_percentage")),
                    0));
  EXPECT_CALL(mqtt,
              subscribeTest(StrEq(expectedChannelTopic(
                                facadeBlind.getChannelNumber(), "set/tilt")),
                            0));
  EXPECT_CALL(
      mqtt,
      subscribeTest(StrEq(expectedChannelTopic(facadeBlind.getChannelNumber(),
                                               "execute_action")),
                    0));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "roller_shutter.facade_blind.commands",
                      "Facade blind command topics",
                      SUPLA_CHANNELTYPE_RELAY,
                      SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND,
                      facadeBlind.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.subscribeChannel(facadeBlind.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              subscribeTest(StrEq(expectedChannelTopic(
                                dimmer.getChannelNumber(), "execute_action")),
                            0));
  EXPECT_CALL(mqtt,
              subscribeTest(StrEq(expectedChannelTopic(
                                dimmer.getChannelNumber(), "set/brightness")),
                            0));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "dimmer.commands",
                      "Dimmer command topics",
                      SUPLA_CHANNELTYPE_DIMMER,
                      SUPLA_CHANNELFNC_DIMMER,
                      dimmer.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.subscribeChannel(dimmer.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              subscribeTest(StrEq(expectedChannelTopic(rgb.getChannelNumber(),
                                                       "execute_action")),
                            0));
  EXPECT_CALL(mqtt,
              subscribeTest(StrEq(expectedChannelTopic(rgb.getChannelNumber(),
                                                       "set/color_brightness")),
                            0));
  EXPECT_CALL(
      mqtt,
      subscribeTest(
          StrEq(expectedChannelTopic(rgb.getChannelNumber(), "set/color")), 0));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "rgb.commands",
                      "RGB controller command topics",
                      SUPLA_CHANNELTYPE_RGBLEDCONTROLLER,
                      SUPLA_CHANNELFNC_RGBLIGHTING,
                      rgb.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.subscribeChannel(rgb.getChannelNumber());
  }

  EXPECT_CALL(
      mqtt,
      subscribeTest(StrEq(expectedChannelTopic(dimmerAndRgb.getChannelNumber(),
                                               "execute_action/rgb")),
                    0));
  EXPECT_CALL(
      mqtt,
      subscribeTest(StrEq(expectedChannelTopic(dimmerAndRgb.getChannelNumber(),
                                               "execute_action/dimmer")),
                    0));
  EXPECT_CALL(
      mqtt,
      subscribeTest(StrEq(expectedChannelTopic(dimmerAndRgb.getChannelNumber(),
                                               "set/brightness")),
                    0));
  EXPECT_CALL(
      mqtt,
      subscribeTest(StrEq(expectedChannelTopic(dimmerAndRgb.getChannelNumber(),
                                               "set/color_brightness")),
                    0));
  EXPECT_CALL(mqtt,
              subscribeTest(StrEq(expectedChannelTopic(
                                dimmerAndRgb.getChannelNumber(), "set/color")),
                            0));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "dimmer_rgb.commands",
                      "Dimmer and RGB controller command topics",
                      SUPLA_CHANNELTYPE_DIMMERANDRGBLED,
                      SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING,
                      dimmerAndRgb.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.subscribeChannel(dimmerAndRgb.getChannelNumber());
  }

  EXPECT_CALL(mqtt,
              subscribeTest(StrEq(expectedChannelTopic(hvac.getChannelNumber(),
                                                       "execute_action")),
                            0));
  EXPECT_CALL(
      mqtt,
      subscribeTest(StrEq(expectedChannelTopic(hvac.getChannelNumber(),
                                               "set/temperature_setpoint")),
                    0));
  EXPECT_CALL(mqtt,
              subscribeTest(
                  StrEq(expectedChannelTopic(hvac.getChannelNumber(),
                                             "set/temperature_setpoint_heat")),
                  0));
  EXPECT_CALL(mqtt,
              subscribeTest(
                  StrEq(expectedChannelTopic(hvac.getChannelNumber(),
                                             "set/temperature_setpoint_cool")),
                  0));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "hvac.thermostat_heat_cool.commands",
                      "Basic heat-cool thermostat command topics",
                      SUPLA_CHANNELTYPE_HVAC,
                      SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL,
                      hvac.getChannelNumber(),
                      "public",
                      kExpectedPrefix);
    mqtt.subscribeChannel(hvac.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests, subscribeChannelSkipsReadOnlyTypes) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock thermometer;
  thermometer.getChannel()->setType(SUPLA_CHANNELTYPE_THERMOMETER);

  ChannelElementMock humidityAndTemp;
  humidityAndTemp.getChannel()->setType(
      SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR);

  ChannelElementMock electricityMeter;
  electricityMeter.getChannel()->setType(SUPLA_CHANNELTYPE_ELECTRICITY_METER);

  ChannelElementMock actionTrigger;
  actionTrigger.getChannel()->setType(SUPLA_CHANNELTYPE_ACTIONTRIGGER);

  ChannelElementMock binarySensor;
  binarySensor.getChannel()->setType(SUPLA_CHANNELTYPE_BINARYSENSOR);

  mqtt.test_setChannelsCount(255);

  EXPECT_CALL(mqtt, subscribeTest(_, _)).Times(0);
  mqtt.subscribeChannel(thermometer.getChannelNumber());
  mqtt.subscribeChannel(humidityAndTemp.getChannelNumber());
  mqtt.subscribeChannel(electricityMeter.getChannelNumber());
  mqtt.subscribeChannel(actionTrigger.getChannelNumber());
  mqtt.subscribeChannel(binarySensor.getChannelNumber());
}

TEST_F(MqttChannelDispatchTests, UnassignedPairPublishesRelayState) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  Supla::Control::RelayRollerShutterPair pair(1, 2);
  ASSERT_TRUE(pair.setDefaultFunctions(SUPLA_CHANNELFNC_NONE,
                                       SUPLA_CHANNELFNC_LIGHTSWITCH));
  mqtt.test_setChannelsCount(255);
  const int number = pair.getChannelNumber();
  expectEmptyState(mqtt, number, "state/tilt");
  expectEmptyState(mqtt, number, "state/is_calibrating");
  expectEmptyState(mqtt, number, "state/shut");
  EXPECT_CALL(mqtt, publishTest(StrEq(expectedChannelTopic(number, "state/on")),
                                StrEq("false"), 0, true));
  mqtt.publishChannelState(number);
}

TEST_F(MqttChannelDispatchTests, InvalidBlindClearsRetainedState) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  ChannelElementMock blind;
  configureRollerRelay(blind.getChannel(),
                       SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND);
  mqtt.test_setChannelsCount(255);
  const int number = blind.getChannelNumber();
  TDSC_FacadeBlindValue value = {};
  value.tilt = 101;
  blind.getChannel()->setNewValue(value);
  expectEmptyState(mqtt, number, "state/on");
  expectEmptyState(mqtt, number, "state/tilt");
  expectEmptyState(mqtt, number, "state/is_calibrating");
  expectEmptyState(mqtt, number, "state/shut");
  mqtt.publishChannelState(number);
}

TEST_F(MqttChannelDispatchTests,
       subscribeChannelUsesRelayRollerShutterPairPrimaryCurrentFunction) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  Supla::Control::RelayRollerShutterPair pair(1, 2);
  pair.setDefaultFunction(SUPLA_CHANNELFNC_LIGHTSWITCH);
  mqtt.test_setChannelsCount(255);

  ASSERT_TRUE(pair.getChannel()->isRollerShutterRelayType());
  EXPECT_CALL(
      mqtt,
      subscribeTest(
          StrEq(expectedChannelTopic(pair.getChannelNumber(), "set/on")), 0));
  EXPECT_CALL(mqtt,
              subscribeTest(StrEq(expectedChannelTopic(pair.getChannelNumber(),
                                                       "execute_action")),
                            0));

  mqtt.subscribeChannel(pair.getChannelNumber());
}

TEST_F(MqttChannelDispatchTests,
       subscribeChannelSkipsRelayRollerShutterPairUnavailableSecondary) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  Supla::Control::RelayRollerShutterPair pair(1, 2);
  pair.getSecondaryChannel()->setStateOnlineAndNotAvailable();
  mqtt.test_setChannelsCount(255);

  EXPECT_CALL(mqtt, subscribeTest(_, _)).Times(0);

  mqtt.subscribeChannel(pair.getSecondaryChannelNumber());
}

TEST_F(MqttChannelDispatchTests, publishHADiscoveryCoversChannelTypes) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock relay;
  configureRelay(relay.getChannel(), SUPLA_CHANNELFNC_POWERSWITCH);

  ChannelElementMock roller;
  configureRollerRelay(roller.getChannel(),
                       SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);

  ChannelElementMock thermometer;
  thermometer.getChannel()->setType(SUPLA_CHANNELTYPE_THERMOMETER);

  ChannelElementMock humidityAndTemp;
  humidityAndTemp.getChannel()->setType(
      SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR);

  ChannelElementMock dimmer;
  dimmer.getChannel()->setType(SUPLA_CHANNELTYPE_DIMMER);
  dimmer.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_DIMMER);

  ChannelElementMock rgb;
  rgb.getChannel()->setType(SUPLA_CHANNELTYPE_RGBLEDCONTROLLER);
  rgb.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_RGBLIGHTING);

  ChannelElementMock dimmerAndRgb;
  dimmerAndRgb.getChannel()->setType(SUPLA_CHANNELTYPE_DIMMERANDRGBLED);
  dimmerAndRgb.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING);

  ChannelElementMock binarySensor;
  binarySensor.getChannel()->setType(SUPLA_CHANNELTYPE_BINARYSENSOR);
  binarySensor.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR);

  ChannelElementMock actionTrigger;
  actionTrigger.getChannel()->setType(SUPLA_CHANNELTYPE_ACTIONTRIGGER);
  actionTrigger.getChannel()->setActionTriggerCaps(SUPLA_ACTION_CAP_HOLD);

  mqtt.test_setChannelsCount(255);

  auto baseDiscovery = [&](int channel) {
    return baseDiscoveryPayload(channel);
  };

  auto relayPayload = baseDiscovery(relay.getChannelNumber());
  relayPayload["name"] =
      std::string("#") + std::to_string(relay.getChannelNumber()) + " " +
      Supla::getRelayChannelName(SUPLA_CHANNELFNC_POWERSWITCH);
  relayPayload["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix +
                            "_" + std::to_string(relay.getChannelNumber()) +
                            "_0";
  relayPayload["qos"] = 0;
  relayPayload["ret"] = false;
  relayPayload["opt"] = false;
  relayPayload["stat_t"] = "~/state/on";
  relayPayload["cmd_t"] = "~/set/on";
  relayPayload["pl_on"] = "true";
  relayPayload["pl_off"] = "false";
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "switch", relay.getChannelNumber(), 0)),
                          JsonEq(jsonToString(relayPayload)),
                          0,
                          true));
  expectRelayDiscoveryCleanup(mqtt, relay.getChannelNumber(), "switch");
  mqtt.publishHADiscovery(relay.getChannelNumber());

  auto rollerPayload = baseDiscovery(roller.getChannelNumber());
  rollerPayload["name"] =
      std::string("#") + std::to_string(roller.getChannelNumber()) + " " +
      Supla::getRelayChannelName(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);
  rollerPayload["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix +
                             "_" + std::to_string(roller.getChannelNumber()) +
                             "_0";
  rollerPayload["qos"] = 0;
  rollerPayload["ret"] = false;
  rollerPayload["opt"] = false;
  rollerPayload["cmd_t"] = "~/execute_action";
  rollerPayload["pl_open"] = "REVEAL";
  rollerPayload["pl_cls"] = "SHUT";
  rollerPayload["pl_stop"] = "STOP";
  rollerPayload["set_pos_t"] = "~/set/closing_percentage";
  rollerPayload["pos_t"] = "~/state/shut";
  rollerPayload["pos_open"] = 0;
  rollerPayload["pos_clsd"] = 100;
  rollerPayload["pos_tpl"] =
      "{% if value is defined %}{% if value | int < 0 %}0{% elif value | int "
      "> 100 %}100{% else %}{{value | int}}{% endif %}{% else %}0{% endif %}";
  rollerPayload["dev_cla"] = "shutter";
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "cover", roller.getChannelNumber(), 0)),
                          JsonEq(jsonToString(rollerPayload)),
                          0,
                          true));
  expectRelayDiscoveryCleanup(mqtt, roller.getChannelNumber(), "cover");
  mqtt.publishHADiscovery(roller.getChannelNumber());

  auto thermometerPayload = baseDiscovery(thermometer.getChannelNumber());
  thermometerPayload["name"] = std::string("#") +
                               std::to_string(thermometer.getChannelNumber()) +
                               " Temperature";
  thermometerPayload["uniq_id"] =
      std::string("supla_") + kExpectedObjectPrefix + "_" +
      std::to_string(thermometer.getChannelNumber()) + "_0";
  thermometerPayload["dev_cla"] = "temperature";
  thermometerPayload["unit_of_meas"] = "°C";
  thermometerPayload["stat_cla"] = "measurement";
  thermometerPayload["qos"] = 0;
  thermometerPayload["ret"] = false;
  thermometerPayload["opt"] = false;
  thermometerPayload["stat_t"] = "~/state/temperature";
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "sensor", thermometer.getChannelNumber(), 0)),
                          JsonEq(jsonToString(thermometerPayload)),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "home_assistant.thermometer",
                      "Home Assistant discovery for a temperature sensor",
                      SUPLA_CHANNELTYPE_THERMOMETER,
                      0,
                      thermometer.getChannelNumber(),
                      "home_assistant",
                      kExpectedPrefix);
    mqtt.publishHADiscovery(thermometer.getChannelNumber());
  }

  auto humidityPayload = baseDiscovery(humidityAndTemp.getChannelNumber());
  humidityPayload["name"] = std::string("#") +
                            std::to_string(humidityAndTemp.getChannelNumber()) +
                            " Humidity";
  humidityPayload["dev_cla"] = "humidity";
  humidityPayload["stat_cla"] = "measurement";
  humidityPayload["unit_of_meas"] = "%";
  humidityPayload["uniq_id"] =
      std::string("supla_") + kExpectedObjectPrefix + "_" +
      std::to_string(humidityAndTemp.getChannelNumber()) + "_0";
  humidityPayload["qos"] = 0;
  humidityPayload["ret"] = false;
  humidityPayload["opt"] = false;
  humidityPayload["stat_t"] = "~/state/humidity";
  auto humidityTemperaturePayload =
      baseDiscovery(humidityAndTemp.getChannelNumber());
  humidityTemperaturePayload["name"] =
      std::string("#") + std::to_string(humidityAndTemp.getChannelNumber()) +
      " Temperature";
  humidityTemperaturePayload["uniq_id"] =
      std::string("supla_") + kExpectedObjectPrefix + "_" +
      std::to_string(humidityAndTemp.getChannelNumber()) + "_1";
  humidityTemperaturePayload["dev_cla"] = "temperature";
  humidityTemperaturePayload["unit_of_meas"] = "°C";
  humidityTemperaturePayload["stat_cla"] = "measurement";
  humidityTemperaturePayload["qos"] = 0;
  humidityTemperaturePayload["ret"] = false;
  humidityTemperaturePayload["opt"] = false;
  humidityTemperaturePayload["stat_t"] = "~/state/temperature";
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "sensor", humidityAndTemp.getChannelNumber(), 1)),
                          JsonEq(jsonToString(humidityTemperaturePayload)),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "sensor", humidityAndTemp.getChannelNumber(), 0)),
                          JsonEq(jsonToString(humidityPayload)),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(
        mqtt.documentationRecorder(),
        "home_assistant.therm_hygro",
        "Home Assistant discovery for temperature and humidity entities",
        SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR,
        0,
        humidityAndTemp.getChannelNumber(),
        "home_assistant",
        kExpectedPrefix);
    mqtt.publishHADiscovery(humidityAndTemp.getChannelNumber());
  }

  auto dimmerPayload = baseDiscovery(dimmer.getChannelNumber());
  dimmerPayload["name"] = "Dimmer";
  dimmerPayload["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix +
                             "_" + std::to_string(dimmer.getChannelNumber()) +
                             "_0";
  dimmerPayload["qos"] = 0;
  dimmerPayload["ret"] = false;
  dimmerPayload["opt"] = false;
  dimmerPayload["stat_t"] = "~/state/on";
  dimmerPayload["cmd_t"] = "~/execute_action";
  dimmerPayload["pl_on"] = "TURN_ON";
  dimmerPayload["pl_off"] = "TURN_OFF";
  dimmerPayload["stat_val_tpl"] =
      "{% if value == \"true\" %}TURN_ON{% else %}TURN_OFF{% endif %}";
  dimmerPayload["on_cmd_type"] = "last";
  dimmerPayload["bri_cmd_t"] = "~/set/brightness";
  dimmerPayload["bri_scl"] = 100;
  dimmerPayload["bri_stat_t"] = "~/state/brightness";
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "light", dimmer.getChannelNumber(), 0)),
                          JsonEq(jsonToString(dimmerPayload)),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "home_assistant.dimmer",
                      "Home Assistant discovery for a dimmer",
                      SUPLA_CHANNELTYPE_DIMMER,
                      SUPLA_CHANNELFNC_DIMMER,
                      dimmer.getChannelNumber(),
                      "home_assistant",
                      kExpectedPrefix);
    mqtt.publishHADiscovery(dimmer.getChannelNumber());
  }

  auto rgbPayload = baseDiscovery(rgb.getChannelNumber());
  rgbPayload["name"] = "RGB Lighting";
  rgbPayload["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix + "_" +
                          std::to_string(rgb.getChannelNumber()) + "_0";
  rgbPayload["qos"] = 0;
  rgbPayload["ret"] = false;
  rgbPayload["opt"] = false;
  rgbPayload["stat_t"] = "~/state/on";
  rgbPayload["cmd_t"] = "~/execute_action";
  rgbPayload["pl_on"] = "TURN_ON";
  rgbPayload["pl_off"] = "TURN_OFF";
  rgbPayload["stat_val_tpl"] =
      "{% if value == \"true\" %}TURN_ON{% else %}TURN_OFF{% endif %}";
  rgbPayload["on_cmd_type"] = "last";
  rgbPayload["bri_cmd_t"] = "~/set/color_brightness";
  rgbPayload["bri_scl"] = 100;
  rgbPayload["bri_stat_t"] = "~/state/color_brightness";
  rgbPayload["rgb_stat_t"] = "~/state/color";
  rgbPayload["rgb_cmd_t"] = "~/set/color";
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "light", rgb.getChannelNumber(), 0)),
                          JsonEq(jsonToString(rgbPayload)),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "home_assistant.rgb",
                      "Home Assistant discovery for an RGB controller",
                      SUPLA_CHANNELTYPE_RGBLEDCONTROLLER,
                      SUPLA_CHANNELFNC_RGBLIGHTING,
                      rgb.getChannelNumber(),
                      "home_assistant",
                      kExpectedPrefix);
    mqtt.publishHADiscovery(rgb.getChannelNumber());
  }

  auto dimmerAndRgbDimmerPayload =
      baseDiscovery(dimmerAndRgb.getChannelNumber());
  dimmerAndRgbDimmerPayload["name"] = "Dimmer";
  dimmerAndRgbDimmerPayload["uniq_id"] =
      std::string("supla_") + kExpectedObjectPrefix + "_" +
      std::to_string(dimmerAndRgb.getChannelNumber()) + "_0";
  dimmerAndRgbDimmerPayload["qos"] = 0;
  dimmerAndRgbDimmerPayload["ret"] = false;
  dimmerAndRgbDimmerPayload["opt"] = false;
  dimmerAndRgbDimmerPayload["stat_t"] = "~/state/dimmer/on";
  dimmerAndRgbDimmerPayload["cmd_t"] = "~/execute_action/dimmer";
  dimmerAndRgbDimmerPayload["pl_on"] = "TURN_ON";
  dimmerAndRgbDimmerPayload["pl_off"] = "TURN_OFF";
  dimmerAndRgbDimmerPayload["stat_val_tpl"] =
      "{% if value == \"true\" %}TURN_ON{% else %}TURN_OFF{% endif %}";
  dimmerAndRgbDimmerPayload["on_cmd_type"] = "last";
  dimmerAndRgbDimmerPayload["bri_cmd_t"] = "~/set/brightness";
  dimmerAndRgbDimmerPayload["bri_scl"] = 100;
  dimmerAndRgbDimmerPayload["bri_stat_t"] = "~/state/brightness";
  auto dimmerAndRgbRgbPayload = baseDiscovery(dimmerAndRgb.getChannelNumber());
  dimmerAndRgbRgbPayload["name"] = "RGB Lighting";
  dimmerAndRgbRgbPayload["uniq_id"] =
      std::string("supla_") + kExpectedObjectPrefix + "_" +
      std::to_string(dimmerAndRgb.getChannelNumber()) + "_1";
  dimmerAndRgbRgbPayload["qos"] = 0;
  dimmerAndRgbRgbPayload["ret"] = false;
  dimmerAndRgbRgbPayload["opt"] = false;
  dimmerAndRgbRgbPayload["stat_t"] = "~/state/rgb/on";
  dimmerAndRgbRgbPayload["cmd_t"] = "~/execute_action/rgb";
  dimmerAndRgbRgbPayload["pl_on"] = "TURN_ON";
  dimmerAndRgbRgbPayload["pl_off"] = "TURN_OFF";
  dimmerAndRgbRgbPayload["stat_val_tpl"] =
      "{% if value == \"true\" %}TURN_ON{% else %}TURN_OFF{% endif %}";
  dimmerAndRgbRgbPayload["on_cmd_type"] = "last";
  dimmerAndRgbRgbPayload["bri_cmd_t"] = "~/set/color_brightness";
  dimmerAndRgbRgbPayload["bri_scl"] = 100;
  dimmerAndRgbRgbPayload["bri_stat_t"] = "~/state/color_brightness";
  dimmerAndRgbRgbPayload["rgb_stat_t"] = "~/state/color";
  dimmerAndRgbRgbPayload["rgb_cmd_t"] = "~/set/color";
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "light", dimmerAndRgb.getChannelNumber(), 0)),
                          JsonEq(jsonToString(dimmerAndRgbDimmerPayload)),
                          0,
                          true));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "light", dimmerAndRgb.getChannelNumber(), 1)),
                          JsonEq(jsonToString(dimmerAndRgbRgbPayload)),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(
        mqtt.documentationRecorder(),
        "home_assistant.dimmer_rgb",
        "Home Assistant discovery for combined dimmer and RGB entities",
        SUPLA_CHANNELTYPE_DIMMERANDRGBLED,
        SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING,
        dimmerAndRgb.getChannelNumber(),
        "home_assistant",
        kExpectedPrefix);
    mqtt.publishHADiscovery(dimmerAndRgb.getChannelNumber());
  }

  auto binarySensorPayload = baseDiscovery(binarySensor.getChannelNumber());
  binarySensorPayload["name"] =
      std::string("#") + std::to_string(binarySensor.getChannelNumber()) +
      " Door sensor";
  binarySensorPayload["uniq_id"] =
      std::string("supla_") + kExpectedObjectPrefix + "_" +
      std::to_string(binarySensor.getChannelNumber()) + "_0";
  binarySensorPayload["qos"] = 0;
  binarySensorPayload["ret"] = false;
  binarySensorPayload["opt"] = false;
  binarySensorPayload["stat_t"] = "~/state";
  binarySensorPayload["dev_cla"] = "door";
  binarySensorPayload["payload_on"] = "open";
  binarySensorPayload["payload_off"] = "closed";
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedDiscoveryTopic(
                      "binary_sensor", binarySensor.getChannelNumber(), 0)),
                  JsonEq(jsonToString(binarySensorPayload)),
                  0,
                  true));
  mqtt.publishHADiscovery(binarySensor.getChannelNumber());

  nlohmann::json actionTriggerPayload = {
      {"dev",
       {{"ids", "my-device-0405ab"},
        {"mf", "Unknown"},
        {"name", "My Device"},
        {"sw", ""}}},
      {"automation_type", "trigger"},
      {"topic",
       std::string(kExpectedPrefix) + "/channels/" +
           std::to_string(actionTrigger.getChannelNumber()) +
           "/button_long_press"},
      {"type", "button_long_press"},
      {"subtype", "button_1"},
      {"payload", "button_long_press"},
      {"qos", 0},
      {"ret", false},
  };
  EXPECT_CALL(
      mqtt,
      publishTest(
          StrEq(expectedDiscoveryTopic(
              "device_automation", actionTrigger.getChannelNumber(), 0)),
          JsonEq(jsonToString(actionTriggerPayload)),
          0,
          true));
  for (int actionIdx = 1; actionIdx < 8; actionIdx++) {
    EXPECT_CALL(mqtt,
                publishTest(StrEq(expectedDiscoveryTopic(
                                "device_automation",
                                actionTrigger.getChannelNumber(),
                                actionIdx)),
                            StrEq(""),
                            0,
                            true));
  }
  mqtt.publishHADiscovery(actionTrigger.getChannelNumber());
}

TEST_F(MqttChannelDispatchTests, publishHADiscoveryCoversRelayImpulseVariants) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  struct Case {
    int function;
    const char *device_class;
    const char *button_name;
  };

  const std::vector<Case> cases = {
      {SUPLA_CHANNELFNC_CONTROLLINGTHEGATE, "gate", "SBS"},
      {SUPLA_CHANNELFNC_CONTROLLINGTHEGARAGEDOOR, "garage", "SBS"},
      {SUPLA_CHANNELFNC_CONTROLLINGTHEDOORLOCK, "door", "Open"},
      {SUPLA_CHANNELFNC_CONTROLLINGTHEGATEWAYLOCK, "door", "Open"},
  };

  ChannelElementMock relay;
  relay.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);
  mqtt.test_setChannelsCount(255);

  MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                    "home_assistant.relay.impulse_variants",
                    "Home Assistant discovery for impulse relay variants",
                    SUPLA_CHANNELTYPE_RELAY,
                    SUPLA_CHANNELFNC_CONTROLLINGTHEGATE,
                    relay.getChannelNumber(),
                    "home_assistant",
                    kExpectedPrefix);
  for (const auto &item : cases) {
    relay.getChannel()->setDefaultFunction(item.function);

    auto payload = baseDiscoveryPayload(relay.getChannelNumber());
    payload["name"] = std::string("#") +
                      std::to_string(relay.getChannelNumber()) + " " +
                      Supla::getRelayChannelName(item.function);
    payload["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix + "_" +
                         std::to_string(relay.getChannelNumber()) + "_0";
    payload["qos"] = 0;
    payload["ret"] = false;
    payload["opt"] = false;
    payload["stat_t"] = "~/state/on";
    payload["cmd_t"] = "~/set/on";
    payload["payload_open"] = "true";
    if (item.device_class != nullptr) {
      payload["dev_cla"] = item.device_class;
    }
    std::string payloadText = jsonToString(payload);
    payloadText.pop_back();
    payloadText += ",\"payload_close\":null,\"payload_stop\":null}";

    EXPECT_CALL(mqtt,
                publishTest(StrEq(expectedDiscoveryTopic(
                                "cover", relay.getChannelNumber(), 0)),
                            JsonEq(payloadText),
                            0,
                            true));
    auto button = baseDiscoveryPayload(relay.getChannelNumber());
    button["name"] = "#" + std::to_string(relay.getChannelNumber()) + " " +
                     item.button_name;
    button["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix + "_" +
                        std::to_string(relay.getChannelNumber()) + "_1";
    button["qos"] = 0;
    button["ret"] = false;
    button["opt"] = false;
    button["cmd_t"] = "~/execute_action";
    button["pl_prs"] = "OPEN_CLOSE";
    EXPECT_CALL(mqtt,
                publishTest(StrEq(expectedDiscoveryTopic(
                                "button", relay.getChannelNumber(), 1)),
                            JsonEq(jsonToString(button)), 0, true));
    expectRelayDiscoveryCleanup(mqtt, relay.getChannelNumber(), "cover", true);
    mqtt.publishHADiscovery(relay.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests, impulseRelayOpenCloseUsesOnCommand) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  StrictMock<ChannelElementMock> relay;
  relay.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);
  const int channel = relay.getChannelNumber();
  mqtt.test_setChannelsCount(channel + 1);
  const auto command = expectedChannelTopic(channel, "execute_action");

  for (const auto function : {SUPLA_CHANNELFNC_CONTROLLINGTHEGATE,
                              SUPLA_CHANNELFNC_CONTROLLINGTHEGARAGEDOOR,
                              SUPLA_CHANNELFNC_CONTROLLINGTHEDOORLOCK,
                              SUPLA_CHANNELFNC_CONTROLLINGTHEGATEWAYLOCK}) {
    SCOPED_TRACE(function);
    relay.getChannel()->setDefaultFunction(function);
    EXPECT_CALL(relay, handleNewValueFromServer(_))
        .WillOnce([channel](TSD_SuplaChannelNewValue *value) {
          EXPECT_EQ(value->ChannelNumber, channel);
          EXPECT_EQ(value->value[0], 1);
          return 1;
        });
    EXPECT_TRUE(mqtt.processData(command.c_str(), "OPEN_CLOSE"));
    EXPECT_TRUE(mqtt.processData(command.c_str(), "OPEN_CLOSE_EXTRA"));
    EXPECT_TRUE(testing::Mock::VerifyAndClearExpectations(&relay));
  }
  relay.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);
  EXPECT_TRUE(mqtt.processData(command.c_str(), "OPEN_CLOSE"));

  relay.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEGATE);
  EXPECT_CALL(mqtt, subscribeTest(
      StrEq(expectedChannelTopic(channel, "set/on")), 0));
  EXPECT_CALL(mqtt, subscribeTest(StrEq(command), 0));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "relay.impulse_gate.commands",
                      "Command topics for an impulse relay",
                      SUPLA_CHANNELTYPE_RELAY,
                      SUPLA_CHANNELFNC_CONTROLLINGTHEGATE,
                      channel,
                      "public",
                      kExpectedPrefix);
    mqtt.subscribeChannel(channel);
  }
}

TEST_F(MqttChannelDispatchTests, relayFunctionChangeRemovesObsoleteDiscovery) {
  SuplaDeviceClass sd;
  NiceMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  ChannelElementMock relay;
  relay.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);
  const int channel = relay.getChannelNumber();
  mqtt.test_setChannelsCount(channel + 1);
  const auto button = expectedDiscoveryTopic("button", channel, 1);

  relay.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);
  mqtt.processConfigChanges();

  EXPECT_CALL(mqtt, subscribeTest(_, _)).Times(0);
  EXPECT_CALL(mqtt, unsubscribeTest(_)).Times(0);
  EXPECT_CALL(mqtt, publishTest(_, _, _, _)).Times(testing::AnyNumber());
  EXPECT_CALL(mqtt, publishTest(StrEq(button), Not(StrEq("")), 0, true));
  relay.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEGATE);
  mqtt.processConfigChanges();
  ASSERT_TRUE(testing::Mock::VerifyAndClearExpectations(&mqtt));

  EXPECT_CALL(mqtt, subscribeTest(_, _)).Times(0);
  EXPECT_CALL(mqtt, unsubscribeTest(_)).Times(0);
  EXPECT_CALL(mqtt, publishTest(_, _, _, _)).Times(testing::AnyNumber());
  expectEmptyDiscovery(mqtt, "button", channel, 1);
  expectEmptyDiscovery(mqtt, "cover", channel);
  relay.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);
  mqtt.processConfigChanges();
  ASSERT_TRUE(testing::Mock::VerifyAndClearExpectations(&mqtt));

  EXPECT_CALL(mqtt, subscribeTest(
      StrEq(expectedChannelTopic(channel, "set/on")), 0));
  EXPECT_CALL(mqtt, subscribeTest(
      StrEq(expectedChannelTopic(channel, "execute_action")), 0));
  mqtt.publishDeviceStatus(true);
  mqtt.publishChannelSetup(channel);
}

TEST_F(MqttChannelDispatchTests, relaySetupRetriesOnlyFailedSubscription) {
  class FailingMqtt : public MqttTestMock {
   public:
    using MqttTestMock::MqttTestMock;

    bool subscribeImp(const char *topic, int qos) override {
      MqttTestMock::subscribeImp(topic, qos);
      return !failAction ||
             !std::string_view(topic).ends_with("/execute_action");
    }

    bool failAction = true;
  };

  SuplaDeviceClass sd;
  NiceMock<FailingMqtt> mqtt(&sd);
  initMqtt(sd, mqtt);
  ChannelElementMock relay;
  relay.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);
  relay.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);
  const int channel = relay.getChannelNumber();
  mqtt.test_setChannelsCount(channel + 1);
  const auto on = expectedChannelTopic(channel, "set/on");
  const auto action = expectedChannelTopic(channel, "execute_action");

  EXPECT_CALL(mqtt, subscribeTest(StrEq(on), 0));
  EXPECT_CALL(mqtt, subscribeTest(StrEq(action), 0));
  mqtt.processConfigChanges();
  ASSERT_TRUE(testing::Mock::VerifyAndClearExpectations(&mqtt));

  mqtt.failAction = false;
  EXPECT_CALL(mqtt, subscribeTest(_, _)).Times(0);
  EXPECT_CALL(mqtt, subscribeTest(StrEq(action), 0));
  relay.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEGATE);
  mqtt.processConfigChanges();
}

TEST_F(MqttChannelDispatchTests, publishHADiscoveryCoversRelaySwitchVariants) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  struct Case {
    int function;
    const char *topic_type;
  };

  const std::vector<Case> cases = {
      {SUPLA_CHANNELFNC_POWERSWITCH, "switch"},
      {SUPLA_CHANNELFNC_LIGHTSWITCH, "light"},
      {SUPLA_CHANNELFNC_PUMPSWITCH, "switch"},
      {SUPLA_CHANNELFNC_HEATORCOLDSOURCESWITCH, "switch"},
  };

  ChannelElementMock relay;
  relay.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);
  mqtt.test_setChannelsCount(255);

  MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                    "home_assistant.relay.switch_variants",
                    "Home Assistant discovery for switch relay variants",
                    SUPLA_CHANNELTYPE_RELAY,
                    SUPLA_CHANNELFNC_POWERSWITCH,
                    relay.getChannelNumber(),
                    "home_assistant",
                    kExpectedPrefix);
  for (const auto &item : cases) {
    relay.getChannel()->setDefaultFunction(item.function);

    auto payload = baseDiscoveryPayload(relay.getChannelNumber());
    payload["name"] = std::string("#") +
                      std::to_string(relay.getChannelNumber()) + " " +
                      Supla::getRelayChannelName(item.function);
    payload["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix + "_" +
                         std::to_string(relay.getChannelNumber()) + "_0";
    payload["qos"] = 0;
    payload["ret"] = false;
    payload["opt"] = false;
    payload["stat_t"] = "~/state/on";
    payload["cmd_t"] = "~/set/on";
    payload["pl_on"] = "true";
    payload["pl_off"] = "false";

    EXPECT_CALL(mqtt,
                publishTest(StrEq(expectedDiscoveryTopic(
                                item.topic_type, relay.getChannelNumber(), 0)),
                            JsonEq(jsonToString(payload)),
                            0,
                            true));
    expectRelayDiscoveryCleanup(
        mqtt, relay.getChannelNumber(), item.topic_type);
    mqtt.publishHADiscovery(relay.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests,
       publishHADiscoveryUsesRelayRollerShutterPairSecondaryChannel) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  Supla::Control::RelayRollerShutterPair pair(1, 2);
  pair.getSecondaryChannel()->setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);
  mqtt.test_setChannelsCount(255);

  const int channelNumber = pair.getSecondaryChannelNumber();
  auto payload = baseDiscoveryPayload(channelNumber);
  payload["name"] = std::string("#") + std::to_string(channelNumber) + " " +
                    Supla::getRelayChannelName(SUPLA_CHANNELFNC_POWERSWITCH);
  payload["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix + "_" +
                       std::to_string(channelNumber) + "_0";
  payload["qos"] = 0;
  payload["ret"] = false;
  payload["opt"] = false;
  payload["stat_t"] = "~/state/on";
  payload["cmd_t"] = "~/set/on";
  payload["pl_on"] = "true";
  payload["pl_off"] = "false";

  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedDiscoveryTopic("switch", channelNumber, 0)),
                  JsonEq(jsonToString(payload)),
                  0,
                  true));
  expectRelayDiscoveryCleanup(mqtt, channelNumber, "switch");
  mqtt.publishHADiscovery(channelNumber);
}

TEST_F(MqttChannelDispatchTests,
       publishHADiscoveryClearsRelayRollerShutterPairUnavailableSecondary) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  Supla::Control::RelayRollerShutterPair pair(1, 2);
  pair.getSecondaryChannel()->setStateOnlineAndNotAvailable();
  mqtt.test_setChannelsCount(255);

  const int channelNumber = pair.getSecondaryChannelNumber();
  expectRelayDiscoveryCleanup(mqtt, channelNumber, nullptr);

  mqtt.publishHADiscovery(channelNumber);
}

TEST_F(MqttChannelDispatchTests,
       relayRollerShutterModeChangeRefreshesBothChannelsDiscovery) {
  SuplaDeviceClass sd;
  NiceMock<MqttTestMock> mqtt(&sd);
  NiceMock<DigitalInterfaceMock> ioMock;
  SimpleTime time;
  initMqtt(sd, mqtt);

  Supla::Control::RelayRollerShutterPair pair(1, 2);
  const int primaryChannel = pair.getChannelNumber();
  const int secondaryChannel = pair.getSecondaryChannelNumber();
  mqtt.test_setChannelsCount(secondaryChannel + 1);

  EXPECT_CALL(mqtt, publishTest(_, _, _, _)).Times(testing::AnyNumber());
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedDiscoveryTopic("light", primaryChannel)),
                  Not(StrEq("")),
                  0,
                  true));
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedDiscoveryTopic("light", secondaryChannel)),
                  Not(StrEq("")),
                  0,
                  true));

  mqtt.notifyConfigChange(primaryChannel);
  mqtt.notifyConfigChange(secondaryChannel);
  mqtt.processConfigChanges();
  testing::Mock::VerifyAndClearExpectations(&mqtt);

  TSD_ChannelConfig config = {};
  config.ChannelNumber = primaryChannel;
  config.Func = SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER;
  config.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;

  EXPECT_CALL(mqtt, publishTest(_, _, _, _)).Times(testing::AnyNumber());
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedDiscoveryTopic("cover", primaryChannel)),
                  Not(StrEq("")),
                  0,
                  true));
  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedDiscoveryTopic("light", secondaryChannel)),
                  StrEq(""),
                  0,
                  true));
  EXPECT_CALL(mqtt,
              unsubscribeTest(HasSubstr("/channels/" +
                                        std::to_string(primaryChannel) + "/")))
      .Times(0);
  EXPECT_CALL(mqtt, unsubscribeTest(StrEq(
      expectedChannelTopic(primaryChannel, "set/on"))));
  EXPECT_CALL(mqtt,
              subscribeTest(StrEq(expectedChannelTopic(
                                primaryChannel, "set/closing_percentage")),
                            _));
  EXPECT_CALL(
      mqtt,
      subscribeTest(
          StrEq(expectedChannelTopic(primaryChannel, "execute_action")), _))
      .Times(0);
  EXPECT_CALL(
      mqtt,
      unsubscribeTest(StrEq(expectedChannelTopic(secondaryChannel, "set/on"))));
  EXPECT_CALL(mqtt,
              unsubscribeTest(StrEq(expectedChannelTopic(
                  secondaryChannel, "set/closing_percentage"))));
  EXPECT_CALL(mqtt,
              unsubscribeTest(
                  StrEq(expectedChannelTopic(secondaryChannel, "set/tilt"))));
  EXPECT_CALL(mqtt,
              unsubscribeTest(StrEq(
                  expectedChannelTopic(secondaryChannel, "execute_action"))));
  EXPECT_CALL(
      mqtt,
      subscribeTest(
          HasSubstr("/channels/" + std::to_string(secondaryChannel) + "/"), _))
      .Times(0);

  pair.handleChannelConfig(&config, false);
  mqtt.processConfigChanges();
}

TEST_F(MqttChannelDispatchTests,
       publishHADiscoveryUsesRelayRollerShutterPairPrimaryCurrentFunction) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  Supla::Control::RelayRollerShutterPair pair(1, 2);
  pair.setDefaultFunction(SUPLA_CHANNELFNC_LIGHTSWITCH);
  mqtt.test_setChannelsCount(255);

  const int channelNumber = pair.getChannelNumber();
  auto payload = baseDiscoveryPayload(channelNumber);
  payload["name"] = std::string("#") + std::to_string(channelNumber) + " " +
                    Supla::getRelayChannelName(SUPLA_CHANNELFNC_LIGHTSWITCH);
  payload["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix + "_" +
                       std::to_string(channelNumber) + "_0";
  payload["qos"] = 0;
  payload["ret"] = false;
  payload["opt"] = false;
  payload["stat_t"] = "~/state/on";
  payload["cmd_t"] = "~/set/on";
  payload["pl_on"] = "true";
  payload["pl_off"] = "false";

  EXPECT_CALL(
      mqtt,
      publishTest(StrEq(expectedDiscoveryTopic("light", channelNumber, 0)),
                  JsonEq(jsonToString(payload)),
                  0,
                  true));
  expectRelayDiscoveryCleanup(mqtt, channelNumber, "light");
  mqtt.publishHADiscovery(channelNumber);
}

TEST_F(MqttChannelDispatchTests,
       publishHADiscoveryCoversRollerShutterVariants) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  struct Case {
    int function;
    uint32_t func_bit;
    const char *device_class;
    bool tilt;
  };

  const std::vector<Case> cases = {
      {SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER,
       SUPLA_BIT_FUNC_CONTROLLINGTHEROLLERSHUTTER,
       "shutter",
       false},
      {SUPLA_CHANNELFNC_VERTICAL_BLIND,
       SUPLA_BIT_FUNC_VERTICAL_BLIND,
       "shutter",
       true},
      {SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND,
       SUPLA_BIT_FUNC_CONTROLLINGTHEFACADEBLIND,
       "shutter",
       true},
      {SUPLA_CHANNELFNC_CONTROLLINGTHEROOFWINDOW,
       SUPLA_BIT_FUNC_CONTROLLINGTHEROOFWINDOW,
       "window",
       false},
      {SUPLA_CHANNELFNC_TERRACE_AWNING,
       SUPLA_BIT_FUNC_TERRACE_AWNING,
       "awning",
       false},
      {SUPLA_CHANNELFNC_ROLLER_GARAGE_DOOR,
       SUPLA_BIT_FUNC_ROLLER_GARAGE_DOOR,
       "garage",
       false},
      {SUPLA_CHANNELFNC_CURTAIN, SUPLA_BIT_FUNC_CURTAIN, "curtain", false},
      {SUPLA_CHANNELFNC_PROJECTOR_SCREEN,
       SUPLA_BIT_FUNC_PROJECTOR_SCREEN,
       "shade",
       false},
  };

  ChannelElementMock roller;
  roller.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);
  mqtt.test_setChannelsCount(255);

  MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                    "home_assistant.roller_shutter.variants",
                    "Home Assistant discovery for cover function variants",
                    SUPLA_CHANNELTYPE_RELAY,
                    SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER,
                    roller.getChannelNumber(),
                    "home_assistant",
                    kExpectedPrefix);
  for (const auto &item : cases) {
    roller.getChannel()->setDefaultFunction(item.function);
    roller.getChannel()->setFuncList(item.func_bit);

    auto payload = baseDiscoveryPayload(roller.getChannelNumber());
    payload["name"] = std::string("#") +
                      std::to_string(roller.getChannelNumber()) + " " +
                      Supla::getRelayChannelName(item.function);
    payload["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix + "_" +
                         std::to_string(roller.getChannelNumber()) + "_0";
    payload["qos"] = 0;
    payload["ret"] = false;
    payload["opt"] = false;
    payload["cmd_t"] = "~/execute_action";
    payload["pl_open"] = "REVEAL";
    payload["pl_cls"] = "SHUT";
    payload["pl_stop"] = "STOP";
    payload["set_pos_t"] = "~/set/closing_percentage";
    payload["pos_t"] = "~/state/shut";
    payload["pos_open"] = 0;
    payload["pos_clsd"] = 100;
    payload["pos_tpl"] =
        "{% if value is defined %}{% if value | int < 0 %}0{% elif value | int "
        "> 100 %}100{% else %}{{value | int}}{% endif %}{% else %}0{% endif %}";
    payload["dev_cla"] = item.device_class;
    if (item.tilt) {
      payload["tilt_cmd_t"] = "~/set/tilt";
      payload["tilt_status_t"] = "~/state/tilt";
      payload["tilt_min"] = 100;
      payload["tilt_max"] = 0;
      payload["tilt_opened_value"] = 0;
      payload["tilt_closed_value"] = 100;
      payload["tilt_status_tpl"] =
          "{% if int(value, default=0) <= 0 %}0{% elif value | int > 100 %}"
          "100{% else %}{{value | int}}{% endif %}";
    }

    EXPECT_CALL(mqtt,
                publishTest(StrEq(expectedDiscoveryTopic(
                                "cover", roller.getChannelNumber(), 0)),
                            JsonEq(jsonToString(payload)),
                            0,
                            true));
    expectRelayDiscoveryCleanup(mqtt, roller.getChannelNumber(), "cover");
    mqtt.publishHADiscovery(roller.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests, publishHADiscoveryCoversBinarySensorVariants) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  struct Case {
    int function;
    const char *name_suffix;
    const char *device_class;
    bool open_closed;
  };

  const std::vector<Case> cases = {
      {SUPLA_CHANNELFNC_OPENINGSENSOR_GATEWAY, "Gateway sensor", "door", true},
      {SUPLA_CHANNELFNC_OPENINGSENSOR_GATE, "Gate sensor", "garage_door", true},
      {SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR, "Door sensor", "door", true},
      {SUPLA_CHANNELFNC_OPENINGSENSOR_GARAGEDOOR,
       "Garage door sensor",
       "garage_door",
       true},
      {SUPLA_CHANNELFNC_NOLIQUIDSENSOR, "Liquid sensor", "moisture", false},
      {SUPLA_CHANNELFNC_FLOOD_SENSOR, "Flood sensor", "moisture", false},
      {SUPLA_CHANNELFNC_CONTAINER_LEVEL_SENSOR,
       "Container level sensor",
       nullptr,
       false},
      {SUPLA_CHANNELFNC_OPENINGSENSOR_ROLLERSHUTTER,
       "Roller shutter sensor",
       "window",
       true},
      {SUPLA_CHANNELFNC_OPENINGSENSOR_ROOFWINDOW,
       "Roof window sensor",
       "window",
       true},
      {SUPLA_CHANNELFNC_OPENINGSENSOR_WINDOW, "Window sensor", "window", true},
      {SUPLA_CHANNELFNC_HOTELCARDSENSOR, "Hotel card sensor", nullptr, false},
      {SUPLA_CHANNELFNC_ALARMARMAMENTSENSOR,
       "Alarm armament sensor",
       nullptr,
       false},
      {SUPLA_CHANNELFNC_MAILSENSOR, "Mail sensor", nullptr, false},
      {SUPLA_CHANNELFNC_MOTION_SENSOR, "Motion sensor", nullptr, false},
      {SUPLA_CHANNELFNC_BINARY_SENSOR, "Binary sensor", nullptr, false},
  };

  ChannelElementMock sensor;
  sensor.getChannel()->setType(SUPLA_CHANNELTYPE_BINARYSENSOR);
  mqtt.test_setChannelsCount(255);

  MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                    "home_assistant.binary_sensor.variants",
                    "Home Assistant discovery for binary sensor variants",
                    SUPLA_CHANNELTYPE_BINARYSENSOR,
                    SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR,
                    sensor.getChannelNumber(),
                    "home_assistant",
                    kExpectedPrefix);
  for (const auto &item : cases) {
    sensor.getChannel()->setDefaultFunction(item.function);

    auto payload = baseDiscoveryPayload(sensor.getChannelNumber());
    payload["name"] = std::string("#") +
                      std::to_string(sensor.getChannelNumber()) + " " +
                      item.name_suffix;
    payload["uniq_id"] = std::string("supla_") + kExpectedObjectPrefix + "_" +
                         std::to_string(sensor.getChannelNumber()) + "_0";
    payload["qos"] = 0;
    payload["ret"] = false;
    payload["opt"] = false;
    payload["stat_t"] = "~/state";
    if (item.device_class != nullptr) {
      payload["dev_cla"] = item.device_class;
    }
    if (item.open_closed) {
      payload["payload_on"] = "open";
      payload["payload_off"] = "closed";
    }

    EXPECT_CALL(mqtt,
                publishTest(StrEq(expectedDiscoveryTopic(
                                "binary_sensor", sensor.getChannelNumber(), 0)),
                            JsonEq(jsonToString(payload)),
                            0,
                            true));
    mqtt.publishHADiscovery(sensor.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests, PublishesEventsFromBareAtChannel) {
  SuplaDeviceClass sd;
  Supla::AtChannel channel;
  channel.setType(SUPLA_CHANNELTYPE_ACTIONTRIGGER);
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  mqtt.setRegisteredAndReady();

  const auto topic =
      expectedChannelTopic(channel.getChannelNumber(), "button_long_press");
  EXPECT_CALL(mqtt, publishTest(StrEq(topic), "button_long_press", 0, false));
  channel.pushAction(SUPLA_ACTION_CAP_HOLD);
  channel.sendUpdate();
}

TEST_F(MqttChannelDispatchTests, publishHADiscoveryCoversActionTriggerAllCaps) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock actionTrigger;
  actionTrigger.getChannel()->setType(SUPLA_CHANNELTYPE_ACTIONTRIGGER);
  actionTrigger.getChannel()->setActionTriggerCaps(
      SUPLA_ACTION_CAP_HOLD | SUPLA_ACTION_CAP_TOGGLE_x1 |
      SUPLA_ACTION_CAP_TOGGLE_x2 | SUPLA_ACTION_CAP_TOGGLE_x3 |
      SUPLA_ACTION_CAP_TOGGLE_x4 | SUPLA_ACTION_CAP_TOGGLE_x5 |
      SUPLA_ACTION_CAP_TURN_ON | SUPLA_ACTION_CAP_TURN_OFF);

  mqtt.test_setChannelsCount(255);

  struct Case {
    int action_idx;
    const char *type;
  };

  const std::vector<Case> cases = {
      {0, "button_long_press"},
      {1, "button_short_press"},
      {2, "button_double_press"},
      {3, "button_triple_press"},
      {4, "button_quadruple_press"},
      {5, "button_quintuple_press"},
      {6, "button_turn_on"},
      {7, "button_turn_off"},
  };

  MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                    "home_assistant.action_trigger.all_capabilities",
                    "Home Assistant discovery for action trigger capabilities",
                    SUPLA_CHANNELTYPE_ACTIONTRIGGER,
                    SUPLA_CHANNELFNC_ACTIONTRIGGER,
                    actionTrigger.getChannelNumber(),
                    "home_assistant",
                    kExpectedPrefix);
  for (const auto &item : cases) {
    auto payload = nlohmann::json{
        {"dev",
         {{"ids", "my-device-0405ab"},
          {"mf", "Unknown"},
          {"name", "My Device"},
          {"sw", ""}}},
        {"automation_type", "trigger"},
        {"topic",
         std::string(kExpectedPrefix) + "/channels/" +
             std::to_string(actionTrigger.getChannelNumber()) + "/" +
             item.type},
        {"type", item.type},
        {"subtype", "button_1"},
        {"payload", item.type},
        {"qos", 0},
        {"ret", false},
    };

    EXPECT_CALL(mqtt,
                publishTest(StrEq(expectedDiscoveryTopic(
                                "device_automation",
                                actionTrigger.getChannelNumber(),
                                item.action_idx)),
                            JsonEq(jsonToString(payload)),
                            0,
                            true));
  }
  mqtt.publishHADiscovery(actionTrigger.getChannelNumber());
}

TEST_F(MqttChannelDispatchTests, publishHADiscoveryCoversHvac) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);
  hvac.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  hvac.setSubfunction(SUPLA_HVAC_SUBFUNCTION_HEAT);
  hvac.setMainThermometerChannelNo(hvac.getChannelNumber());

  mqtt.test_setChannelsCount(255);

  const std::string currentTemperatureTopic =
      std::string(kExpectedPrefix) + "/channels/" +
      std::to_string(hvac.getMainThermometerChannelNo()) + "/state/temperature";
  nlohmann::json hvacPayload = {
      {"avty",
       {{{"t", std::string(kExpectedPrefix) + "/state/connected"},
         {"pl_avail", "true"},
         {"pl_not_avail", "false"}},
        {{"t",
          std::string(kExpectedPrefix) + "/channels/" +
              std::to_string(hvac.getChannelNumber()) + "/state/available"},
         {"pl_avail", "true"},
         {"pl_not_avail", "false"}}}},
      {"avty_mode", "all"},
      {"~",
       std::string(kExpectedPrefix) + "/channels/" +
           std::to_string(hvac.getChannelNumber())},
      {"dev",
       {{"ids", "my-device-0405ab"},
        {"mf", "Unknown"},
        {"name", "My Device"},
        {"sw", ""}}},
      {"name",
       std::string("#") + std::to_string(hvac.getChannelNumber()) +
           " Thermostat"},
      {"uniq_id",
       std::string("supla_") + kExpectedObjectPrefix + "_" +
           std::to_string(hvac.getChannelNumber()) + "_0"},
      {"qos", 0},
      {"ret", false},
      {"opt", false},
      {"action_topic", "~/state/action"},
      {"current_temperature_topic", currentTemperatureTopic},
      {"current_humidity_topic", "None"},
      {"max_temp", "-327.68"},
      {"min_temp", "-327.68"},
      {"modes", nlohmann::json::array({"off", "auto", "heat"})},
      {"mode_stat_t", "~/state/mode"},
      {"mode_command_topic", "~/execute_action"},
      {"power_command_topic", "~/execute_action"},
      {"payload_off", "turn_off"},
      {"payload_on", "turn_on"},
      {"temperature_unit", "C"},
      {"temp_step", "0.1"},
      {"temperature_command_topic", "~/set/temperature_setpoint"},
      {"temperature_state_topic", "~/state/temperature_setpoint"},
  };
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "climate", hvac.getChannelNumber(), 0)),
                          JsonEq(jsonToString(hvacPayload)),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "home_assistant.hvac.thermostat_heat",
                      "Home Assistant discovery for a heat thermostat",
                      SUPLA_CHANNELTYPE_HVAC,
                      SUPLA_CHANNELFNC_HVAC_THERMOSTAT,
                      hvac.getChannelNumber(),
                      "home_assistant",
                      kExpectedPrefix);
    mqtt.publishHADiscovery(hvac.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests, publishHADiscoveryCoversHvacCoolSubfunction) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);
  hvac.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  hvac.setSubfunction(SUPLA_HVAC_SUBFUNCTION_COOL);
  hvac.setMainThermometerChannelNo(hvac.getChannelNumber());

  mqtt.test_setChannelsCount(255);

  const std::string currentTemperatureTopic =
      std::string(kExpectedPrefix) + "/channels/" +
      std::to_string(hvac.getMainThermometerChannelNo()) + "/state/temperature";
  nlohmann::json hvacPayload = {
      {"avty",
       {{{"t", std::string(kExpectedPrefix) + "/state/connected"},
         {"pl_avail", "true"},
         {"pl_not_avail", "false"}},
        {{"t",
          std::string(kExpectedPrefix) + "/channels/" +
              std::to_string(hvac.getChannelNumber()) + "/state/available"},
         {"pl_avail", "true"},
         {"pl_not_avail", "false"}}}},
      {"avty_mode", "all"},
      {"~",
       std::string(kExpectedPrefix) + "/channels/" +
           std::to_string(hvac.getChannelNumber())},
      {"dev",
       {{"ids", "my-device-0405ab"},
        {"mf", "Unknown"},
        {"name", "My Device"},
        {"sw", ""}}},
      {"name",
       std::string("#") + std::to_string(hvac.getChannelNumber()) +
           " Thermostat"},
      {"uniq_id",
       std::string("supla_") + kExpectedObjectPrefix + "_" +
           std::to_string(hvac.getChannelNumber()) + "_0"},
      {"qos", 0},
      {"ret", false},
      {"opt", false},
      {"action_topic", "~/state/action"},
      {"current_temperature_topic", currentTemperatureTopic},
      {"current_humidity_topic", "None"},
      {"max_temp", "-327.68"},
      {"min_temp", "-327.68"},
      {"modes", nlohmann::json::array({"off", "auto", "cool"})},
      {"mode_stat_t", "~/state/mode"},
      {"mode_command_topic", "~/execute_action"},
      {"power_command_topic", "~/execute_action"},
      {"payload_off", "turn_off"},
      {"payload_on", "turn_on"},
      {"temperature_unit", "C"},
      {"temp_step", "0.1"},
      {"temperature_command_topic", "~/set/temperature_setpoint"},
      {"temperature_state_topic", "~/state/temperature_setpoint"},
  };
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "climate", hvac.getChannelNumber(), 0)),
                          JsonEq(jsonToString(hvacPayload)),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "home_assistant.hvac.thermostat_cool",
                      "Home Assistant discovery for a cool thermostat",
                      SUPLA_CHANNELTYPE_HVAC,
                      SUPLA_CHANNELFNC_HVAC_THERMOSTAT,
                      hvac.getChannelNumber(),
                      "home_assistant",
                      kExpectedPrefix);
    mqtt.publishHADiscovery(hvac.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests, publishHADiscoveryCoversHvacHeatCoolVariant) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);
  hvac.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL);
  hvac.setMainThermometerChannelNo(hvac.getChannelNumber());

  mqtt.test_setChannelsCount(255);

  const std::string currentTemperatureTopic =
      std::string(kExpectedPrefix) + "/channels/" +
      std::to_string(hvac.getMainThermometerChannelNo()) + "/state/temperature";
  nlohmann::json hvacPayload = {
      {"avty",
       {{{"t", std::string(kExpectedPrefix) + "/state/connected"},
         {"pl_avail", "true"},
         {"pl_not_avail", "false"}},
        {{"t",
          std::string(kExpectedPrefix) + "/channels/" +
              std::to_string(hvac.getChannelNumber()) + "/state/available"},
         {"pl_avail", "true"},
         {"pl_not_avail", "false"}}}},
      {"avty_mode", "all"},
      {"~",
       std::string(kExpectedPrefix) + "/channels/" +
           std::to_string(hvac.getChannelNumber())},
      {"dev",
       {{"ids", "my-device-0405ab"},
        {"mf", "Unknown"},
        {"name", "My Device"},
        {"sw", ""}}},
      {"name",
       std::string("#") + std::to_string(hvac.getChannelNumber()) +
           " Thermostat"},
      {"uniq_id",
       std::string("supla_") + kExpectedObjectPrefix + "_" +
           std::to_string(hvac.getChannelNumber()) + "_0"},
      {"qos", 0},
      {"ret", false},
      {"opt", false},
      {"action_topic", "~/state/action"},
      {"current_temperature_topic", currentTemperatureTopic},
      {"current_humidity_topic", "None"},
      {"max_temp", "-327.68"},
      {"min_temp", "-327.68"},
      {"modes",
       nlohmann::json::array({"off", "auto", "heat", "cool", "heat_cool"})},
      {"mode_stat_t", "~/state/mode"},
      {"mode_command_topic", "~/execute_action"},
      {"power_command_topic", "~/execute_action"},
      {"payload_off", "turn_off"},
      {"payload_on", "turn_on"},
      {"temperature_unit", "C"},
      {"temp_step", "0.1"},
      {"temperature_high_command_topic", "~/set/temperature_setpoint_cool"},
      {"temperature_high_state_topic", "~/state/temperature_setpoint_cool"},
      {"temperature_low_command_topic", "~/set/temperature_setpoint_heat"},
      {"temperature_low_state_topic", "~/state/temperature_setpoint_heat"},
  };
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "climate", hvac.getChannelNumber(), 0)),
                          JsonEq(jsonToString(hvacPayload)),
                          0,
                          true));
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "home_assistant.hvac.thermostat_heat_cool",
                      "Home Assistant discovery for a heat-cool thermostat",
                      SUPLA_CHANNELTYPE_HVAC,
                      SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL,
                      hvac.getChannelNumber(),
                      "home_assistant",
                      kExpectedPrefix);
    mqtt.publishHADiscovery(hvac.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests,
       publishHADiscoveryCoversHvacDifferentialVariant) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);
  hvac.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_HVAC_THERMOSTAT_DIFFERENTIAL);
  hvac.setMainThermometerChannelNo(hvac.getChannelNumber());

  mqtt.test_setChannelsCount(255);

  const std::string currentTemperatureTopic =
      std::string(kExpectedPrefix) + "/channels/" +
      std::to_string(hvac.getMainThermometerChannelNo()) + "/state/temperature";
  nlohmann::json hvacPayload = {
      {"avty",
       {{{"t", std::string(kExpectedPrefix) + "/state/connected"},
         {"pl_avail", "true"},
         {"pl_not_avail", "false"}},
        {{"t",
          std::string(kExpectedPrefix) + "/channels/" +
              std::to_string(hvac.getChannelNumber()) + "/state/available"},
         {"pl_avail", "true"},
         {"pl_not_avail", "false"}}}},
      {"avty_mode", "all"},
      {"~",
       std::string(kExpectedPrefix) + "/channels/" +
           std::to_string(hvac.getChannelNumber())},
      {"dev",
       {{"ids", "my-device-0405ab"},
        {"mf", "Unknown"},
        {"name", "My Device"},
        {"sw", ""}}},
      {"name",
       std::string("#") + std::to_string(hvac.getChannelNumber()) +
           " Thermostat"},
      {"uniq_id",
       std::string("supla_") + kExpectedObjectPrefix + "_" +
           std::to_string(hvac.getChannelNumber()) + "_0"},
      {"qos", 0},
      {"ret", false},
      {"opt", false},
      {"action_topic", "~/state/action"},
      {"current_temperature_topic", currentTemperatureTopic},
      {"current_humidity_topic", "None"},
      {"max_temp", "-327.68"},
      {"min_temp", "-327.68"},
      {"modes", nlohmann::json::array({"off", "auto", "heat"})},
      {"mode_stat_t", "~/state/mode"},
      {"mode_command_topic", "~/execute_action"},
      {"power_command_topic", "~/execute_action"},
      {"payload_off", "turn_off"},
      {"payload_on", "turn_on"},
      {"temperature_unit", "C"},
      {"temp_step", "0.1"},
      {"temperature_command_topic", "~/set/temperature_setpoint"},
      {"temperature_state_topic", "~/state/temperature_setpoint"},
  };
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "climate", hvac.getChannelNumber(), 0)),
                          JsonEq(jsonToString(hvacPayload)),
                          0,
                          true));
  mqtt.publishHADiscovery(hvac.getChannelNumber());
}

TEST_F(MqttChannelDispatchTests,
       publishHADiscoveryCoversHvacDomesticHotWaterVariant) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  OutputSimulatorWithCheck output;
  Supla::Control::HvacBase hvac(&output);
  hvac.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_HVAC_DOMESTIC_HOT_WATER);
  hvac.setMainThermometerChannelNo(hvac.getChannelNumber());

  mqtt.test_setChannelsCount(255);

  const std::string currentTemperatureTopic =
      std::string(kExpectedPrefix) + "/channels/" +
      std::to_string(hvac.getMainThermometerChannelNo()) + "/state/temperature";
  nlohmann::json hvacPayload = {
      {"avty",
       {{{"t", std::string(kExpectedPrefix) + "/state/connected"},
         {"pl_avail", "true"},
         {"pl_not_avail", "false"}},
        {{"t",
          std::string(kExpectedPrefix) + "/channels/" +
              std::to_string(hvac.getChannelNumber()) + "/state/available"},
         {"pl_avail", "true"},
         {"pl_not_avail", "false"}}}},
      {"avty_mode", "all"},
      {"~",
       std::string(kExpectedPrefix) + "/channels/" +
           std::to_string(hvac.getChannelNumber())},
      {"dev",
       {{"ids", "my-device-0405ab"},
        {"mf", "Unknown"},
        {"name", "My Device"},
        {"sw", ""}}},
      {"name",
       std::string("#") + std::to_string(hvac.getChannelNumber()) +
           " Thermostat"},
      {"uniq_id",
       std::string("supla_") + kExpectedObjectPrefix + "_" +
           std::to_string(hvac.getChannelNumber()) + "_0"},
      {"qos", 0},
      {"ret", false},
      {"opt", false},
      {"action_topic", "~/state/action"},
      {"current_temperature_topic", currentTemperatureTopic},
      {"current_humidity_topic", "None"},
      {"max_temp", "-327.68"},
      {"min_temp", "-327.68"},
      {"modes", nlohmann::json::array({"off", "auto", "heat"})},
      {"mode_stat_t", "~/state/mode"},
      {"mode_command_topic", "~/execute_action"},
      {"power_command_topic", "~/execute_action"},
      {"payload_off", "turn_off"},
      {"payload_on", "turn_on"},
      {"temperature_unit", "C"},
      {"temp_step", "0.1"},
      {"temperature_command_topic", "~/set/temperature_setpoint"},
      {"temperature_state_topic", "~/state/temperature_setpoint"},
  };
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic(
                              "climate", hvac.getChannelNumber(), 0)),
                          JsonEq(jsonToString(hvacPayload)),
                          0,
                          true));
  mqtt.publishHADiscovery(hvac.getChannelNumber());
}

TEST_F(MqttChannelDispatchTests, publishHADiscoveryCoversElectricityMeter) {
  SuplaDeviceClass sd;
  NiceMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  Supla::Sensor::ElectricityMeter electricityMeter;
  SimpleTime time;

  electricityMeter.onInit();
  electricityMeter.setFwdActEnergy(0, 1000);
  electricityMeter.setRvrActEnergy(0, 2000);
  electricityMeter.setFwdBalancedEnergy(3000);
  electricityMeter.setRvrBalancedEnergy(4000);
  electricityMeter.setFreq(5000);
  electricityMeter.setVoltage(0, 2300);
  electricityMeter.setCurrent(0, 1234);
  electricityMeter.setPowerActive(0, 123456);
  electricityMeter.setPowerReactive(0, 234567);
  electricityMeter.setPowerApparent(0, 345678);
  electricityMeter.setPowerFactor(0, 876);
  electricityMeter.setPhaseAngle(0, 123);

  electricityMeter.setFwdActEnergy(1, 1001);
  electricityMeter.setRvrActEnergy(1, 2001);
  electricityMeter.setFwdReactEnergy(1, 3001);
  electricityMeter.setRvrReactEnergy(1, 4001);
  electricityMeter.setVoltage(1, 2301);
  electricityMeter.setCurrent(1, 1235);
  electricityMeter.setPowerActive(1, 123457);
  electricityMeter.setPowerReactive(1, 234568);
  electricityMeter.setPowerApparent(1, 345679);
  electricityMeter.setPowerFactor(1, 877);
  electricityMeter.setPhaseAngle(1, 124);

  electricityMeter.setFwdActEnergy(2, 1002);
  electricityMeter.setRvrActEnergy(2, 2002);
  electricityMeter.setFwdReactEnergy(2, 3002);
  electricityMeter.setRvrReactEnergy(2, 4002);
  electricityMeter.setVoltage(2, 2302);
  electricityMeter.setCurrent(2, 1236);
  electricityMeter.setPowerActive(2, 123458);
  electricityMeter.setPowerReactive(2, 234569);
  electricityMeter.setPowerApparent(2, 345680);
  electricityMeter.setPowerFactor(2, 878);
  electricityMeter.setPhaseAngle(2, 125);
  time.advance(10000);
  electricityMeter.iterateAlways();

  mqtt.test_setChannelsCount(255);

  auto expectedEmPayload = [&](int parameterId,
                               const std::string &displayName,
                               const std::string &stateTopic,
                               const std::string &unitOfMeasure,
                               const std::string &statClass,
                               const std::string &deviceClass) {
    nlohmann::json payload =
        baseDiscoveryPayload(electricityMeter.getChannelNumber());
    payload.update({
        {"name",
         std::string("#") +
             std::to_string(electricityMeter.getChannelNumber()) +
             " Electricity Meter (" + displayName + ")"},
        {"uniq_id",
         std::string("supla_") + kExpectedObjectPrefix + "_" +
             std::to_string(electricityMeter.getChannelNumber()) + "_" +
             std::to_string(parameterId)},
        {"qos", 0},
        {"unit_of_meas", unitOfMeasure},
        {"stat_t", "~/state/" + stateTopic},
        {"stat_cla", statClass},
    });
    if (!deviceClass.empty()) {
      payload["dev_cla"] = deviceClass;
    }
    return payload;
  };

  struct EmDiscoveryExpectation {
    int parameter_id;
    const char *display_name;
    const char *state_topic;
    const char *unit_of_measure;
    const char *stat_class;
    const char *device_class;
  };

  const std::vector<EmDiscoveryExpectation> expectations = {
      {1,
       "Total forward active energy",
       "total_forward_active_energy",
       "kWh",
       "total_increasing",
       "energy"},
      {2,
       "Total reverse active energy",
       "total_reverse_active_energy",
       "kWh",
       "total_increasing",
       "energy"},
      {3,
       "Total forward balanced active energy",
       "total_forward_balanced_active_energy",
       "kWh",
       "total_increasing",
       "energy"},
      {4,
       "Total reverse balanced active energy",
       "total_reverse_balanced_active_energy",
       "kWh",
       "total_increasing",
       "energy"},
      {5,
       "Total forward active energy - Phase 1",
       "phases/1/total_forward_active_energy",
       "kWh",
       "total_increasing",
       "energy"},
      {6,
       "Total reverse active energy - Phase 1",
       "phases/1/total_reverse_active_energy",
       "kWh",
       "total_increasing",
       "energy"},
      {7,
       "Total forward reactive energy - Phase 1",
       "phases/1/total_forward_reactive_energy",
       "kvarh",
       "total_increasing",
       "reactive_energy"},
      {8,
       "Total reverse reactive energy - Phase 1",
       "phases/1/total_reverse_reactive_energy",
       "kvarh",
       "total_increasing",
       "reactive_energy"},
      {9,
       "Frequency - Phase 1",
       "phases/1/frequency",
       "Hz",
       "measurement",
       "frequency"},
      {10,
       "Voltage - Phase 1",
       "phases/1/voltage",
       "V",
       "measurement",
       "voltage"},
      {11,
       "Current - Phase 1",
       "phases/1/current",
       "A",
       "measurement",
       "current"},
      {12,
       "Power active - Phase 1",
       "phases/1/power_active",
       "W",
       "measurement",
       "power"},
      {13,
       "Power reactive - Phase 1",
       "phases/1/power_reactive",
       "var",
       "measurement",
       "reactive_power"},
      {14,
       "Power apparent - Phase 1",
       "phases/1/power_apparent",
       "VA",
       "measurement",
       "apparent_power"},
      {15,
       "Power factor - Phase 1",
       "phases/1/power_factor",
       "",
       "measurement",
       "power_factor"},
      {16,
       "Phase angle - Phase 1",
       "phases/1/phase_angle",
       "°",
       "measurement",
       ""},
      {17,
       "Total forward active energy - Phase 2",
       "phases/2/total_forward_active_energy",
       "kWh",
       "total_increasing",
       "energy"},
      {18,
       "Total reverse active energy - Phase 2",
       "phases/2/total_reverse_active_energy",
       "kWh",
       "total_increasing",
       "energy"},
      {19,
       "Total forward reactive energy - Phase 2",
       "phases/2/total_forward_reactive_energy",
       "kvarh",
       "total_increasing",
       "reactive_energy"},
      {20,
       "Total reverse reactive energy - Phase 2",
       "phases/2/total_reverse_reactive_energy",
       "kvarh",
       "total_increasing",
       "reactive_energy"},
      {21,
       "Frequency - Phase 2",
       "phases/2/frequency",
       "Hz",
       "measurement",
       "frequency"},
      {22,
       "Voltage - Phase 2",
       "phases/2/voltage",
       "V",
       "measurement",
       "voltage"},
      {23,
       "Current - Phase 2",
       "phases/2/current",
       "A",
       "measurement",
       "current"},
      {24,
       "Power active - Phase 2",
       "phases/2/power_active",
       "W",
       "measurement",
       "power"},
      {25,
       "Power reactive - Phase 2",
       "phases/2/power_reactive",
       "var",
       "measurement",
       "reactive_power"},
      {26,
       "Power apparent - Phase 2",
       "phases/2/power_apparent",
       "VA",
       "measurement",
       "apparent_power"},
      {27,
       "Power factor - Phase 2",
       "phases/2/power_factor",
       "",
       "measurement",
       "power_factor"},
      {28,
       "Phase angle - Phase 2",
       "phases/2/phase_angle",
       "°",
       "measurement",
       ""},
      {29,
       "Total forward active energy - Phase 3",
       "phases/3/total_forward_active_energy",
       "kWh",
       "total_increasing",
       "energy"},
      {30,
       "Total reverse active energy - Phase 3",
       "phases/3/total_reverse_active_energy",
       "kWh",
       "total_increasing",
       "energy"},
      {31,
       "Total forward reactive energy - Phase 3",
       "phases/3/total_forward_reactive_energy",
       "kvarh",
       "total_increasing",
       "reactive_energy"},
      {32,
       "Total reverse reactive energy - Phase 3",
       "phases/3/total_reverse_reactive_energy",
       "kvarh",
       "total_increasing",
       "reactive_energy"},
      {33,
       "Frequency - Phase 3",
       "phases/3/frequency",
       "Hz",
       "measurement",
       "frequency"},
      {34,
       "Voltage - Phase 3",
       "phases/3/voltage",
       "V",
       "measurement",
       "voltage"},
      {35,
       "Current - Phase 3",
       "phases/3/current",
       "A",
       "measurement",
       "current"},
      {36,
       "Power active - Phase 3",
       "phases/3/power_active",
       "W",
       "measurement",
       "power"},
      {37,
       "Power reactive - Phase 3",
       "phases/3/power_reactive",
       "var",
       "measurement",
       "reactive_power"},
      {38,
       "Power apparent - Phase 3",
       "phases/3/power_apparent",
       "VA",
       "measurement",
       "apparent_power"},
      {39,
       "Power factor - Phase 3",
       "phases/3/power_factor",
       "",
       "measurement",
       "power_factor"},
      {40,
       "Phase angle - Phase 3",
       "phases/3/phase_angle",
       "°",
       "measurement",
       ""},
  };

  for (const auto &expectation : expectations) {
    EXPECT_CALL(
        mqtt,
        publishTest(
            StrEq(expectedDiscoveryTopic("sensor",
                                         electricityMeter.getChannelNumber(),
                                         expectation.parameter_id)),
            JsonEq(jsonToString(expectedEmPayload(expectation.parameter_id,
                                                  expectation.display_name,
                                                  expectation.state_topic,
                                                  expectation.unit_of_measure,
                                                  expectation.stat_class,
                                                  expectation.device_class))),
            0,
            true));
  }
  {
    MQTT_DOC_SCENARIO(mqtt.documentationRecorder(),
                      "home_assistant.electricity_meter",
                      "Home Assistant discovery for an electricity meter",
                      SUPLA_CHANNELTYPE_ELECTRICITY_METER,
                      SUPLA_CHANNELFNC_ELECTRICITY_METER,
                      electricityMeter.getChannelNumber(),
                      "home_assistant",
                      kExpectedPrefix);
    mqtt.publishHADiscovery(electricityMeter.getChannelNumber());
  }
}

TEST_F(MqttChannelDispatchTests, processDataCoversControlTypes) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock roller;
  configureRollerRelay(roller.getChannel(),
                       SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);

  ChannelElementMock dimmer;
  dimmer.getChannel()->setType(SUPLA_CHANNELTYPE_DIMMER);
  dimmer.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_DIMMER);

  ChannelElementMock rgb;
  rgb.getChannel()->setType(SUPLA_CHANNELTYPE_RGBLEDCONTROLLER);
  rgb.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_RGBLIGHTING);

  ChannelElementMock dimmerAndRgb;
  dimmerAndRgb.getChannel()->setType(SUPLA_CHANNELTYPE_DIMMERANDRGBLED);
  dimmerAndRgb.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING);

  ChannelElementMock hvac;
  hvac.getChannel()->setType(SUPLA_CHANNELTYPE_HVAC);
  hvac.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  hvac.getChannel()->setHvacFlagCoolSubfunction(
      Supla::HvacCoolSubfunctionFlag::CoolSubfunction);

  mqtt.test_setChannelsCount(255);

  const auto closingTopic =
      expectedChannelTopic(roller.getChannelNumber(), "set/closing_percentage");
  const std::pair<const char *, int> positions[] = {
      {"0", 10}, {"10", 20}, {"100", 110}};
  for (const auto &[payload, expected] : positions) {
    EXPECT_CALL(roller, handleNewValueFromServer(_))
        .WillOnce([expected](TSD_SuplaChannelNewValue *value) {
          EXPECT_EQ(expected, value->value[0]);
          return 0;
        });
    EXPECT_TRUE(mqtt.processData(closingTopic.c_str(), payload));
  }

  EXPECT_CALL(roller, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(30, value->value[1]);
        return 0;
      });
  EXPECT_TRUE(mqtt.processData(
      (expectedChannelTopic(roller.getChannelNumber(), "set/tilt")).c_str(),
      "20"));

  EXPECT_CALL(roller, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(10, value->value[1]);
        return 0;
      });
  EXPECT_TRUE(mqtt.processData(
      (expectedChannelTopic(roller.getChannelNumber(), "set/tilt")).c_str(),
      "0"));

  EXPECT_CALL(roller, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(110, value->value[1]);
        return 0;
      });
  EXPECT_TRUE(mqtt.processData(
      (expectedChannelTopic(roller.getChannelNumber(), "set/tilt")).c_str(),
      "100"));

  EXPECT_CALL(roller, handleNewValueFromServer(_)).Times(0);
  for (const char *payload : {"", "2X3", "101", "-1", "2147483648"}) {
    SCOPED_TRACE(payload);
    EXPECT_TRUE(mqtt.processData(closingTopic.c_str(), payload));
  }
  EXPECT_TRUE(mqtt.processData(
      (expectedChannelTopic(roller.getChannelNumber(), "set/tilt")).c_str(),
      "malformed"));

  EXPECT_CALL(dimmer, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(55, value->value[0]);
        EXPECT_EQ(RGBW_COMMAND_SET_BRIGHTNESS_WITHOUT_TURN_ON, value->value[6]);
        return 0;
      });
  EXPECT_TRUE(mqtt.processData(
      (expectedChannelTopic(dimmer.getChannelNumber(), "set/brightness"))
          .c_str(),
      "55"));

  EXPECT_CALL(rgb, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(3, value->value[2]);
        EXPECT_EQ(2, value->value[3]);
        EXPECT_EQ(1, value->value[4]);
        EXPECT_EQ(RGBW_COMMAND_SET_RGB_WITHOUT_TURN_ON, value->value[6]);
        return 0;
      });
  EXPECT_TRUE(mqtt.processData(
      (expectedChannelTopic(rgb.getChannelNumber(), "set/color")).c_str(),
      "1,2,3"));

  EXPECT_CALL(rgb, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(44, value->value[1]);
        EXPECT_EQ(RGBW_COMMAND_SET_COLOR_BRIGHTNESS_WITHOUT_TURN_ON,
                  value->value[6]);
        return 0;
      });
  EXPECT_TRUE(mqtt.processData(
      (expectedChannelTopic(rgb.getChannelNumber(), "set/color_brightness"))
          .c_str(),
      "44"));

  EXPECT_CALL(rgb, handleNewValueFromServer(_)).Times(0);
  const auto colorTopic =
      expectedChannelTopic(rgb.getChannelNumber(), "set/color");
  for (const char *payload : {",2,3", "1,,3", "1,2,", "4294967296,2,3"}) {
    SCOPED_TRACE(payload);
    EXPECT_FALSE(mqtt.processData(colorTopic.c_str(), payload));
  }

  EXPECT_CALL(dimmerAndRgb, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(7, value->value[2]);
        EXPECT_EQ(8, value->value[3]);
        EXPECT_EQ(9, value->value[4]);
        EXPECT_EQ(RGBW_COMMAND_SET_RGB_WITHOUT_TURN_ON, value->value[6]);
        return 0;
      });
  EXPECT_TRUE(mqtt.processData(
      (expectedChannelTopic(dimmerAndRgb.getChannelNumber(), "set/color"))
          .c_str(),
      "9,8,7"));

  EXPECT_CALL(dimmerAndRgb, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(66, value->value[1]);
        EXPECT_EQ(RGBW_COMMAND_SET_COLOR_BRIGHTNESS_WITHOUT_TURN_ON,
                  value->value[6]);
        return 0;
      });
  EXPECT_TRUE(
      mqtt.processData((expectedChannelTopic(dimmerAndRgb.getChannelNumber(),
                                             "set/color_brightness"))
                           .c_str(),
                       "66"));

  EXPECT_CALL(dimmerAndRgb, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(77, value->value[0]);
        EXPECT_EQ(RGBW_COMMAND_SET_BRIGHTNESS_WITHOUT_TURN_ON, value->value[6]);
        return 0;
      });
  EXPECT_TRUE(mqtt.processData(
      (expectedChannelTopic(dimmerAndRgb.getChannelNumber(), "set/brightness"))
          .c_str(),
      "77"));

  EXPECT_CALL(dimmerAndRgb, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(RGBW_COMMAND_TURN_OFF_RGB, value->value[6]);
        return 0;
      });
  EXPECT_TRUE(
      mqtt.processData((expectedChannelTopic(dimmerAndRgb.getChannelNumber(),
                                             "execute_action/rgb"))
                           .c_str(),
                       "turn_off"));

  EXPECT_CALL(hvac, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        auto *hvacValue = reinterpret_cast<THVACValue *>(value->value);
        EXPECT_EQ(1950, hvacValue->SetpointTemperatureCool);
        EXPECT_TRUE(hvacValue->Flags &
                    SUPLA_HVAC_VALUE_FLAG_SETPOINT_TEMP_COOL_SET);
        return 0;
      });
  EXPECT_TRUE(
      mqtt.processData((expectedChannelTopic(hvac.getChannelNumber(),
                                             "set/temperature_setpoint"))
                           .c_str(),
                       "19.5"));

  EXPECT_CALL(hvac, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        auto *hvacValue = reinterpret_cast<THVACValue *>(value->value);
        EXPECT_EQ(1850, hvacValue->SetpointTemperatureHeat);
        EXPECT_TRUE(hvacValue->Flags &
                    SUPLA_HVAC_VALUE_FLAG_SETPOINT_TEMP_HEAT_SET);
        return 0;
      });
  EXPECT_TRUE(
      mqtt.processData((expectedChannelTopic(hvac.getChannelNumber(),
                                             "set/temperature_setpoint_heat"))
                           .c_str(),
                       "18,509"));

  EXPECT_CALL(hvac, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        auto *hvacValue = reinterpret_cast<THVACValue *>(value->value);
        EXPECT_EQ(2250, hvacValue->SetpointTemperatureCool);
        EXPECT_TRUE(hvacValue->Flags &
                    SUPLA_HVAC_VALUE_FLAG_SETPOINT_TEMP_COOL_SET);
        return 0;
      });
  EXPECT_TRUE(
      mqtt.processData((expectedChannelTopic(hvac.getChannelNumber(),
                                             "set/temperature_setpoint_cool"))
                           .c_str(),
                       "22.5"));

  EXPECT_CALL(hvac, handleNewValueFromServer(_)).Times(0);
  for (const char *suffix : {"set/temperature_setpoint",
                             "set/temperature_setpoint_heat",
                             "set/temperature_setpoint_cool"}) {
    SCOPED_TRACE(suffix);
    const auto topic = expectedChannelTopic(hvac.getChannelNumber(), suffix);
    for (const char *payload :
         {"", "abc", "2X3", "+", ".", "20.12X", "20.1.2",
          "327.68", "-327.69", "99999999999999"}) {
      SCOPED_TRACE(payload);
      EXPECT_TRUE(mqtt.processData(topic.c_str(), payload));
    }
  }
}

TEST_F(MqttChannelDispatchTests, processDataDispatchesDimmerActionsOnce) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock dimmer;
  dimmer.getChannel()->setType(SUPLA_CHANNELTYPE_DIMMER);
  dimmer.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_DIMMER);
  mqtt.test_setChannelsCount(255);

  expectLightActions(mqtt, dimmer, "execute_action", kDimmerActionCodes);
}

TEST_F(MqttChannelDispatchTests, processDataDispatchesRgbActionsOnce) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock rgb;
  rgb.getChannel()->setType(SUPLA_CHANNELTYPE_RGBLEDCONTROLLER);
  rgb.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_RGBLIGHTING);
  mqtt.test_setChannelsCount(255);

  expectLightActions(mqtt, rgb, "execute_action", kRgbActionCodes);
}

TEST_F(MqttChannelDispatchTests,
       processDataDispatchesCombinedLightActionsOnce) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock dimmerAndRgb;
  dimmerAndRgb.getChannel()->setType(SUPLA_CHANNELTYPE_DIMMERANDRGBLED);
  dimmerAndRgb.getChannel()->setDefaultFunction(
      SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING);
  mqtt.test_setChannelsCount(255);

  expectLightActions(mqtt, dimmerAndRgb, "execute_action/rgb", kRgbActionCodes);
  expectLightActions(
      mqtt, dimmerAndRgb, "execute_action/dimmer", kDimmerActionCodes);
}

TEST_F(MqttChannelDispatchTests, processDataCoversHvacActionsAndBoundaries) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock hvac;
  hvac.getChannel()->setType(SUPLA_CHANNELTYPE_HVAC);
  hvac.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  mqtt.test_setChannelsCount(255);

  const std::vector<std::pair<const char *, int>> actions = {
      {"turn_on", SUPLA_HVAC_MODE_CMD_TURN_ON},
      {"turn_off", SUPLA_HVAC_MODE_OFF},
      {"off", SUPLA_HVAC_MODE_OFF},
      {"toggle", SUPLA_HVAC_MODE_CMD_TURN_ON},
      {"auto", SUPLA_HVAC_MODE_CMD_WEEKLY_SCHEDULE},
      {"heat", SUPLA_HVAC_MODE_HEAT},
      {"cool", SUPLA_HVAC_MODE_COOL},
      {"heat_cool", SUPLA_HVAC_MODE_HEAT_COOL},
  };
  const auto actionTopic =
      expectedChannelTopic(hvac.getChannelNumber(), "execute_action");
  for (const auto &[payload, expectedMode] : actions) {
    EXPECT_CALL(hvac, handleNewValueFromServer(_))
        .WillOnce([expectedMode](TSD_SuplaChannelNewValue *value) {
          auto *hvacValue = reinterpret_cast<THVACValue *>(value->value);
          EXPECT_EQ(expectedMode, hvacValue->Mode);
          return 0;
        });
    EXPECT_TRUE(mqtt.processData(actionTopic.c_str(), payload));
  }

  EXPECT_CALL(hvac, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        auto *hvacValue = reinterpret_cast<THVACValue *>(value->value);
        EXPECT_EQ(1950, hvacValue->SetpointTemperatureHeat);
        EXPECT_TRUE(hvacValue->Flags &
                    SUPLA_HVAC_VALUE_FLAG_SETPOINT_TEMP_HEAT_SET);
        return 0;
      });
  EXPECT_TRUE(mqtt.processData(
      expectedChannelTopic(hvac.getChannelNumber(), "set/temperature_setpoint")
          .c_str(),
      "19.5"));

  EXPECT_CALL(hvac, handleNewValueFromServer(_)).Times(0);
  EXPECT_TRUE(mqtt.processData(
      expectedChannelTopic(hvac.getChannelNumber(), "set/temperature_setpoint")
          .c_str(),
      "9999"));
  EXPECT_TRUE(mqtt.processData(actionTopic.c_str(), "unsupported"));
}

TEST_F(MqttChannelDispatchTests, HvacCommandCarriesSecondaryChannelNumber) {
  class HvacWithSecondaryChannel : public ChannelElementMock {
   public:
    Supla::Channel *getSecondaryChannel() override { return &secondary; }
    const Supla::Channel *getSecondaryChannel() const override {
      return &secondary;
    }

    void fillSuplaChannelNewValue(TSD_SuplaChannelNewValue *value) override {
      EXPECT_EQ(secondary.getChannelNumber(), value->ChannelNumber);
    }

   private:
    Supla::Channel secondary;
  };

  SuplaDeviceClass sd;
  StrictMock<HvacWithSecondaryChannel> hvac;
  auto channel = hvac.getSecondaryChannel();
  channel->setType(SUPLA_CHANNELTYPE_HVAC);
  channel->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  const int number = channel->getChannelNumber();
  ASSERT_NE(hvac.getChannelNumber(), number);
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  EXPECT_CALL(hvac, handleNewValueFromServer(_))
      .WillOnce([number](TSD_SuplaChannelNewValue *value) {
        EXPECT_EQ(number, value->ChannelNumber);
        const auto *hvacValue =
            reinterpret_cast<const THVACValue *>(value->value);
        EXPECT_EQ(1950, hvacValue->SetpointTemperatureHeat);
        return 0;
      });
  const auto topic = expectedChannelTopic(number, "set/temperature_setpoint");
  EXPECT_TRUE(mqtt.processData(topic.c_str(), "19.5"));
}

TEST_F(MqttChannelDispatchTests, processDataHvacToggleTurnsOffActiveHvac) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);

  ChannelElementMock hvac;
  hvac.getChannel()->setType(SUPLA_CHANNELTYPE_HVAC);
  hvac.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  hvac.getChannel()->setHvacMode(SUPLA_HVAC_MODE_HEAT);
  hvac.getChannel()->setHvacIsOn(true);
  mqtt.test_setChannelsCount(255);

  EXPECT_CALL(hvac, handleNewValueFromServer(_))
      .WillOnce([](TSD_SuplaChannelNewValue *value) {
        auto *hvacValue = reinterpret_cast<THVACValue *>(value->value);
        EXPECT_EQ(SUPLA_HVAC_MODE_OFF, hvacValue->Mode);
        return 0;
      });

  const auto actionTopic =
      expectedChannelTopic(hvac.getChannelNumber(), "execute_action");
  EXPECT_TRUE(mqtt.processData(actionTopic.c_str(), "toggle"));
}

TEST_F(MqttChannelDispatchTests, HvacCommandsDoNotInferStateDuringUpdate) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  ChannelElementMock hvac;
  hvac.getChannel()->setType(SUPLA_CHANNELTYPE_HVAC);
  hvac.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  hvac.getChannel()->setStateFirmwareUpdateOngoing();
  mqtt.test_setChannelsCount(255);
  const int number = hvac.getChannelNumber();
  EXPECT_CALL(hvac, handleNewValueFromServer(_)).Times(0);
  EXPECT_TRUE(mqtt.processData(
      expectedChannelTopic(number, "execute_action").c_str(), "toggle"));
  EXPECT_TRUE(mqtt.processData(
      expectedChannelTopic(number, "set/temperature_setpoint").c_str(), "20"));
}

TEST_F(MqttChannelDispatchTests, processDataHvacToggleUsesSemanticIsOnState) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  mqtt.test_setChannelsCount(255);

  auto expectToggle = [&](bool proportional,
                          uint8_t percent,
                          bool isOn,
                          uint8_t expectedRaw,
                          int expectedMode) {
    ChannelElementMock hvac;
    hvac.getChannel()->setType(SUPLA_CHANNELTYPE_HVAC);
    hvac.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
    if (proportional) {
      hvac.getChannel()->setHvacIsOnPercent(percent);
    } else {
      hvac.getChannel()->setHvacIsOn(isOn);
    }
    EXPECT_EQ(expectedRaw, hvac.getChannel()->getHvacIsOnRaw());

    EXPECT_CALL(hvac, handleNewValueFromServer(_))
        .WillOnce([expectedMode](TSD_SuplaChannelNewValue *value) {
          auto *hvacValue = reinterpret_cast<THVACValue *>(value->value);
          EXPECT_EQ(expectedMode, hvacValue->Mode);
          return 0;
        });

    const auto actionTopic =
        expectedChannelTopic(hvac.getChannelNumber(), "execute_action");
    EXPECT_TRUE(mqtt.processData(actionTopic.c_str(), "toggle"));
  };

  expectToggle(false, 0, false, 0, SUPLA_HVAC_MODE_CMD_TURN_ON);
  expectToggle(false, 0, true, 1, SUPLA_HVAC_MODE_OFF);
  expectToggle(true, 0, false, 2, SUPLA_HVAC_MODE_CMD_TURN_ON);
  expectToggle(true, 50, false, 52, SUPLA_HVAC_MODE_OFF);
}

TEST_F(MqttChannelDispatchTests,
       processDataRoutesRelayRollerShutterPairSecondaryRelayTopic) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  DigitalInterfaceMock ioMock;
  const int gpio0 = 1;
  const int gpio1 = 2;
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  mqtt.test_setChannelsCount(255);

  ASSERT_EQ(Supla::Element::getElementByChannelNumber(
                pair.getSecondaryChannelNumber()),
            &pair);
  ASSERT_FALSE(pair.getSecondaryChannel()->isRollerShutterRelayType());
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(2);
  EXPECT_CALL(ioMock, pinMode(gpio0, OUTPUT));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(2);
  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  pair.onInit();

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1)).Times(0);
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 1));

  EXPECT_TRUE(mqtt.processData(
      (expectedChannelTopic(pair.getSecondaryChannelNumber(), "set/on"))
          .c_str(),
      "true"));
  EXPECT_FALSE(pair.getChannel()->getValueBool());
  EXPECT_TRUE(pair.getSecondaryChannel()->getValueBool());
}

TEST_F(MqttChannelDispatchTests,
       processDataRoutesRelayRollerShutterPairPrimaryRelayFunctionTopic) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  DigitalInterfaceMock ioMock;
  const int gpio0 = 1;
  const int gpio1 = 2;
  Supla::Control::RelayRollerShutterPair pair(gpio0, gpio1);
  pair.setDefaultFunction(SUPLA_CHANNELFNC_LIGHTSWITCH);
  mqtt.test_setChannelsCount(255);

  ASSERT_TRUE(pair.getChannel()->isRollerShutterRelayType());
  EXPECT_CALL(ioMock, digitalWrite(gpio0, 0)).Times(2);
  EXPECT_CALL(ioMock, pinMode(gpio0, OUTPUT));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 0)).Times(2);
  EXPECT_CALL(ioMock, pinMode(gpio1, OUTPUT));
  pair.onInit();

  EXPECT_CALL(ioMock, digitalWrite(gpio0, 1));
  EXPECT_CALL(ioMock, digitalWrite(gpio1, 1)).Times(0);

  EXPECT_TRUE(mqtt.processData(
      (expectedChannelTopic(pair.getChannelNumber(), "set/on")).c_str(),
      "true"));
  EXPECT_TRUE(pair.getChannel()->getValueBool());
  EXPECT_FALSE(pair.getSecondaryChannel()->getValueBool());
}

TEST_F(MqttChannelDispatchTests,
       processDataRejectsRelayRollerShutterPairUnavailableSecondary) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  Supla::Control::RelayRollerShutterPair pair(1, 2);
  pair.getSecondaryChannel()->setStateOnlineAndNotAvailable();
  mqtt.test_setChannelsCount(255);

  EXPECT_FALSE(mqtt.processData(
      (expectedChannelTopic(pair.getSecondaryChannelNumber(), "set/on"))
          .c_str(),
      "true"));
  EXPECT_FALSE(pair.getSecondaryChannel()->getValueBool());
}

TEST_F(MqttChannelDispatchTests, HandlesChannelNumbersAboveChannelCount) {
  ChannelElementMock relay;
  relay.getChannel()->setType(SUPLA_CHANNELTYPE_RELAY);
  relay.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);
  ChannelElementMock dimmer;
  dimmer.getChannel()->setType(SUPLA_CHANNELTYPE_DIMMER);
  dimmer.getChannel()->setDefaultFunction(SUPLA_CHANNELFNC_DIMMER);
  ASSERT_TRUE(dimmer.getChannel()->setChannelNumber(112));

  SuplaDeviceClass sd;
  NiceMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  mqtt.setRegisteredAndReady();

  EXPECT_CALL(mqtt, publishTest(_, _, _, _)).Times(AtLeast(0));
  EXPECT_CALL(mqtt, subscribeTest(_, _)).Times(AtLeast(0));
  EXPECT_CALL(mqtt,
              publishTest(StrEq(expectedDiscoveryTopic("light", 112)), _, _, _))
      .Times(AtLeast(1));
  EXPECT_CALL(mqtt, subscribeTest(HasSubstr("/channels/112/"), _))
      .Times(AtLeast(1));
  mqtt.publishChannelSetup(112);

  // gaps between channel numbers are skipped
  EXPECT_CALL(mqtt, publishTest(HasSubstr("/channels/5/"), _, _, _)).Times(0);
  EXPECT_CALL(mqtt, publishTest(HasSubstr("_5_0/"), _, _, _)).Times(0);
  mqtt.publishChannelSetup(5);
}

TEST_F(MqttChannelDispatchTests, LightingUsesFunctionForEveryChannelType) {
  SuplaDeviceClass sd;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  mqtt.test_setChannelsCount(255);
  StrictMock<ChannelElementMock> light;
  const int number = light.getChannelNumber();
  auto channel = light.getChannel();
  channel->setNewValue(9, 8, 7, 42, 0, 25);

  constexpr struct {
    int function;
    const char *whiteEntity;
    bool rgb;
  } functions[] = {
      {SUPLA_CHANNELFNC_NONE, nullptr, false},
      {SUPLA_CHANNELFNC_DIMMER, "Dimmer", false},
      {SUPLA_CHANNELFNC_DIMMER_CCT, "CCT", false},
      {SUPLA_CHANNELFNC_RGBLIGHTING, nullptr, true},
      {SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING, "Dimmer", true},
      {SUPLA_CHANNELFNC_DIMMER_CCT_AND_RGB, "CCT", true},
  };
  using Topics = std::map<std::string, std::string>;
  for (int type : {SUPLA_CHANNELTYPE_DIMMER,
                   SUPLA_CHANNELTYPE_RGBLEDCONTROLLER,
                   SUPLA_CHANNELTYPE_DIMMERANDRGBLED}) {
    channel->setType(type);
    const bool legacyWhite = type == SUPLA_CHANNELTYPE_DIMMER;
    const bool legacyRgb = type == SUPLA_CHANNELTYPE_RGBLEDCONTROLLER;
    const char *whiteOn = legacyWhite ? "state/on" : "state/dimmer/on";
    const char *rgbOn = legacyRgb ? "state/on" : "state/rgb/on";
    const char *whiteAction =
        legacyWhite ? "execute_action" : "execute_action/dimmer";
    const char *rgbAction =
        legacyRgb ? "execute_action" : "execute_action/rgb";

    for (const auto &test : functions) {
      SCOPED_TRACE(testing::Message() << type << '/' << test.function);
      channel->setDefaultFunction(test.function);
      const bool cct = test.whiteEntity &&
                       strcmp(test.whiteEntity, "CCT") == 0;
      Topics states;
      std::set<std::string> subscriptions;
      auto expectState = [&](const char *topic, const char *payload) {
        states.emplace(expectedChannelTopic(number, topic), payload);
      };
      auto expectSubscription = [&](const char *topic) {
        subscriptions.insert(expectedChannelTopic(number, topic));
      };

      if (test.whiteEntity) {
        expectState("state/brightness", "0");
        expectState(whiteOn, "false");
        expectSubscription("set/brightness");
        expectSubscription(whiteAction);
      }
      if (test.rgb) {
        expectState("state/color_brightness", "42");
        expectState("state/color", "9,8,7");
        expectState(rgbOn, "true");
        expectSubscription("set/color_brightness");
        expectSubscription("set/color");
        expectSubscription(rgbAction);
      }
      if (cct) {
        expectState("state/white_temperature", "25");
        expectSubscription("set/white_temperature");
      }

      Topics published;
      auto collectPublish = [&](const std::string &topic,
                                const std::string &payload,
                                int, bool) {
        EXPECT_TRUE(published.emplace(topic, payload).second);
      };
      ON_CALL(mqtt, publishTest(_, _, 0, true))
          .WillByDefault(collectPublish);
      EXPECT_CALL(mqtt, publishTest(_, _, 0, true)).Times(states.size());
      mqtt.publishChannelState(number);
      EXPECT_EQ(states, published);
      ASSERT_TRUE(testing::Mock::VerifyAndClearExpectations(&mqtt));

      std::set<std::string> subscribed;
      ON_CALL(mqtt, subscribeTest(_, 0))
          .WillByDefault([&](const std::string &topic, int) {
            EXPECT_TRUE(subscribed.insert(topic).second);
          });
      EXPECT_CALL(mqtt, subscribeTest(_, 0)).Times(subscriptions.size());
      mqtt.subscribeChannel(number);
      EXPECT_EQ(subscriptions, subscribed);
      ASSERT_TRUE(testing::Mock::VerifyAndClearExpectations(&mqtt));

      auto expectRequest = [&](const char *topic,
                               const char *payload,
                               int command,
                               bool active) {
        if (active) {
          EXPECT_CALL(light, handleNewValueFromServer(_))
              .WillOnce([&](TSD_SuplaChannelNewValue *value) {
                EXPECT_EQ(number, value->ChannelNumber);
                EXPECT_EQ(command, value->value[6]);
                return 0;
              });
        }
        EXPECT_EQ(active,
                  mqtt.processData(expectedChannelTopic(number, topic).c_str(),
                                   payload));
        EXPECT_TRUE(testing::Mock::VerifyAndClearExpectations(&light));
      };
      expectRequest(whiteAction, "TURN_ON", RGBW_COMMAND_TURN_ON_DIMMER,
                    test.whiteEntity != nullptr);
      expectRequest(rgbAction, "TURN_OFF", RGBW_COMMAND_TURN_OFF_RGB, test.rgb);
      expectRequest("set/brightness", "50",
                    RGBW_COMMAND_SET_BRIGHTNESS_WITHOUT_TURN_ON,
                    test.whiteEntity != nullptr);
      expectRequest("set/color_brightness", "50",
                    RGBW_COMMAND_SET_COLOR_BRIGHTNESS_WITHOUT_TURN_ON,
                    test.rgb);
      expectRequest("set/color", "1,2,3", RGBW_COMMAND_SET_RGB_WITHOUT_TURN_ON,
                    test.rgb);
      expectRequest("set/white_temperature", "100",
                    RGBW_COMMAND_SET_WHITE_TEMPERATURE_WITHOUT_TURN_ON, cct);

      published.clear();
      EXPECT_CALL(mqtt, publishTest(_, _, 0, true))
          .Times((test.whiteEntity ? 1 : 0) + test.rgb);
      mqtt.publishHADiscovery(number);
      auto checkEntity = [&](int id, const char *name, const char *stateTopic,
                             const char *actionTopic, bool rgbEntity) {
        const auto topic = expectedDiscoveryTopic("light", number, id);
        auto it = published.find(topic);
        ASSERT_NE(it, published.end());
        auto payload = nlohmann::json::parse(it->second);
        EXPECT_EQ(name, payload.at("name").get<std::string>());
        EXPECT_EQ("~/" + std::string(stateTopic),
                  payload.at("stat_t").get<std::string>());
        EXPECT_EQ("~/" + std::string(actionTopic),
                  payload.at("cmd_t").get<std::string>());
        EXPECT_EQ("supla_" + std::string(kExpectedObjectPrefix) + "_" +
                      std::to_string(number) + "_" + std::to_string(id),
                  payload.at("uniq_id").get<std::string>());
        EXPECT_EQ(rgbEntity, payload.contains("rgb_cmd_t"));
        EXPECT_EQ(cct && !rgbEntity, payload.contains("color_temp_kelvin"));
        if (cct && !rgbEntity) {
          EXPECT_EQ(true, payload.at("color_temp_kelvin"));
          EXPECT_EQ(2700, payload.at("min_kelvin"));
          EXPECT_EQ(6500, payload.at("max_kelvin"));
          EXPECT_EQ("~/set/white_temperature",
                    payload.at("color_temp_command_topic").get<std::string>());
          EXPECT_EQ("~/state/white_temperature",
                    payload.at("color_temp_state_topic").get<std::string>());
          EXPECT_TRUE(payload.contains("color_temp_value_template"));
          EXPECT_TRUE(payload.contains("color_temp_command_template"));
        }
      };
      if (test.whiteEntity) {
        checkEntity(legacyRgb ? 1 : 0, test.whiteEntity, whiteOn, whiteAction,
                    false);
      }
      if (test.rgb) {
        checkEntity(legacyRgb ? 0 : 1, "RGB Lighting", rgbOn, rgbAction, true);
      }
      ASSERT_TRUE(testing::Mock::VerifyAndClear(&mqtt));
    }
  }
}

namespace {

class MqttTestLight : public Supla::Control::LightingPwmBase {
 public:
  void setRGBCCTValueOnDevice(uint32_t[5], int) override {}
};

}  // namespace

TEST_F(MqttChannelDispatchTests, WhiteTemperatureDoesNotChangeOtherValues) {
  SimpleTime time;
  SuplaDeviceClass sd;
  MqttTestLight light;
  StrictMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  const int number = light.getChannelNumber();
  const auto temperature =
      expectedChannelTopic(number, "set/white_temperature");
  const auto color = expectedChannelTopic(number, "set/color");

  time.advance(500);
  light.onInit();
  light.iterateAlways();
  for (int brightness : {0, 35}) {
    light.setRGBCCT(5, 6, 7, 42, brightness, 20);
    for (const char *bad : {"", "-1", "101", " 12", "12 ", "1.5", "+10",
                            "1x", "abc", "100000000000000000000"}) {
      EXPECT_FALSE(mqtt.processData(temperature.c_str(), bad));
    }
    TSD_SuplaChannelNewValue value = {};
    light.fillSuplaChannelNewValue(&value);
    EXPECT_EQ(20, value.value[7]);

    EXPECT_TRUE(mqtt.processData(temperature.c_str(), "0"));
    light.fillSuplaChannelNewValue(&value);
    EXPECT_EQ(0, value.value[7]);

    EXPECT_TRUE(mqtt.processData(temperature.c_str(), "100"));
    light.fillSuplaChannelNewValue(&value);
    EXPECT_EQ(100, value.value[7]);
    EXPECT_EQ(brightness, value.value[0]);
    EXPECT_EQ(42, value.value[1]);
    EXPECT_EQ(5, value.value[4]);
    EXPECT_EQ(6, value.value[3]);
    EXPECT_EQ(7, value.value[2]);
    EXPECT_EQ(brightness != 0, light.isOnW());
    EXPECT_TRUE(light.isOnRGB());

    EXPECT_TRUE(mqtt.processData(color.c_str(), "10,11,12"));
    light.fillSuplaChannelNewValue(&value);
    EXPECT_EQ(100, value.value[7]);
    EXPECT_EQ(brightness, value.value[0]);
    EXPECT_EQ(42, value.value[1]);
    EXPECT_EQ(10, value.value[4]);
    EXPECT_EQ(11, value.value[3]);
    EXPECT_EQ(12, value.value[2]);
  }
}

TEST_F(MqttChannelDispatchTests, LightingReconcilesRetainedTopicsOnReconnect) {
  SuplaDeviceClass sd;
  MqttTestLight light;
  NiceMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  mqtt.setRegisteredAndReady();
  const int number = light.getChannelNumber();
  auto channel = light.getChannel();

  std::map<std::string, std::string> retained;
  std::set<std::string> subscribed;
  std::set<std::string> unsubscribed;
  std::set<std::string> removed;
  ON_CALL(mqtt, publishTest(_, _, _, true))
      .WillByDefault([&](const std::string &topic, const std::string &value,
                         int, bool) {
        if (value.empty()) {
          retained.erase(topic);
          removed.insert(topic);
        } else {
          retained[topic] = value;
        }
      });
  ON_CALL(mqtt, subscribeTest(_, _))
      .WillByDefault([&](const std::string &topic, int) {
        subscribed.insert(topic);
      });
  ON_CALL(mqtt, unsubscribeTest(_))
      .WillByDefault([&](const std::string &topic) {
        subscribed.erase(topic);
        unsubscribed.insert(topic);
      });

  const auto white = expectedDiscoveryTopic("light", number, 0);
  const auto rgb = expectedDiscoveryTopic("light", number, 1);
  const auto available = expectedChannelTopic(number, "state/available");
  const auto whiteTemperature =
      expectedChannelTopic(number, "state/white_temperature");
  const auto brightness = expectedChannelTopic(number, "state/brightness");
  const auto color = expectedChannelTopic(number, "state/color");
  const auto cctCommand = expectedChannelTopic(number, "set/white_temperature");
  const auto rgbAction = expectedChannelTopic(number, "execute_action/rgb");

  mqtt.publishChannelSetup(number);
  ASSERT_TRUE(retained.contains(white));
  const auto rgbConfig = retained.at(rgb);
  ASSERT_TRUE(retained.contains(whiteTemperature));
  ASSERT_TRUE(subscribed.contains(cctCommand));
  const auto allCommands = subscribed;
  EXPECT_EQ(6, allCommands.size());

  EXPECT_CALL(mqtt, publishTest(_, _, _, _)).Times(0);
  EXPECT_CALL(mqtt, subscribeTest(_, _)).Times(0);
  EXPECT_CALL(mqtt, unsubscribeTest(_)).Times(0);
  channel->setSupLanValidityTimeSec(30);
  mqtt.processConfigChanges();
  ASSERT_TRUE(testing::Mock::VerifyAndClearExpectations(&mqtt));

  // A server function change uses the normal channel config path.
  unsubscribed.clear();
  TSD_ChannelConfig config = {};
  config.Func = SUPLA_CHANNELFNC_RGBLIGHTING;
  light.handleChannelConfig(&config, false);
  mqtt.processConfigChanges();
  EXPECT_FALSE(retained.contains(white));
  EXPECT_FALSE(retained.contains(whiteTemperature));
  EXPECT_FALSE(retained.contains(brightness));
  EXPECT_EQ(rgbConfig, retained.at(rgb));
  EXPECT_FALSE(removed.contains(rgb));
  EXPECT_EQ(allCommands, unsubscribed);
  EXPECT_EQ(3, subscribed.size());
  EXPECT_FALSE(mqtt.processData(cctCommand.c_str(), "100"));

  // The local configuration path also marks the channel for setup.
  EXPECT_TRUE(light.setRuntimeFunction(SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING));
  mqtt.processConfigChanges();
  ASSERT_TRUE(retained.contains(white));
  EXPECT_FALSE(retained.contains(whiteTemperature));
  EXPECT_FALSE(subscribed.contains(cctCommand));
  EXPECT_FALSE(removed.contains(rgb));

  mqtt.test_setDisconnected();
  channel->setDefaultFunction(SUPLA_CHANNELFNC_DIMMER_CCT);
  ASSERT_TRUE(retained.contains(rgb));
  ASSERT_TRUE(retained.contains(color));

  // Reconnect runs the same setup even if no value change was transmitted.
  mqtt.setRegisteredAndReady();
  removed.clear();
  mqtt.publishDeviceStatus(true);
  mqtt.publishChannelSetup(number);
  mqtt.processConfigChanges();
  EXPECT_EQ("true", retained.at(std::string(kExpectedPrefix) +
                                "/state/connected"));
  EXPECT_EQ("true", retained.at(available));
  EXPECT_TRUE(retained.contains(white));
  EXPECT_FALSE(removed.contains(white));
  EXPECT_TRUE(retained.contains(whiteTemperature));
  EXPECT_FALSE(retained.contains(rgb));
  EXPECT_FALSE(retained.contains(color));
  EXPECT_EQ(3, subscribed.size());
  EXPECT_TRUE(subscribed.contains(cctCommand));
  EXPECT_FALSE(mqtt.processData(rgbAction.c_str(), "TURN_ON"));

  channel->setStateOffline();
  mqtt.sendChannelValueChanged(number, nullptr, 0, 0);
  EXPECT_EQ("false", retained.at(available));
  EXPECT_TRUE(retained.contains(white));
  EXPECT_FALSE(mqtt.processData(cctCommand.c_str(), "100"));

  channel->setStateOnlineAndNotAvailable();
  mqtt.sendChannelValueChanged(number, nullptr, 0, 0);
  EXPECT_FALSE(retained.contains(white));
  EXPECT_FALSE(retained.contains(whiteTemperature));
  EXPECT_TRUE(subscribed.empty());

  channel->setStateOnline();
  mqtt.sendChannelValueChanged(number, nullptr, 0, 0);
  EXPECT_EQ("true", retained.at(available));
  EXPECT_TRUE(retained.contains(white));
  EXPECT_TRUE(subscribed.contains(cctCommand));

  channel->setDefaultFunction(SUPLA_CHANNELFNC_NONE);
  mqtt.processConfigChanges();
  EXPECT_FALSE(retained.contains(white));
  EXPECT_FALSE(retained.contains(brightness));
  EXPECT_FALSE(retained.contains(whiteTemperature));
  EXPECT_TRUE(subscribed.empty());
}

TEST_F(MqttChannelDispatchTests, DocumentsConfigurableLightingTopics) {
  SuplaDeviceClass sd;
  MqttTestLight light;
  NiceMock<MqttTestMock> mqtt(&sd);
  initMqtt(sd, mqtt);
  const auto number = light.getChannelNumber();
  light.getChannel()->setNewValue(9, 8, 7, 42, 30, 25);

  constexpr struct {
    int function;
    const char *functionName;
    const char *id;
    const char *description;
  } scenarios[] = {
      {SUPLA_CHANNELFNC_DIMMER, "SUPLA_CHANNELFNC_DIMMER",
       "lighting.dimmer", "Dimmer on a configurable lighting channel"},
      {SUPLA_CHANNELFNC_RGBLIGHTING, "SUPLA_CHANNELFNC_RGBLIGHTING",
       "lighting.rgb", "RGB on a configurable lighting channel"},
      {SUPLA_CHANNELFNC_DIMMER_CCT, "SUPLA_CHANNELFNC_DIMMER_CCT",
       "lighting.cct", "Dimmable tunable white lighting"},
      {SUPLA_CHANNELFNC_DIMMER_CCT_AND_RGB,
       "SUPLA_CHANNELFNC_DIMMER_CCT_AND_RGB", "lighting.rgb_cct",
       "Independent tunable white and RGB lighting"},
  };
  for (const auto &scenario : scenarios) {
    light.getChannel()->setDefaultFunction(scenario.function);
    MqttDocumentationScenarioMetadata metadata = {
        scenario.id, scenario.description, "SUPLA_CHANNELTYPE_DIMMERANDRGBLED",
        scenario.functionName, "public", number, kExpectedPrefix};
    {
      MqttDocumentationScenario record(mqtt.documentationRecorder(), metadata);
      mqtt.publishChannelState(number);
      mqtt.subscribeChannel(number);
    }
    metadata.id = "home_assistant." + metadata.id;
    metadata.category = "home_assistant";
    MqttDocumentationScenario record(mqtt.documentationRecorder(), metadata);
    mqtt.publishHADiscovery(number);
  }
}
