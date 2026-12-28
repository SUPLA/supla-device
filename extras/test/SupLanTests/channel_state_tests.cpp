// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gtest/gtest.h>
#include <supla/channels/binary_sensor_channel.h>
#include <supla/channels/channel.h>
#include <supla/channels/channel_state.h>
#include <supla/sensor/thermometer_driver.h>

#include <cmath>

namespace {
using namespace Supla;  // NOLINT(build/namespaces)

TEST(SupLanChannelState, UnavailableAndUnsupportedNumericStateAreNeverZero) {
  Supla::ChannelState unavailable;
  EXPECT_TRUE(std::isnan(unavailable.numeric()));
  TDS_SuplaDeviceChannel_E snapshot = {};
  snapshot.Type = SUPLA_CHANNELTYPE_CONTAINER;
  snapshot.Default = SUPLA_CHANNELFNC_CONTAINER;
  snapshot.value[0] = 51;
  Supla::ChannelState container(&snapshot, true);
  EXPECT_DOUBLE_EQ(container.numeric(), 50);
  snapshot.Type = SUPLA_CHANNELTYPE_ELECTRICITY_METER;
  EXPECT_TRUE(std::isnan(container.numeric()));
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
  EXPECT_TRUE(std::isnan(ChannelState(&snapshot, true).temperature()));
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

TEST(SupLanChannelState, IndependentTemperatureAndHumidityReadings) {
  Channel::resetToDefaults();
  Channel sensor(0);
  sensor.setType(SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR);
  sensor.setDefaultFunction(SUPLA_CHANNELFNC_HUMIDITYANDTEMPERATURE);
  TDS_SuplaDeviceChannel_E snapshot;
  const Channel &source = sensor;
  const auto local = source.state();
  const ChannelState remote(&snapshot, true);
  sensor.setNewValue(-12.345, 0.0);
  ASSERT_TRUE(buildChannelSnapshot(&sensor, &snapshot));
  for (const auto &state : {local, remote}) {
    EXPECT_DOUBLE_EQ(state.temperature(), -12.345);
    EXPECT_DOUBLE_EQ(state.humidity(), 0.0);
    EXPECT_DOUBLE_EQ(state.numeric(), state.temperature());
    EXPECT_DOUBLE_EQ(state.numeric(true), state.humidity());
  }
  sensor.setNewValue(TEMPERATURE_NOT_AVAILABLE, 45.625);
  ASSERT_TRUE(buildChannelSnapshot(&sensor, &snapshot));
  for (const auto &state : {local, remote}) {
    EXPECT_TRUE(state.available());
    EXPECT_TRUE(std::isnan(state.temperature()));
    EXPECT_TRUE(std::isnan(state.numeric()));
    EXPECT_DOUBLE_EQ(state.humidity(), 45.625);
  }
  sensor.setNewValue(0.0, 100.001);
  ASSERT_TRUE(buildChannelSnapshot(&sensor, &snapshot));
  EXPECT_DOUBLE_EQ(local.temperature(), 0.0);
  EXPECT_TRUE(std::isnan(local.humidity()));
  EXPECT_TRUE(std::isnan(remote.numeric(true)));

  sensor.setType(SUPLA_CHANNELTYPE_HUMIDITYSENSOR);
  sensor.setDefaultFunction(SUPLA_CHANNELFNC_HUMIDITY);
  sensor.setNewValue(TEMPERATURE_NOT_AVAILABLE, 100.0);
  ASSERT_TRUE(buildChannelSnapshot(&sensor, &snapshot));
  for (const auto &state : {local, remote}) {
    EXPECT_TRUE(std::isnan(state.temperature()));
    EXPECT_DOUBLE_EQ(state.humidity(), 100.0);
    EXPECT_DOUBLE_EQ(state.numeric(), 100.0);
  }
}

TEST(SupLanChannelState, UnavailableSourcesAndStaleViewsRejectAllReads) {
  Channel::resetToDefaults();
  Channel sensor(0);
  sensor.setType(SUPLA_CHANNELTYPE_THERMOMETER);
  sensor.setDefaultFunction(SUPLA_CHANNELFNC_THERMOMETER);
  sensor.setNewValue(21.5);
  TDS_SuplaDeviceChannel_E snapshot;
  uint32_t generation = 1;
  const ChannelState remote(&snapshot, true, 10, &generation);
  for (auto setter : {&Channel::setStateOffline,
                      &Channel::setStateOnlineAndNotAvailable,
                      &Channel::setStateOfflineRemoteWakeupNotSupported}) {
    (sensor.*setter)();
    ASSERT_TRUE(buildChannelSnapshot(&sensor, &snapshot));
    EXPECT_EQ(snapshot.Offline, sensor.getOfflineFlag());
    for (const auto &state : {sensor.state(), remote}) {
      EXPECT_FALSE(state.available());
      EXPECT_TRUE(std::isnan(state.temperature()));
      uint8_t bytes[SUPLA_CHANNELVALUE_SIZE] = {42};
      EXPECT_FALSE(state.value(bytes));
      EXPECT_EQ(bytes[0], 42);
    }
    EXPECT_DOUBLE_EQ(sensor.getValueDouble(), 21.5);
  }
  sensor.setStateFirmwareUpdateOngoing();
  ASSERT_TRUE(buildChannelSnapshot(&sensor, &snapshot));
  EXPECT_EQ(snapshot.Offline,
             SUPLA_CHANNEL_OFFLINE_FLAG_FIRMWARE_UPDATE_ONGOING);
  for (const auto &state : {sensor.state(), remote}) {
    EXPECT_TRUE(state.available());
    EXPECT_TRUE(state.isFirmwareUpdateOngoing());
    EXPECT_DOUBLE_EQ(state.temperature(), 21.5);
    EXPECT_DOUBLE_EQ(state.numeric(), 21.5);
  }
  sensor.setStateOnline();
  ASSERT_TRUE(buildChannelSnapshot(&sensor, &snapshot));
  EXPECT_DOUBLE_EQ(remote.temperature(), 21.5);
  EXPECT_TRUE(std::isnan(ChannelState(&snapshot, false).temperature()));
  ++generation;
  EXPECT_FALSE(remote.available());
  EXPECT_EQ(remote.type(), 0u);
  EXPECT_EQ(remote.function(), 0u);
  EXPECT_TRUE(std::isnan(remote.temperature()));
  EXPECT_TRUE(std::isnan(remote.numeric()));
}

TEST(SupLanChannelState, InversionIsAppliedOnceAndFalseIsSuccessful) {
  Channel::resetToDefaults();
  BinarySensorChannel sensor;
  sensor.setType(SUPLA_CHANNELTYPE_BINARYSENSOR);
  sensor.setDefaultFunction(SUPLA_CHANNELFNC_BINARY_SENSOR);
  sensor.setNewValue(true);
  sensor.setServerInvertLogic(true);
  TDS_SuplaDeviceChannel_E snapshot;
  ASSERT_TRUE(buildChannelSnapshot(&sensor, &snapshot));
  for (const auto &state : {sensor.state(), ChannelState(&snapshot, true)}) {
    bool active = true;
    EXPECT_TRUE(state.binary(&active));
    EXPECT_FALSE(active);
    EXPECT_DOUBLE_EQ(state.numeric(), 0.0);
    uint8_t bytes[SUPLA_CHANNELVALUE_SIZE];
    ASSERT_TRUE(state.value(bytes));
    EXPECT_EQ(bytes[0], 0);
    active = true;
    EXPECT_FALSE(state.relay(&active));
    EXPECT_TRUE(active);
    EXPECT_FALSE(state.binary(nullptr));
  }
  snapshot.Default = SUPLA_CHANNELFNC_SMOKE_SENSOR;
  const ChannelState smoke(&snapshot, true);
  EXPECT_TRUE(smoke.availableFor(ChannelCapability::BinaryState));
  EXPECT_FALSE(smoke.availableFor(ChannelCapability::FloodDetection));
}

TEST(SupLanChannelState, CountersKeepAllBitsAndNoneHasNoTypedReading) {
  Channel::resetToDefaults();
  Channel source(0);
  source.setType(SUPLA_CHANNELTYPE_IMPULSE_COUNTER);
  source.setDefaultFunction(SUPLA_CHANNELFNC_IC_EVENTS);
  const uint64_t count = (UINT64_C(1) << 60) + 1;
  source.setNewValue(count);
  TDS_SuplaDeviceChannel_E snapshot;
  ASSERT_TRUE(buildChannelSnapshot(&source, &snapshot));
  uint64_t value = 0;
  ASSERT_TRUE(source.state().counter(&value));
  EXPECT_EQ(value, count);
  const ChannelState remote(&snapshot, true);
  value = 0;
  ASSERT_TRUE(remote.counter(&value));
  EXPECT_EQ(value, count);
  snapshot.Default = SUPLA_CHANNELFNC_NONE;
  value = 99;
  EXPECT_FALSE(remote.counter(&value));
  EXPECT_EQ(value, 99u);
  EXPECT_TRUE(std::isnan(remote.numeric()));
}

TEST(SupLanChannelState, RelayAndShutterUseDifferentLayouts) {
  Channel::resetToDefaults();
  Channel source(0);
  source.setType(SUPLA_CHANNELTYPE_RELAY);
  source.setDefaultFunction(SUPLA_CHANNELFNC_POWERSWITCH);
  source.setNewValue(true);
  TDS_SuplaDeviceChannel_E snapshot;
  ASSERT_TRUE(buildChannelSnapshot(&source, &snapshot));
  const ChannelState remote(&snapshot, true);
  ChannelState::Shutter shutter;
  bool on = false;
  ASSERT_TRUE(remote.relay(&on));
  EXPECT_TRUE(on);
  EXPECT_FALSE(remote.shutter(&shutter));
  snapshot.Default = SUPLA_CHANNELFNC_THERMOMETER;
  EXPECT_FALSE(remote.relay(&on));
  EXPECT_TRUE(on);
  EXPECT_FALSE(remote.shutter(&shutter));
  EXPECT_TRUE(std::isnan(remote.numeric()));
  source.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND);
  TDSC_FacadeBlindValue blind = {};
  blind.position = -1;
  blind.tilt = 38;
  source.setNewValue(blind);
  ASSERT_TRUE(buildChannelSnapshot(&source, &snapshot));
  for (const auto &state : {source.state(), remote}) {
    EXPECT_FALSE(state.relay(&on));
    EXPECT_TRUE(std::isnan(state.numeric()));
    ASSERT_TRUE(state.shutter(&shutter));
    EXPECT_EQ(shutter.position, -1);
    EXPECT_EQ(shutter.tilt, 38);
  }
}

TEST(SupLanChannelState, NumericSupportIsIndependentOfSampleValidity) {
  Channel::resetToDefaults();
  Channel source(0);
  source.setType(SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR);
  source.setDefaultFunction(SUPLA_CHANNELFNC_HUMIDITYANDTEMPERATURE);
  source.setNewValue(0.0, -1.0);
  TDS_SuplaDeviceChannel_E snapshot;
  ASSERT_TRUE(buildChannelSnapshot(&source, &snapshot));
  const ChannelState remote(&snapshot, true);
  for (const auto &state : {source.state(), remote}) {
    double value = 42;
    EXPECT_TRUE(state.readNumeric(&value));
    EXPECT_DOUBLE_EQ(value, 0);
    EXPECT_TRUE(state.readNumeric(&value, true));
    EXPECT_TRUE(std::isnan(value));
    EXPECT_FALSE(state.readNumeric(nullptr));
  }
  double value = 42;
  snapshot.Default = SUPLA_CHANNELFNC_THERMOMETER;
  EXPECT_FALSE(remote.readNumeric(&value, true));
  snapshot.Default = SUPLA_CHANNELFNC_NONE;
  EXPECT_FALSE(remote.readNumeric(&value));
  source.setStateOffline();
  EXPECT_FALSE(source.state().readNumeric(&value));
  EXPECT_DOUBLE_EQ(value, 42);
}

TEST(SupLanChannelState, UnassignedRelayUsesShutterLayoutOnlyIfUnambiguous) {
  Channel::resetToDefaults();
  Channel source(0);
  source.setType(SUPLA_CHANNELTYPE_RELAY);
  source.setFuncList(SUPLA_BIT_FUNC_CONTROLLINGTHEROLLERSHUTTER);
  ChannelState::Shutter shutter;
  ASSERT_TRUE(source.state().shutter(&shutter));
  source.addToFuncList(SUPLA_BIT_FUNC_LIGHTSWITCH);
  source.setNewValue(true);
  bool on = false;
  ASSERT_TRUE(source.state().relay(&on));
  EXPECT_TRUE(on);
  EXPECT_FALSE(source.state().shutter(&shutter));
  source.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER);
  EXPECT_TRUE(source.state().shutter(&shutter));
  EXPECT_FALSE(source.state().relay(&on));
}

