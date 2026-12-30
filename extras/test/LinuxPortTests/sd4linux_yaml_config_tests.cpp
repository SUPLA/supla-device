// SPDX-FileCopyrightText: AC SOFTWARE SP. Z. O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <SuplaDevice.h>
#include <config_key_collector.h>
#include <gtest/gtest.h>
#include <linux_remote_channel.h>
#include <protocol_layer_mock.h>
#include <simple_time.h>
#include <config_simulator.h>
#include <supla-common/proto.h>
#include <supla/element.h>
#include <supla/parser/json.h>
#include <supla/parser/parser.h>
#include <supla/protocol/supla_srpc.h>
#include <supla/sensor/electricity_meter_parsed.h>
#include <supla/sensor/thermometer_driver.h>
#include <supla/output/mqtt.h>
#include <supla/source/mqtt_src.h>
#include <supla/source/source.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <atomic>
#include <cstring>
#include <fstream>
#include <filesystem>  // NOLINT(build/c++17)
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <nlohmann/json.hpp>

#include "linux_yaml_config.h"
#include "supla/control/action_trigger_parsed.h"
#include "supla/control/button_parsed.h"
#include "supla/control/custom_hvac.h"
#include "supla/control/custom_relay.h"
#include "supla/control/rgbcct_parsed.h"
#include "supla/control/rgbcct_remote.h"
#include "supla/control/roller_shutter_interface.h"
#include "supla/control/virtual_relay.h"
#include "supla/control/valve_base.h"

extern "C" const char *supla_test_get_last_log();
extern "C" void supla_test_clear_last_log();

namespace Supla::Linux {
void initExtensions() {
}
}  // namespace Supla::Linux

namespace {

class FakeYamlSource : public Supla::Source::Source {
 public:
  std::string getContent() override {
    return content;
  }
  bool isConnected() override { return connected; }
  std::string content;
  bool connected = true;
};

class FakeYamlParser : public Supla::Parser::Parser {
 public:
  explicit FakeYamlParser(Supla::Source::Source* source)
      : Supla::Parser::Parser(source) {
  }

  std::variant<int, bool, std::string> state = 0;
  bool stateValid = true;

  double getValue(const std::string&) override {
    return 0;
  }

  std::variant<int, bool, std::string> getStateValue(
      const std::string&) override {
    valid = stateValid;
    return state;
  }

  bool isBasedOnIndex() override {
    return false;
  }

 protected:
  bool refreshSource() override {
    valid = true;
    return true;
  }
};

class FakePayload : public Supla::Payload::Payload {
 public:
  explicit FakePayload(bool basedOnIndex = false)
      : Supla::Payload::Payload(nullptr), basedOnIndex(basedOnIndex) {
  }

  bool isBasedOnIndex() override {
    return basedOnIndex;
  }

  void turnOn(const std::string&,
              std::variant<int, bool, std::string>) override {
  }

  void turnOff(const std::string&,
               std::variant<int, bool, std::string>) override {
  }

  void addKey(const std::string& key, int index) override {
    lastKey = key;
    lastIndex = index;
  }

  std::string lastKey;
  int lastIndex = -1;

 private:
  bool basedOnIndex;
};

class TestLinuxYamlConfig : public Supla::LinuxYamlConfig {
 public:
  TestLinuxYamlConfig() : Supla::LinuxYamlConfig("") {
  }

  using Supla::KeyValue::getBlobSize;
  using Supla::LinuxYamlConfig::addActionTriggerParsed;
  using Supla::LinuxYamlConfig::addRgbCctParsed;
  using Supla::LinuxYamlConfig::addCustomHvac;
  using Supla::LinuxYamlConfig::addCustomChannel;
  using Supla::LinuxYamlConfig::addCustomRelay;
  using Supla::LinuxYamlConfig::addCmdRelay;
  using Supla::LinuxYamlConfig::addCmdValve;
  using Supla::LinuxYamlConfig::addCmdRollerShutter;
  using Supla::LinuxYamlConfig::addHvac;
  using Supla::LinuxYamlConfig::addOutput;
  using Supla::LinuxYamlConfig::addVirtualRelay;
  using Supla::LinuxYamlConfig::addSource;
  using Supla::LinuxYamlConfig::findParser;
  using Supla::LinuxYamlConfig::loadTopLevelSources;
  using Supla::LinuxYamlConfig::parseChannel;
  using Supla::LinuxYamlConfig::saveGuidAuth;
  using Supla::LinuxYamlConfig::config;
  bool hasPendingSave() const { return saveDelayMs != 0; }

  bool addStatusSource(FakeYamlSource *source,
                       const char *type = "Json",
                       const char *name = "status") {
    sources[sourceCount++] = source;
    YAML::Node settings;
    settings["type"] = type;
    settings["refresh_time_ms"] = 10;
    return addParserWithName(settings, name, source) != nullptr;
  }
};

class UmaskGuard {
 public:
  explicit UmaskGuard(mode_t mask) : originalMask(::umask(mask)) {
  }

  ~UmaskGuard() {
    ::umask(originalMask);
  }

 private:
  mode_t originalMask;
};

class Sd4linuxYamlCredentialTests : public ::testing::Test {
 protected:
  void SetUp() override {
    const auto directoryTemplate =
        std::filesystem::temp_directory_path() /
        ("supla_yaml_credentials_tests_" + std::to_string(getpid()) +
         "_XXXXXX");
    std::string writableDirectoryTemplate = directoryTemplate.string();
    std::vector<char> writableDirectory(writableDirectoryTemplate.begin(),
                                        writableDirectoryTemplate.end());
    writableDirectory.push_back('\0');

    ASSERT_NE(mkdtemp(writableDirectory.data()), nullptr);
    tempDirectory = writableDirectory.data();
  }

  void TearDown() override {
    if (tempDirectory.empty()) {
      return;
    }

    std::error_code error;
    std::filesystem::remove_all(tempDirectory, error);
    EXPECT_FALSE(error) << error.message();
  }

  static bool saveCredentials(const std::filesystem::path& stateDirectory) {
    TestLinuxYamlConfig config;
    std::array<char, SUPLA_GUID_SIZE> guid;
    std::array<char, SUPLA_AUTHKEY_SIZE> authkey;
    guid.fill(0x11);
    authkey.fill(0x22);

    return config.setGUID(guid.data()) && config.setAuthKey(authkey.data()) &&
           config.saveGuidAuth(stateDirectory.string());
  }

  std::filesystem::path tempDirectory;
};

Supla::Control::RgbCctParsed* getCreatedRgb(Supla::Element* previousElement) {
  auto createdElement = Supla::Element::last();
  if (createdElement == previousElement) {
    return nullptr;
  }
  return dynamic_cast<Supla::Control::RgbCctParsed*>(createdElement);
}

constexpr int metadataFields() {
  return SUPLA_CHANNELSTATE_FIELD_WIFIRSSI |
         SUPLA_CHANNELSTATE_FIELD_WIFISIGNALSTRENGTH |
         SUPLA_CHANNELSTATE_FIELD_BRIDGENODESIGNALSTRENGTH |
         SUPLA_CHANNELSTATE_FIELD_SWITCHCYCLECOUNT;
}

TDSC_ChannelState readChannelState(Supla::Element *element) {
  TDSC_ChannelState state = {};
  state.ChannelNumber = element->getChannel()->getChannelNumber();
  element->handleGetChannelState(&state);
  return state;
}

void deleteCreatedElement(Supla::Element* previousElement) {
  auto createdElement = Supla::Element::last();
  if (createdElement != previousElement) {
    delete createdElement;
  }
}

}  // namespace

TEST_F(Sd4linuxYamlCredentialTests,
       SavesCredentialsWithOwnerOnlyPermissionsRegardlessOfUmask) {
  UmaskGuard umaskGuard(0022);
  const auto stateDirectory = tempDirectory / "state";
  const auto credentialPath = stateDirectory / "guid_auth.yaml";

  ASSERT_TRUE(saveCredentials(stateDirectory));

  struct stat fileStat = {};
  ASSERT_EQ(::stat(credentialPath.c_str(), &fileStat), 0);
  EXPECT_EQ(fileStat.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO), 0600);
}

TEST_F(Sd4linuxYamlCredentialTests,
       TightensPermissionsOfExistingCredentialFileWhenRewritten) {
  const auto stateDirectory = tempDirectory / "state";
  const auto credentialPath = stateDirectory / "guid_auth.yaml";
  ASSERT_TRUE(std::filesystem::create_directories(stateDirectory));

  std::ofstream existingCredentials(credentialPath);
  ASSERT_TRUE(existingCredentials.is_open());
  existingCredentials << "old credentials";
  existingCredentials.close();
  ASSERT_EQ(::chmod(credentialPath.c_str(), 0644), 0);

  ASSERT_TRUE(saveCredentials(stateDirectory));

  struct stat fileStat = {};
  ASSERT_EQ(::stat(credentialPath.c_str(), &fileStat), 0);
  EXPECT_EQ(fileStat.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO), 0600);
}

TEST_F(Sd4linuxYamlCredentialTests,
       RejectsCredentialPathSymlinkWithoutModifyingItsTarget) {
  const auto stateDirectory = tempDirectory / "state";
  const auto credentialPath = stateDirectory / "guid_auth.yaml";
  const auto targetPath = tempDirectory / "credential-target";
  ASSERT_TRUE(std::filesystem::create_directories(stateDirectory));

  std::ofstream target(targetPath);
  ASSERT_TRUE(target.is_open());
  target << "unchanged";
  target.close();
  ASSERT_EQ(::symlink(targetPath.c_str(), credentialPath.c_str()), 0);

  EXPECT_FALSE(saveCredentials(stateDirectory));

  struct stat linkStat = {};
  ASSERT_EQ(::lstat(credentialPath.c_str(), &linkStat), 0);
  EXPECT_TRUE(S_ISLNK(linkStat.st_mode));

  std::ifstream targetAfterSave(targetPath);
  std::string targetContents;
  std::getline(targetAfterSave, targetContents);
  EXPECT_EQ(targetContents, "unchanged");
}

TEST_F(Sd4linuxYamlCredentialTests,
       RetriesFailedDelayedSaveAfterPathRecovery) {
  SimpleTime time;
  const auto storagePath = tempDirectory / "config_storage.bin";
  ASSERT_TRUE(std::filesystem::create_directory(storagePath));
  TestLinuxYamlConfig config;
  config.config["state_files_path"] = tempDirectory.string();
  ASSERT_TRUE(config.setString("test_key", "test_value"));
  config.saveWithDelay(1);
  time.advance(2);
  config.saveIfNeeded();
  EXPECT_TRUE(config.hasPendingSave());

  ASSERT_TRUE(std::filesystem::remove(storagePath));
  time.advance(4999);
  config.saveIfNeeded();
  EXPECT_FALSE(std::filesystem::exists(storagePath));
  time.advance(2);
  config.saveIfNeeded();
  EXPECT_FALSE(config.hasPendingSave());
  EXPECT_TRUE(std::filesystem::is_regular_file(storagePath));
}

TEST_F(Sd4linuxYamlCredentialTests,
       SavesNewAndExistingConfigStorageWithOwnerOnlyPermissions) {
  UmaskGuard umaskGuard(0022);
  const auto storagePath = tempDirectory / "config_storage.bin";
  TestLinuxYamlConfig config;
  config.config["state_files_path"] = tempDirectory.string();
  ASSERT_TRUE(config.setString("test_key", "test_value"));
  std::array<uint8_t, 256> serialized = {};
  const auto size = config.serializeToMemory(serialized.data(),
                                             serialized.size());
  ASSERT_GT(size, 0U);
  const std::string expected(reinterpret_cast<char*>(serialized.data()), size);

  for (bool existing : {false, true}) {
    if (existing) {
      std::ofstream oldFile(storagePath, std::ios::binary);
      ASSERT_TRUE(oldFile.is_open());
      oldFile << std::string(1024, 'x');
      oldFile.close();
      ASSERT_EQ(::chmod(storagePath.c_str(), 0644), 0);
    }
    config.commit();

    struct stat fileStat = {};
    ASSERT_EQ(::stat(storagePath.c_str(), &fileStat), 0);
    EXPECT_EQ(fileStat.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO), 0600);
    std::ifstream saved(storagePath, std::ios::binary);
    ASSERT_TRUE(saved.is_open());
    const std::string actual{std::istreambuf_iterator<char>(saved),
                             std::istreambuf_iterator<char>()};
    EXPECT_EQ(actual, expected);
  }
}

TEST_F(Sd4linuxYamlCredentialTests,
       RejectsConfigStorageSymlinkWithoutModifyingItsTarget) {
  const auto targetPath = tempDirectory / "target";
  const auto storagePath = tempDirectory / "config_storage.bin";
  {
    std::ofstream target(targetPath);
    ASSERT_TRUE(target.is_open());
    target << "unchanged";
  }
  ASSERT_EQ(::chmod(targetPath.c_str(), 0644), 0);
  ASSERT_EQ(::symlink(targetPath.c_str(), storagePath.c_str()), 0);
  TestLinuxYamlConfig config;
  config.config["state_files_path"] = tempDirectory.string();
  ASSERT_TRUE(config.setString("test_key", "test_value"));
  supla_test_clear_last_log();

  config.commit();

  EXPECT_NE(std::string(supla_test_get_last_log()).find(
                "failed to write read/write config storage file"),
            std::string::npos);
  struct stat fileStat = {};
  ASSERT_EQ(::stat(targetPath.c_str(), &fileStat), 0);
  EXPECT_EQ(fileStat.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO), 0644);
  std::ifstream target(targetPath);
  std::string content;
  std::getline(target, content);
  EXPECT_EQ(content, "unchanged");
}

TEST_F(Sd4linuxYamlCredentialTests, LoadsSavedEmptyConfigStorage) {
  {
    TestLinuxYamlConfig config;
    config.config["state_files_path"] = tempDirectory.string();
    ASSERT_TRUE(config.commitWithResult());
  }
  ASSERT_EQ(std::filesystem::file_size(tempDirectory / "config_storage.bin"),
            0U);

  TestLinuxYamlConfig config;
  config.config["state_files_path"] = tempDirectory.string();
  EXPECT_TRUE(config.init());
}

TEST_F(Sd4linuxYamlCredentialTests, LogsInvalidConfigStorageData) {
  const auto storagePath = tempDirectory / "config_storage.bin";
  {
    std::ofstream file(storagePath, std::ios::binary);
    file.put('x');
    ASSERT_TRUE(file.good());
  }

  TestLinuxYamlConfig config;
  config.config["state_files_path"] = tempDirectory.string();
  supla_test_clear_last_log();

  EXPECT_FALSE(config.init());
  const std::string log = supla_test_get_last_log();
  EXPECT_NE(log.find("invalid storage data"), std::string::npos);
  EXPECT_NE(log.find(storagePath.string()), std::string::npos);
  EXPECT_NE(log.find("(1 bytes)"), std::string::npos);
}

TEST_F(Sd4linuxYamlCredentialTests, RejectsUnreadableConfigStorage) {
  const auto storagePath = tempDirectory / "config_storage.bin";
  ASSERT_TRUE(std::filesystem::create_directory(storagePath));

  TestLinuxYamlConfig config;
  config.config["state_files_path"] = tempDirectory.string();
  supla_test_clear_last_log();

  // Depending on the standard library, opening a directory fails either at
  // open or at read - both must be reported as an error with the path.
  EXPECT_FALSE(config.init());
  const std::string log = supla_test_get_last_log();
  EXPECT_NE(log.find(storagePath.string()), std::string::npos);
}

TEST_F(Sd4linuxYamlCredentialTests, LoadsConfigStorageOfMaximumSize) {
  const auto storagePath = tempDirectory / "config_storage.bin";
  {
    std::ofstream file(storagePath, std::ios::binary);
    file << std::string(1024 * 1024, 'x');
    ASSERT_TRUE(file.good());
  }

  TestLinuxYamlConfig config;
  config.config["state_files_path"] = tempDirectory.string();
  supla_test_clear_last_log();

  // Garbage content is rejected, but not as an oversized file.
  EXPECT_FALSE(config.init());
  const std::string log = supla_test_get_last_log();
  EXPECT_NE(log.find("invalid storage data"), std::string::npos);
}

TEST_F(Sd4linuxYamlCredentialTests, RejectsOversizedConfigStorage) {
  const auto storagePath = tempDirectory / "config_storage.bin";
  {
    std::ofstream file(storagePath, std::ios::binary);
    file << std::string(1024 * 1024 + 1, 'x');
    ASSERT_TRUE(file.good());
  }

  TestLinuxYamlConfig config;
  config.config["state_files_path"] = tempDirectory.string();
  supla_test_clear_last_log();

  EXPECT_FALSE(config.init());
  const std::string log = supla_test_get_last_log();
  EXPECT_NE(log.find("file is too big"), std::string::npos);
}

