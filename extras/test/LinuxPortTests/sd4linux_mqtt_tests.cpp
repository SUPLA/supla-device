// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>
#include <linux_mqtt_client.h>
#include <linux_remote_channel.h>
#include <mqtt_client.h>
#include <supla/source/mqtt_src.h>
#include <supla/output/mqtt.h>

#include <simple_time.h>
#include <supla/parser/simple.h>
#include <supla/element.h>
#include <supla/sensor/electricity_meter_parsed.h>

#include <atomic>
#include <memory>
#include <string>
#include <stdexcept>
#include <thread>
#include <unordered_map>

namespace {
std::unordered_map<std::string, std::string> initialTopics;
bool modifyTopicsDuringInit = false;
int transportStarts = 0;

class MqttTestConfig : public Supla::LinuxYamlConfig {
 public:
  MqttTestConfig() : LinuxYamlConfig("") {
    config = YAML::Load("mqtt: {host: localhost, use_ssl: false}");
  }
  using LinuxYamlConfig::config;
};

void receive(const std::string& topic, const std::string& message) {
  mqtt_response_publish published = {};
  published.topic_name = topic.data();
  published.topic_name_size = topic.size();
  published.application_message = message.data();
  published.application_message_size = message.size();
  Supla::LinuxMqttClient::publishCallback(nullptr, &published);
}
}  // namespace

// Replace transport startup only; exercise the real client and source without
// a broker or a background network thread.
int mqtt_client_init(std::string, int, std::string, std::string, std::string,
                     const std::unordered_map<std::string, std::string>& topics,
                     void (*)(void**, struct mqtt_response_publish*)) {
  ++transportStarts;
  if (modifyTopicsDuringInit) {
    Supla::LinuxMqttClient::getInstance()->subscribeTopic("mqtt-test/init-new");
    receive("mqtt-test/init", "updated");
  }
  initialTopics = topics;
  return 0;
}

void mqtt_client_free() {
}

class LinuxMqttTests : public ::testing::Test {
 protected:
  SimpleTime time;
  MqttTestConfig config;
  std::shared_ptr<Supla::LinuxMqttClient> client =
      Supla::LinuxMqttClient::getInstance(config);
  void SetUp() override { time.advance(1); }
  void TearDown() override {
    client.reset();
    Supla::LinuxMqttClient::getInstance().reset();
  }
};

TEST_F(LinuxMqttTests, RemoteOutputQueuesJsonWithRequestedQosWithoutRetain) {
  for (int qos = 0; qos <= 2; ++qos) {
    config.config = YAML::Load(
        "mqtt: {host: localhost, use_ssl: false}\nsuplan: {enabled: true}\n"
        "supla: {proto: 30}\nremote_channels:\n  door:\n"
        "    delivery: SupLanPeer\n    channel_id: 44\n"
        "    output: {type: MQTT, control_topic: test/door, qos: " +
        std::to_string(qos) + "}");
    ASSERT_TRUE(config.loadChannels());
    Supla::LinuxSupLanConfig lan;
    ASSERT_TRUE(config.getSupLanConfig(&lan));
    ASSERT_EQ(lan.remotes.size(), 1U);
    Supla::LinuxRemoteChannel remote(lan.remotes[0]);
    mqtt_client transport = {};
    transport.error = MQTT_OK;
    alignas(mqtt_queued_message) uint8_t bytes[1024] = {};
    MQTT_PAL_MUTEX_INIT(&transport.mutex);
    mqtt_mq_init(&transport.mq, bytes, sizeof(bytes));
    client->mq_client = &transport;
    TDS_SuplaDeviceChannel_E snapshot = {};
    snapshot.Type = SUPLA_CHANNELTYPE_RELAY;
    snapshot.Default = SUPLA_CHANNELFNC_POWERSWITCH;
    snapshot.value[0] = 1;
    const Supla::ChannelState state(&snapshot, true);
    remote.publish(Supla::ChannelAccessStatus::AUTHORIZED, state, 0);
    remote.publish(Supla::ChannelAccessStatus::AUTHORIZED, state, 1);
    client->mq_client = nullptr;
    pthread_mutex_destroy(&transport.mutex);
    ASSERT_EQ(mqtt_mq_length(&transport.mq), 1);
    EXPECT_EQ(bytes[0], 0x30 | (qos << 1));
    std::string packet(reinterpret_cast<char*>(bytes), sizeof(bytes));
    EXPECT_NE(packet.find("test/door"), std::string::npos);
    EXPECT_NE(packet.find(R"("value":true)"), std::string::npos);
  }
}

