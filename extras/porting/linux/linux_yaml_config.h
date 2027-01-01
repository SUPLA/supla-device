// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

/*
 * Linux YAML based config file.
 *
 * It contains a read-only YAML configuration file (by default
 * etc/supla-device.yaml) and read/write files below state_files_path:
 * guid_auth.yaml for GUID and AUTHKEY, config_storage.bin for writable
 * configuration, and state.bin for runtime state.
 *
 * All "set" methods are executed against read/write storage or disabled.
 * It overrides some "get" methods to use read only storage with different
 * keys than those used by default in supla-device.
 *
 * Example config yaml file. Names and values are case-sensitive.
 * Please pay attention to spaces, as those are important in YAML files.

name: Device name
# log_level - optional, values: info (default), debug, verbose, warning, error
log_level: debug
# proto_verbose_log - optional, defaults to false; enables protocol diagnostics
# decoded SRPC logs; credential-bearing calls are redacted
proto_verbose_log: false

supla:
  server: svrXYZ.supla.org
  mail: mail@user.com

# Order in channels is important. First item is channel 0, then 1, etc.
# Supla Cloud doesn't like changes in channel list, so you can only add channels
# at the end of the list. Otherwise, you will have to remove device from
# Cloud and register it again (whole measurement history will be lost).
channels:
  - type: VirtualRelay

  - type: ImpulseCounterParsed
    counter: total_m3
    source:
      type: File
      file: /home/something
    parser:
      type: Json

 */

#ifndef EXTRAS_PORTING_LINUX_LINUX_YAML_CONFIG_H_
#define EXTRAS_PORTING_LINUX_LINUX_YAML_CONFIG_H_