TEST_F(Sd4linuxYamlCredentialTests, InitReportsInaccessibleStateDirectory) {
  if (::geteuid() == 0) {
    GTEST_SKIP() << "root ignores directory permissions";
  }
  const auto stateDir = tempDirectory / "state";
  ASSERT_TRUE(std::filesystem::create_directory(stateDir));
  ASSERT_EQ(::chmod(stateDir.c_str(), 0), 0);

  TestLinuxYamlConfig config;
  config.config["state_files_path"] = stateDir.string();
  supla_test_clear_last_log();

  EXPECT_FALSE(config.init());
  ASSERT_EQ(::chmod(stateDir.c_str(), 0700), 0);
  const std::string log = supla_test_get_last_log();
  EXPECT_NE(log.find("failed to access"), std::string::npos);
}

TEST_F(Sd4linuxYamlCredentialTests, CommitReplacesStorageAtomically) {
  const auto storagePath = tempDirectory / "config_storage.bin";

  TestLinuxYamlConfig config;
  config.config["state_files_path"] = tempDirectory.string();
  ASSERT_TRUE(config.setString("test_key", "test_value"));
  ASSERT_TRUE(config.commitWithResult());
  ASSERT_TRUE(config.commitWithResult());

  // Temp files are renamed into place, none are left behind.
  for (const auto& entry : std::filesystem::directory_iterator(tempDirectory)) {
    EXPECT_EQ(entry.path().filename().string().find("config_storage.bin.tmp"),
              std::string::npos)
        << entry.path();
  }
  EXPECT_GT(std::filesystem::file_size(storagePath), 0U);

  TestLinuxYamlConfig restored;
  restored.config["state_files_path"] = tempDirectory.string();
  ASSERT_TRUE(restored.init());
  char value[32] = {};
  ASSERT_TRUE(restored.getString("test_key", value, sizeof(value)));
  EXPECT_STREQ(value, "test_value");
}

TEST_F(Sd4linuxYamlCredentialTests, ConcurrentCommitsPublishCompleteFiles) {
  const auto storagePath = tempDirectory / "config_storage.bin";
  TestLinuxYamlConfig config;
  config.config["state_files_path"] = tempDirectory.string();
  // Close to the per-value format limit, so a write takes a while.
  const std::string payload(60 * 1024, 'a');
  ASSERT_TRUE(config.setBlob("payload", payload.c_str(), payload.size()));

  std::atomic<bool> allSucceeded{true};
  std::vector<std::thread> writers;
  for (int i = 0; i < 4; i++) {
    writers.emplace_back([&]() {
      for (int j = 0; j < 10; j++) {
        if (!config.commitWithResult()) {
          allSucceeded = false;
        }
      }
    });
  }
  for (auto& writer : writers) {
    writer.join();
  }

  EXPECT_TRUE(allSucceeded);
  EXPECT_TRUE(std::filesystem::is_regular_file(storagePath));

  // Verify through the real loader, not by comparing serializer output.
  TestLinuxYamlConfig restored;
  restored.config["state_files_path"] = tempDirectory.string();
  ASSERT_TRUE(restored.init());
  std::string loaded(payload.size(), '\0');
  ASSERT_EQ(restored.getBlobSize("payload"), static_cast<int>(payload.size()));
  ASSERT_TRUE(restored.getBlob("payload", loaded.data(), loaded.size()));
  EXPECT_EQ(loaded, payload);
}

TEST_F(Sd4linuxYamlCredentialTests, LogsConfigStorageWriteFailure) {
  TestLinuxYamlConfig config;
  config.config["state_files_path"] = (tempDirectory / "missing").string();
  ASSERT_TRUE(config.setString("test_key", "test_value"));
  supla_test_clear_last_log();

  config.commit();

  EXPECT_NE(std::string(supla_test_get_last_log()).find(
                "failed to write read/write config storage file"),
            std::string::npos);
  EXPECT_FALSE(std::filesystem::exists(tempDirectory / "missing"));
}

TEST(Sd4linuxYamlConfigTests, AllowsRgbCctWithoutStateAndRejectsMissingParser) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_TRUE(config.addRgbCctParsed(YAML::Load("fade_effect_ms: 100"),
                                     0,
                                     nullptr));
  auto rgb = getCreatedRgb(previousElement);
  ASSERT_NE(rgb, nullptr);
  EXPECT_FALSE(rgb->isParameterConfigured("state"));
  deleteCreatedElement(previousElement);

  previousElement = Supla::Element::last();
  EXPECT_FALSE(config.addRgbCctParsed(YAML::Load("state: status"),
                                      0,
                                      nullptr));
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, LoadsNativePwmLayoutsIncludingTwoCctChannels) {
  Supla::Channel::resetToDefaults();
  TestLinuxYamlConfig config;
  config.config = YAML::Load(R"(
channels:
- {type: RgbCctParsed, layout: dimmer}
- {type: RgbCctParsed, layout: cct}
- {type: RgbCctParsed, layout: rgb}
- {type: RgbCctParsed, layout: rgbw}
- {type: RgbCctParsed, layout: rgbcct}
- {type: RgbCctParsed, layout: cct, name: cct_left}
- {type: RgbCctParsed, layout: cct, name: cct_right}
)");
  EXPECT_TRUE(config.loadChannels());

  const uint32_t dimmer = SUPLA_RGBW_BIT_FUNC_DIMMER;
  const uint32_t cct = dimmer | SUPLA_RGBW_BIT_FUNC_DIMMER_CCT;
  const uint32_t rgb = cct | SUPLA_RGBW_BIT_FUNC_RGB_LIGHTING;
  const uint32_t rgbw = rgb | SUPLA_RGBW_BIT_FUNC_DIMMER_AND_RGB_LIGHTING;
  const uint32_t rgbcct = rgbw | SUPLA_RGBW_BIT_FUNC_DIMMER_CCT_AND_RGB;
  constexpr std::array<uint32_t, 7> functions = {
      SUPLA_CHANNELFNC_DIMMER, SUPLA_CHANNELFNC_DIMMER_CCT,
      SUPLA_CHANNELFNC_RGBLIGHTING, SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING,
      SUPLA_CHANNELFNC_DIMMER_CCT_AND_RGB, SUPLA_CHANNELFNC_DIMMER_CCT,
      SUPLA_CHANNELFNC_DIMMER_CCT,
  };
  const std::array<uint32_t, 7> masks = {
      dimmer, cct, rgb, rgbw, rgbcct, cct, cct,
  };
  for (size_t i = 0; i < functions.size(); ++i) {
    SCOPED_TRACE(i);
    const auto *channel = Supla::Channel::GetByChannelNumber(i);
    if (!channel) {
      ADD_FAILURE() << "Missing lighting channel";
      continue;
    }
    EXPECT_EQ(channel->getChannelType(), SUPLA_CHANNELTYPE_DIMMERANDRGBLED);
    EXPECT_EQ(channel->getDefaultFunction(), functions[i]);
    EXPECT_EQ(channel->getFuncList(), masks[i]);
  }
  while (auto *element = Supla::Element::last()) delete element;
}

TEST(Sd4linuxYamlConfigTests, MeterPhasesAreExplicitAndValidated) {
  const uint64_t flags[] = {SUPLA_CHANNEL_FLAG_PHASE1_UNSUPPORTED,
                            SUPLA_CHANNEL_FLAG_PHASE2_UNSUPPORTED,
                            SUPLA_CHANNEL_FLAG_PHASE3_UNSUPPORTED};
  for (int mask = 0; mask < 8; ++mask) {
    Supla::Channel::resetToDefaults();
    TestLinuxYamlConfig config;
    ASSERT_TRUE(config.addStatusSource(new FakeYamlSource));
    auto meter = YAML::Load(R"(
type: ElectricityMeterParsed
parser: status
)");
    for (int i = 0; i < 3; ++i) {
      if (mask & (1 << i)) {
        meter["supported_phases"].push_back(i + 1);
      }
    }
    ASSERT_TRUE(config.parseChannel(meter, 0));
    std::unique_ptr<Supla::Element> element(Supla::Element::last());
    for (int i = 0; i < 3; ++i) {
      EXPECT_EQ((element->getChannel()->getFlags() & flags[i]) != 0,
                mask != 0 && !(mask & (1 << i)));
    }
  }

  for (const auto *invalid : {"supported_phases: []", "supported_phases: 1",
                              "supported_phases: null", "supported_phases: [4]",
                              "supported_phases: [1, 1]",
                              "supported_phases: [one]",
                              "offline_on_invalid_measurements: []",
                              "supported_phases: [1]\nphase_2: [{voltage: v}]"
                             }) {
    SCOPED_TRACE(invalid);
    TestLinuxYamlConfig config;
    ASSERT_TRUE(config.addStatusSource(new FakeYamlSource));
    const auto prefix = "type: ElectricityMeterParsed\nparser: status\n";
    EXPECT_FALSE(config.parseChannel(YAML::Load(prefix + std::string(invalid)),
                                      0));
  }
}

TEST_F(Sd4linuxYamlCredentialTests,
       MeterValidityAndAvailabilityWithFileExpiry) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  TestLinuxYamlConfig config;
  auto *availability = new FakeYamlSource;
  ASSERT_TRUE(config.addStatusSource(availability));
  auto meterPath = tempDirectory / "meter.json";
  auto yaml = YAML::Load(R"(
type: ElectricityMeterParsed
source: {type: File, expiration_time_sec: 1}
parser: {type: Json, refresh_time_ms: 10}
supported_phases: [1]
offline_on_invalid_measurements: true
phase_1: [{voltage: v}, {current: i}]
availability: {parser: status, field: status}
)");
  yaml["source"]["file"] = meterPath.string();
  ASSERT_TRUE(config.parseChannel(yaml, 0));
  std::unique_ptr<Supla::Element> element(Supla::Element::last());
  auto *meter = dynamic_cast<Supla::Sensor::ElectricityMeterParsed*>(
      element.get());
  ASSERT_NE(meter, nullptr);
  auto *channel = meter->getChannel();
  meter->onInit();
  EXPECT_FALSE(channel->isStateOnline());

  auto iterate = [&]() {
    time.advance(20);
    config.iterateChannelAvailability();
    meter->readValuesFromDevice();
  };
  auto sample = [&](const char *data) {
    std::ofstream(meterPath) << data;
    iterate();
  };
  sample(R"({"v":"230.5","i":2})");
  EXPECT_TRUE(channel->isStateOnline());
  EXPECT_EQ(meter->getVoltage(0), 23050);
  // An empty read within the File grace period keeps the previous sample.
  sample("");
  EXPECT_TRUE(channel->isStateOnline());
  EXPECT_EQ(meter->getVoltage(0), 23050);
  for (const auto *invalid : {"broken", R"({"v":230})",
                              R"({"v":"230V","i":2})", R"({"v":1000,"i":2})",
                              R"({"v":230,"i":-1})"}) {
    sample(invalid);
    EXPECT_FALSE(channel->isStateOnline()) << invalid;
  }
  availability->content = R"({"status":"firmware_update_ongoing"})";
  sample(R"({"v":229,"i":2})");
  EXPECT_TRUE(channel->isStateFirmwareUpdateOngoing());
  std::filesystem::last_write_time(
      meterPath, std::filesystem::file_time_type::clock::now() -
                     std::chrono::seconds(10));
  iterate();
  EXPECT_TRUE(channel->isStateFirmwareUpdateOngoing());
  availability->content = "{}";
  iterate();
  EXPECT_FALSE(channel->isStateOnline());
  sample(R"({"v":229,"i":2})");
  EXPECT_TRUE(channel->isStateOnline());
}

TEST(Sd4linuxYamlConfigTests, MeterKeepsLegacyOnlineBehaviorByDefault) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  TestLinuxYamlConfig config;
  auto *source = new FakeYamlSource;
  source->content = R"({"v":230})";
  ASSERT_TRUE(config.addStatusSource(source));
  ASSERT_TRUE(config.parseChannel(YAML::Load(R"(
type: ElectricityMeterParsed
parser: status
phase_1: [{voltage: v}, {current: i}]
)"), 0));
  std::unique_ptr<Supla::Element> element(Supla::Element::last());
  time.advance(20);
  element->onInit();
  EXPECT_TRUE(element->getChannel()->isStateOnline());
}

TEST(Sd4linuxYamlConfigTests, RemoteLightValidationAndAvailability) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  TestLinuxYamlConfig config;
  auto *source = new FakeYamlSource;
  ASSERT_TRUE(config.addStatusSource(source, "Simple"));
  auto yaml = YAML::Load(R"(
type: RgbCctRemote
layout: rgbcct
parser: status
white_brightness: 0
availability: 1
)");
  EXPECT_FALSE(config.parseChannel(yaml, 0));
  yaml["output"] = YAML::Load("{type: File, file: /dev/null}");
  yaml["white_brightness"] = "bad-index";
  EXPECT_FALSE(config.parseChannel(yaml, 0));
  yaml["white_brightness"] = 0;
  yaml["sync_timeout_ms"] = 20;
  EXPECT_FALSE(config.parseChannel(yaml, 0));
  yaml["sync_timeout_ms"] = 1000;
  ASSERT_TRUE(config.parseChannel(yaml, 0));
  std::unique_ptr<Supla::Element> element(Supla::Element::last());
  element->onInit();
  auto *light = dynamic_cast<Supla::Control::RgbCctRemote *>(element.get());
  ASSERT_NE(light, nullptr);
  EXPECT_FALSE(light->getChannel()->isStateOnline());
  source->content = "invalid\nfirmware_update_ongoing\n";
  time.advance(20);
  config.iterateChannelAvailability();
  light->iterateAlways();
  EXPECT_TRUE(light->getChannel()->isStateFirmwareUpdateOngoing());
  source->content = "invalid\n";
  time.advance(20);
  config.iterateChannelAvailability();
  light->iterateAlways();
  EXPECT_FALSE(light->getChannel()->isStateOnline());
  source->content = "42\n";
  time.advance(20);
  config.iterateChannelAvailability();
  light->iterateAlways();
  EXPECT_TRUE(light->getChannel()->isStateOnline());
  EXPECT_EQ(light->getCurrentDimmerBrightness(), 42);
}

TEST(Sd4linuxYamlConfigTests, RejectsInvalidPwmAndShutterOutputSettings) {
  TestLinuxYamlConfig config;
  for (const char *settings : {"layout: invalid", "pwm_resolution_bits: 16",
                               "pwm_resolution_bits: high",
                               "output_interval_ms: 250",
                               "initial_state: invalid",
                               "layout: cct\ndefault_function_number: 190"}) {
    SCOPED_TRACE(settings);
    EXPECT_FALSE(config.addRgbCctParsed(YAML::Load(settings), 0, nullptr));
  }
  for (const char *settings : {"opening_time_ms: 1000",
                               "motor_command_timeout_ms: 0",
                               "motor_command_timeout_ms: slow",
                               "output_interval_ms: fast",
                               "output_interval_ms: 0",
                               "tilt_control_type: 4"}) {
    SCOPED_TRACE(settings);
    EXPECT_FALSE(config.addCmdRollerShutter(
        YAML::Load(settings), 0, nullptr));
  }
}