TEST_F(LinuxMqttTests, InvalidSecurityCannotCreateSourcesOutputsOrTransport) {
  client.reset();
  Supla::LinuxMqttClient::getInstance().reset();
  const int before = transportStarts;
  for (const char* fields : {"", "use_ssl: true", "use_ssl: broken",
                             "use_ssl: true, verify_ca: []",
                             "use_ssl: false, port: 8883"}) {
    SCOPED_TRACE(fields);
    config.config = YAML::Load(std::string("mqtt: {host: localhost, ") +
                               fields + "}");
    EXPECT_THROW(Supla::LinuxMqttClient::getInstance(config),
                 std::invalid_argument);
    EXPECT_THROW((Supla::Source::Mqtt(config, {"mqtt-test/tls"})),
                 std::invalid_argument);
    EXPECT_THROW((Supla::Output::Mqtt(config, "mqtt-test/tls", 0)),
                 std::invalid_argument);
    EXPECT_FALSE(Supla::LinuxMqttClient::getInstance());
    Supla::LinuxMqttClient::start();
    EXPECT_EQ(transportStarts, before);
  }
}

TEST_F(LinuxMqttTests, ExplicitTlsChoicesAndCaFileReachTheClientUnchanged) {
  for (const char* fields : {"use_ssl: false",
                             "use_ssl: true, verify_ca: false",
                             "use_ssl: true, verify_ca: true",
                             "use_ssl: true, verify_ca: true, "
                             "ca_file: ca.pem"}) {
    SCOPED_TRACE(fields);
    client.reset();
    Supla::LinuxMqttClient::getInstance().reset();
    config.config = YAML::Load(std::string("mqtt: {host: localhost, ") +
                               fields + "}");
    client = Supla::LinuxMqttClient::getInstance(config);
    ASSERT_TRUE(client);
    EXPECT_EQ(client->useSSL, config.getMqttClientUseSSL());
    EXPECT_EQ(client->verifyCA, config.getMqttClientVerifyCA());
    EXPECT_EQ(client->fileCA,
              config.config["mqtt"]["ca_file"].as<std::string>(""));
    const int before = transportStarts;
    Supla::LinuxMqttClient::start();
    EXPECT_EQ(transportStarts, before + 1);
  }
}

TEST_F(LinuxMqttTests, ReturnsIndependentCopyOfLatestMessage) {
  const std::string topic = "mqtt-test/copy";
  client->subscribeTopic(topic);
  std::string message;
  EXPECT_TRUE(client->getMessage(topic, message));
  EXPECT_TRUE(message.empty());
  receive(topic, "first");
  EXPECT_TRUE(client->getMessage(topic, message));
  receive(topic, "last");
  EXPECT_EQ(message, "first");
  EXPECT_TRUE(client->getMessage(topic, message));
  EXPECT_EQ(message, "last");
  client->unsubscribeTopic(topic);
  receive(topic, "late");
  EXPECT_FALSE(client->getMessage(topic, message));
}

TEST_F(LinuxMqttTests, CombinesTopicsInConfiguredOrderIncludingEmptyMessages) {
  Supla::Source::Mqtt source(config,
      {"mqtt-test/first", "mqtt-test/empty", "mqtt-test/last"});
  EXPECT_TRUE(source.getContent().empty());
  receive("mqtt-test/last", "last");
  receive("mqtt-test/first", "first");
  EXPECT_EQ(source.getContent(), "first\n\nlast");
  client->unsubscribeTopic("mqtt-test/empty");
  EXPECT_EQ(source.getContent(), "first\nlast");
  receive("mqtt-test/first", "updated");
  EXPECT_EQ(source.getContent(), "updated\nlast");
  client->unsubscribeTopic("mqtt-test/first");
  EXPECT_EQ(source.getContent(), "last");
}