TEST(SupLanChannelState, ShutterRejectsInvalidFieldsWithoutPartialWrites) {
  Channel::resetToDefaults();
  Channel source(0);
  source.setType(SUPLA_CHANNELTYPE_RELAY);
  source.setDefaultFunction(SUPLA_CHANNELFNC_CONTROLLINGTHEFACADEBLIND);
  TDS_SuplaDeviceChannel_E snapshot;
  const ChannelState remote(&snapshot, true);
  TDSC_FacadeBlindValue blind = {};
  for (int value : {-2, -1, 0, 100, 101, 127}) {
    for (bool tilt : {false, true}) {
      blind.position = tilt ? 20 : value;
      blind.tilt = tilt ? value : 30;
      source.setNewValue(blind);
      ASSERT_TRUE(buildChannelSnapshot(&source, &snapshot));
      for (const auto &state : {source.state(), remote}) {
        ChannelState::Shutter result = {11, 12};
        const bool valid = value >= -1 && value <= 100;
        EXPECT_EQ(state.shutter(&result), valid);
        EXPECT_EQ(result.position, valid ? blind.position : 11);
        EXPECT_EQ(result.tilt, valid ? blind.tilt : 12);
      }
    }
  }
  // The byte at the tilt offset is reserved on ordinary shutters.
  snapshot.Default = SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER;
  ChannelState::Shutter result;
  ASSERT_TRUE(remote.shutter(&result));
  EXPECT_EQ(result.tilt, -1);
}