TEST(Sd4linuxYamlConfigTests, ConfiguresNativeFacadeBlindTimingAndStateOutput) {
  Supla::Channel::resetToDefaults();
  TestLinuxYamlConfig config;
  ASSERT_TRUE(config.parseChannel(YAML::Load(R"(
type: CmdRollerShutter
default_function_number: 900
cmd_up_on: "true"
cmd_up_off: "true"
cmd_down_on: "true"
cmd_down_off: "true"
opening_time_ms: 5000
closing_time_ms: 6000
tilting_time_ms: 1000
tilt_control_type: 1
motor_command_timeout_ms: 450
output: {type: File, file: /dev/null}
payload: {type: Simple}
output_interval_ms: 100
)"), 0));
  std::unique_ptr<Supla::Element> element(Supla::Element::last());
  auto *blind = dynamic_cast<Supla::Control::RollerShutterInterface*>(
      element.get());
  ASSERT_NE(blind, nullptr);
  EXPECT_EQ(blind->getChannel()->getChannelType(), SUPLA_CHANNELTYPE_RELAY);
  EXPECT_TRUE(blind->isTiltConfigured());
  EXPECT_EQ(blind->getOpeningTimeMs(), 5000);
  EXPECT_EQ(blind->getClosingTimeMs(), 6000);
  EXPECT_EQ(blind->getTiltingTimeMs(), 1000);
}

TEST(Sd4linuxYamlConfigTests,
     RelayDefaultFunctionKeepsWeeklyScheduleOptIn) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_TRUE(config.addVirtualRelay(
      YAML::Load("default_function: light_switch"), 0));
  auto relay = dynamic_cast<Supla::Control::VirtualRelay*>(
      Supla::Element::last());
  ASSERT_NE(relay, nullptr);
  EXPECT_EQ(relay->getChannel()->getDefaultFunction(),
            SUPLA_CHANNELFNC_LIGHTSWITCH);
  EXPECT_FALSE(relay->getChannel()->isWeeklyScheduleAvailable());
  deleteCreatedElement(previousElement);

  previousElement = Supla::Element::last();
  EXPECT_TRUE(config.addVirtualRelay(
      YAML::Load("default_function: light_switch\nweekly_schedule: true"),
      0));
  relay = dynamic_cast<Supla::Control::VirtualRelay*>(Supla::Element::last());
  ASSERT_NE(relay, nullptr);
  EXPECT_TRUE(relay->isWeeklyScheduleAvailable());
  EXPECT_TRUE(relay->getChannel()->isWeeklyScheduleAvailable());
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests,
     ParsedChannelsAcceptDefaultFunctionNumberAsCommonParameter) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_TRUE(config.addRgbCctParsed(
      YAML::Load("default_function_number: 180"), 0, nullptr));
  auto rgb = getCreatedRgb(previousElement);
  ASSERT_NE(rgb, nullptr);
  EXPECT_EQ(rgb->getChannel()->getDefaultFunction(), 180);
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests,
     ActionTriggerAcceptsCommonDefaultFunctionNumber) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_TRUE(config.addActionTriggerParsed(
      YAML::Load("name: at\ndefault_function_number: 700"), 0));
  auto at = dynamic_cast<Supla::Control::ActionTriggerParsed*>(
      Supla::Element::last());
  ASSERT_NE(at, nullptr);
  EXPECT_EQ(at->getChannel()->getDefaultFunction(), 700);
  EXPECT_FALSE(at->isWeeklyScheduleSupported());
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests,
     ActionTriggerWeeklyScheduleCanBeEnabledFromYaml) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_TRUE(config.addActionTriggerParsed(
      YAML::Load("name: at\nweekly_schedule: true"), 0));
  auto at = dynamic_cast<Supla::Control::ActionTriggerParsed*>(
      Supla::Element::last());
  ASSERT_NE(at, nullptr);
  EXPECT_TRUE(at->isWeeklyScheduleSupported());
  EXPECT_TRUE(at->getChannel()->isWeeklyScheduleAvailable());
  deleteCreatedElement(previousElement);
}

class AtDurationYamlConfig : public TestLinuxYamlConfig {
 public:
  AtDurationYamlConfig() { setConfigInitDone(true); }
  bool commitWithResult() override { return commitAllowed; }
  bool commitAllowed = true;
};

class Sd4linuxAtDurationTests : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(Supla::Element::begin(), nullptr);
    Supla::Channel::resetToDefaults();
  }
  void TearDown() override {
    while (auto element = Supla::Element::last()) delete element;
    Supla::Channel::resetToDefaults();
  }
  Supla::Control::ActionTriggerParsed *create(const std::string& extra) {
    if (!config.parseChannel(YAML::Load(
            "type: ActionTriggerParsed\nname: duration_test\n" + extra), 0)) {
      return nullptr;
    }
    return dynamic_cast<Supla::Control::ActionTriggerParsed*>(
        Supla::Element::last());
  }
  TChannelConfig_ActionTrigger read(Supla::Control::ActionTriggerParsed *at) {
    TChannelConfig_ActionTrigger value = {};
    int size = 0;
    at->fillChannelConfig(&value, &size, SUPLA_CONFIG_TYPE_DEFAULT);
    EXPECT_EQ(size, sizeof(value));
    return value;
  }
  void seed(Supla::Control::ActionTriggerParsed *at, uint32_t duration = 7) {
    TSD_ChannelConfig wire = {};
    wire.ConfigType = SUPLA_CONFIG_TYPE_DEFAULT;
    wire.ConfigSize = sizeof(TChannelConfig_ActionTrigger);
    TChannelConfig_ActionTrigger value = {};
    value.ActiveActions = SUPLA_ACTION_CAP_HOLD;
    value.TemporaryUnlockDurationSec = duration;
    value.TemporaryUnlockSensorIsSet = 1;
    value.TemporaryUnlockSensorChannelNo = 4;
    value.TemporaryUnlockSensorEdge = SUPLA_AT_SENSOR_EDGE_BOTH;
    memcpy(wire.Config, &value, sizeof(value));
    ASSERT_EQ(at->handleChannelConfig(&wire), SUPLA_CONFIG_RESULT_TRUE);
  }
  SimpleTime time;
  AtDurationYamlConfig config;
};

TEST_F(Sd4linuxAtDurationTests, StartupOverridesOnlyDurationAndStagesIt) {
  auto at = create("temporary_unlock_duration_sec: 30");
  ASSERT_NE(at, nullptr);
  seed(at);
  at->onLoadConfig(nullptr);
  const auto value = read(at);
  EXPECT_EQ(value.TemporaryUnlockDurationSec, 30U);
  EXPECT_EQ(value.ActiveActions, SUPLA_ACTION_CAP_HOLD);
  EXPECT_EQ(value.TemporaryUnlockSensorIsSet, 1);
  EXPECT_EQ(value.TemporaryUnlockSensorChannelNo, 4);
  EXPECT_EQ(value.TemporaryUnlockSensorEdge, SUPLA_AT_SENSOR_EDGE_BOTH);
  at->onLoadConfig(nullptr);
  EXPECT_EQ(read(at).TemporaryUnlockDurationSec, 30U);
}

TEST_F(Sd4linuxAtDurationTests, OmissionPreservesSavedDuration) {
  auto at = create("");
  ASSERT_NE(at, nullptr);
  seed(at);
  at->onLoadConfig(nullptr);
  EXPECT_EQ(read(at).TemporaryUnlockDurationSec, 7U);
}

TEST_F(Sd4linuxAtDurationTests, StartupDurationUsesFirstServerActions) {
  using testing::_;
  SuplaDeviceClass sd;
  testing::NiceMock<ProtocolLayerMock> proto;
  Supla::Protocol::SuplaSrpc srpc(&sd, 29);
  auto at = create("temporary_unlock_duration_sec: 30");
  ASSERT_NE(at, nullptr);
  at->onLoadConfig(&sd);
  at->onRegistered(&srpc);
  uint32_t actions = 0;
  EXPECT_FALSE(config.getUInt32("0_at_actions", &actions));
  seed(at);  // First server configuration arrives after the YAML override.
  ASSERT_TRUE(config.getUInt32("0_at_actions", &actions));
  EXPECT_EQ(actions, SUPLA_ACTION_CAP_HOLD);
  at->handleChannelConfigFinished();
  EXPECT_CALL(proto, setChannelConfig(_, _, _, 16, SUPLA_CONFIG_TYPE_DEFAULT))
      .WillOnce([](uint8_t, int, void *data, int, uint8_t) {
        TChannelConfig_ActionTrigger wire = {};
        memcpy(&wire, data, sizeof(wire));
        EXPECT_EQ(wire.ActiveActions, SUPLA_ACTION_CAP_HOLD);
        EXPECT_EQ(wire.TemporaryUnlockDurationSec, 30u);
        return true;
      });
  at->iterateConnected();
}

TEST_F(Sd4linuxAtDurationTests, MatchingSavedDurationStillOverridesServer) {
  using testing::_;
  SuplaDeviceClass sd;
  testing::NiceMock<ProtocolLayerMock> proto;
  Supla::Protocol::SuplaSrpc srpc(&sd, 29);
  Supla::Control::ActionTriggerStoredConfig stored;
  stored.duration = 30;
  ASSERT_TRUE(config.setBlob("0_at_tmp", reinterpret_cast<char*>(&stored),
                             sizeof(stored)));
  auto at = create("temporary_unlock_duration_sec: 30");
  ASSERT_NE(at, nullptr);
  at->onLoadConfig(&sd);
  at->onRegistered(&srpc);
  seed(at, 60);
  EXPECT_EQ(read(at).TemporaryUnlockDurationSec, 30u);
  EXPECT_EQ(read(at).ActiveActions, SUPLA_ACTION_CAP_HOLD);
  at->handleChannelConfigFinished();
  EXPECT_CALL(proto, setChannelConfig(_, _, _, 16, SUPLA_CONFIG_TYPE_DEFAULT))
      .WillOnce(testing::Return(true));
  at->iterateConnected();
}

