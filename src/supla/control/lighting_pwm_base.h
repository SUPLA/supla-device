// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef SRC_SUPLA_CONTROL_LIGHTING_PWM_BASE_H_
#define SRC_SUPLA_CONTROL_LIGHTING_PWM_BASE_H_

#include <stdint.h>

#include <supla/io/io_pin.h>
#include <supla/timer.h>

#include "../action_handler.h"
#include "../actions.h"
#include "../channel_element.h"

#define RGBW_STATE_ON_INIT_RESTORE -1
#define RGBW_STATE_ON_INIT_OFF     0
#define RGBW_STATE_ON_INIT_ON      1

namespace Supla {

class Mutex;

namespace Control {

class BrightnessAdjuster {
 public:
  virtual ~BrightnessAdjuster() = default;
  virtual int adjustBrightness(int input) = 0;
  virtual void setMaxHwValue(int maxHwValue) = 0;
};

class GeometricBrightnessAdjuster : public BrightnessAdjuster {
 public:
  explicit GeometricBrightnessAdjuster(double power = 1.505,
                                       int offset = 0,
                                       int maxHwValue = 1023);
  void setMaxHwValue(int maxHwValue) override;
  int adjustBrightness(int input) override;

 private:
  double power = 1.505;
  int offset = 0;
  int maxHwValue = 1023;
};

class Button;

class LightingPwmBase : public ChannelElement,
                        public ActionHandler,
                        public FastTimer {
 public:
  enum ButtonControlType : uint8_t {
    BUTTON_FOR_RGBW,
    BUTTON_FOR_RGB,
    BUTTON_FOR_W,
    BUTTON_NOT_USED
  };

  enum class AutoIterateMode : uint8_t { OFF, DIMMER, RGB, ALL };

  enum class LegacyChannelFunction : uint8_t { None, RGBW, RGB, Dimmer };

  /**
   * Constructor
   *
   * @param parent parent RGBW object - set to null, for first instance, then
   * remaining instances should be passed one after another in order to properly
   * handle channel disabling based on parent's function.
   */
  explicit LightingPwmBase(LightingPwmBase *parent = nullptr);
  virtual ~LightingPwmBase();

  void purgeConfig() override;
  Supla::ApplyConfigResult applyChannelConfig(TSD_ChannelConfig *result,
                                              bool local = false) override;
  void fillChannelConfig(void *channelConfig,
                         int *size,
                         uint8_t configType) override;

  virtual void setRGBCCTValueOnDevice(uint32_t output[5], int usedOutputs) = 0;

  virtual void setRGBW(int red,
                       int green,
                       int blue,
                       int colorBrightness,
                       int whiteBrightness,
                       bool toggle = false,
                       bool instant = false);

  virtual void setRGBCCT(int red,
                         int green,
                         int blue,
                         int colorBrightness,
                         int whiteBrightness,
                         int whiteTemperature,
                         bool toggle = false,
                         bool instant = false);

  uint8_t handleRemoteAction(uint32_t actionId, const uint8_t *params,
                             size_t length) override;
  int32_t handleNewValueFromServer(TSD_SuplaChannelNewValue *newValue) override;
  virtual void turnOn();
  virtual void turnOff();
  virtual void toggle();
  bool isOn();
  bool isOnW();
  bool isOnRGB();
  void handleAction(int event, int action) override;
  void setStep(int step);
  void setDefaultDimmedBrightness(int dimmedBrightness);
  void setFadeEffectTime(int timeMs);
  void setMinIterationBrightness(uint8_t minBright);
  void setMinMaxIterationDelay(uint16_t delayMs);

  void onInit() override;
  void iterateAlways() override;
  void onFastTimer() override;
  void onLoadState() override;
  void onSaveState() override;
  bool isStateStorageMigrationNeeded() const override;
  void onLoadConfig(SuplaDeviceClass *) override;

  /**
   * Enables storage conversion from legacy channel function to new
   *
   * @param channelFunction None, RGBW, RGB, Dimmer
   */
  void convertStorageFromLegacyChannel(LegacyChannelFunction channelFunction);

  /**
   * Disables storage conversion from legacy channel function to new. Use
   * together with convertStorageFromLegacyChannel to keep legacy storage
   * format.
   */
  void setSkipLegacyMigration();

  void attach(Supla::Control::Button *);

  // Method is used by external integrations to prepare TSD_SuplaChannelNewValue
  // value for specific channel type (i.e. to prefill durationMS field when
  // required)
  void fillSuplaChannelNewValue(TSD_SuplaChannelNewValue *value) override;

  virtual LightingPwmBase &setDefaultStateOn();
  virtual LightingPwmBase &setDefaultStateOff();
  virtual LightingPwmBase &setDefaultStateRestore();
  // Set mapping between interface setting of brightness and actual value
  // set on device. Values should be between 0.0 and 1.0.
  // I.e. if limit is set to (0.05, 1.0), then values from Supla in range
  // 0-100% are mapped to PWM values in range 5% and 100% of hardware max.
  LightingPwmBase &setBrightnessRatioLimits(float min, float max);
  // Set mapping between interface setting of color brightness and actual value
  // set on device. Values should be between 0.0 and 1.0.
  LightingPwmBase &setColorBrightnessRatioLimits(float min, float max);

  void setBrightnessAdjuster(BrightnessAdjuster *adjuster);
  int getCurrentDimmerBrightness() const;
  int getCurrentRGBBrightness() const;

  /**
   * Suspends or resumes channel control of the physical outputs.
   *
   * A suspended channel is marked as temporarily unavailable and its outputs
   * are switched off. The suspension persists regardless of the configured
   * channel function until this method is called with false.
   */
  void setChannelSuspended(bool suspended);
  bool isChannelSuspended() const;

  /**
   * Sets minimum PWM frequency.
   * This will only set class member. Actual usage of PWM frequency settings
   * depends on RGBCCT object implementation.
   *
   * @param minPwmFrequency [Hz]
   */
  void setMinPwmFrequency(uint16_t minPwmFrequency);

  /**
   * Sets maximum PWM frequency.
   * This will only set class member. Actual usage of PWM frequency settings
   * depends on RGBCCT object implementation.
   *
   * @param maxPwmFrequency [Hz]
   */
  void setMaxPwmFrequency(uint16_t maxPwmFrequency);

  /**
   * Sets PWM frequency and applies validation. Stored value will be set to the
   * nearest allowed value.
   *
   * This will only set class member. Actual usage of PWM frequency settings
   * depends on RGBCCT object implementation.
   *
   * @param pwmFrequency [Hz]
   */
  void setPwmFrequency(uint16_t pwmFrequency);

  /**
   * Applies the same PWM frequency validation as setPwmFrequency().
   *
   * @param pwmFrequency [Hz]
   * @param minPwmFrequency minimum allowed frequency [Hz]
   * @param maxPwmFrequency maximum allowed frequency [Hz]
   * @param stepPwmFrequency step between allowed frequencies [Hz]
   *
   * @return corrected PWM frequency [Hz]
   */
  static uint16_t normalizePwmFrequency(uint16_t pwmFrequency,
                                        uint16_t minPwmFrequency,
                                        uint16_t maxPwmFrequency,
                                        uint16_t stepPwmFrequency);

  /**
   * Sets PWM frequency step.
   * This will only set class member. Actual usage of PWM frequency settings
   * depends on RGBCCT object implementation.
   *
   * @param stepPwmFrequency [Hz]
   */
  void setStepPwmFrequency(uint16_t stepPwmFrequency);

  /**
   * Sets PWM resolution bits and updates the remembered hardware max value.
   *
   * This value is owned by the lighting instance and later applied to outputs.
   */
  void setPwmResolutionBits(uint8_t pwmResolutionBits);

  /**
   * Returns minimum PWM frequency
   *
   * @return minimum PWM frequency [Hz]
   */
  uint16_t getMinPwmFrequency() const;

  /**
   * Returns maximum PWM frequency
   *
   * @return maximum PWM frequency [Hz]
   */
  uint16_t getMaxPwmFrequency() const;

  /**
   * Returns current PWM frequency
   *
   * @return current PWM frequency [Hz]
   */
  uint16_t getPwmFrequency() const;

  /**
   * Returns PWM frequency step
   *
   * @return PWM frequency step [Hz]
   */
  uint16_t getStepPwmFrequency() const;

  /**
   * Returns current PWM resolution bits remembered by this lighting instance.
   */
  uint8_t getPwmResolutionBits() const;

  /**
   * Checks if this instance has parent
   *
   * @return true if this instance has parent
   */
  bool hasParent() const;

  /**
   * Returns number of ancestor instances (by parent)
   *
   * @return number of ancestor instances
   */
  int getAncestorCount() const;

 protected:
  /**
   * Returns number of GPIO pins that are required to control this channel.
   * I.e. RGB channel requires 3 GPIOs, one is given by current RGBCCT object,
   * and remaining 2 are taken from descendant instances. So if descendant
   * instance call this on its parent, it will return 2
   *
   * @return number of GPIO pins that are required by parent object to allow
   *         proper operation of it's function
   */
  int getMissingGpioCount() const;

  void setMaxHwValue(int newMaxHwValue);

  uint32_t scalePwmValueForOutput(const Supla::Io::IoPin &pin,
                                  uint32_t value) const;

  void enableChannel();
  void disableChannel();
  void updateEnabledState();
  // Returns the pending held-button dimming action, or 0. Caller holds mutex.
  int getAutoIterateAction(uint32_t now);

  uint8_t addWithLimit(int value, int addition, int limit = 255);
  virtual void iterateDimmerRGBW(int rgbStep, int wStep);
  // Set mapping between interface setting of brightness and actual value
  // set on device.
  // Input value is in range 0-100.
  // Returns value in range 0-1023 adjusted by selected function.
  int adjustBrightness(int value);

  int getStep(int step, int target, int current) const;
  bool calculateAndUpdate(int targetValue,
                          int16_t *hwValue,
                          int distance,
                          uint32_t *lastChangeMs,
                          const uint32_t now) const;

  struct RequestedState {
    uint8_t red = 0;               // 0 - 255
    uint8_t green = 255;           // 0 - 255
    uint8_t blue = 0;              // 0 - 255
    uint8_t colorBrightness = 0;   // 0 - 100
    uint8_t whiteBrightness = 0;   // 0 - 100
    uint8_t whiteTemperature = 0;  // 0 - 100
  } requested;

  struct LastNonZeroState {
    uint8_t colorBrightness = 100;  // 0 - 100
    uint8_t whiteBrightness = 100;  // 0 - 100
  } lastNonZero;

  struct HardwareState {
    int16_t red = -1;               // 0 - maxHwValue
    int16_t green = -1;             // 0 - maxHwValue
    int16_t blue = -1;              // 0 - maxHwValue
    int16_t colorBrightness = -1;   // 0 - maxHwValue
    int16_t brightness = -1;        // 0 - maxHwValue
    int16_t whiteTemperature = -1;  // 0 - maxHwValue
    int16_t white1Brightness = -1;  // 0 - maxHwValue
    int16_t white2Brightness = -1;  // 0 - maxHwValue
    uint16_t redDistance = 0;
    uint16_t greenDistance = 0;
    uint16_t blueDistance = 0;
    uint16_t colorBrightnessDistance = 0;
    uint16_t brightnessDistance = 0;
    uint16_t whiteTemperatureDistance = 0;
  } hardware;

  struct TimingState {
    uint32_t lastTick = 0;
    uint32_t lastChangeRedMs = 0;
    uint32_t lastChangeGreenMs = 0;
    uint32_t lastChangeBlueMs = 0;
    uint32_t lastChangeColorBrightnessMs = 0;
    uint32_t lastChangeBrightnessMs = 0;
    uint32_t lastChangeWhiteTemperatureMs = 0;
    uint32_t lastMsgReceivedMs = 0;
    uint32_t lastIterateDimmerTimestamp = 0;
    uint32_t iterationDelayTimestamp = 0;
    uint32_t lastAutoIterateStartTimestamp = 0;
  } timing;

  uint8_t buttonStep = 10;               // 10
  uint8_t defaultDimmedBrightness = 20;  // 20
  bool dimIterationDirection = false;
  bool resetDisance = false;
  bool instant = false;
  bool enabled = true;
  bool manuallySuspended = false;
  bool initDone = false;
  bool skipLegacyMigration = false;
  int8_t stateOnInit = RGBW_STATE_ON_INIT_RESTORE;
  uint8_t minIterationBrightness = 1;
  uint8_t maxTotalHwPower = 100;
  uint8_t usedChannels = 0;
  LegacyChannelFunction legacyChannelFunction = LegacyChannelFunction::None;

  enum ButtonControlType buttonControlType = BUTTON_FOR_RGBW;
  enum AutoIterateMode autoIterateMode = AutoIterateMode::OFF;

  float minBrightnessRatio = 0.0f;
  float maxBrightnessRatio = 1.0f;
  float minColorBrightnessRatio = 0.0f;
  float maxColorBrightnessRatio = 1.0f;

  uint16_t minMaxIterationDelay = 750;
  uint16_t fadeEffect = 500;

  uint16_t minPwmFrequency = 100;
  uint16_t maxPwmFrequency = 9000;
  uint16_t pwmFrequency = 500;
  uint16_t stepPwmFrequency = 1;

  uint16_t maxHwValue = 1023;
  uint8_t pwmResolutionBits = 10;

  uint32_t previousChannelFunction = 0;

  float warmWhiteGain = 1.0;
  float coldWhiteGain = 1.0;

  BrightnessAdjuster *brightnessAdjuster = nullptr;
  Supla::Control::Button *attachedButton = nullptr;
  LightingPwmBase *parent = nullptr;
  Supla::Mutex *mutex = nullptr;
};

using RGBCCTBase = LightingPwmBase;

};  // namespace Control
};  // namespace Supla

#endif  // SRC_SUPLA_CONTROL_LIGHTING_PWM_BASE_H_