TEST_F(LinuxMqttTests, RejectsWildcardsInYamlSourceTopics) {
  for (const char* fields : {"state_topic: 'sensors/#'",
                             "state_topic: sensors/+, sub_topics: [temp]",
                             "state_topic: sensors, sub_topics: [temp, '#']"}) {
    SCOPED_TRACE(fields);
    config.config = YAML::Load(std::string(
        "mqtt: {host: localhost, use_ssl: false}\n"
        "sources: {data: {type: MQTT, ") + fields + "}}\n"
        "channels: [{type: VirtualRelay}]\n");
    EXPECT_FALSE(config.loadChannels());
  }
}

TEST_F(LinuxMqttTests, IgnoresMessagesOutsideExactSubscriptions) {
  Supla::Source::Mqtt source(config, {"mqtt-test/state"});
  receive("mqtt-test/state", "current");
  receive("mqtt-test/state/child", "child");
  EXPECT_EQ(source.getContent(), "current");
  std::string message;
  EXPECT_FALSE(client->getMessage("mqtt-test/state/child", message));
}

TEST_F(LinuxMqttTests, InitializationUsesSnapshotOutsideMapLock) {
  client->subscribeTopic("mqtt-test/init");
  receive("mqtt-test/init", "before");
  modifyTopicsDuringInit = true;
  Supla::LinuxMqttClient::start();
  modifyTopicsDuringInit = false;
  EXPECT_EQ(initialTopics.at("mqtt-test/init"), "before");
  EXPECT_EQ(initialTopics.count("mqtt-test/init-new"), 0);
  std::string message;
  EXPECT_TRUE(client->getMessage("mqtt-test/init", message));
  EXPECT_EQ(message, "updated");
  client->unsubscribeTopic("mqtt-test/init");
  client->unsubscribeTopic("mqtt-test/init-new");
}

TEST_F(LinuxMqttTests, ConcurrentReceiveAndContentReadPreserveWholeMessages) {
  Supla::Source::Mqtt source(config,
                            {"mqtt-test/concurrent", "mqtt-test/tail"});
  const std::string first(512, 'a');
  const std::string second(1024, 'b');
  receive("mqtt-test/concurrent", first);
  receive("mqtt-test/tail", "tail");
  std::atomic<bool> start(false);
  std::thread writer([&]() {
    while (!start.load()) {
      std::this_thread::yield();
    }
    for (int i = 0; i < 10000; i++) {
      receive("mqtt-test/concurrent", i % 2 == 0 ? first : second);
    }
  });
  start = true;
  for (int i = 0; i < 10000; i++) {
    const auto content = source.getContent();
    EXPECT_TRUE(content == first + "\ntail" || content == second + "\ntail");
  }
  writer.join();
  EXPECT_EQ(source.getContent(), second + "\ntail");
}

TEST_F(LinuxMqttTests, ConcurrentSubscribeEraseReceiveAndRead) {
  const std::string topic = "mqtt-test/churn";
  client->subscribeTopic(topic);
  const std::string payload(512, 'x');
  std::atomic<bool> start(false);
  std::thread writer([&]() {
    while (!start.load()) {
      std::this_thread::yield();
    }
    for (int i = 0; i < 10000; i++) {
      receive(topic, payload);
    }
  });
  std::thread subscriptions([&]() {
    while (!start.load()) {
      std::this_thread::yield();
    }
    for (int i = 0; i < 10000; i++) {
      client->unsubscribeTopic(topic);
      client->subscribeTopic(topic);
      const auto other = "mqtt-test/rehash/" + std::to_string(i);
      client->subscribeTopic(other);
    }
    for (int i = 0; i < 10000; i++) {
      client->unsubscribeTopic("mqtt-test/rehash/" + std::to_string(i));
    }
  });
  start = true;
  for (int i = 0; i < 10000; i++) {
    std::string message;
    if (client->getMessage(topic, message)) {
      EXPECT_TRUE(message.empty() || message == payload);
    }
  }
  writer.join();
  subscriptions.join();
  receive(topic, "final");
  std::string message;
  EXPECT_TRUE(client->getMessage(topic, message));
  EXPECT_EQ(message, "final");
  client->unsubscribeTopic(topic);
  EXPECT_FALSE(client->getMessage(topic, message));
}