TEST_F(Sd4linuxAtDurationTests, FactoryDurationFillsMissingServerConfig) {
  using testing::_;
  SuplaDeviceClass sd;
  testing::NiceMock<ProtocolLayerMock> proto;
  Supla::Protocol::SuplaSrpc srpc(&sd, 29);
  auto at = create("temporary_unlock_factory_defaults: true\n"
                   "temporary_unlock_duration_sec: 30");
  ASSERT_NE(at, nullptr);
  at->onLoadConfig(&sd);
  at->onRegistered(&srpc);
  TSD_ChannelConfig request = {};
  const uint32_t actions = SUPLA_ACTION_CAP_HOLD;
  request.ConfigSize = sizeof(actions);
  memcpy(request.Config, &actions, sizeof(actions));
  ASSERT_EQ(at->handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
  at->handleChannelConfigFinished();
  EXPECT_CALL(proto, setChannelConfig(_, _, _, 16, SUPLA_CONFIG_TYPE_DEFAULT))
      .WillOnce([](uint8_t, int, void *data, int, uint8_t) {
        TChannelConfig_ActionTrigger wire = {};
        memcpy(&wire, data, sizeof(wire));
        EXPECT_EQ(wire.ActiveActions, SUPLA_ACTION_CAP_HOLD);
        EXPECT_EQ(wire.TemporaryUnlockDurationSec, 30u);
        return true;
      });
  at->iterateConnected();
  TSDS_SetChannelConfigResult ack = {};
  ack.Result = SUPLA_CONFIG_RESULT_TRUE;
  at->handleSetChannelConfigResult(&ack);

  // An explicit zero must override the factory duration across restarts.
  request.ConfigSize = sizeof(TChannelConfig_ActionTrigger);
  ASSERT_EQ(at->handleChannelConfig(&request), SUPLA_CONFIG_RESULT_TRUE);
  at->onLoadConfig(&sd);
  EXPECT_EQ(read(at).TemporaryUnlockDurationSec, 0u);
}

TEST_F(Sd4linuxAtDurationTests, StoredActionsDoNotBlockFactoryDefaults) {
  auto at = create("temporary_unlock_factory_defaults: true\n"
                   "temporary_unlock_duration_sec: 30");
  ASSERT_NE(at, nullptr);
  Supla::Control::ActionTriggerStoredConfig stored;
  stored.version = Supla::Control::ActionTriggerStoredConfig::ActionsOnly;
  ASSERT_TRUE(config.setBlob("0_at_tmp", reinterpret_cast<char*>(&stored),
                             sizeof(stored)));
  ASSERT_TRUE(config.setUInt32("0_at_actions", SUPLA_ACTION_CAP_HOLD));
  at->onLoadConfig(nullptr);
  const auto value = read(at);
  EXPECT_EQ(value.TemporaryUnlockDurationSec, 30u);
  EXPECT_EQ(value.ActiveActions, SUPLA_ACTION_CAP_HOLD);
}

TEST_F(Sd4linuxAtDurationTests, ZeroAndMaximumAreAccepted) {
  for (auto seconds : {0, 64800}) {
    auto at = create("temporary_unlock_duration_sec: " +
                     std::to_string(seconds));
    ASSERT_NE(at, nullptr);
    at->onLoadConfig(nullptr);
    EXPECT_EQ(read(at).TemporaryUnlockDurationSec,
              static_cast<uint32_t>(seconds));
    delete at;
  }
}

TEST_F(Sd4linuxAtDurationTests, InvalidDurationsAreRejectedBeforeCreation) {
  for (const auto *value : {"-1", "64801", "4294967296", "text", "1.5",
                             "[]", "{}", "null", "18446744073709551616"}) {
    SCOPED_TRACE(value);
    EXPECT_EQ(create(std::string("temporary_unlock_duration_sec: ") + value),
              nullptr);
    EXPECT_EQ(Supla::Element::begin(), nullptr);
  }
}

TEST_F(Sd4linuxAtDurationTests, FailedPersistenceKeepsAcceptedRuntimeDuration) {
  auto at = create("temporary_unlock_duration_sec: 30");
  ASSERT_NE(at, nullptr);
  seed(at);
  config.commitAllowed = false;
  at->onLoadConfig(nullptr);
  time.advance(5001);
  config.saveIfNeeded();
  EXPECT_EQ(read(at).TemporaryUnlockDurationSec, 30U);
}

TEST_F(Sd4linuxAtDurationTests,
       SensorNamesResolveInBothDirectionsAndChannelZero) {
  for (bool forward : {false, true}) {
    const std::string sensor =
        "- {type: CustomChannel, name: contact, channel_type: 1000, "
        "channel_number: 0}\n";
    const std::string trigger =
        "- {type: ActionTriggerParsed, name: button, channel_number: 7, "
        "temporary_unlock_sensor: contact, "
        "temporary_unlock_sensor_edge: rising}\n";
    config.config = YAML::Load("channels:\n" +
        (forward ? trigger + sensor : sensor + trigger));
    ASSERT_TRUE(config.loadChannels());
    auto at = dynamic_cast<Supla::Control::ActionTriggerParsed*>(
        Supla::Element::getElementByChannelNumber(7));
    ASSERT_NE(at, nullptr);
    seed(at);
    at->onLoadConfig(nullptr);
    const auto value = read(at);
    EXPECT_EQ(value.TemporaryUnlockSensorIsSet, 1);
    EXPECT_EQ(value.TemporaryUnlockSensorChannelNo, 0);
    EXPECT_EQ(value.TemporaryUnlockSensorEdge, SUPLA_AT_SENSOR_EDGE_RISING);
    EXPECT_EQ(value.TemporaryUnlockDurationSec, 7U);
    EXPECT_EQ(value.ActiveActions, SUPLA_ACTION_CAP_HOLD);
    while (auto element = Supla::Element::last()) delete element;
    Supla::Channel::resetToDefaults();
  }
}

TEST_F(Sd4linuxAtDurationTests, SensorEdgesTriggerUnlockWithoutExtendingTimer) {
  for (const auto* edge : {"rising", "falling", "both"}) {
    SCOPED_TRACE(edge);
    SimpleTime time;
    time.advance(1);
    config.config = YAML::Load(std::string(R"(
channels:
- {type: ActionTriggerParsed, name: button, temporary_unlock_duration_sec: 3,
   temporary_unlock_sensor: contact, temporary_unlock_sensor_edge: )") +
        edge + R"(}
- {type: CustomChannel, name: contact, channel_type: 1000}
)");
    ASSERT_TRUE(config.loadChannels());
    auto at = dynamic_cast<Supla::Control::ActionTriggerParsed*>(
        Supla::Element::getElementByChannelNumber(0));
    ASSERT_NE(at, nullptr);
    at->onLoadConfig(nullptr);
    at->onInit();
    TSD_SuplaChannelNewValue command = {};
    reinterpret_cast<TActionTriggerProperties*>(command.value)->ButtonMode =
        SUPLA_BUTTON_MODE_LOCKED_TEMPORARY_UNLOCK_ALLOWED;
    ASSERT_EQ(at->handleNewValueFromServer(&command), 1);
    auto sensor = Supla::Channel::GetByChannelNumber(1);
    ASSERT_NE(sensor, nullptr);
    const bool initial = std::string(edge) == "falling";
    sensor->setNewValue(initial);
    at->iterateAlways();
    EXPECT_FALSE(at->isTemporaryUnlockActive());
    sensor->setNewValue(!initial);
    at->iterateAlways();
    ASSERT_TRUE(at->isTemporaryUnlockActive());
    time.advance(1000);
    sensor->setNewValue(initial);
    at->iterateAlways();
    sensor->setNewValue(!initial);
    at->iterateAlways();
    time.advance(2000);
    at->iterateAlways();
    EXPECT_FALSE(at->isTemporaryUnlockActive());
    EXPECT_TRUE(at->isEffectivelyLocked());
    while (auto element = Supla::Element::last()) delete element;
    Supla::Channel::resetToDefaults();
  }
}

TEST_F(Sd4linuxAtDurationTests, NoneClearsStoredSensorWithoutChangingDuration) {
  config.config = YAML::Load(R"(
channels:
- {type: ActionTriggerParsed, name: button, temporary_unlock_sensor_edge: none}
)");
  ASSERT_TRUE(config.loadChannels());
  auto at = dynamic_cast<Supla::Control::ActionTriggerParsed*>(
      Supla::Element::getElementByChannelNumber(0));
  ASSERT_NE(at, nullptr);
  seed(at);
  at->onLoadConfig(nullptr);
  const auto value = read(at);
  EXPECT_EQ(value.TemporaryUnlockSensorIsSet, 0);
  EXPECT_EQ(value.TemporaryUnlockSensorEdge, SUPLA_AT_SENSOR_EDGE_NONE);
  EXPECT_EQ(value.TemporaryUnlockDurationSec, 7U);
}

TEST_F(Sd4linuxAtDurationTests,
       InvalidSensorSettingsAreRejectedBeforeCreation) {
  for (const auto* extra : {
           "temporary_unlock_sensor: contact",
           "temporary_unlock_sensor_edge: rising",
           "temporary_unlock_sensor_edge: invalid",
           "temporary_unlock_sensor_edge: []",
           "temporary_unlock_sensor_edge: null",
           "temporary_unlock_sensor: []\ntemporary_unlock_sensor_edge: both",
           "temporary_unlock_sensor: ''\ntemporary_unlock_sensor_edge: both",
           "temporary_unlock_sensor: contact\n"
           "temporary_unlock_sensor_edge: none"}) {
    SCOPED_TRACE(extra);
    EXPECT_EQ(create(extra), nullptr);
    EXPECT_EQ(Supla::Element::begin(), nullptr);
  }
}

TEST_F(Sd4linuxAtDurationTests, BadReferencesDoNotApplyEarlierSensorOverrides) {
  for (const auto* target : {"missing", "wrong_type", "button"}) {
    config.config = YAML::Load(std::string(R"(
channels:
- {type: CustomChannel, name: contact, channel_type: 1000}
- {type: VirtualRelay, name: wrong_type}
- {type: ActionTriggerParsed, name: good, temporary_unlock_sensor: contact,
   temporary_unlock_sensor_edge: both}
- {type: ActionTriggerParsed, name: button, temporary_unlock_sensor: )") +
        target + ", temporary_unlock_sensor_edge: both}\n");
    EXPECT_FALSE(config.loadChannels());
    auto at = dynamic_cast<Supla::Control::ActionTriggerParsed*>(
        Supla::Element::getElementByChannelNumber(2));
    ASSERT_NE(at, nullptr);
    at->onLoadConfig(nullptr);
    EXPECT_EQ(read(at).TemporaryUnlockSensorIsSet, 0);
    while (auto element = Supla::Element::last()) delete element;
    Supla::Channel::resetToDefaults();
  }
}

TEST_F(Sd4linuxAtDurationTests, FailedSaveKeepsAcceptedRuntimeSensorSettings) {
  config.config = YAML::Load(R"(
channels:
- {type: CustomChannel, name: contact, channel_type: 1000}
- {type: ActionTriggerParsed, name: button, temporary_unlock_duration_sec: 30,
   temporary_unlock_sensor: contact, temporary_unlock_sensor_edge: rising}
)");
  ASSERT_TRUE(config.loadChannels());
  auto at = dynamic_cast<Supla::Control::ActionTriggerParsed*>(
      Supla::Element::getElementByChannelNumber(1));
  ASSERT_NE(at, nullptr);
  seed(at);
  config.commitAllowed = false;
  at->onLoadConfig(nullptr);
  time.advance(5001);
  config.saveIfNeeded();
  const auto value = read(at);
  EXPECT_EQ(value.TemporaryUnlockDurationSec, 30U);
  EXPECT_EQ(value.TemporaryUnlockSensorIsSet, 1);
  EXPECT_EQ(value.TemporaryUnlockSensorChannelNo, 0);
  EXPECT_EQ(value.TemporaryUnlockSensorEdge, SUPLA_AT_SENSOR_EDGE_RISING);
}

TEST_F(Sd4linuxAtDurationTests, FileSensorExampleLoadsWithExpectedSettings) {
  const auto example = std::filesystem::path(__FILE__).parent_path()
      .parent_path().parent_path() /
      "examples/linux/at_temporary_unlock.yaml";
  config.config = YAML::LoadFile(example.string());
  ASSERT_TRUE(config.loadChannels());
  auto at = dynamic_cast<Supla::Control::ActionTriggerParsed*>(
      Supla::Element::getElementByChannelNumber(0));
  ASSERT_NE(at, nullptr);
  at->onLoadConfig(nullptr);
  const auto value = read(at);
  EXPECT_EQ(value.TemporaryUnlockDurationSec, 30U);
  EXPECT_EQ(value.TemporaryUnlockSensorIsSet, 1);
  EXPECT_EQ(value.TemporaryUnlockSensorChannelNo, 1);
  EXPECT_EQ(value.TemporaryUnlockSensorEdge, SUPLA_AT_SENSOR_EDGE_RISING);
}

class Sd4linuxAtRelatedChannelTests : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(Supla::Element::begin(), nullptr);
    Supla::Channel::resetToDefaults();
  }
  void clearElements() {
    while (auto element = Supla::Element::last()) delete element;
    Supla::Channel::resetToDefaults();
  }
  void TearDown() override { clearElements(); }
  uint8_t relatedChannel(int channelNumber) {
    auto element = Supla::Element::getElementByChannelNumber(channelNumber);
    auto at = element ? element->getActionTrigger() : nullptr;
    EXPECT_NE(at, nullptr);
    return at ? static_cast<Supla::AtChannel*>(at->getChannel())
                    ->getRelatedChannelNumber() : 255;
  }
  TestLinuxYamlConfig config;
};

TEST_F(Sd4linuxAtRelatedChannelTests,
       TwoTriggersResolveForwardAndBackwardToZero) {
  config.config = YAML::Load(R"(
channels:
- {type: ActionTriggerParsed, name: up, channel_number: 11, related_channel: motor}
- {type: VirtualRelay, name: motor, channel_number: 0}
- {type: ActionTriggerParsed, name: down, channel_number: 12, related_channel: motor}
)");
  ASSERT_TRUE(config.loadChannels());
  EXPECT_EQ(relatedChannel(11), 1);  // Protocol stores channel number + 1.
  EXPECT_EQ(relatedChannel(12), 1);
}

TEST_F(Sd4linuxAtRelatedChannelTests,
       AnyChannelTypeAndActualNumbersAreSupported) {
  // An element created before YAML shifts automatically allocated numbers.
  new Supla::Control::VirtualRelay();
  config.config = YAML::Load(R"(
channels:
- {type: CustomChannel, name: contact, channel_type: 1000}
- {type: ActionTriggerParsed, name: at, related_channel: contact}
)");
  ASSERT_TRUE(config.loadChannels());
  EXPECT_EQ(relatedChannel(2), 2);  // contact is channel 1, not YAML index 0.
}

TEST_F(Sd4linuxAtRelatedChannelTests, MissingParameterLeavesTriggerUnrelated) {
  config.config = YAML::Load(R"(
channels:
- {type: ActionTriggerParsed, name: at}
)");
  ASSERT_TRUE(config.loadChannels());
  EXPECT_EQ(relatedChannel(0), 0);
}

TEST_F(Sd4linuxAtRelatedChannelTests,
       UnknownReferenceDoesNotApplyEarlierLinks) {
  config.config = YAML::Load(R"(
channels:
- {type: VirtualRelay, name: motor}
- {type: ActionTriggerParsed, name: good, related_channel: motor}
- {type: ActionTriggerParsed, name: bad, related_channel: missing}
)");
  EXPECT_FALSE(config.loadChannels());
  EXPECT_EQ(relatedChannel(1), 0);
  EXPECT_EQ(relatedChannel(2), 0);
}

TEST_F(Sd4linuxAtRelatedChannelTests, AmbiguousTargetNameIsRejected) {
  config.config = YAML::Load(R"(
channels:
- {type: VirtualRelay, name: motor}
- {type: VirtualRelay, name: motor}
- {type: ActionTriggerParsed, name: at, related_channel: motor}
)");
  EXPECT_FALSE(config.loadChannels());
  EXPECT_STREQ(supla_test_get_last_log(),
      "AT \"at\": unknown or ambiguous related_channel \"motor\"");
  EXPECT_EQ(relatedChannel(2), 0);
}

TEST_F(Sd4linuxAtRelatedChannelTests, SelfReferenceDoesNotApplyEarlierLinks) {
  config.config = YAML::Load(R"(
channels:
- {type: VirtualRelay, name: motor}
- {type: ActionTriggerParsed, name: good, related_channel: motor}
- {type: ActionTriggerParsed, name: self, related_channel: self}
)");
  EXPECT_FALSE(config.loadChannels());
  EXPECT_STREQ(supla_test_get_last_log(),
      "AT \"self\": invalid related channel \"self\"");
  EXPECT_EQ(relatedChannel(1), 0);
  EXPECT_EQ(relatedChannel(2), 0);
}

TEST_F(Sd4linuxAtRelatedChannelTests, AmbiguousTriggerNameIsReportedCorrectly) {
  config.config = YAML::Load(R"(
channels:
- {type: VirtualRelay, name: motor}
- {type: ActionTriggerParsed, name: duplicate, related_channel: motor}
- {type: ActionTriggerParsed, name: duplicate}
)");
  EXPECT_FALSE(config.loadChannels());
  EXPECT_STREQ(supla_test_get_last_log(),
      "AT: unknown or ambiguous trigger name \"duplicate\"");
  EXPECT_EQ(relatedChannel(1), 0);
  EXPECT_EQ(relatedChannel(2), 0);
}

TEST_F(Sd4linuxAtRelatedChannelTests, InvalidReferenceShapesAreRejected) {
  for (const char* value : {"null", "''", "[]", "{}"}) {
    SCOPED_TRACE(value);
    config.config = YAML::Load(std::string(
        "channels: [{type: ActionTriggerParsed, name: at, related_channel: ") +
        value + "}]");
    EXPECT_FALSE(config.loadChannels());
    clearElements();
  }
}

TEST_F(Sd4linuxAtRelatedChannelTests, NamesFromEarlierLoadAreNotReused) {
  config.config = YAML::Load(
      "channels: [{type: VirtualRelay, name: old}]");
  ASSERT_TRUE(config.loadChannels());
  clearElements();
  config.config = YAML::Load(
      "channels: [{type: ActionTriggerParsed, name: at, "
      "related_channel: old}]");
  EXPECT_FALSE(config.loadChannels());
}

TEST(Sd4linuxYamlConfigTests,
     ParsedRelayWeeklyScheduleCanBeEnabledFromYaml) {
  TestLinuxYamlConfig config;
  FakePayload payload(true);
  auto previousElement = Supla::Element::last();

  EXPECT_TRUE(config.addCustomRelay(
      YAML::Load("default_function: light_switch\nweekly_schedule: true"),
      0,
      nullptr,
      &payload));
  auto relay = dynamic_cast<Supla::Control::CustomRelay*>(
      Supla::Element::last());
  ASSERT_NE(relay, nullptr);
  EXPECT_TRUE(relay->isWeeklyScheduleAvailable());
  EXPECT_TRUE(relay->getChannel()->isWeeklyScheduleAvailable());
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, RejectsUnknownRelayDefaultFunction) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_FALSE(config.addVirtualRelay(
      YAML::Load("default_function: coffee_machine"), 0));
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, UsesFixedTlsSuplaServerPort) {
  TestLinuxYamlConfig config;
  config.config = YAML::Load("port: 2015\n");

  EXPECT_EQ(config.getSuplaServerPort(), 2016);
}

TEST(Sd4linuxYamlConfigTests, UsesDefaultAndConfiguredSuplaProtocolVersion) {
  TestLinuxYamlConfig config;

  config.config = YAML::Load("supla: {}\n");
  EXPECT_EQ(config.getProtoVersion(), 27);

  config.config = YAML::Load("supla:\n  proto: 29\n");
  EXPECT_EQ(config.getProtoVersion(), 29);

  config.config = YAML::Load("supla:\n  proto: 22\n");
  EXPECT_EQ(config.getProtoVersion(), 23);

  config.config = YAML::Load("supla:\n  proto: 255\n");
  EXPECT_EQ(config.getProtoVersion(), SUPLA_PROTO_VERSION);
}

TEST(Sd4linuxYamlConfigTests, RemoteOnlyDoesNotRegisterLocalChannels) {
  TestLinuxYamlConfig config;
  const auto before = Supla::Channel::Begin();
  config.config = YAML::Load(R"(
supla: {proto: 30}
suplan: {enabled: true}
remote_channels:
  outside: {channel_id: 12345, delivery: ServerStream}
  outside_lan: {channel_id: 12345, delivery: SupLanPeer}
)");
  ASSERT_TRUE(config.loadChannels());
  Supla::LinuxSupLanConfig lan;
  ASSERT_TRUE(config.getSupLanConfig(&lan));
  ASSERT_EQ(lan.remotes.size(), 2U);
  EXPECT_EQ(lan.remotes[0].key.delivery, Supla::RemoteDelivery::ServerStream);
  EXPECT_EQ(lan.remotes[1].key.delivery, Supla::RemoteDelivery::SupLanPeer);
  EXPECT_EQ(lan.remotes[0].key.channelId, lan.remotes[1].key.channelId);
  EXPECT_EQ(lan.remotes[0].output, nullptr);
  EXPECT_EQ(Supla::Channel::Begin(), before);
}

TEST(Sd4linuxYamlConfigTests, InvalidRemoteConfigurationFailsAtLoad) {
  const std::string prefix = "supla: {proto: 30}\nsuplan: {enabled: true}\n";
  const std::string valid = "{channel_id: 1, delivery: ServerStream}";
  for (const auto& yaml : std::vector<std::string>{
           "remote_channels: {t: " + valid + "}",
           "supla: {proto: 29}\nsuplan: {enabled: true}\n"
           "remote_channels: {t: " + valid + "}",
           prefix + "remote_channels: {}",
           prefix + "remote_channels: {123: " + valid + "}",
           prefix + "remote_channels: {t: " + valid + ", t: " + valid + "}",
           prefix + "remote_channels: {t: {channel_id: 0, "
                    "delivery: SupLanPeer}}",
           prefix + "remote_channels: {t: {channel_id: 2147483648, "
                    "delivery: ServerStream}}",
           prefix + "remote_channels: {t: {channel_id: 1, delivery: Unknown}}",
           prefix + "remote_channels: {t: {channel_id: 1, delivery: SupLanPeer,"
                    " permissions: CONTROL}}",
           prefix + "remote_channels: {t: {channel_id: 1, delivery: SupLanPeer,"
                    " output: {type: Cmd, command: false}}}",
           prefix + "remote_channels: {t: {channel_id: 1, delivery: SupLanPeer,"
                    " output: {type: File}}}",
           prefix + "remote_channels: {t: {channel_id: 1, delivery: SupLanPeer,"
                    " output: {type: MQTT, control_topic: 'a/#'}}}"}) {
    TestLinuxYamlConfig config;
    config.config = YAML::Load(yaml);
    EXPECT_FALSE(config.loadChannels()) << yaml;
  }
}

