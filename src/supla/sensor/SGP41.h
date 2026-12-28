// SPDX-FileCopyrightText: malarz
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_SENSOR_SGP41_H_
#define SRC_SUPLA_SENSOR_SGP41_H_

// Dependency: Sensirion I2C SGP41 Arduino Library
// - use library manager to install it
// https://github.com/Sensirion/arduino-i2c-sgp41

#include "SensirionI2CSgp41.h"

#include <supla/sensor/therm_hygro_meter.h>
#include <supla/sensor/general_purpose_measurement.h>

namespace Supla {
namespace Sensor {
class SGP41 : public Element {
 public:
  explicit SGP41(ThermHygroMeter *ptr = nullptr) {
    th = ptr;
    vocchannel = new GeneralPurposeMeasurement();
    vocchannel->setDefaultUnitAfterValue("");
    vocchannel->setInitialCaption("VOC index");
    vocchannel->getChannel()->setDefaultIcon(8);
    vocchannel->setDefaultValuePrecision(1);

    noxchannel = new GeneralPurposeMeasurement();
    noxchannel->setDefaultUnitAfterValue("");
    noxchannel->setInitialCaption("NOx index");
    noxchannel->getChannel()->setDefaultIcon(8);
    noxchannel->setDefaultValuePrecision(1);
  }

  void onInit() override {
    sgp.begin(Wire);
  }

  GeneralPurposeMeasurement* getVOCchannel() {
    return vocchannel;
  }

  GeneralPurposeMeasurement* getNOXchannel() {
    return noxchannel;
  }

  void iterateAlways() override {
    // every 1 sec read from device
    if (millis() - lastReadTime > 1000) {
      readValuesFromDevice();
      lastReadTime = millis();
    }
  }

 private:
  void readValuesFromDevice() {
    uint16_t error;
    float temperature = TEMPERATURE_NOT_AVAILABLE;
    float humidity = HUMIDITY_NOT_AVAILABLE;
    if (th != nullptr) {
      const auto state = th->getChannel()->state();
      temperature = state.temperature();
      humidity = state.humidity();
    }
    uint16_t srawVoc = 0;
    uint16_t srawNox = 0;

    if (temperature >= -45 && temperature <= 130) {
      compensationT = static_cast<uint16_t>((temperature + 45) * 65535 / 175);
    } else {
      compensationT = defaultCompenstaionT;
    }

    if (humidity >= 0 && humidity <= 100) {
      compensationRh = static_cast<uint16_t>(humidity * 65535 / 100);
    } else {
      compensationRh = defaultCompenstaionRh;
    }

    if (skipFirstReadingsCounter > 0) {
      error = sgp.executeConditioning(compensationRh, compensationT, srawVoc);
      skipFirstReadingsCounter--;
    } else {
      error = sgp.measureRawSignals(compensationRh, compensationT, srawVoc,
        srawNox);
    }

    if (error) {
      if (retryCount <= 10) {
        retryCount++;
      }
      if (retryCount > 10) {
        vocchannel->setValue(NAN);
        noxchannel->setValue(NAN);
      }
    } else {
      retryCount = 0;
      vocchannel->setValue(srawVoc);
      noxchannel->setValue(srawNox);
    }
  }

 protected:
  uint16_t defaultCompenstaionRh = 0x8000;  // in ticks as defined by SGP41
  uint16_t defaultCompenstaionT = 0x6666;   // in ticks as defined by SGP41
  uint16_t compensationRh = 0;              // in ticks as defined by SGP41
  uint16_t compensationT = 0;               // in ticks as defined by SGP41
  int8_t retryCount = 0;
  ::SensirionI2CSgp41 sgp;
  GeneralPurposeMeasurement *vocchannel = nullptr;
  GeneralPurposeMeasurement *noxchannel = nullptr;
  ThermHygroMeter *th = nullptr;
  uint32_t lastReadTime = 0;
  int skipFirstReadingsCounter = 10;
};

};  // namespace Sensor
};  // namespace Supla

#endif  // SRC_SUPLA_SENSOR_SGP41_H_