TEST_F(LinuxMqttTests, DocumentSnapshotsPreserveIdentityContentAndReceipt) {
  Supla::Source::Mqtt source(config,
      {"docs/0508", "docs/0505"}, {"0508", "0505"});
  auto documents = source.getDocuments();
  ASSERT_EQ(documents.size(), 2u);
  EXPECT_EQ(documents[0].id, "0508");
  EXPECT_FALSE(documents[0].received);
  receive("docs/0505", "{\n\"data\": {\"val\": 230.5}\n}");
  receive("docs/0508", "");
  documents = source.getDocuments();
  EXPECT_TRUE(documents[0].received);
  EXPECT_TRUE(documents[0].content.empty());
  EXPECT_TRUE(documents[1].received);
  EXPECT_EQ(documents[1].content, "{\n\"data\": {\"val\": 230.5}\n}");
  receive("docs/0508", "4.2");
  EXPECT_EQ(source.getDocuments()[0].content, "4.2");
  EXPECT_TRUE(documents[0].content.empty());
  EXPECT_EQ(source.getDocuments()[1].content, documents[1].content);
  EXPECT_EQ(source.getContent(), "4.2\n" + documents[1].content);
}

TEST_F(LinuxMqttTests, ExpirationIncludesExactDeadlineAndRecoversOnReceive) {
  Supla::Source::Mqtt source(config, {"expiry/boundary"}, {}, 1);
  receive("expiry/boundary", "first");
  time.advance(1000);
  EXPECT_TRUE(source.getDocuments()[0].fresh);
  time.advance(1);
  EXPECT_FALSE(source.getDocuments()[0].fresh);
  EXPECT_TRUE(source.getContent().empty());
  receive("expiry/boundary", "second");
  EXPECT_TRUE(source.getDocuments()[0].fresh);
  EXPECT_EQ(source.getContent(), "second");
}

TEST_F(LinuxMqttTests, ExpirationHandlesMillisRollover) {
  Supla::Source::Mqtt source(config, {"expiry/wrap"}, {}, 1);
  time.value = UINT32_MAX - 500;
  receive("expiry/wrap", "before-wrap");
  time.advance(1000);
  EXPECT_TRUE(source.getDocuments()[0].fresh);
  time.advance(1);
  EXPECT_FALSE(source.getDocuments()[0].fresh);
  receive("expiry/wrap", "after-wrap");
  EXPECT_TRUE(source.getDocuments()[0].fresh);
  EXPECT_EQ(source.getContent(), "after-wrap");
}

TEST_F(LinuxMqttTests, MaximumExpirationEventuallyExpires) {
  Supla::Source::Mqtt source(config, {"expiry/maximum"}, {},
      Supla::Source::Mqtt::MaximumExpirationTimeSec);
  receive("expiry/maximum", "current");
  time.advance(Supla::Source::Mqtt::MaximumExpirationTimeSec * 1000u);
  EXPECT_TRUE(source.getDocuments()[0].fresh);
  time.advance(1);
  EXPECT_FALSE(source.getDocuments()[0].fresh);
}

TEST_F(LinuxMqttTests, RejectsExpirationOutsideMillisRange) {
  EXPECT_THROW((Supla::Source::Mqtt(config, {"expiry/invalid"}, {},
      Supla::Source::Mqtt::MaximumExpirationTimeSec + 1)),
      std::invalid_argument);
}

TEST_F(LinuxMqttTests, ExpiredMessageStaysInvalidAcrossAFullMillisCycle) {
  Supla::Source::Mqtt source(config, {"expiry/cycle"}, {}, 1);
  receive("expiry/cycle", "same-payload");
  time.advance(1001);
  ASSERT_FALSE(source.getDocuments()[0].fresh);
  time.advance(INT32_MAX);
  ASSERT_FALSE(source.getDocuments()[0].fresh);
  time.advance(INT32_MAX - 999);
  ASSERT_EQ(time.value, 1u);  // Same timestamp as the original receipt.
  EXPECT_FALSE(source.getDocuments()[0].fresh);
  EXPECT_TRUE(source.getContent().empty());
  receive("expiry/cycle", "same-payload");
  EXPECT_TRUE(source.getDocuments()[0].fresh);
  EXPECT_EQ(source.getContent(), "same-payload");
}