TEST_F(Sd4linuxYamlCredentialTests, RemoteFilePublishesChangesAndInvalidation) {
  const auto path = tempDirectory / "outside.json";
  TestLinuxYamlConfig config;
  config.config = YAML::Load(
      "supla: {proto: 30}\nsuplan: {enabled: true}\nremote_channels:\n"
      "  outside:\n    channel_id: 12345\n    delivery: ServerStream\n"
      "    output: {type: File, file: '" + path.string() + "'}\n");
  ASSERT_TRUE(config.loadChannels());
  Supla::LinuxSupLanConfig lan;
  ASSERT_TRUE(config.getSupLanConfig(&lan));
  ASSERT_EQ(lan.remotes.size(), 1U);
  Supla::LinuxRemoteChannel remote(lan.remotes.front());
  using Status = Supla::ChannelAccessStatus;
  auto read = [&]() { return nlohmann::json::parse(std::ifstream(path)); };
  TDS_SuplaDeviceChannel_E snapshot = {};
  snapshot.Type = SUPLA_CHANNELTYPE_THERMOMETER;
  snapshot.Default = SUPLA_CHANNELFNC_THERMOMETER;
  double value = -12.25;
  memcpy(snapshot.value, &value, sizeof(value));
  Supla::ChannelState state(&snapshot, true);
  remote.publish(Status::PENDING_APPROVAL, state, 0);
  EXPECT_FALSE(read().at("available").get<bool>());
  EXPECT_TRUE(read().at("raw").is_null());
  remote.publish(Status::AUTHORIZED, state, 1);
  EXPECT_EQ(read().at("value"), value);
  EXPECT_EQ(read().at("raw").size(), 8U);
  std::ofstream(path) << "unchanged";
  remote.received(2);
  remote.publish(Status::AUTHORIZED, state, 2);
  std::string marker;
  std::ifstream(path) >> marker;
  EXPECT_EQ(marker, "unchanged");
  snapshot.ValueValidityTimeSec = 60;
  remote.publish(Status::AUTHORIZED, state, 3);
  EXPECT_EQ(read().at("validity_sec"), 60);
  snapshot.Offline = 1;
  remote.publish(Status::AUTHORIZED, state, 4);
  EXPECT_TRUE(read().at("value").is_null());
  EXPECT_TRUE(read().at("raw").is_null());
  snapshot.Offline = 0;
  remote.publish(Status::AUTHORIZED, state, 5);
  EXPECT_EQ(read().at("value"), value);
  remote.publish(Status::REJECTED, state, 6);
  EXPECT_TRUE(read().at("value").is_null());
}

TEST(Sd4linuxYamlConfigTests, SupLanIsDisabledWhenSectionIsAbsent) {
  TestLinuxYamlConfig config;
  Supla::LinuxSupLanConfig suplan;

  config.config = YAML::Load("supla: {}\n");
  ASSERT_TRUE(config.getSupLanConfig(&suplan));
  EXPECT_FALSE(suplan.enabled);
  EXPECT_EQ(suplan.unicastPort, 2016);
  EXPECT_EQ(suplan.bindAddress, "0.0.0.0");
}

TEST(Sd4linuxYamlConfigTests, ReadsSupLanUnicastPort) {
  TestLinuxYamlConfig config;
  Supla::LinuxSupLanConfig suplan;
  config.config = YAML::Load(
      "suplan:\n  enabled: true\n  unicast_port: 2018\n");
  ASSERT_TRUE(config.getSupLanConfig(&suplan));
  EXPECT_TRUE(suplan.enabled);
  EXPECT_EQ(suplan.unicastPort, 2018);
}

TEST(Sd4linuxYamlConfigTests, SupLanCanSelectAnIPv4Interface) {
  TestLinuxYamlConfig config;
  Supla::LinuxSupLanConfig suplan;
  config.config = YAML::Load(
      "suplan:\n  enabled: true\n  bind_address: 192.168.0.177\n");
  ASSERT_TRUE(config.getSupLanConfig(&suplan));
  EXPECT_EQ(suplan.bindAddress, "192.168.0.177");
  for (const char* invalid : {"localhost", "::1", "256.0.0.1", "''"}) {
    config.config = YAML::Load(std::string("suplan:\n  bind_address: ") +
                               invalid + "\n");
    EXPECT_FALSE(config.getSupLanConfig(&suplan));
  }
}

TEST(Sd4linuxYamlConfigTests, DisabledSupLanAcceptsUnicastPort) {
  TestLinuxYamlConfig config;
  Supla::LinuxSupLanConfig suplan;
  config.config = YAML::Load(
      "suplan:\n  enabled: false\n  unicast_port: 2018\n");
  ASSERT_TRUE(config.getSupLanConfig(&suplan));
  EXPECT_FALSE(suplan.enabled);
  EXPECT_EQ(suplan.unicastPort, 2018);
}

TEST(Sd4linuxYamlConfigTests, RejectsObsoleteSupLanModeAndRole) {
  TestLinuxYamlConfig config;
  Supla::LinuxSupLanConfig suplan;
  for (const char* obsolete : {"mode: server", "mode: poc", "role: A"}) {
    config.config = YAML::Load(std::string("suplan:\n  enabled: true\n  ") +
                               obsolete + "\n");
    EXPECT_FALSE(config.getSupLanConfig(&suplan)) << obsolete;
  }
}

TEST(Sd4linuxYamlConfigTests, RejectsInvalidSupLanUnicastPort) {
  TestLinuxYamlConfig config;
  Supla::LinuxSupLanConfig suplan;
  for (const char* invalid : {"0", "65536"}) {
    config.config = YAML::Load(std::string("suplan:\n  unicast_port: ") +
                               invalid + "\n");
    EXPECT_FALSE(config.getSupLanConfig(&suplan)) << invalid;
  }
}

TEST(Sd4linuxYamlConfigTests, RejectsQosForMqttSource) {
  TestLinuxYamlConfig config;

  EXPECT_EQ(config.addSource(YAML::Load(
                "type: MQTT\n"
                "state_topic: state\n"
                "qos: 1\n")),
            nullptr);
}

TEST(Sd4linuxYamlConfigTests, UnusedMqttDoesNotRequireSecurityFields) {
  ASSERT_EQ(Supla::Element::begin(), nullptr);
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();
  config.config = YAML::Load("channels: [{type: VirtualRelay}]");
  EXPECT_TRUE(config.loadChannels());
  deleteCreatedElement(previousElement);
  ASSERT_EQ(Supla::Element::begin(), nullptr);
}

TEST(Sd4linuxYamlConfigTests, RequiresExplicitMqttSecurityForSourceAndOutput) {
  for (const char* fields : {"", "use_ssl: true",
                             "use_ssl: false, port: 8883"}) {
    SCOPED_TRACE(fields);
    TestLinuxYamlConfig config;
    config.config = YAML::Load(std::string("mqtt: {host: localhost, ") +
                               fields + "}");
    EXPECT_EQ(config.addSource(YAML::Load(
                  "type: MQTT\nstate_topic: state\n")), nullptr);
    EXPECT_EQ(config.addOutput(YAML::Load(
                  "type: MQTT\ncontrol_topic: control\n")), nullptr);
    EXPECT_FALSE(config.loadTopLevelSources(YAML::Load(
        "named: {type: MQTT, state_topic: state}")));
  }
}

TEST(Sd4linuxYamlConfigTests, RejectsIncompleteMqttDuringChannelLoading) {
  for (const char* usage : {
           "channels: [{type: VirtualRelay, source: "
           "{type: MQTT, state_topic: state}}]",
           "channels: [{type: VirtualRelay, output: "
           "{type: MQTT, control_topic: control}}]",
           "sources: {named: {type: MQTT, state_topic: state}}\n"
           "channels: [{type: VirtualRelay, source: {use: named}}]",
           "channels:\n"
           "- {type: VirtualRelay, source: "
           "{name: named, type: MQTT, state_topic: state}}\n"
           "- {type: VirtualRelay, source: {use: named}}"}) {
    TestLinuxYamlConfig config;
    config.config = YAML::Load(std::string(usage) +
                               "\nmqtt: {host: localhost, use_ssl: true}");
    EXPECT_FALSE(config.loadChannels());
  }
}

TEST(Sd4linuxYamlConfigTests,
     ExplicitMqttSecurityPreservesPortsAndVerification) {
  struct Case {
    const char* fields;
    int port;
    bool ssl;
    bool verify;
  };
  const Case cases[] = {
      {"use_ssl: false", 1883, false, false},
      {"use_ssl: true, verify_ca: false", 8883, true, false},
      {"use_ssl: true, verify_ca: true", 8883, true, true},
      {"use_ssl: true, verify_ca: true, ca_file: ca.pem", 8883, true, true},
      {"use_ssl: true, verify_ca: true, port: 1884", 1884, true, true},
      {"use_ssl: false, port: 1884", 1884, false, false}};
  for (const auto& entry : cases) {
    SCOPED_TRACE(entry.fields);
    TestLinuxYamlConfig config;
    config.config = YAML::Load(std::string("mqtt: {host: localhost, ") +
                               entry.fields + "}");
    ASSERT_TRUE(config.isValidMqttConfig());
    EXPECT_EQ(config.getMqttClientUseSSL(), entry.ssl);
    EXPECT_EQ(config.getMqttClientVerifyCA(), entry.verify);
    EXPECT_EQ(config.getMqttClientPort(), entry.port);
    EXPECT_NE(config.addSource(YAML::Load(
                  "type: MQTT\nstate_topic: state\n")), nullptr);
    EXPECT_NE(config.addOutput(YAML::Load(
                  "type: MQTT\ncontrol_topic: control\n")), nullptr);
    ASSERT_TRUE(config.loadTopLevelSources(YAML::Load(
        "named: {type: MQTT, state_topic: state}")));
    EXPECT_NE(config.addSource(YAML::Load("use: named")), nullptr);
    EXPECT_NE(config.addSource(YAML::Load(
                  "name: inline\ntype: MQTT\nstate_topic: state\n")), nullptr);
    EXPECT_NE(config.addSource(YAML::Load("use: inline")), nullptr);
    EXPECT_NE(config.addOutput(YAML::Load(
                  "name: control\ntype: MQTT\ncontrol_topic: control\n")),
              nullptr);
    EXPECT_NE(config.addOutput(YAML::Load("use: control")), nullptr);
  }
}

TEST(Sd4linuxYamlConfigTests,
     RejectsInvalidMqttBooleanTypesWithFieldDiagnostic) {
  for (const char* value : {"null", "[]", "{}", "1", "broken", "\"false\"",
                            "!!str true"}) {
    for (const char* field : {"use_ssl", "verify_ca"}) {
      SCOPED_TRACE(std::string(field) + ": " + value);
      TestLinuxYamlConfig config;
      config.config = YAML::Load("mqtt: {host: localhost, use_ssl: true}");
      config.config["mqtt"][field] = YAML::Load(value);
      supla_test_clear_last_log();
      EXPECT_FALSE(config.isValidMqttConfig());
      EXPECT_NE(std::string(supla_test_get_last_log()).find(
                    std::string("mqtt.") + field + " must be a boolean"),
                std::string::npos);
      EXPECT_EQ(config.addSource(YAML::Load(
                    "type: MQTT\nstate_topic: state\n")), nullptr);
      EXPECT_EQ(config.addOutput(YAML::Load(
                    "type: MQTT\ncontrol_topic: control\n")), nullptr);
    }
  }
}

TEST(Sd4linuxYamlConfigTests, ExplainsMissingSecurityAndConflictingPort) {
  const char* fields[] = {"", "use_ssl: true", "use_ssl: false, port: 8883"};
  const char* messages[] = {
      "Config: mqtt.use_ssl is required (true/false)",
      "Config: mqtt.verify_ca is required when mqtt.use_ssl=true",
      "Config: mqtt.use_ssl=false conflicts with mqtt.port=8883"};
  for (int i = 0; i < 3; ++i) {
    TestLinuxYamlConfig config;
    config.config = YAML::Load(std::string("mqtt: {host: localhost, ") +
                               fields[i] + "}");
    supla_test_clear_last_log();
    EXPECT_FALSE(config.isValidMqttConfig());
    EXPECT_NE(std::string(supla_test_get_last_log()).find(messages[i]),
              std::string::npos);
  }
}

TEST(Sd4linuxYamlConfigTests, RejectsQosForReusedMqttSource) {
  TestLinuxYamlConfig config;
  config.config = YAML::Load("mqtt: {host: localhost, use_ssl: false}");

  ASSERT_TRUE(config.loadTopLevelSources(YAML::Load(
      "mqtt_state:\n"
      "  type: MQTT\n"
      "  state_topic: state\n")));

  EXPECT_EQ(config.addSource(YAML::Load(
                "use: mqtt_state\n"
                "qos: 1\n")),
            nullptr);
}

TEST(Sd4linuxYamlConfigTests, AcceptsMqttOutputQosRange) {
  TestLinuxYamlConfig config;
  config.config = YAML::Load("mqtt: {host: localhost, use_ssl: false}");

  for (int qos = 0; qos <= 2; qos++) {
    EXPECT_NE(config.addOutput(YAML::Load(
                  "type: MQTT\n"
                  "control_topic: control\n"
                  "qos: " +
                  std::to_string(qos))),
              nullptr);
  }
}

TEST(Sd4linuxYamlConfigTests, RejectsMqttOutputQosOutsideRange) {
  TestLinuxYamlConfig config;
  config.config = YAML::Load("mqtt: {host: localhost, use_ssl: false}");

  EXPECT_EQ(config.addOutput(YAML::Load(
                "type: MQTT\n"
                "control_topic: control\n"
                "qos: -1\n")),
            nullptr);
  EXPECT_EQ(config.addOutput(YAML::Load(
                "type: MQTT\n"
                "control_topic: control\n"
                "qos: 3\n")),
            nullptr);
}

TEST(Sd4linuxYamlConfigTests, RejectsCustomCaSecurityLevel) {
  const auto path = std::filesystem::temp_directory_path() /
                    ("supla_yaml_security_level_" +
                     std::to_string(getpid()) + ".yaml");
  {
    std::ofstream output(path);
    ASSERT_TRUE(output.is_open());
    output << "security_level: 1\n";
  }

  Supla::LinuxYamlConfig config(path.string());
  EXPECT_FALSE(config.init());

  std::error_code error;
  EXPECT_TRUE(std::filesystem::remove(path, error));
  EXPECT_FALSE(error) << error.message();
}

TEST(Sd4linuxYamlConfigTests, RejectsUnsupportedSecurityLevel) {
  const auto path = std::filesystem::temp_directory_path() /
                    ("supla_yaml_security_level_unsupported_" +
                     std::to_string(getpid()) + ".yaml");
  {
    std::ofstream output(path);
    ASSERT_TRUE(output.is_open());
    output << "security_level: 3\n";
  }

  Supla::LinuxYamlConfig config(path.string());
  EXPECT_FALSE(config.init());

  std::error_code error;
  EXPECT_TRUE(std::filesystem::remove(path, error));
  EXPECT_FALSE(error) << error.message();
}

TEST(Sd4linuxYamlConfigTests, RejectsUnsupportedLogLevel) {
  const auto path = std::filesystem::temp_directory_path() /
                    ("supla_yaml_log_level_unsupported_" +
                     std::to_string(getpid()) + ".yaml");
  {
    std::ofstream output(path);
    ASSERT_TRUE(output.is_open());
    output << "log_level: trace\n";
  }

  Supla::LinuxYamlConfig config(path.string());
  EXPECT_FALSE(config.init());

  std::error_code error;
  EXPECT_TRUE(std::filesystem::remove(path, error));
  EXPECT_FALSE(error) << error.message();
}

TEST(Sd4linuxYamlConfigTests, RejectsUnsupportedInitialStateForRelays) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();
  auto invalidState = YAML::Load("initial_state: invalid\n");

  EXPECT_FALSE(config.addVirtualRelay(invalidState, 0));
  EXPECT_EQ(Supla::Element::last(), previousElement);
  EXPECT_FALSE(config.addCmdRelay(invalidState, 0, nullptr));
  EXPECT_EQ(Supla::Element::last(), previousElement);

  FakePayload payload;
  EXPECT_FALSE(config.addCustomRelay(invalidState, 0, nullptr, &payload));
  EXPECT_EQ(Supla::Element::last(), previousElement);
}

TEST(Sd4linuxYamlConfigTests, SupportsDifferentialHvacDefaultFunction) {
  TestLinuxYamlConfig config;
  FakePayload payload;
  auto channel = YAML::Load(
      "main_thermometer_channel_no: 1\n"
      "aux_thermometer_channel_no: 2\n"
      "default_function: diff\n");

  for (bool custom : {true, false}) {
    SCOPED_TRACE(custom);
    auto previousElement = Supla::Element::last();
    if (custom) {
      ASSERT_TRUE(config.addCustomHvac(channel, 0, &payload));
    } else {
      channel["cmd_on"] = "on";
      channel["cmd_off"] = "off";
      ASSERT_TRUE(config.addHvac(channel, 0));
    }
    ASSERT_NE(Supla::Element::last(), previousElement);
    auto hvac = dynamic_cast<Supla::Control::HvacBase*>(Supla::Element::last());
    ASSERT_NE(hvac, nullptr);
    EXPECT_EQ(hvac->getChannel()->getDefaultFunction(),
              SUPLA_CHANNELFNC_HVAC_THERMOSTAT_DIFFERENTIAL);
    EXPECT_TRUE(hvac->isFunctionSupported(
        SUPLA_CHANNELFNC_HVAC_THERMOSTAT_DIFFERENTIAL));
    delete hvac;
  }
}

