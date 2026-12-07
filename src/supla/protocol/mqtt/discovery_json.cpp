// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef ARDUINO_ARCH_AVR

#include "discovery_json.h"

#include <SuplaDevice.h>
#include <string.h>
#include <supla/channels/channel.h>
#include <supla/device/register_device.h>
#include <supla/protocol/mqtt.h>
#include <supla/tools.h>

#include <new>

namespace Supla {
namespace Protocol {

void DiscoveryJson::clear(Mqtt &mqtt,
                          const Channel &channel,
                          const char *component,
                          int subId) {
  char objectId[30] = {};
  mqtt.generateObjectId(objectId, channel.getChannelNumber(), subId);
  auto topic = mqtt.getHADiscoveryTopic(component, objectId);
  mqtt.publish(topic.c_str(), "", -1, 1, true);
}
namespace {

char hexDigit(uint8_t value) {
  return value < 10 ? '0' + value : 'a' + value - 10;
}

const char *deviceClassName(HADeviceClass value) {
  switch (value) {
    case HADeviceClass_ApparentPower:
      return SUPLA_DISCOVERY_FLASH("apparent_power");
    case HADeviceClass_Current:
      return SUPLA_DISCOVERY_FLASH("current");
    case HADeviceClass_Energy:
      return SUPLA_DISCOVERY_FLASH("energy");
    case HADeviceClass_ReactiveEnergy:
      return SUPLA_DISCOVERY_FLASH("reactive_energy");
    case HADeviceClass_Frequency:
      return SUPLA_DISCOVERY_FLASH("frequency");
    case HADeviceClass_PowerFactor:
      return SUPLA_DISCOVERY_FLASH("power_factor");
    case HADeviceClass_Power:
      return SUPLA_DISCOVERY_FLASH("power");
    case HADeviceClass_ReactivePower:
      return SUPLA_DISCOVERY_FLASH("reactive_power");
    case HADeviceClass_Voltage:
      return SUPLA_DISCOVERY_FLASH("voltage");
    case HADeviceClass_Outlet:
      return SUPLA_DISCOVERY_FLASH("outlet");
    case HADeviceClass_Gate:
      return SUPLA_DISCOVERY_FLASH("gate");
    case HADeviceClass_Door:
      return SUPLA_DISCOVERY_FLASH("door");
    case HADeviceClass_Garage:
      return SUPLA_DISCOVERY_FLASH("garage");
    case HADeviceClass_Moisture:
      return SUPLA_DISCOVERY_FLASH("moisture");
    case HADeviceClass_Window:
      return SUPLA_DISCOVERY_FLASH("window");
    case HADeviceClass_Awning:
      return SUPLA_DISCOVERY_FLASH("awning");
    case HADeviceClass_Blind:
      return SUPLA_DISCOVERY_FLASH("blind");
    case HADeviceClass_Curtain:
      return SUPLA_DISCOVERY_FLASH("curtain");
    case HADeviceClass_Shutter:
      return SUPLA_DISCOVERY_FLASH("shutter");
    case HADeviceClass_Shade:
      return SUPLA_DISCOVERY_FLASH("shade");
    case HADeviceClass_GarageDoor:
      return SUPLA_DISCOVERY_FLASH("garage_door");
    case HADeviceClass_Temperature:
      return SUPLA_DISCOVERY_FLASH("temperature");
    case HADeviceClass_Humidity:
      return SUPLA_DISCOVERY_FLASH("humidity");
    case HADeviceClass_None:
      return nullptr;
  }
  return nullptr;
}

}  // namespace

bool DiscoveryJson::canWrite(size_t bytes) const {
  return output && length <= capacity && bytes <= capacity - length;
}

void DiscoveryJson::append(const char *value, size_t bytes) {
  if (canWrite(bytes)) {
    memcpy(output + length, value, bytes);
  }
  length += bytes;
}

void DiscoveryJson::literal(const char *text) {
#if defined(ARDUINO_ARCH_ESP8266)
  const size_t bytes = strlen_P(text);
  if (canWrite(bytes)) {
    memcpy_P(output + length, text, bytes);
  }
  length += bytes;
#else
  append(text, strlen(text));
#endif
}

void DiscoveryJson::character(char value) {
  append(&value, 1);
}

void DiscoveryJson::escape(const char *value) {
  if (!value) {
    return;
  }
  const char *begin = value;
  for (; *value; value++) {
    const auto byte = static_cast<uint8_t>(*value);
    if (byte < 0x20 || byte == '"' || byte == '\\') {
      append(begin, value - begin);
      if (byte < 0x20) {
        const char escaped[] = {'\\', 'u', '0', '0',
                                hexDigit(byte >> 4), hexDigit(byte & 0x0f)};
        append(escaped, sizeof(escaped));
      } else {
        const char escaped[] = {'\\', *value};
        append(escaped, sizeof(escaped));
      }
      begin = value + 1;
    }
  }
  append(begin, value - begin);
}

void DiscoveryJson::unsignedNumber(uint32_t value) {
  char digits[10];
  char *end = digits + sizeof(digits);
  char *first = end;
  do {
    *--first = '0' + value % 10;
    value /= 10;
  } while (value);
  append(first, end - first);
}

void DiscoveryJson::number(int32_t value) {
  if (value < 0) {
    character('-');
    unsignedNumber(0U - static_cast<uint32_t>(value));
  } else {
    unsignedNumber(value);
  }
}

void DiscoveryJson::hundredths(int16_t value) {
  int magnitude = value;
  if (magnitude < 0) {
    character('-');
    magnitude = -magnitude;
  }
  unsignedNumber(magnitude / 100);
  const char fraction[] = {'.',
                           static_cast<char>('0' + magnitude / 10 % 10),
                           static_cast<char>('0' + magnitude % 10)};
  append(fraction, sizeof(fraction));
}

void DiscoveryJson::channelPath(const char *prefix, int channelNumber) {
  escape(prefix);
  literal(SUPLA_DISCOVERY_FLASH("/channels/"));
  number(channelNumber);
}

void DiscoveryJson::startNumberedName(int channelNumber) {
  literal(SUPLA_DISCOVERY_FLASH(",\"name\":\"#"));
  number(channelNumber);
  character(' ');
}

void DiscoveryJson::numberedName(int channelNumber, const char *name) {
  startNumberedName(channelNumber);
  escape(name);
  character('"');
}

void DiscoveryJson::startStateTopic() {
  literal(SUPLA_DISCOVERY_FLASH(",\"stat_t\":\"~/state"));
}

void DiscoveryJson::stateTopic(const char *suffix) {
  startStateTopic();
  if (suffix) {
    literal(suffix);
  }
  character('"');
}

void DiscoveryJson::commandAndState(const char *command, const char *state) {
  startStateTopic();
  character('/');
  escape(state);
  literal(SUPLA_DISCOVERY_FLASH("\",\"cmd_t\":\"~/"));
  escape(command);
  character('"');
}

void DiscoveryJson::onOffPayloads(const char *on, const char *off) {
  literal(SUPLA_DISCOVERY_FLASH(",\"pl_on\":\""));
  literal(on);
  literal(SUPLA_DISCOVERY_FLASH("\",\"pl_off\":\""));
  literal(off);
  character('"');
}

void DiscoveryJson::unit(const char *value, bool inFlash) {
  literal(SUPLA_DISCOVERY_FLASH(",\"unit_of_meas\":\""));
  if (inFlash) {
    literal(value);
  } else {
    escape(value);
  }
  character('"');
}

void DiscoveryJson::stateClass(HAStateClass value) {
  const char *name;
  switch (value) {
    case HAStateClass_Measurement:
      name = SUPLA_DISCOVERY_FLASH("measurement");
      break;
    case HAStateClass_Total:
      name = SUPLA_DISCOVERY_FLASH("total");
      break;
    case HAStateClass_TotalIncreasing:
      name = SUPLA_DISCOVERY_FLASH("total_increasing");
      break;
    default:
      return;
  }
  literal(SUPLA_DISCOVERY_FLASH(",\"stat_cla\":\""));
  literal(name);
  character('"');
}

void DiscoveryJson::deviceClass(HADeviceClass value) {
  deviceClass(deviceClassName(value));
}

void DiscoveryJson::deviceClass(const char *name) {
  if (name) {
    literal(SUPLA_DISCOVERY_FLASH(",\"dev_cla\":\""));
    literal(name);
    character('"');
  }
}

const char *DiscoveryJson::kilowattHour() {
  return SUPLA_DISCOVERY_FLASH("kWh");
}

void DiscoveryJson::deviceMetadata(const Mqtt &mqtt) {
  literal(SUPLA_DISCOVERY_FLASH("{\"dev\":{\"ids\":\""));
  escape(mqtt.getHostname());
  literal(SUPLA_DISCOVERY_FLASH("\",\"mf\":\""));
  escape(getManufacturer(RegisterDevice::getManufacturerId()));
  literal(SUPLA_DISCOVERY_FLASH("\",\"name\":\""));
  escape(RegisterDevice::getName());
  literal(SUPLA_DISCOVERY_FLASH("\",\"sw\":\""));
  escape(RegisterDevice::getSoftVer());
  literal(SUPLA_DISCOVERY_FLASH("\"}"));
}

void DiscoveryJson::availabilityEntry(const char *prefix, int channelNumber) {
  literal(SUPLA_DISCOVERY_FLASH("{\"t\":\""));
  if (channelNumber < 0) {
    escape(prefix);
    literal(SUPLA_DISCOVERY_FLASH("/state/connected"));
  } else {
    channelPath(prefix, channelNumber);
    literal(SUPLA_DISCOVERY_FLASH("/state/available"));
  }
  literal(SUPLA_DISCOVERY_FLASH(
      "\",\"pl_avail\":\"true\",\"pl_not_avail\":\"false\"}"));
}

void DiscoveryJson::entityMetadata(Mqtt &mqtt,
                                   const Channel &channel,
                                   const char *objectId,
                                   Kind kind) {
  const auto prefix = mqtt.getPrefix();
  const auto number = channel.getChannelNumber();
  const bool sleeping = mqtt.getSdc()->isSleepingDeviceEnabled();
  literal(SUPLA_DISCOVERY_FLASH(",\"avty\":["));
  if (!sleeping) {
    availabilityEntry(prefix, -1);
    character(',');
  }
  availabilityEntry(prefix, number);
  character(']');
  if (!sleeping) {
    literal(SUPLA_DISCOVERY_FLASH(",\"avty_mode\":\"all\""));
  }

  literal(SUPLA_DISCOVERY_FLASH(",\"~\":\""));
  channelPath(prefix, number);
  literal(SUPLA_DISCOVERY_FLASH("\",\"uniq_id\":\"supla_"));
  escape(objectId);
  character('"');

  if (kind != Kind::Entity && channel.isSleepingEnabled()) {
    literal(SUPLA_DISCOVERY_FLASH(",\"expire_after\":"));
    unsignedNumber(channel.getValidityTimeSec());
  }
}

bool DiscoveryJson::publish(Mqtt &mqtt,
                            const Channel &channel,
                            const char *component,
                            int subId,
                            Kind kind,
                            const void *context,
                            Writer write) {
  if (!mqtt.getPrefix()) {
    return false;
  }

  char objectId[30] = {};
  mqtt.generateObjectId(objectId, channel.getChannelNumber(), subId);
  char *payload = nullptr;
  size_t bytes = 0;
  for (int pass = 0; pass < 2; pass++) {
    DiscoveryJson json(payload, bytes);
    json.deviceMetadata(mqtt);
    if (kind != Kind::Trigger) {
      json.entityMetadata(mqtt, channel, objectId, kind);
    }
    if (kind != Kind::Counter) {
      json.literal(SUPLA_DISCOVERY_FLASH(",\"qos\":0"));
    }
    if (kind != Kind::Counter && kind != Kind::Meter) {
      json.literal(SUPLA_DISCOVERY_FLASH(",\"ret\":false"));
      if (kind != Kind::Trigger) {
        json.literal(SUPLA_DISCOVERY_FLASH(",\"opt\":false"));
      }
    }
    write(json, context);
    json.character('}');

    if (pass == 0) {
      bytes = json.length;
      payload = new (std::nothrow) char[bytes + 1];
      if (!payload) {
        return false;
      }
    } else if (json.length != bytes) {
      delete[] payload;
      return false;
    }
  }

  payload[bytes] = '\0';
  auto topic = mqtt.getHADiscoveryTopic(component, objectId);
  mqtt.publish(topic.c_str(), payload, -1, 1, true);
  delete[] payload;
  return true;
}

}  // namespace Protocol
}  // namespace Supla

#endif  // ARDUINO_ARCH_AVR