TEST_F(LinuxMqttTests, SharedTopicHasIndependentExpirationPerSource) {
  Supla::Source::Mqtt shortLived(config, {"expiry/shared"}, {}, 1);
  Supla::Source::Mqtt longLived(config, {"expiry/shared"}, {}, 3);
  Supla::Source::Mqtt unlimited(config, {"expiry/shared"});
  receive("expiry/shared", "current");
  time.advance(1001);
  EXPECT_FALSE(shortLived.getDocuments()[0].fresh);
  EXPECT_TRUE(longLived.getDocuments()[0].fresh);
  EXPECT_EQ(unlimited.getContent(), "current");
  time.advance(2000);
  EXPECT_FALSE(longLived.getDocuments()[0].fresh);
  EXPECT_EQ(unlimited.getContent(), "current");
  receive("expiry/shared", "new");
  EXPECT_TRUE(shortLived.getDocuments()[0].fresh);
  EXPECT_TRUE(longLived.getDocuments()[0].fresh);
}

TEST_F(LinuxMqttTests, RecreatedTopicRevivesExpiredSource) {
  Supla::Source::Mqtt source(config, {"expiry/recreated"}, {}, 1);
  receive("expiry/recreated", "same-payload");
  time.advance(1001);
  ASSERT_FALSE(source.getDocuments()[0].fresh);
  client->unsubscribeTopic("expiry/recreated");
  client->subscribeTopic("expiry/recreated");
  receive("expiry/recreated", "same-payload");
  EXPECT_TRUE(source.getDocuments()[0].fresh);
  EXPECT_EQ(source.getContent(), "same-payload");
}

TEST_F(LinuxMqttTests, ReceiptAtMillisZeroIsValid) {
  Supla::Source::Mqtt source(config, {"expiry/zero"}, {}, 1);
  for (uint32_t timestamp : {UINT32_C(0), UINT32_MAX}) {
    time.value = timestamp;
    receive("expiry/zero", "current");
    EXPECT_TRUE(source.getDocuments()[0].fresh);
    time.advance(1);
    EXPECT_TRUE(source.getDocuments()[0].fresh);
    time.advance(1001);
    EXPECT_FALSE(source.getDocuments()[0].fresh);
  }
}

TEST_F(LinuxMqttTests, DocumentsExpireIndependentlyAndRecover) {
  Supla::Source::Mqtt source(config,
      {"expiry/a", "expiry/b"}, {"a", "b"}, 1);
  Supla::Source::Mqtt unlimited(config,
      {"expiry/a", "expiry/b"}, {"a", "b"});
  receive("expiry/a", "old");
  time.advance(1100);
  receive("expiry/b", "new");
  auto documents = source.getDocuments();
  EXPECT_TRUE(documents[0].received);
  EXPECT_FALSE(documents[0].fresh);
  EXPECT_EQ(documents[0].content, "old");
  EXPECT_TRUE(documents[1].fresh);
  EXPECT_TRUE(source.getContent().empty());
  EXPECT_TRUE(unlimited.getDocuments()[0].fresh);
  EXPECT_EQ(unlimited.getContent(), "old\nnew");
  receive("expiry/a", "renewed");
  EXPECT_TRUE(source.getDocuments()[0].fresh);
  EXPECT_EQ(source.getDocuments()[0].content, "renewed");
}

TEST_F(LinuxMqttTests, ConcurrentDocumentSnapshotKeepsWholePayloadAndMetadata) {
  Supla::Source::Mqtt source(config, {"snapshot/a", "snapshot/b"}, {"a", "b"});
  const std::string first(512, 'a'), second(1024, 'b');
  receive("snapshot/a", first);
  receive("snapshot/b", "constant");
  std::thread writer([&]() {
    for (int i = 0; i < 10000; ++i) {
      receive("snapshot/a", i % 2 ? first : second);
    }
  });
  for (int i = 0; i < 10000; ++i) {
    const auto documents = source.getDocuments();
    EXPECT_EQ(documents[0].id, "a");
    EXPECT_TRUE(documents[0].received);
    EXPECT_TRUE(documents[0].fresh);
    EXPECT_TRUE(documents[0].content == first ||
                documents[0].content == second);
    EXPECT_EQ(documents[1].content, "constant");
  }
  writer.join();
}