TEST(Sd4linuxYamlConfigTests, RejectsUnsupportedHvacDefaultFunction) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();
  auto invalidFunction = YAML::Load(
      "cmd_on: on\n"
      "cmd_off: off\n"
      "main_thermometer_channel_no: 1\n"
      "default_function: unknown\n");

  EXPECT_FALSE(config.addHvac(invalidFunction, 0));
  deleteCreatedElement(previousElement);

  FakePayload payload;
  previousElement = Supla::Element::last();
  auto customInvalidFunction = YAML::Load(
      "main_thermometer_channel_no: 1\n"
      "default_function: unknown\n");
  EXPECT_FALSE(config.addCustomHvac(customInvalidFunction, 0, &payload));
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, ParseErrorDoesNotLogYamlSource) {
  const auto path = std::filesystem::temp_directory_path() /
                    ("supla_yaml_parse_error_" + std::to_string(getpid()) +
                     ".yaml");
  {
    std::ofstream output(path);
    ASSERT_TRUE(output.is_open());
    output << "password: [SUPER_SECRET_TEST_VALUE\n";
  }

  supla_test_clear_last_log();
  Supla::LinuxYamlConfig config(path.string());
  EXPECT_FALSE(config.init());

  std::string log = supla_test_get_last_log();
  EXPECT_NE(log.find("Config file YAML error"), std::string::npos);
  EXPECT_NE(log.find("line"), std::string::npos);
  EXPECT_NE(log.find("column"), std::string::npos);
  EXPECT_EQ(log.find("SUPER_SECRET_TEST_VALUE"), std::string::npos);

  std::error_code error;
  EXPECT_TRUE(std::filesystem::remove(path, error));
  EXPECT_FALSE(error) << error.message();
}

TEST(Sd4linuxYamlConfigTests, AllowsParserlessRgbCctForcedBatteryPowered) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_TRUE(config.addRgbCctParsed(
      YAML::Load("force_battery_powered: true"), 0, nullptr));
  auto rgb = getCreatedRgb(previousElement);
  ASSERT_NE(rgb, nullptr);
  EXPECT_TRUE(rgb->getChannel()->isBatteryPowered());
  EXPECT_FALSE(rgb->isParameterConfigured("force_battery_powered"));
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, AllowsParserlessRgbCctWithoutForcedBattery) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_TRUE(config.addRgbCctParsed(
      YAML::Load("force_battery_powered: false"), 0, nullptr));
  auto rgb = getCreatedRgb(previousElement);
  ASSERT_NE(rgb, nullptr);
  EXPECT_FALSE(rgb->getChannel()->isBatteryPowered());
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests,
     RejectsParserlessRgbCctDynamicBatteryParameters) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_FALSE(config.addRgbCctParsed(YAML::Load("battery_level: level"),
                                      0,
                                      nullptr));
  deleteCreatedElement(previousElement);

  previousElement = Supla::Element::last();
  EXPECT_FALSE(config.addRgbCctParsed(YAML::Load("battery_powered: powered"),
                                      0,
                                      nullptr));
  deleteCreatedElement(previousElement);

  previousElement = Supla::Element::last();
  EXPECT_FALSE(config.addRgbCctParsed(YAML::Load("battery_state: state"),
                                      0,
                                      nullptr));
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests,
     MapsRgbCctStateOnValuesAndOfflineHandlingThroughYaml) {
  SimpleTime time;
  TestLinuxYamlConfig config;
  FakeYamlSource source;
  FakeYamlParser parser(&source);
  auto previousElement = Supla::Element::last();

  auto channel = YAML::Load(
      "state: status\n"
      "state_on_values: [7]\n"
      "offline_on_invalid_state: true\n"
      "channel_number: 3\n");
  EXPECT_TRUE(config.addRgbCctParsed(channel, 0, &parser));

  auto rgb = getCreatedRgb(previousElement);
  ASSERT_NE(rgb, nullptr);
  EXPECT_TRUE(rgb->isParameterConfigured("state"));
  EXPECT_EQ(rgb->getChannelNumber(), 3);

  parser.state = 7;
  EXPECT_EQ(rgb->getStateValue(), 1);
  EXPECT_FALSE(rgb->isOffline());

  parser.state = 6;
  EXPECT_EQ(rgb->getStateValue(), 0);
  EXPECT_FALSE(rgb->isOffline());

  parser.state = -1;
  EXPECT_EQ(rgb->getStateValue(), -1);
  EXPECT_TRUE(rgb->isOffline());

  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, ParserBackedRgbCctCanForceBatteryPowered) {
  TestLinuxYamlConfig config;
  FakeYamlSource source;
  FakeYamlParser parser(&source);
  auto previousElement = Supla::Element::last();

  EXPECT_TRUE(config.addRgbCctParsed(
      YAML::Load("force_battery_powered: true"), 0, &parser));
  auto rgb = getCreatedRgb(previousElement);
  ASSERT_NE(rgb, nullptr);
  EXPECT_TRUE(rgb->getChannel()->isBatteryPowered());
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, MapsBatteryStateAndWholeDeviceFlag) {
  SimpleTime time;
  TestLinuxYamlConfig config;
  FakeYamlSource source;
  FakeYamlParser parser(&source);
  auto previousElement = Supla::Element::last();

  auto channel = YAML::Load(
      "battery_state: battery\n"
      "battery_state_applies_to_whole_device: true\n");
  ASSERT_TRUE(config.addRgbCctParsed(channel, 0, &parser));
  auto rgb = getCreatedRgb(previousElement);
  ASSERT_NE(rgb, nullptr);
  EXPECT_TRUE(rgb->isParameterConfigured("battery_state"));

  parser.state = std::string("low");
  ASSERT_TRUE(rgb->refreshParserSource());
  EXPECT_EQ(rgb->getChannel()->getBatteryState(), Supla::BatteryState::Low);
  EXPECT_TRUE(rgb->getChannel()->isBatteryStateAppliedToWholeDevice());

  TDSC_ChannelState channelState = {};
  channelState.ChannelNumber = rgb->getChannelNumber();
  rgb->handleGetChannelState(&channelState);
  EXPECT_NE(channelState.Fields & SUPLA_CHANNELSTATE_FIELD_BATTERY_STATE, 0);
  EXPECT_NE(channelState.Fields &
                SUPLA_CHANNELSTATE_FIELD_DEVICE_BATTERY_STATE,
            0);
  EXPECT_EQ(channelState.BatteryState, SUPLA_BATTERY_STATE_LOW);

  parser.state = std::string("normal");
  rgb->updateParsedChannelInfo();
  EXPECT_EQ(rgb->getChannel()->getBatteryState(), Supla::BatteryState::Normal);

  parser.state = 1;
  rgb->updateParsedChannelInfo();
  EXPECT_EQ(rgb->getChannel()->getBatteryState(), Supla::BatteryState::Low);

  parser.state = 0;
  rgb->updateParsedChannelInfo();
  EXPECT_EQ(rgb->getChannel()->getBatteryState(), Supla::BatteryState::Normal);

  parser.state = std::string("unknown");
  rgb->updateParsedChannelInfo();
  EXPECT_EQ(rgb->getChannel()->getBatteryState(), Supla::BatteryState::NotSet);
  EXPECT_FALSE(rgb->getChannel()->isBatteryStateAppliedToWholeDevice());

  parser.state = std::string("low");
  parser.stateValid = false;
  rgb->updateParsedChannelInfo();
  EXPECT_EQ(rgb->getChannel()->getBatteryState(), Supla::BatteryState::NotSet);

  channelState = {};
  channelState.ChannelNumber = rgb->getChannelNumber();
  rgb->handleGetChannelState(&channelState);
  EXPECT_EQ(channelState.Fields & SUPLA_CHANNELSTATE_FIELD_BATTERY_STATE, 0);
  EXPECT_EQ(channelState.Fields &
                SUPLA_CHANNELSTATE_FIELD_DEVICE_BATTERY_STATE,
            0);

  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, MeterIgnoresOptionalChannelStateFields) {
  SimpleTime time;
  TestLinuxYamlConfig config;
  auto *source = new FakeYamlSource;
  ASSERT_TRUE(config.addStatusSource(source));
  ASSERT_TRUE(config.parseChannel(YAML::Load(R"(
type: ElectricityMeterParsed
parser: status
phase_1: [{voltage: v}]
offline_on_invalid_measurements: true
wifi_rssi: rssi
wifi_signal_strength: wifi
bridge_signal_strength: bridge
switch_cycle_count: cycles
battery_level: battery
battery_level_applies_to_whole_device: true
)"), 0));
  std::unique_ptr<Supla::Element> element(Supla::Element::last());
  auto *meter = dynamic_cast<Supla::Sensor::ElectricityMeterParsed *>(
      element.get());
  ASSERT_NE(meter, nullptr);
  source->content = R"({"v":230,"battery":83,"rssi":-63,"wifi":0,
                        "bridge":100,"cycles":4294967295})";
  meter->onInit();
  EXPECT_TRUE(meter->getChannel()->isStateOnline());
  EXPECT_EQ(meter->getVoltage(0), 23000);
  auto state = readChannelState(meter);
  EXPECT_EQ(state.Fields & metadataFields(), metadataFields());
  EXPECT_EQ(static_cast<int8_t>(state.WiFiRSSI), -63);
  EXPECT_EQ(state.WiFiSignalStrength, 0);
  EXPECT_EQ(state.BridgeNodeSignalStrength, 100);
  EXPECT_EQ(state.SwitchCycleCount, UINT32_MAX);
  EXPECT_NE(state.Fields & SUPLA_CHANNELSTATE_FIELD_BATTERYLEVEL, 0);
  EXPECT_NE(state.Fields & SUPLA_CHANNELSTATE_FIELD_DEVICE_BATTERYLEVEL, 0);
  EXPECT_EQ(state.BatteryLevel, 83);

  source->connected = false;
  EXPECT_EQ(readChannelState(meter).Fields & metadataFields(), 0);
  EXPECT_EQ(meter->getChannel()->getBridgeSignalStrength(), 255);
  source->connected = true;
  EXPECT_EQ(readChannelState(meter).Fields & metadataFields(), 0);
  EXPECT_EQ(meter->getChannel()->getBridgeSignalStrength(), 255);
  source->content = R"({"v":229,"battery":83,"rssi":-129,"wifi":"75abc",
                        "bridge":101,"cycles":10.5})";
  time.advance(20);
  meter->readValuesFromDevice();
  EXPECT_EQ(readChannelState(meter).Fields & metadataFields(), 0);
  EXPECT_EQ(meter->getChannel()->getBridgeSignalStrength(), 255);
  EXPECT_TRUE(meter->getChannel()->isStateOnline());
  EXPECT_EQ(meter->getVoltage(0), 22900);
}