#include <supla/channel_element.h>
#include <supla/channels/remote_channel_manager.h>
#include <supla/control/control_payload.h>
#include <supla/output/output.h>
#include <supla/parser/parser.h>
#include <supla/sensor/electricity_meter_parsed.h>
#include <supla/sensor/sensor_parsed.h>
#include <supla/source/source.h>
#include <supla/storage/config.h>
#include <supla/storage/key_value.h>
#include <supla/payload/payload.h>
#include <yaml-cpp/exceptions.h>
#include <yaml-cpp/yaml.h>

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace Supla {

namespace Control {
class ActionTrigger;
class Button;
class LinuxLighting;
class Relay;
}

struct LinuxRemoteConfig {
  std::string name;
  RemoteChannelKey key;
  Output::Output* output = nullptr;  // Owned by LinuxYamlConfig.
  bool mqtt = false;
};

struct LinuxSupLanConfig {
  std::vector<LinuxRemoteConfig> remotes;
  bool enabled = false;
  uint16_t unicastPort = 2016;
  std::string bindAddress = "0.0.0.0";
};

class LinuxYamlConfig : public KeyValue {
 public:
  explicit LinuxYamlConfig(const std::string& file);
  virtual ~LinuxYamlConfig();

  bool isDebug();
  bool isVerbose();
  bool isWarning();
  bool isError();
  bool isProtoVerboseLog();

  bool loadChannels();

  bool init() override;

  bool generateGuidAndAuthkey() override;
  bool isConfigModeSupported() override;

  // Generic getters and setters
  // getUInt8 may be read from yaml or from KeyValue storage, so we override
  // this method. It may be extended to other parameters in future (if needed).
  bool getUInt8(const char* key, uint8_t* result) override;

  bool commit() override;

  // Device generic config
  bool setGUID(const char* guid) override;
  bool getGUID(char* result) override;
  bool setAuthKey(const char* authkey) override;
  bool getAuthKey(char* result) override;

  bool setDeviceName(const char* name) override;  // disabled
  bool getDeviceName(char* result) override;

  // Supla protocol config
  bool setSuplaCommProtocolEnabled(bool enabled) override;  // disabled
  bool setSuplaServerPort(int32_t port) override;           // disabled
  bool setEmail(const char* email) override;                // disabled

  bool isSuplaCommProtocolEnabled() override;
  bool getSuplaServer(char* result) override;
  int32_t getSuplaServerPort() override;
  bool getEmail(char* result) override;

  int getProtoVersion();
  bool getSupLanConfig(LinuxSupLanConfig* result) const;

  std::string getStateFilesPath();

  bool isMqttSource();
  bool isValidMqttConfig() const;

  bool getMqttClientHost(char* result) const;
  int32_t getMqttClientPort() const;
  bool getMqttClientUsername(char* result) const;
  bool getMqttClientPassword(char* result) const;
  bool getMqttClientName(char* result) const;
  bool getMqttClientUseSSL() const;
  bool getMqttClientVerifyCA() const;
  bool getMqttClientFileCA(char* result) const;

  void iterateChannelAvailability();
  void markChannelParameterUsed();
  YAML::Node getAndMarkChannelParameter(const YAML::Node& channel,
                                         const char* parameter);
  bool addCommonChannelParameters(const YAML::Node& ch,
                                  Supla::Element* element);

 protected:
  bool loadTopLevelSources(const YAML::Node& sourcesNode);
  std::vector<LinuxRemoteConfig> remoteChannels;
  bool loadRemoteChannels();
  bool loadTopLevelParsers(const YAML::Node& parsersNode);
  bool parseChannel(const YAML::Node& ch, int channelNumber);
  bool addSourceAndParser(const YAML::Node& node,
                          Supla::Source::Source** source,
                          Supla::Parser::Parser** parser);
  bool checkUnrecognizedParameters(const YAML::Node& node,
                                   const char* kind,
                                   int index);
  bool loadButtons(const YAML::Node& buttonsNode);
  bool parseButton(const YAML::Node& btn, int buttonIndex);
  bool attachButton(const YAML::Node& attachNode,
                    Supla::Control::Button* button,
                    int buttonIndex);
  Supla::Source::Source* findSource(const std::string& name);
  Supla::Parser::Parser* findParser(const std::string& name);
  Supla::Source::Source* addSourceWithName(const YAML::Node& source,
                                           const std::string& name);
  Supla::Parser::Parser* addParserWithName(const YAML::Node& parser,
                                           const std::string& name,
                                           Supla::Source::Source* src);
  Supla::Parser::Parser* addParser(const YAML::Node& parser,
                                   Supla::Source::Source* src);
  Supla::Source::Source* addSource(const YAML::Node& ch);
  Supla::Payload::Payload* addPayload(const YAML::Node& payload,
                                         Supla::Output::Output* out);
  Supla::Output::Output* addOutput(const YAML::Node& ch);

  bool addVirtualRelay(const YAML::Node& ch, int channelNumber);
  bool addCmdRelay(const YAML::Node& ch,
                   int channelNumber,
                   Supla::Parser::Parser*);
  bool addCmdRollerShutter(const YAML::Node& ch,
                           int channelNumber,
                           Supla::Parser::Parser*,
                           Supla::Payload::Payload* payload = nullptr);
  bool configureLighting(const YAML::Node &ch, int channelNumber,
                         Control::LinuxLighting *lighting);
  bool addRgbCctRemote(const YAML::Node &ch, int channelNumber,
                       Parser::Parser *parser, Payload::Payload *payload);
  bool addRgbCctParsed(const YAML::Node& ch,
                       int channelNumber,
                       Supla::Parser::Parser*,
                       Supla::Payload::Payload* payload = nullptr);
  bool addCustomRelay(const YAML::Node& ch,
                      int channelNumber,
                      Parser::Parser* parser,
                      Payload::Payload* payload);
  bool addCmdValve(const YAML::Node& ch,
                   int channelNumber,
                   Supla::Parser::Parser*);
  bool addFronius(const YAML::Node& ch, int channelNumber);
  bool addSolarEdge(const YAML::Node& ch, int channelNumber);
  bool addAfore(const YAML::Node& ch, int channelNumber);
  bool addHvac(const YAML::Node& ch, int channelNumber);
  bool addHvacRemote(const YAML::Node& ch,
                     int channelNumber,
                     Supla::Parser::Parser *parser,
                     Supla::Output::Output *output);
  bool addAvailability(const YAML::Node& ch, Supla::Element *element);
  bool addCustomHvac(const YAML::Node& ch,
                     int channelNumber,
                     Payload::Payload* payload);
  bool addCommonParameters(const YAML::Node& ch,
                           Supla::Element* element);
  bool addWeeklyScheduleParameter(const YAML::Node& ch,
                                  Supla::Element* element);
  bool addDefaultFunctionNumber(const YAML::Node& ch,
                                Supla::Element* element);
  bool addRelayDefaultFunction(const YAML::Node& ch,
                               Supla::Control::Relay* relay);
  bool addThermometerParsed(const YAML::Node& ch,
                            int channelNumber,
                            Supla::Parser::Parser* parser);
  bool addImpulseCounterParsed(const YAML::Node& ch,
                               int channelNumber,
                               Supla::Parser::Parser* parser);
  bool addElectricityMeterParsed(const YAML::Node& ch,
                                 int channelNumber,
                                 Supla::Parser::Parser* parser);
  bool addBinaryParsed(const YAML::Node& ch,
                       int channelNumber,
                       Supla::Parser::Parser* parser);
  bool addThermHygroMeterParsed(const YAML::Node& ch,
                                int channelNumber,
                                Supla::Parser::Parser* parser);
  bool addHumidityParsed(const YAML::Node& ch,
                         int channelNumber,
                         Supla::Parser::Parser* parser);
  bool addPressureParsed(const YAML::Node& ch,
                         int channelNumber,
                         Supla::Parser::Parser* parser);
  bool addRainParsed(const YAML::Node& ch,
                     int channelNumber,
                     Supla::Parser::Parser* parser);
  bool addWindParsed(const YAML::Node& ch,
                     int channelNumber,
                     Supla::Parser::Parser* parser);
  bool addWeightParsed(const YAML::Node& ch,
                       int channelNumber,
                       Supla::Parser::Parser* parser);
  bool addContainerParsed(const YAML::Node& ch,
                       int channelNumber,
                       Supla::Parser::Parser* parser);
  bool addDistanceParsed(const YAML::Node& ch,
                         int channelNumber,
                         Supla::Parser::Parser* parser);
  bool addCustomChannel(const YAML::Node& ch,
                         int channelNumber,
                         Supla::Parser::Parser* parser);
  bool addCommonParametersParsed(const YAML::Node& ch,
                                 Supla::Sensor::SensorParsedBase* sensor,
                                 Supla::Parser::Parser* parser);
  void loadGuidAuthFromPath(const std::string& path);
  bool saveGuidAuth(const std::string& path);
  bool addStateParser(const YAML::Node& ch,
                      Supla::Sensor::SensorParsedBase* sensor,
                      Supla::Parser::Parser* parser,
                      bool mandatory);
  bool addStatePayload(const YAML::Node& ch,
                        Supla::Payload::ControlPayloadBase* control,
                        Payload::Payload* payload,
                        bool mandatory);
  bool addActionTriggerActions(const YAML::Node& ch,
                               Supla::Sensor::SensorParsedBase* sensor,
                               bool mandatory);
  bool addActionTriggerParsed(const YAML::Node& ch, int channnelNumber);
  bool resolveActionTriggerRelatedChannels();
  void registerChannelName(const YAML::Node& ch, Supla::Element* element);
  bool addGeneralPurposeMeasurementParsed(const YAML::Node& ch,
                                          int channelNumber,
                                          Supla::Parser::Parser* parser);
  bool addGeneralPurposeMeterParsed(const YAML::Node& ch,
                                    int channelNumber,
                                    Supla::Parser::Parser* parser);
  bool addGeneralPurposeTextParsed(const YAML::Node& ch,
                                   int channelNumber,
                                   Supla::Parser::Parser* parser);

  void logError(const std::string& filename, const YAML::Exception& ex) const;

  std::string file;
  YAML::Node config;
  std::string stateFilesLocaltion;

  std::string guid;
  std::string authkey;
  std::map<std::string, int> channelNames;
  std::set<int> lightingButtonChannels;
  std::map<std::string, int> parserNames;
  std::map<std::string, int> sourceNames;
  std::map<std::string, int> payloadNames;
  std::map<std::string, int> outputNames;
  std::map<int, Supla::Parser::Parser*> parsers;
  std::map<int, Supla::Source::Source*> sources;
  std::map<int, Supla::Payload::Payload*> payloads;
  std::map<int, Supla::Output::Output*> outputs;

  struct ChannelAvailability {
    Supla::Element *element;
    Supla::Parser::Parser *parser;
    std::string key;
    Supla::Sensor::SensorParsedBase *sensor;
    uint64_t readRevision = 0;
    int parsedCode = -1;
    bool overridden = false;
    int primaryState = SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE;
    int secondaryState = SUPLA_CHANNEL_OFFLINE_FLAG_ONLINE;
  };
  std::vector<ChannelAvailability> channelAvailability;
  Supla::Parser::Parser *currentChannelParser = nullptr;

  std::set<std::string> usedChannelParameters;
  std::size_t untrackedChannelParameterCount = 0;
  int parserCount = 0;
  int sourceCount = 0;
  int payloadCount = 0;
  int outputCount = 0;

  bool initDone = false;
  std::variant<int, bool, std::string> parseStateValue(const YAML::Node& node);
};
};  // namespace Supla

#endif  // EXTRAS_PORTING_LINUX_LINUX_YAML_CONFIG_H_