TEST_F(LinuxMqttTests, SimpleParserKeepsLegacyIndicesWithMissingMessages) {
  Supla::Source::Mqtt source(config, {"simple/a", "simple/b"});
  Supla::Parser::Simple parser(&source);
  parser.addKey("temperature", 0);
  parser.addKey("humidity", 1);
  EXPECT_FALSE(parser.refreshSource());
  receive("simple/b", "48");
  ASSERT_TRUE(parser.refreshSource());
  // Preserve the legacy omission of leading empty entries in getContent().
  EXPECT_DOUBLE_EQ(parser.getValue("temperature"), 48);
  EXPECT_EQ(parser.getValue("humidity"), 0);
  EXPECT_FALSE(parser.isValid());
  receive("simple/b", "");
  receive("simple/a", "21.5");
  ASSERT_TRUE(parser.refreshSource());
  EXPECT_DOUBLE_EQ(parser.getValue("temperature"), 21.5);
  EXPECT_EQ(parser.getValue("humidity"), 0);
  EXPECT_FALSE(parser.isValid());
  receive("simple/b", "48");
  ASSERT_TRUE(parser.refreshSource());
  EXPECT_DOUBLE_EQ(parser.getValue("humidity"), 48);
  EXPECT_DOUBLE_EQ(parser.getValue("temperature"), 21.5);
}

TEST_F(LinuxMqttTests,
       YamlMeterReadsIndependentDocumentsAndRejectsIncompleteData) {
  mqtt_client transport = {};
  transport.error = MQTT_OK;
  client->mq_client = &transport;
  config.config = YAML::Load(R"(
mqtt: {host: localhost, use_ssl: false}
channels:
- type: ElectricityMeterParsed
  name: meter
  source:
    type: MQTT
    state_topic: data/dev/1/0b04
    sub_topics: ["0509", "0508", "0505"]
    expiration_time_sec: 600
  parser: {type: Json, multi_document: true, refresh_time_ms: 1000}
  wifi_rssi: "0505:/rssi"
  phase_1:
  - voltage: "0505:/data/val"
  - current: "0508:/data/val"
  - power_active: "0509:/data/val"
)");
  ASSERT_EQ(Supla::Element::begin(), nullptr);
  ASSERT_TRUE(config.loadChannels());
  auto* meter = dynamic_cast<Supla::Sensor::ElectricityMeterParsed*>(
      Supla::Element::begin());
  ASSERT_NE(meter, nullptr);
  std::unique_ptr<Supla::Element> cleanup(meter);
  receive("data/dev/1/0b04/0505", R"({"data":{"val":"230.5"},"rssi":-71})");
  receive("data/dev/1/0b04/0508", R"({"data":{"val":"4.2"}})");
  meter->onInit();
  // Missing power blocks measurements, but the voltage document has RSSI.
  TDSC_ChannelState state = {};
  state.ChannelNumber = meter->getChannel()->getChannelNumber();
  meter->handleGetChannelState(&state);
  EXPECT_NE(state.Fields & SUPLA_CHANNELSTATE_FIELD_WIFIRSSI, 0);
  EXPECT_EQ(static_cast<int8_t>(state.WiFiRSSI), -71);
  EXPECT_EQ(meter->getVoltage(0), 0);
  EXPECT_EQ(meter->getCurrent(0), 0u);
  TElectricityMeter_ExtendedValue_V3 value = {};
  meter->updateChannelValues();
  value = *reinterpret_cast<TElectricityMeter_ExtendedValue_V3*>(
      meter->getChannel()->getExtValue()->value);
  EXPECT_EQ(value.m_count, 0);
  // Cache hits must not turn an incomplete snapshot into a valid measurement.
  meter->readValuesFromDevice();
  meter->updateChannelValues();
  value = *reinterpret_cast<TElectricityMeter_ExtendedValue_V3*>(
      meter->getChannel()->getExtValue()->value);
  EXPECT_EQ(value.m_count, 0);
  receive("data/dev/1/0b04/0509", R"({"data":{"val":"966.0"}})");
  time.advance(1001);
  meter->readValuesFromDevice();
  EXPECT_EQ(meter->getVoltage(0), 23050);
  EXPECT_EQ(meter->getCurrent(0), 4200u);
  EXPECT_EQ(meter->getPowerActive(0), 96600000);
  meter->updateChannelValues();
  value = *reinterpret_cast<TElectricityMeter_ExtendedValue_V3*>(
      meter->getChannel()->getExtValue()->value);
  EXPECT_EQ(value.m_count, 1);
  EXPECT_NE(value.measured_values & EM_VAR_VOLTAGE, 0u);
  EXPECT_NE(value.measured_values & EM_VAR_CURRENT, 0u);
  EXPECT_NE(value.measured_values & EM_VAR_POWER_ACTIVE, 0u);
  // A conversion failure must not publish a valid zero, including cache hits.
  receive("data/dev/1/0b04/0508", R"({"data":{"val":"broken"}})");
  time.advance(1001);
  meter->readValuesFromDevice();
  meter->updateChannelValues();
  value = *reinterpret_cast<TElectricityMeter_ExtendedValue_V3*>(
      meter->getChannel()->getExtValue()->value);
  EXPECT_EQ(value.m_count, 0);
  meter->readValuesFromDevice();
  meter->updateChannelValues();
  value = *reinterpret_cast<TElectricityMeter_ExtendedValue_V3*>(
      meter->getChannel()->getExtValue()->value);
  EXPECT_EQ(value.m_count, 0);
  receive("data/dev/1/0b04/0508", R"({"data":{"val":5}})");
  time.advance(1001);
  meter->readValuesFromDevice();
  EXPECT_EQ(meter->getCurrent(0), 5000u);
  EXPECT_EQ(meter->getVoltage(0), 23050);
  client->mq_client = nullptr;
}

