// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>
#include <supla/channels/channel.h>
#include <supla/channels/channel_state.h>
#include <supla/sensor/thermometer_driver.h>

#include <cmath>

namespace {
using namespace Supla;  // NOLINT(build/namespaces)

TEST(SupLanChannelState, UnavailableAndUnsupportedNumericStateAreNeverZero) {
  Supla::ChannelState unavailable;
  EXPECT_TRUE(std::isnan(unavailable.getValueDouble()));
  TDS_SuplaDeviceChannel_E snapshot = {};
  snapshot.Type = SUPLA_CHANNELTYPE_CONTAINER;
  snapshot.Default = SUPLA_CHANNELFNC_CONTAINER;
  snapshot.value[0] = 51;
  Supla::ChannelState container(&snapshot, true);
  EXPECT_DOUBLE_EQ(container.getValueDouble(), 50);
  snapshot.Type = SUPLA_CHANNELTYPE_ELECTRICITY_METER;
  EXPECT_TRUE(std::isnan(container.getValueDouble()));
}

TEST(SupLanChannelState, RemoteNoneIsUnavailableButLocalNoneRemainsCompatible) {
  Channel::resetToDefaults();
  Channel source(0);
  for (auto type : {SUPLA_CHANNELTYPE_BINARYSENSOR,
                    SUPLA_CHANNELTYPE_THERMOMETER, SUPLA_CHANNELTYPE_HVAC}) {
    source.setType(type);
    source.setDefaultFunction(0);
    const auto role = type == SUPLA_CHANNELTYPE_BINARYSENSOR
        ? ChannelCapability::BinaryState : type == SUPLA_CHANNELTYPE_THERMOMETER
        ? ChannelCapability::Temperature : ChannelCapability::HvacDemand;
    EXPECT_TRUE(ChannelState(&source).availableFor(role));
    TDS_SuplaDeviceChannel_E snapshot;
    ASSERT_TRUE(buildChannelSnapshot(&source, &snapshot));
    EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(role));
  }
}

TEST(SupLanChannelState, BroadActiveBinaryMatrixAndModernTemperatureTypes) {
  const uint32_t functions[] = {
      SUPLA_CHANNELFNC_BINARY_SENSOR, SUPLA_CHANNELFNC_FLOOD_SENSOR,
      SUPLA_CHANNELFNC_CONTAINER_LEVEL_SENSOR, SUPLA_CHANNELFNC_NOLIQUIDSENSOR,
      SUPLA_CHANNELFNC_OPENINGSENSOR_WINDOW,
      SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR,
      SUPLA_CHANNELFNC_HOTELCARDSENSOR, SUPLA_CHANNELFNC_ALARMARMAMENTSENSOR,
      SUPLA_CHANNELFNC_MAILSENSOR, SUPLA_CHANNELFNC_MOTION_SENSOR,
      SUPLA_CHANNELFNC_OPENINGSENSOR_ROLLERSHUTTER,
      SUPLA_CHANNELFNC_OPENINGSENSOR_ROOFWINDOW,
      SUPLA_CHANNELFNC_OPENINGSENSOR_GARAGEDOOR,
      SUPLA_CHANNELFNC_OPENINGSENSOR_GATE,
      SUPLA_CHANNELFNC_OPENINGSENSOR_GATEWAY};
  TDS_SuplaDeviceChannel_E snapshot = {};
  snapshot.Type = SUPLA_CHANNELTYPE_BINARYSENSOR;
  for (auto function : functions) {
    snapshot.Default = function;
    for (auto role : {ChannelCapability::BinaryState,
                      ChannelCapability::FloodDetection,
                      ChannelCapability::ContainerLevel})
      EXPECT_TRUE(ChannelState(&snapshot, true).availableFor(role)) << function;
    EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(
        ChannelCapability::Temperature));
  }
  snapshot.Default = SUPLA_CHANNELFNC_POWERSWITCH;
  EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(
      ChannelCapability::BinaryState));
  snapshot.Type = SUPLA_CHANNELTYPE_RELAY;
  snapshot.Default = SUPLA_CHANNELFNC_BINARY_SENSOR;
  EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(
      ChannelCapability::BinaryState));
  snapshot.Default = SUPLA_CHANNELFNC_THERMOMETER;
  snapshot.Type = 3000;
  EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(
      ChannelCapability::Temperature));
  EXPECT_EQ(ChannelState(&snapshot, true).temperature(),
            TEMPERATURE_NOT_AVAILABLE);
  for (auto type : {SUPLA_CHANNELTYPE_THERMOMETER,
                    SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR}) {
    snapshot.Type = type;
    EXPECT_TRUE(ChannelState(&snapshot, true).availableFor(
        ChannelCapability::Temperature));
  }
}

TEST(SupLanChannelState,
       CapabilityUsesSelectedMetadataAndPreservesLocalFunctions) {
  Channel::resetToDefaults();
  Channel local(0);
  local.setType(SUPLA_CHANNELTYPE_BINARYSENSOR);
  local.setDefault(SUPLA_CHANNELFNC_MAILSENSOR);
  local.setNewValue(true);
  TDS_SuplaDeviceChannel_E snapshot;
  ASSERT_TRUE(buildChannelSnapshot(&local, &snapshot));
  EXPECT_TRUE(
      ChannelState(&local).availableFor(ChannelCapability::FloodDetection));
  EXPECT_TRUE(ChannelState(&snapshot, true)
                  .availableFor(ChannelCapability::ContainerLevel));
  snapshot.Default = SUPLA_CHANNELFNC_POWERSWITCH;
  snapshot.FuncList = UINT32_MAX;
  EXPECT_FALSE(ChannelState(&snapshot, true).availableFor(
      ChannelCapability::ContainerLevel));
  bool value;
  EXPECT_FALSE(ChannelState(&snapshot, true).binary(&value));
  snapshot.Default = SUPLA_CHANNELFNC_FLOOD_SENSOR;
  EXPECT_TRUE(ChannelState(&snapshot, true).binary(&value));
  EXPECT_TRUE(value);
}

}  // namespace