TEST(Sd4linuxYamlConfigTests, SharedSimpleParserKeepsSensorFieldsIndependent) {
  SimpleTime time;
  TestLinuxYamlConfig config;
  auto *source = new FakeYamlSource;
  ASSERT_TRUE(config.addStatusSource(source, "Simple"));
  ASSERT_TRUE(config.parseChannel(YAML::Load(R"(
type: ThermometerParsed
parser: status
temperature: 0
wifi_rssi: 1
wifi_signal_strength: 2
bridge_signal_strength: 3
switch_cycle_count: 4
)"), 0));
  std::unique_ptr<Supla::Element> first(Supla::Element::last());
  ASSERT_TRUE(config.parseChannel(YAML::Load(R"(
type: ThermometerParsed
parser: status
temperature: 5
wifi_rssi: 6
wifi_signal_strength: 7
bridge_signal_strength: 8
switch_cycle_count: 9
)"), 1));
  std::unique_ptr<Supla::Element> second(Supla::Element::last());
  source->content = "20\n-51\n10\n0\n3\n21\n-88\n90\n100\n999";
  time.advance(20);
  first->onInit();
  second->onInit();
  const auto a = readChannelState(first.get());
  const auto b = readChannelState(second.get());
  EXPECT_EQ(a.Fields & metadataFields(), metadataFields());
  EXPECT_EQ(b.Fields & metadataFields(), metadataFields());
  EXPECT_EQ(static_cast<int8_t>(a.WiFiRSSI), -51);
  EXPECT_EQ(static_cast<int8_t>(b.WiFiRSSI), -88);
  EXPECT_EQ(a.WiFiSignalStrength, 10);
  EXPECT_EQ(b.WiFiSignalStrength, 90);
  EXPECT_EQ(a.BridgeNodeSignalStrength, 0);
  EXPECT_EQ(b.BridgeNodeSignalStrength, 100);
  EXPECT_EQ(a.SwitchCycleCount, 3);
  EXPECT_EQ(b.SwitchCycleCount, 999);

  source->content = "22\n-51\n75abc\n45\n3\n23\n-88\n90";
  time.advance(10001);
  second->iterateAlways();
  const auto partial = readChannelState(second.get());
  EXPECT_EQ(partial.Fields & metadataFields(),
            SUPLA_CHANNELSTATE_FIELD_WIFIRSSI |
                SUPLA_CHANNELSTATE_FIELD_WIFISIGNALSTRENGTH);
  EXPECT_EQ(second->getChannel()->getBridgeSignalStrength(), 255);
  first->iterateAlways();
  EXPECT_EQ(first->getChannel()->getValueDouble(), 22);
  EXPECT_EQ(second->getChannel()->getValueDouble(), 23);
  EXPECT_EQ(readChannelState(first.get()).Fields &
                SUPLA_CHANNELSTATE_FIELD_WIFISIGNALSTRENGTH, 0);

  // The missing temperature at index 5 must not hide the first sensor's data.
  source->content = "24\n-62\n80\n49\n4";
  time.advance(10001);
  second->iterateAlways();
  EXPECT_LE(second->getChannel()->getValueDouble(), TEMPERATURE_NOT_AVAILABLE);
  const auto remaining = readChannelState(first.get());
  EXPECT_EQ(remaining.Fields & metadataFields(), metadataFields());
  EXPECT_EQ(static_cast<int8_t>(remaining.WiFiRSSI), -62);
  EXPECT_EQ(remaining.BridgeNodeSignalStrength, 49);
}

TEST(Sd4linuxYamlConfigTests, CustomChannelBatteryAloneDoesNotPollSource) {
  class BatterySource : public FakeYamlSource {
   public:
    std::string getContent() override {
      ADD_FAILURE() << "Unexpected battery source read";
      return R"({"battery":75})";
    }
  };
  SimpleTime time;
  TestLinuxYamlConfig config;
  ASSERT_TRUE(config.addStatusSource(new BatterySource));
  ASSERT_TRUE(config.parseChannel(YAML::Load(R"(
type: CustomChannel
channel_type: 1000
parser: status
battery_level: battery
)"), 0));
  std::unique_ptr<Supla::Element> element(Supla::Element::last());
  element->onInit();
  time.advance(10001);
  element->iterateAlways();
}

TEST(Sd4linuxYamlConfigTests, CustomChannelRefreshesItsOwnMetadata) {
  SimpleTime time;
  TestLinuxYamlConfig config;
  auto *source = new FakeYamlSource;
  ASSERT_TRUE(config.addStatusSource(source));
  ASSERT_TRUE(config.parseChannel(YAML::Load(R"(
type: CustomChannel
channel_type: 1000
parser: status
bridge_signal_strength: signal
switch_cycle_count: cycles
)"), 0));
  std::unique_ptr<Supla::Element> element(Supla::Element::last());
  source->content = R"({"signal":58,"cycles":15})";
  time.advance(20);
  element->onInit();
  EXPECT_EQ(readChannelState(element.get()).BridgeNodeSignalStrength, 58);

  source->connected = false;
  time.advance(101);
  element->iterateAlways();
  source->connected = true;
  EXPECT_EQ(readChannelState(element.get()).Fields & metadataFields(), 0);
  source->content = R"({"signal":64,"cycles":18})";
  time.advance(101);
  element->iterateAlways();
  const auto state = readChannelState(element.get());
  EXPECT_EQ(state.BridgeNodeSignalStrength, 64);
  EXPECT_EQ(state.SwitchCycleCount, 18);
}

TEST(Sd4linuxYamlConfigTests, RejectsInvalidMetadataFields) {
  TestLinuxYamlConfig config;
  ASSERT_TRUE(config.addStatusSource(new FakeYamlSource));
  ASSERT_TRUE(config.addStatusSource(new FakeYamlSource, "Simple", "lines"));
  for (const auto *yaml : {"{parser: lines, wifi_rssi: -1}",
                           "{parser: lines, bridge_signal_strength: abc}",
                           "{parser: status, wifi_signal_strength: ''}",
                           "{parser: status, switch_cycle_count: []}"}) {
    auto channel = YAML::Load(yaml);
    channel["type"] = "RgbCctParsed";
    auto previous = Supla::Element::last();
    EXPECT_FALSE(config.parseChannel(channel, 0)) << yaml;
    deleteCreatedElement(previous);
  }
}

TEST(Sd4linuxYamlConfigTests, MissingMetadataDocumentDoesNotBlockState) {
  class SourceWithMetadata : public FakeYamlSource {
   public:
    std::vector<std::string> getDocumentIds() const override {
      return {"default", "info"};
    }
  } source;
  SimpleTime time;
  TestLinuxYamlConfig config;
  Supla::Parser::Json parser(&source, true);
  source.content = R"({"on":1})";
  ASSERT_TRUE(config.addRgbCctParsed(YAML::Load(R"(
state: default:/on
bridge_signal_strength: info:/signal
)"), 0, &parser));
  std::unique_ptr<Supla::Element> element(Supla::Element::last());
  ASSERT_TRUE(parser.refreshParserSource());
  EXPECT_EQ(parser.getValue("default:/on"), 1);
  EXPECT_EQ(readChannelState(element.get()).Fields & metadataFields(), 0);
  EXPECT_TRUE(parser.isValid());
}

TEST(Sd4linuxYamlConfigTests, RejectsParserlessChannelStateMappings) {
  TestLinuxYamlConfig config;
  for (const char *yaml : {"wifi_rssi: rssi",
                           "wifi_signal_strength: strength",
                           "bridge_signal_strength: bridge",
                           "switch_cycle_count: cycles"}) {
    auto previousElement = Supla::Element::last();
    EXPECT_FALSE(config.addRgbCctParsed(YAML::Load(yaml), 0, nullptr));
    deleteCreatedElement(previousElement);
  }
}

TEST(Sd4linuxYamlConfigTests, RejectsCustomHvacWithoutPayload) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();
  auto channel = YAML::Load(
      "type: CustomHvac\n"
      "main_thermometer_channel_no: 1\n");

  EXPECT_FALSE(config.parseChannel(channel, 0));
  EXPECT_EQ(Supla::Element::last(), previousElement);
}

TEST(Sd4linuxYamlConfigTests, PreservesArbitraryCustomChannelTypes) {
  TestLinuxYamlConfig config;

  for (uint32_t type : {static_cast<uint32_t>(SUPLA_CHANNELTYPE_DIGIGLASS),
                        424242u}) {
    auto previousElement = Supla::Element::last();
    auto channel = YAML::Load("channel_type: " + std::to_string(type) +
                              "\nvalue: 01 02 03 04 05 06 07 08\n");

    ASSERT_TRUE(config.addCustomChannel(channel, 0, nullptr));
    auto createdElement = Supla::Element::last();
    ASSERT_NE(createdElement, previousElement);

    TDS_SuplaDeviceChannel_D registration = {};
    createdElement->getChannel()->fillDeviceChannelStruct(&registration);
    EXPECT_EQ(registration.Type, type);
    deleteCreatedElement(previousElement);
  }
}

TEST(Sd4linuxYamlConfigTests, AcceptsCustomHvacWithPayload) {
  TestLinuxYamlConfig config;
  FakePayload payload;
  auto previousElement = Supla::Element::last();
  auto channel = YAML::Load(
      "type: CustomHvac\n"
      "main_thermometer_channel_no: 1\n");

  EXPECT_TRUE(config.addCustomHvac(channel, 0, &payload));

  auto createdElement = Supla::Element::last();
  auto customHvac = dynamic_cast<Supla::Control::CustomHvac*>(createdElement);
  ASSERT_NE(createdElement, previousElement);
  ASSERT_NE(customHvac, nullptr);
  delete createdElement;
}

TEST(Sd4linuxYamlConfigTests, MapsCustomHvacJsonStateField) {
  TestLinuxYamlConfig config;
  FakePayload payload;
  auto previousElement = Supla::Element::last();
  auto channel = YAML::Load(
      "type: CustomHvac\n"
      "main_thermometer_channel_no: 1\n"
      "set_state: state\n");

  EXPECT_TRUE(config.addCustomHvac(channel, 0, &payload));
  EXPECT_EQ(payload.lastKey, "state");
  EXPECT_EQ(payload.lastIndex, -1);

  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, RejectsCustomRelayWithoutPayload) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_FALSE(config.parseChannel(YAML::Load("type: CustomRelay\n"), 0));
  EXPECT_EQ(Supla::Element::last(), previousElement);
}

TEST(Sd4linuxYamlConfigTests, RequiresStateFieldForCustomRelayJsonPayload) {
  TestLinuxYamlConfig config;
  FakePayload payload;
  auto previousElement = Supla::Element::last();

  EXPECT_FALSE(config.addCustomRelay(YAML::Load("type: CustomRelay\n"),
                                     0,
                                     nullptr,
                                     &payload));
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, AllowsCustomRelaySimplePayloadWithoutStateField) {
  TestLinuxYamlConfig config;
  FakePayload payload(true);
  auto previousElement = Supla::Element::last();

  EXPECT_TRUE(config.addCustomRelay(YAML::Load("type: CustomRelay\n"),
                                    0,
                                    nullptr,
                                    &payload));
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, RejectsCmdValveWithoutRequiredCommand) {
  TestLinuxYamlConfig config;
  FakeYamlSource source;
  FakeYamlParser parser(&source);
  auto previousElement = Supla::Element::last();

  EXPECT_FALSE(config.addCmdValve(YAML::Load(
                                     "cmd_close: close\n"
                                     "state: state\n"),
                                 0,
                                 &parser));
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, CmdValveFloodPolicyUsesProductionConfig) {
  TestLinuxYamlConfig config;
  FakeYamlSource source;
  FakeYamlParser parser(&source);
  auto previousElement = Supla::Element::last();
  ASSERT_TRUE(config.addCmdValve(YAML::Load(
      "cmd_open: true\ncmd_close: true\nstate: state\n"
      "close_on_flood: on_change\n"), 0, &parser));
  auto valve = dynamic_cast<Supla::Control::ValveBase *>(
      Supla::Element::last());
  ASSERT_NE(nullptr, valve);
  TChannelConfig_Valve wire = {};
  int size = 0;
  valve->fillChannelConfig(&wire, &size, SUPLA_CONFIG_TYPE_DEFAULT);
  EXPECT_EQ(sizeof(wire), size);
  EXPECT_EQ(SUPLA_VALVE_CLOSE_ON_FLOOD_TYPE_ON_CHANGE,
            wire.CloseValveOnFloodType);
  deleteCreatedElement(previousElement);
  EXPECT_FALSE(config.addCmdValve(YAML::Load(
      "cmd_open: true\ncmd_close: true\nstate: state\n"
      "close_on_flood: invalid\n"), 0, &parser));
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests,
     RejectsCmdRollerShutterWithoutRequiredCommand) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_FALSE(config.addCmdRollerShutter(YAML::Load(
                                              "cmd_up_on: up\n"
                                              "cmd_up_off: up_off\n"
                                              "cmd_down_on: down\n"),
                                          0,
                                          nullptr));
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, RejectsChannelNumberOutsideAllowedRange) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_FALSE(config.parseChannel(
      YAML::Load("type: VirtualRelay\nchannel_number: -1\n"), 0));
  EXPECT_EQ(Supla::Element::last(), previousElement);

  EXPECT_FALSE(config.parseChannel(
      YAML::Load("type: VirtualRelay\nchannel_number: 128\n"), 0));
  EXPECT_EQ(Supla::Element::last(), previousElement);
}

TEST(Sd4linuxYamlConfigTests,
     RejectsDuplicateChannelNumberWithoutReassigningExistingChannel) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_TRUE(config.parseChannel(
      YAML::Load("type: VirtualRelay\nchannel_number: 5\n"), 0));
  auto firstChannel = Supla::Element::last();
  ASSERT_NE(firstChannel, previousElement);
  EXPECT_EQ(firstChannel->getChannelNumber(), 5);

  EXPECT_FALSE(config.parseChannel(
      YAML::Load("type: VirtualRelay\nchannel_number: 5\n"), 1));
  EXPECT_EQ(Supla::Element::last(), firstChannel);
  EXPECT_EQ(firstChannel->getChannelNumber(), 5);

  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, RejectsIconIdOutsideAllowedRange) {
  TestLinuxYamlConfig config;
  auto previousElement = Supla::Element::last();

  EXPECT_FALSE(config.addVirtualRelay(YAML::Load("icon_id: -1\n"), 0));
  deleteCreatedElement(previousElement);

  previousElement = Supla::Element::last();
  EXPECT_FALSE(config.addVirtualRelay(YAML::Load("icon_id: 256\n"), 0));
  deleteCreatedElement(previousElement);
}

TEST(Sd4linuxYamlConfigTests, RejectsParsedIconIdOutsideAllowedRange) {
  TestLinuxYamlConfig config;
  FakeYamlSource source;
  FakeYamlParser parser(&source);
  auto previousElement = Supla::Element::last();

  EXPECT_FALSE(config.addRgbCctParsed(YAML::Load("icon_id: 256\n"),
                                      0,
                                      &parser));
  deleteCreatedElement(previousElement);
}

TEST_F(Sd4linuxYamlCredentialTests,
       CommitReportsFailureAndWritesDurablePrivateFile) {
  TestLinuxYamlConfig config;
  config.config["state_files_path"] = (tempDirectory / "missing").string();
  ASSERT_TRUE(config.setUInt32("test_commit", 42));
  EXPECT_FALSE(config.commit());
  EXPECT_FALSE(config.commitWithResult());
  config.config["state_files_path"] = tempDirectory.string();
  ASSERT_TRUE(config.commit());
  ASSERT_TRUE(config.commitWithResult());
  const auto path = tempDirectory / "config_storage.bin";
  struct stat metadata = {};
  ASSERT_EQ(::stat(path.c_str(), &metadata), 0);
  EXPECT_EQ(metadata.st_mode & 0777, 0600);
  std::ifstream file(path, std::ios::binary);
  std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), {});
  ConfigSimulator restored;
  ASSERT_TRUE(restored.initFromMemory(bytes.data(), bytes.size()));
  uint32_t value = 0;
  ASSERT_TRUE(restored.getUInt32("test_commit", &value));
  EXPECT_EQ(value, 42u);
}

TEST(Sd4linuxYamlConfigTests, EnablesSupLanWithDefaultTransportSettings) {
  TestLinuxYamlConfig config;
  Supla::LinuxSupLanConfig suplan;
  config.config = YAML::Load("suplan:\n  enabled: true\n");
  ASSERT_TRUE(config.getSupLanConfig(&suplan));
  EXPECT_TRUE(suplan.enabled);
  EXPECT_EQ(suplan.unicastPort, 2016);
  EXPECT_EQ(suplan.bindAddress, "0.0.0.0");
}

TEST(Sd4linuxYamlConfigTests, RejectsInvalidMultiDocumentConfiguration) {
  for (const char* fields : {
           "sub_topics: [a, a]",
           "expiration_time_sec: -1",
           "expiration_time_sec: 2147484",
           "expiration_time_sec: 4294967295",
           "expiration_time_sec: 4294967296",
           "expiration_time_sec: 99999999999999999999999",
           "expiration_time_sec: broken",
           "expiration_time_sec: 1.5",
           "expiration_time_sec: []"}) {
    SCOPED_TRACE(fields);
    TestLinuxYamlConfig config;
    config.config = YAML::Load(std::string(
        "mqtt: {host: localhost, use_ssl: false}\n"
        "sources:\n  data:\n    type: MQTT\n    state_topic: yaml-docs\n    ") +
        fields + "\nchannels: [{type: VirtualRelay}]\n");
    EXPECT_FALSE(config.loadChannels());
  }
  for (const char* mapping : {"unknown:/data/val", "a:data/val",
                               "a:/bad~2escape", ":/data/val"}) {
    SCOPED_TRACE(mapping);
    TestLinuxYamlConfig config;
    config.config = YAML::Load(std::string(
        "mqtt: {host: localhost, use_ssl: false}\n"
        "channels:\n- type: ElectricityMeterParsed\n"
        "  source: {type: MQTT, state_topic: yaml-docs, sub_topics: [a]}\n"
        "  parser: {type: Json, multi_document: true}\n"
        "  phase_1: [{voltage: '") + mapping + "'}]\n");
    auto previous = Supla::Element::last();
    EXPECT_FALSE(config.loadChannels());
    deleteCreatedElement(previous);
  }
}

TEST(Sd4linuxYamlConfigTests, NamedMultiDocumentSourceAndParsersCanBeShared) {
  for (int mode : {-1, 0, 1}) {
    TestLinuxYamlConfig config;
    config.config = YAML::Load(R"(
mqtt: {host: localhost, use_ssl: false}
sources:
  docs: {type: MQTT, state_topic: shared-docs, sub_topics: ["0505", "0508"]}
parsers:
  first: {source: docs, type: Json}
  second: {source: docs, type: Json}
channels:
- type: ElectricityMeterParsed
  parser: first
  phase_1: [{voltage: /data/val}]
- type: ElectricityMeterParsed
  parser: {use: first}
  phase_1: [{current: /data/val}]
- type: ElectricityMeterParsed
  parser: second
  phase_1: [{voltage: /data/val}]
)");
    if (mode >= 0) {
      config.config["parsers"]["first"]["multi_document"] = mode == 1;
      config.config["parsers"]["second"]["multi_document"] = mode == 1;
    }
    if (mode == 1) {
      config.config["channels"][0]["phase_1"][0]["voltage"] = "0505:/data/val";
      config.config["channels"][1]["phase_1"][0]["current"] = "0508:/data/val";
      config.config["channels"][2]["phase_1"][0]["voltage"] = "0505:/data/val";
    }
    auto previous = Supla::Element::last();
    EXPECT_TRUE(config.loadChannels());
    while (Supla::Element::last() != previous) {
      delete Supla::Element::last();
    }
  }
}

TEST(Sd4linuxYamlConfigTests, LegacyMqttSimpleYamlRemainsSupported) {
  TestLinuxYamlConfig config;
  config.config = YAML::Load(R"(
mqtt: {host: localhost, use_ssl: false}
channels:
- type: ThermHygroMeterParsed
  source: {type: MQTT, state_topic: device, sub_topics: [temperature, humidity]}
  parser: {type: Simple}
  temperature: 0
  humidity: 1
)");
  auto previous = Supla::Element::last();
  EXPECT_TRUE(config.loadChannels());
  deleteCreatedElement(previous);
}

TEST(LinuxYamlConfigIterationTests,
       EnumeratesStoredConfigNotYamlChannelFields) {
  TestLinuxYamlConfig config;
  config.config = YAML::Load("channels: [{type: ThermometerParsed}]\n");
  ASSERT_TRUE(config.setBlob("12_hvac_cfg2", "abc", 3));
  ASSERT_TRUE(config.setString("sl-service", "server.example"));
  ConfigKeyCollector found;
  EXPECT_EQ(config.forEachKey("", found.collect, &found),
            Supla::ConfigIterationResult::COMPLETED);
  EXPECT_EQ(found.visits, 2);
  EXPECT_EQ(found.keys.at("12_hvac_cfg2"), Supla::ConfigValueType::BLOB);
  EXPECT_EQ(found.keys.at("sl-service"), Supla::ConfigValueType::STRING);
  ConfigKeyCollector filtered;
  EXPECT_EQ(config.forEachKey("hvac_", filtered.collect, &filtered),
            Supla::ConfigIterationResult::COMPLETED);
  EXPECT_EQ(filtered.visits, 1);
}

TEST(LinuxYamlConfigIterationTests, RestoredPersistentKeysRemainEnumerable) {
  TestLinuxYamlConfig config;
  ASSERT_TRUE(config.setBlob("12_hvac_cfg2", "abc", 3));
  ASSERT_TRUE(config.setString("sl-service", "server.example"));
  std::array<uint8_t, 1024> storage = {};
  const auto size = config.serializeToMemory(storage.data(), storage.size());
  ASSERT_NE(size, SIZE_MAX);
  TestLinuxYamlConfig restored;
  ASSERT_TRUE(restored.initFromMemory(storage.data(), size));
  ConfigKeyCollector found;
  EXPECT_EQ(restored.forEachKey("hvac_", found.collect, &found),
            Supla::ConfigIterationResult::COMPLETED);
  EXPECT_EQ(found.visits, 1);
  EXPECT_EQ(found.keys.at("12_hvac_cfg2"), Supla::ConfigValueType::BLOB);
}

class Sd4linuxButtonTests : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(Supla::Element::begin(), nullptr);
    Supla::Channel::resetToDefaults();
    inputPath = std::filesystem::temp_directory_path() /
                ("supla_button_parsed_tests_" + std::to_string(getpid()));
    writeInput("0");
  }
  void TearDown() override {
    while (auto element = Supla::Element::last()) delete element;
    Supla::Channel::resetToDefaults();
    std::filesystem::remove(inputPath);
  }
  void writeInput(const char* value) {
    std::ofstream(inputPath) << value << "\n";
  }
  bool load(const std::string& buttons) {
    config.config = YAML::Load(R"(
channels:
- {type: VirtualRelay, name: light}
- {type: CmdRollerShutter, name: blind, cmd_up_on: "true",
   cmd_up_off: "true", cmd_down_on: "true", cmd_down_off: "true"}
- {type: RgbCctParsed, name: pwm, layout: rgbw}
- {type: RgbCctRemote, name: remote, layout: dimmer,
   output: {type: File, file: /dev/null}}
buttons:
)" + buttons);
    return config.loadChannels();
  }
  std::string button(const std::string& extra) {
    return "- {source: {type: File, file: \"" + inputPath.string() +
           "\", expiration_time_sec: 0}, parser: {type: Simple}, state: 0, " +
           extra + "}\n";
  }
  Supla::Control::ButtonParsed* firstButton() {
    for (auto e = Supla::Element::begin(); e; e = e->next()) {
      if (auto btn = dynamic_cast<Supla::Control::ButtonParsed*>(e)) {
        return btn;
      }
    }
    return nullptr;
  }
  void initAll() {
    for (auto e = Supla::Element::begin(); e; e = e->next()) {
      e->onInit();
    }
  }
  void click(Supla::Control::ButtonParsed* btn) {
    writeInput("1");
    run(btn, 100);
    writeInput("0");
    run(btn, 500);
  }
  void run(Supla::Control::ButtonParsed* btn, int ms) {
    for (int i = 0; i < ms / 10; i++) {
      time.advance(10);
      btn->iterateAlways();
      btn->onTimer();
    }
  }

  SimpleTime time;
  std::filesystem::path inputPath;
  TestLinuxYamlConfig config;
};

TEST_F(Sd4linuxButtonTests, MonostableButtonMovesAttachedRollerShutter) {
  time.advance(1);
  ASSERT_TRUE(load(button(
      "name: up, type: monostable, attach: {channel: blind, direction: up}")));
  auto btn = firstButton();
  ASSERT_NE(btn, nullptr);
  EXPECT_TRUE(btn->isMonostable());
  auto rs = dynamic_cast<Supla::Control::RollerShutterInterface*>(
      Supla::Element::getElementByChannelNumber(1));
  ASSERT_NE(rs, nullptr);
  initAll();
  run(btn, 200);
  EXPECT_NE(rs->getTargetPosition(), MOVE_UP_POSITION);

  // CmdRollerShutter supports tilt, so a monostable button acts on click.
  click(btn);
  EXPECT_EQ(rs->getTargetPosition(), MOVE_UP_POSITION);
}

TEST_F(Sd4linuxButtonTests, InternalDownButtonFollowsUpsideDownSetting) {
  time.advance(1);
  ASSERT_TRUE(load(button("attach: [{channel: blind, direction: down}]")));
  auto btn = firstButton();
  ASSERT_NE(btn, nullptr);
  auto rs = dynamic_cast<Supla::Control::RollerShutterInterface*>(
      Supla::Element::getElementByChannelNumber(1));
  ASSERT_NE(rs, nullptr);
  initAll();
  click(btn);
  EXPECT_EQ(rs->getTargetPosition(), MOVE_DOWN_POSITION);
}

TEST_F(Sd4linuxButtonTests, LightingButtonUsesNativeWhiteToggleAndHold) {
  time.advance(1);
  ASSERT_TRUE(load(button("attach: {channel: pwm, button_control: white}")));
  auto *btn = firstButton();
  ASSERT_NE(btn, nullptr);
  auto *light = dynamic_cast<Supla::Control::LightingPwmBase*>(
      Supla::Element::getElementByChannelNumber(2));
  ASSERT_NE(light, nullptr);
  initAll();
  run(btn, 200);
  click(btn);
  ASSERT_GT(light->getCurrentDimmerBrightness(), 0);
  EXPECT_EQ(light->getCurrentRGBBrightness(), 0);

  light->setRGBW(0, 0, 0, 0, 50);
  writeInput("1");
  run(btn, 1000);
  light->onFastTimer();
  time.advance(40);
  light->onFastTimer();
  EXPECT_NE(light->getCurrentDimmerBrightness(), 50);
  EXPECT_EQ(light->getCurrentRGBBrightness(), 0);
}

TEST_F(Sd4linuxButtonTests, RemoteLightingUsesNativeButtonClickAndHold) {
  time.advance(1);
  ASSERT_TRUE(load(button(
      "attach: {channel: remote, button_control: white}")));
  auto *btn = firstButton();
  ASSERT_NE(btn, nullptr);
  auto *light = dynamic_cast<Supla::Control::RgbCctRemote*>(
      Supla::Element::getElementByChannelNumber(3));
  ASSERT_NE(light, nullptr);
  initAll();
  run(btn, 200);
  click(btn);
  EXPECT_EQ(light->getCurrentDimmerBrightness(), 100);
  light->setRGBW(0, 0, 0, 0, 50);
  writeInput("1");
  run(btn, 1000);
  light->iterateAlways();
  EXPECT_NE(light->getCurrentDimmerBrightness(), 50);
}

TEST_F(Sd4linuxButtonTests, InvertedButtonTogglesAttachedRelay) {
  time.advance(1);
  writeInput("1");  // inverted: released
  ASSERT_TRUE(load(button("invert_logic: true, attach: {channel: light}")));
  auto btn = firstButton();
  ASSERT_NE(btn, nullptr);
  auto relay = dynamic_cast<Supla::Control::Relay*>(
      Supla::Element::getElementByChannelNumber(0));
  ASSERT_NE(relay, nullptr);
  initAll();
  run(btn, 200);
  EXPECT_FALSE(relay->isOn());

  writeInput("0");
  run(btn, 200);
  EXPECT_TRUE(relay->isOn());
}

TEST_F(Sd4linuxButtonTests, LostSourceReleasesButton) {
  time.advance(1);
  ASSERT_TRUE(load(button("type: bistable, attach: {channel: light}")));
  auto btn = firstButton();
  ASSERT_NE(btn, nullptr);
  auto relay = dynamic_cast<Supla::Control::Relay*>(
      Supla::Element::getElementByChannelNumber(0));
  ASSERT_NE(relay, nullptr);
  initAll();
  writeInput("1");
  run(btn, 200);
  EXPECT_EQ(btn->getLastState(), Supla::Control::PRESSED);

  std::filesystem::remove(inputPath);
  run(btn, 200);
  EXPECT_EQ(btn->getLastState(), Supla::Control::RELEASED);
}

TEST_F(Sd4linuxButtonTests, RejectsInvalidButtonConfig) {
  const std::vector<std::string> invalid = {
      "attach: {channel: missing}",
      "attach: {channel: blind}",
      "attach: {channel: blind, direction: left}",
      "attach: {channel: light, direction: up}",
      "attach: {channel: pwm, direction: up}",
      "attach: {channel: pwm, button_control: invalid}",
      "attach: {channel: light, button_control: rgb}",
      "attach: [{channel: pwm}, {channel: pwm}]",
      "attach: {channel: blind, direction: up, extra: 1}",
      "type: toggle",
      "unknown_parameter: 1",
      "hold_time_ms: -1",
  };
  for (const auto& extra : invalid) {
    SCOPED_TRACE(extra);
    EXPECT_FALSE(load(button(extra)));
    while (auto element = Supla::Element::last()) delete element;
    Supla::Channel::resetToDefaults();
  }

  EXPECT_FALSE(load("- {name: no_parser, attach: {channel: light}}\n"));
}

TEST_F(Sd4linuxButtonTests, CmdSourceKeepsDefaultParserRefreshTime) {
  time.advance(1);
  const auto counterPath = inputPath.string() + "_cmd_count";
  std::filesystem::remove(counterPath);
  config.config = YAML::Load(R"(
channels:
- {type: VirtualRelay, name: light}
buttons:
- {source: {type: Cmd, command: "echo x >> )" + counterPath +
                             R"(; echo 0"}, parser: {type: Simple}, state: 0,
   attach: {channel: light}}
)");
  ASSERT_TRUE(config.loadChannels());
  auto btn = firstButton();
  ASSERT_NE(btn, nullptr);
  initAll();
  run(btn, 1000);

  std::ifstream counter(counterPath);
  const auto lines = std::count(std::istreambuf_iterator<char>(counter),
                                std::istreambuf_iterator<char>(), '\n');
  EXPECT_GE(lines, 1);
  EXPECT_LE(lines, 2);
  std::filesystem::remove(counterPath);
}

TEST(Sd4linuxYamlConfigTests, AvailabilityUsesNamedParserAndOverridesChannel) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  TestLinuxYamlConfig config;
  auto *source = new FakeYamlSource;
  ASSERT_TRUE(config.addStatusSource(source));
  ASSERT_TRUE(config.parseChannel(YAML::Load(R"(
type: VirtualRelay
availability:
  parser: status
  field: /status
)"), 0));
  std::unique_ptr<Supla::Element> element(Supla::Element::last());
  auto *channel = element->getChannel();
  ASSERT_NE(channel, nullptr);
  channel->setStateOffline();

  auto checkStatus = [&](const char *payload, int expected) {
    source->content = payload;
    time.advance(20);
    config.iterateChannelAvailability();
    TDS_SuplaDeviceChannel_E report = {};
    channel->fillDeviceChannelStruct(&report);
    EXPECT_EQ(report.Offline, expected) << payload;
  };

  checkStatus(R"({"status":0})", SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE);
  checkStatus(R"({"status":"offline"})", SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE);
  checkStatus(R"({"status":2})",
              SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE_BUT_NOT_AVAILABLE);
  checkStatus(R"({"status":"offline_remote_wakeup_not_supported"})",
              SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE_REMOTE_WAKEUP_NOT_SUPPORTED);
  checkStatus(R"({"status":"firmware_update_ongoing"})",
              SUPLA_CHANNEL_OFFLINE_FLAG_FIRMWARE_UPDATE_ONGOING);

  EXPECT_TRUE(channel->isStateFirmwareUpdateOngoing());
  checkStatus(R"({"status":1.5})", SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE);
  checkStatus(R"({"status":false})", SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE);
  checkStatus("{}", SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE);
  checkStatus(R"({"status":1e400})", SUPLA_CHANNEL_OFFLINE_FLAG_OFFLINE);
  checkStatus(R"({"status":"online"})", SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE);
  source->connected = false;
  config.iterateChannelAvailability();
  EXPECT_FALSE(channel->isStateOnline());

  source->connected = true;
  config.iterateChannelAvailability();
  EXPECT_TRUE(channel->isStateOnline());

  // A different user of the shared parser may refresh it first.
  auto *parser = config.findParser("status");
  ASSERT_NE(parser, nullptr);
  source->content = R"({"status":"firmware_update_ongoing"})";
  time.advance(20);
  ASSERT_TRUE(parser->refreshParserSource());
  config.iterateChannelAvailability();
  EXPECT_TRUE(channel->isStateFirmwareUpdateOngoing());
  source->content.clear();
  time.advance(20);
  EXPECT_FALSE(parser->refreshParserSource());
  config.iterateChannelAvailability();
  EXPECT_FALSE(channel->isStateOnline());
  checkStatus(R"({"status":"online"})", SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE);
}

TEST(Sd4linuxYamlConfigTests, ParsedValueRefreshPreservesAvailability) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  TestLinuxYamlConfig config;
  auto *status = new FakeYamlSource;
  auto *measurements = new FakeYamlSource;
  status->content = R"({"status":4})";
  measurements->content = R"({"temperature":20})";
  ASSERT_TRUE(config.addStatusSource(status));
  ASSERT_TRUE(config.addStatusSource(measurements, "Json", "measurements"));
  ASSERT_TRUE(config.parseChannel(YAML::Load(R"(
type: ThermometerParsed
parser: measurements
temperature: /temperature
availability:
  parser: status
  field: /status
)"), 0));
  std::unique_ptr<Supla::Element> element(Supla::Element::last());
  auto *channel = element->getChannel();
  ASSERT_NE(channel, nullptr);
  channel->setStateOffline();
  time.advance(250);
  config.iterateChannelAvailability();
  element->iterateAlways();
  EXPECT_EQ(channel->getValueDouble(), 20);
  EXPECT_TRUE(channel->isStateFirmwareUpdateOngoing());

  status->content = "{}";
  time.advance(250);
  config.iterateChannelAvailability();
  EXPECT_TRUE(channel->isStateOnline());
  EXPECT_FALSE(channel->isStateFirmwareUpdateOngoing());

  status->content = R"({"status":2})";
  time.advance(250);
  config.iterateChannelAvailability();
  measurements->connected = false;
  element->iterateAlways();
  EXPECT_TRUE(channel->isStateOnlineAndNotAvailable());

  status->content = "{}";
  time.advance(250);
  config.iterateChannelAvailability();
  EXPECT_FALSE(channel->isStateOnline());
}

TEST(Sd4linuxYamlConfigTests, HvacRemoteReadsOpeningAndAvailabilityFromSimple) {
  Supla::Channel::resetToDefaults();
  SimpleTime time;
  TestLinuxYamlConfig config;
  auto *source = new FakeYamlSource;
  source->content = "35\r\nfirmware_update_ongoing\r\n-62\r\n48\r\n";
  ASSERT_TRUE(config.addStatusSource(source, "Simple"));
  ASSERT_TRUE(config.parseChannel(YAML::Load(R"(
type: HvacRemote
main_thermometer_channel_no: 0
default_function: heat
output:
  type: File
  file: /dev/null
parser: status
heating_opening: 0
availability: 1
wifi_rssi: 2
bridge_signal_strength: 3
)"), 0));
  std::unique_ptr<Supla::Element> element(Supla::Element::last());
  element->getChannel()->setStateOffline();
  time.advance(20);
  config.iterateChannelAvailability();
  element->iterateAlways();

  EXPECT_TRUE(element->getChannel()->isStateFirmwareUpdateOngoing());
  TDS_SuplaDeviceChannel_E report = {};
  element->getChannel()->fillDeviceChannelStruct(&report);
  EXPECT_EQ(report.Offline, SUPLA_CHANNEL_OFFLINE_FLAG_FIRMWARE_UPDATE_ONGOING);
  EXPECT_EQ(report.hvacValue.IsOn, 37);

  const auto state = readChannelState(element.get());
  EXPECT_NE(state.Fields & SUPLA_CHANNELSTATE_FIELD_WIFIRSSI, 0);
  EXPECT_EQ(static_cast<int8_t>(state.WiFiRSSI), -62);
  EXPECT_EQ(state.BridgeNodeSignalStrength, 48);

  source->content = "60error\n0broken\n";
  time.advance(20);
  config.iterateChannelAvailability();
  element->iterateAlways();
  element->getChannel()->fillDeviceChannelStruct(&report);
  EXPECT_EQ(report.hvacValue.IsOn, 37);
  EXPECT_EQ(report.Offline, SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE);
  EXPECT_EQ(readChannelState(element.get()).Fields & metadataFields(), 0);
}

TEST(Sd4linuxYamlConfigTests, HvacRemoteRejectsInvalidThermometerAndLineIndex) {
  TestLinuxYamlConfig config;
  ASSERT_TRUE(config.addStatusSource(new FakeYamlSource, "Simple"));
  auto channel = YAML::Load(R"(
type: HvacRemote
main_thermometer_channel_no: room
output: {type: File, file: /dev/null}
parser: status
heating_opening: opening
)");
  supla_test_clear_last_log();
  EXPECT_FALSE(config.parseChannel(channel, 0));
  EXPECT_NE(std::string(supla_test_get_last_log()).find(
                "main_thermometer_channel_no must be an integer"),
            std::string::npos);

  channel["main_thermometer_channel_no"] = 0;
  supla_test_clear_last_log();
  EXPECT_FALSE(config.parseChannel(channel, 0));
  EXPECT_NE(std::string(supla_test_get_last_log()).find(
                "heating_opening requires a nonnegative line index"),
            std::string::npos);
}