TEST_F(LinuxMqttTests, ChannelStateRequiresNewMessagesAfterReconnect) {
  mqtt_client transport = {};
  transport.error = MQTT_OK;
  client->mq_client = &transport;
  config.config = YAML::Load(R"(
mqtt: {host: localhost, use_ssl: false}
channels:
- type: CustomChannel
  channel_type: 1000
  source: {type: MQTT, state_topic: test/simple, sub_topics: [a, b]}
  parser: {type: Simple, refresh_time_ms: 10}
  wifi_rssi: 0
- type: CustomChannel
  channel_type: 1000
  source: {type: MQTT, state_topic: test, sub_topics: [wifi, bridge]}
  parser: {type: Json, multi_document: true, refresh_time_ms: 10}
  wifi_rssi: wifi:/value
  bridge_signal_strength: bridge:/value
)");
  ASSERT_TRUE(config.loadChannels());
  std::unique_ptr<Supla::Element> first(Supla::Element::begin());
  ASSERT_NE(first, nullptr);
  std::unique_ptr<Supla::Element> second(first->next());
  ASSERT_NE(second, nullptr);
  auto state = [](Supla::Element *element) {
    TDSC_ChannelState result = {};
    result.ChannelNumber = element->getChannel()->getChannelNumber();
    element->handleGetChannelState(&result);
    return result;
  };
  receive("test/simple/b", "-84");
  receive("test/wifi", R"({"value":-60})");
  receive("test/bridge", R"({"value":70})");
  first->onInit();
  second->onInit();
  EXPECT_EQ(state(first.get()).Fields & SUPLA_CHANNELSTATE_FIELD_WIFIRSSI, 0);
  receive("test/simple/a", "");
  time.advance(101);
  first->iterateAlways();
  EXPECT_EQ(state(first.get()).Fields & SUPLA_CHANNELSTATE_FIELD_WIFIRSSI, 0);
  receive("test/simple/a", "-65");
  time.advance(101);
  first->iterateAlways();
  EXPECT_EQ(static_cast<int8_t>(state(first.get()).WiFiRSSI), -65);
  EXPECT_NE(state(first.get()).Fields & SUPLA_CHANNELSTATE_FIELD_WIFIRSSI, 0);
  EXPECT_EQ(state(second.get()).BridgeNodeSignalStrength, 70);

  // Even a reconnect between two parser polls invalidates the old messages.
  client->onDisconnect();
  EXPECT_EQ(state(first.get()).Fields & SUPLA_CHANNELSTATE_FIELD_WIFIRSSI, 0);
  receive("test/wifi", R"({"value":-54})");
  time.advance(101);
  first->iterateAlways();
  second->iterateAlways();
  EXPECT_EQ(state(first.get()).Fields & SUPLA_CHANNELSTATE_FIELD_WIFIRSSI, 0);
  const auto partial = state(second.get());
  EXPECT_EQ(static_cast<int8_t>(partial.WiFiRSSI), -54);
  EXPECT_EQ(partial.Fields & SUPLA_CHANNELSTATE_FIELD_BRIDGENODESIGNALSTRENGTH,
            0);

  receive("test/simple/a", "-65");
  time.advance(101);
  first->iterateAlways();
  EXPECT_EQ(state(first.get()).Fields & SUPLA_CHANNELSTATE_FIELD_WIFIRSSI, 0);
  receive("test/simple/b", "-84");
  receive("test/bridge", R"({"value":72})");
  time.advance(101);
  first->iterateAlways();
  second->iterateAlways();
  EXPECT_EQ(static_cast<int8_t>(state(first.get()).WiFiRSSI), -65);
  EXPECT_EQ(state(second.get()).BridgeNodeSignalStrength, 72);
  client->mq_client = nullptr;
}

