// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_PROTOCOL_MQTT_DISCOVERY_JSON_H_
#define SRC_SUPLA_PROTOCOL_MQTT_DISCOVERY_JSON_H_

#include <stddef.h>
#include <stdint.h>

#if defined(ARDUINO_ARCH_ESP8266)
#include <pgmspace.h>
#define SUPLA_DISCOVERY_FLASH(text) PSTR(text)
#else
#define SUPLA_DISCOVERY_FLASH(text) (text)
#endif

namespace Supla {

class Channel;

namespace Protocol {

class Mqtt;

// https://developers.home-assistant.io/docs/core/entity/sensor/
enum HAStateClass {
  HAStateClass_None,
  HAStateClass_Measurement,
  HAStateClass_Total,
  HAStateClass_TotalIncreasing
};

// https://www.home-assistant.io/integrations/sensor/#device-class
// Not all devices classes are implemented here. Only those which we use are
// present. Add more if needed.
// Also not all parameters used in Supla have corresponding device class in
// HA, so in such case we don't set the device class.
enum HADeviceClass {
  HADeviceClass_None,
  HADeviceClass_ApparentPower,
  HADeviceClass_Current,
  HADeviceClass_Energy,
  HADeviceClass_ReactiveEnergy,
  HADeviceClass_Frequency,
  HADeviceClass_PowerFactor,
  HADeviceClass_Power,
  HADeviceClass_ReactivePower,
  HADeviceClass_Voltage,
  HADeviceClass_Outlet,
  HADeviceClass_Gate,
  HADeviceClass_Door,
  HADeviceClass_Garage,
  HADeviceClass_Moisture,
  HADeviceClass_Window,
  HADeviceClass_Awning,
  HADeviceClass_Blind,
  HADeviceClass_Curtain,
  HADeviceClass_Shutter,
  HADeviceClass_Shade,
  HADeviceClass_GarageDoor,
  HADeviceClass_Temperature,
  HADeviceClass_Humidity,
};

// A null output counts bytes. The same renderer then writes the exact payload.
class DiscoveryJson {
 public:
  static void clear(Mqtt &mqtt,
                    const Channel &channel,
                    const char *component,
                    int subId);

  enum class Kind : uint8_t { Entity, ExpiringEntity, Meter, Counter, Trigger };

  template <typename Render>
  static bool publish(Mqtt &mqtt,
                      const Channel &channel,
                      const char *component,
                      int subId,
                      Kind kind,
                      const Render &render) {
    return publish(mqtt, channel, component, subId, kind, &render,
                   [](DiscoveryJson &json, const void *context) {
                     (*static_cast<const Render *>(context))(json);
                   });
  }

  void literal(const char *text);
  void character(char value);
  void escape(const char *value);
  void number(int32_t value);
  void unsignedNumber(uint32_t value);
  void hundredths(int16_t value);

  void channelPath(const char *prefix, int channelNumber);
  void startNumberedName(int channelNumber);
  void numberedName(int channelNumber, const char *name);
  void stateTopic(const char *suffix = nullptr);
  void startStateTopic();
  void commandAndState(const char *command, const char *state);
  void onOffPayloads(const char *on, const char *off);
  void unit(const char *value, bool inFlash);
  void stateClass(HAStateClass value);
  void deviceClass(HADeviceClass value);
  void deviceClass(const char *name);
  static const char *kilowattHour();

 private:
  using Writer = void (*)(DiscoveryJson &, const void *);
  static bool publish(Mqtt &mqtt,
                      const Channel &channel,
                      const char *component,
                      int subId,
                      Kind kind,
                      const void *context,
                      Writer write);

  DiscoveryJson(char *output, size_t capacity)
      : output(output), capacity(capacity) {}
  bool canWrite(size_t bytes) const;
  void append(const char *value, size_t bytes);
  void deviceMetadata(const Mqtt &mqtt);
  void availabilityEntry(const char *prefix, int channelNumber);
  void entityMetadata(Mqtt &mqtt,
                      const Channel &channel,
                      const char *objectId,
                      Kind kind);

  char *output;
  size_t capacity;
  size_t length = 0;
};

}  // namespace Protocol
}  // namespace Supla

#endif  // SRC_SUPLA_PROTOCOL_MQTT_DISCOVERY_JSON_H_
