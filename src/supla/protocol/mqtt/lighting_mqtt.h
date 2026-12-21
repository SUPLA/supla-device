// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_PROTOCOL_MQTT_LIGHTING_MQTT_H_
#define SRC_SUPLA_PROTOCOL_MQTT_LIGHTING_MQTT_H_

// Set these SDK build definitions to the light's warm and cold endpoints.
#ifndef SUPLA_MQTT_CCT_MIN_KELVIN
#define SUPLA_MQTT_CCT_MIN_KELVIN 2700
#endif
#ifndef SUPLA_MQTT_CCT_MAX_KELVIN
#define SUPLA_MQTT_CCT_MAX_KELVIN 6500
#endif

namespace Supla {
namespace Protocol {

void RegisterLightingMqttHandler();

}  // namespace Protocol
}  // namespace Supla

#endif  // SRC_SUPLA_PROTOCOL_MQTT_LIGHTING_MQTT_H_