TEST_F(LinuxMqttTests, ExpirationNeverShiftsSimpleParserIndices) {
  Supla::Source::Mqtt source(config,
      {"expiry-index/a", "expiry-index/b", "expiry-index/c"},
      {"a", "b", "c"}, 1);
  Supla::Parser::Simple parser(&source);
  parser.addKey("a", 0);
  parser.addKey("b", 1);
  parser.addKey("c", 2);

  receive("expiry-index/a", "10");
  receive("expiry-index/c", "30");
  EXPECT_TRUE(source.getContent().empty());
  EXPECT_FALSE(parser.refreshSource());
  EXPECT_DOUBLE_EQ(parser.getValue("b"), 0);
  EXPECT_FALSE(parser.isValid());

  receive("expiry-index/b", "20");
  ASSERT_TRUE(parser.refreshSource());
  EXPECT_DOUBLE_EQ(parser.getValue("b"), 20);
  EXPECT_TRUE(parser.isValid());

  time.advance(1100);
  receive("expiry-index/a", "11");
  receive("expiry-index/c", "31");
  const auto documents = source.getDocuments();
  EXPECT_FALSE(documents[1].fresh);
  EXPECT_EQ(documents[1].content, "20");
  EXPECT_TRUE(documents[0].fresh);
  EXPECT_TRUE(documents[2].fresh);
  EXPECT_TRUE(source.getContent().empty());
  EXPECT_FALSE(parser.refreshSource());
  EXPECT_DOUBLE_EQ(parser.getValue("b"), 0);
  EXPECT_FALSE(parser.isValid());

  receive("expiry-index/b", "21");
  EXPECT_EQ(source.getContent(), "11\n21\n31");
  ASSERT_TRUE(parser.refreshSource());
  EXPECT_DOUBLE_EQ(parser.getValue("a"), 11);
  EXPECT_DOUBLE_EQ(parser.getValue("b"), 21);
  EXPECT_DOUBLE_EQ(parser.getValue("c"), 31);
  EXPECT_TRUE(parser.isValid());

  // A received empty payload also keeps its own position.
  receive("expiry-index/a", "");
  EXPECT_EQ(source.getContent(), "\n21\n31");
  ASSERT_TRUE(parser.refreshSource());
  EXPECT_DOUBLE_EQ(parser.getValue("b"), 21);
  EXPECT_TRUE(parser.isValid());
  EXPECT_DOUBLE_EQ(parser.getValue("a"), 0);
  EXPECT_FALSE(parser.isValid());
}