TEST(SupLanChannelState, ValvesReportOpeningAndContainersKeepAlarmFlags) {
  Channel::resetToDefaults();
  Channel source(0);
  TDS_SuplaDeviceChannel_E snapshot;
  const ChannelState remote(&snapshot, true);
  ChannelState::Valve valve;
  for (auto type : {SUPLA_CHANNELTYPE_VALVE_OPENCLOSE,
                    SUPLA_CHANNELTYPE_VALVE_PERCENTAGE}) {
    source.setType(type);
    const bool binary = type == SUPLA_CHANNELTYPE_VALVE_OPENCLOSE;
    source.setDefaultFunction(binary ? SUPLA_CHANNELFNC_VALVE_OPENCLOSE
                                     : SUPLA_CHANNELFNC_VALVE_PERCENTAGE);
    source.setValveFloodingFlag(true);
    for (auto opening : {0, 37, 100}) {
      source.setValveOpenState(opening);
      ASSERT_TRUE(buildChannelSnapshot(&source, &snapshot));
      for (const auto &state : {source.state(), remote}) {
        ASSERT_TRUE(state.valve(&valve));
        EXPECT_EQ(valve.openPercent, binary && opening ? 100 : opening);
        EXPECT_EQ(valve.openPercent, source.getValveOpenState());
        EXPECT_TRUE(valve.flags & SUPLA_VALVE_FLAG_FLOODING);
      }
    }
  }
  snapshot.value[0] = 101;
  EXPECT_FALSE(remote.valve(&valve));
  EXPECT_EQ(valve.openPercent, 100);

  source.setType(SUPLA_CHANNELTYPE_CONTAINER);
  source.setDefaultFunction(SUPLA_CHANNELFNC_WATER_TANK);
  source.setContainerWarning(true);
  for (auto level : {-1, 0, 65, 100}) {
    source.setContainerFillValue(level);
    ASSERT_TRUE(buildChannelSnapshot(&source, &snapshot));
    for (const auto &state : {source.state(), remote}) {
      ChannelState::Container container;
      ASSERT_TRUE(state.container(&container));
      EXPECT_EQ(container.level, level);
      EXPECT_TRUE(container.flags & CONTAINER_FLAG_WARNING_LEVEL);
      EXPECT_FALSE(state.valve(&valve));
      if (level < 0) {
        EXPECT_TRUE(std::isnan(state.numeric()));
      } else {
        EXPECT_DOUBLE_EQ(state.numeric(), level);
      }
    }
  }
}

TEST(SupLanChannelState, RgbwAndHvacReadNamedFields) {
  Channel::resetToDefaults();
  Channel source(0);
  TDS_SuplaDeviceChannel_E snapshot;
  source.setType(SUPLA_CHANNELTYPE_DIMMERANDRGBLED);
  source.setDefaultFunction(SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING);
  source.setNewValue(251, 128, 16, 95, 10, 70);
  ASSERT_TRUE(buildChannelSnapshot(&source, &snapshot));
  const ChannelState remote(&snapshot, true);
  for (const auto &state : {source.state(), remote}) {
    TRGBW_Value light;
    ASSERT_TRUE(state.rgbw(&light));
    EXPECT_EQ(light.R, 251);
    EXPECT_EQ(light.G, 128);
    EXPECT_EQ(light.B, 16);
    EXPECT_EQ(light.whiteTemperature, 70);
    EXPECT_DOUBLE_EQ(state.numeric(), 10);
    EXPECT_DOUBLE_EQ(state.numeric(true), 95);
  }
  source.setType(SUPLA_CHANNELTYPE_HVAC);
  source.setDefaultFunction(SUPLA_CHANNELFNC_HVAC_THERMOSTAT);
  source.clearHvacState();
  for (auto flags : {0ULL, SUPLA_HVAC_VALUE_FLAG_COOLING,
                     SUPLA_HVAC_VALUE_FLAG_HEATING}) {
    source.setHvacFlags(flags);
    ASSERT_TRUE(buildChannelSnapshot(&source, &snapshot));
    for (const auto &state : {source.state(), remote}) {
      bool demand;
      ASSERT_TRUE(state.hvacDemand(&demand));
      EXPECT_EQ(demand, flags != 0);
      TRGBW_Value light;
      EXPECT_FALSE(state.rgbw(&light));
    }
  }
}

}  // namespace
