// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 AC SOFTWARE SP. Z O.O.

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sdkconfig.h>

#include <driver/gpio.h>
#include <driver/rmt_tx.h>
#include <driver/rtc_io.h>
#if CONFIG_ESP_CONSOLE_UART_DEFAULT
#include <driver/uart.h>
#elif CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
#include <driver/usb_serial_jtag.h>
#else
#error Select the default UART0 or native USB Serial/JTAG console
#endif
#include <esp_event.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_now.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <nvs_flash.h>
#include <supla/crypto.h>
#include <supla-common/proto.h>
#include <suplan/suplan_crypto.h>
#include <suplan/suplan_crypto_mbedtls.h>
#include <suplan/suplan_runtime.h>
#include <suplan/suplan_wire.h>

#include "pairing.h"

namespace {

namespace Lan = Supla::SupLan;
namespace Pair = ButtonPair;
using Supla::Crypto::constantTimeEqual;
using Supla::Crypto::fillRandom;

constexpr char kTag[] = "button";
constexpr uint8_t kChannel = 6;
constexpr gpio_num_t kRgbPin = GPIO_NUM_8;  // ESP32-C6-DevKitC-1 v1.2
constexpr uint8_t kLedBrightness = 16;
constexpr uint8_t kBroadcast[6] = {255, 255, 255, 255, 255, 255};
constexpr uint8_t kProbe[] = {'B', 'T', 1, 1};
constexpr uint8_t kReply[] = {'B', 'T', 1, 2};
constexpr size_t kMtu = 250;
constexpr uint32_t kPairWindowMs = 20000;
constexpr uint32_t kSendWindowMs = 3200;
constexpr uint32_t kServiceWindowMs = 5000;
constexpr Lan::NodeAddress kSource = {Lan::kNodeIdLocal, 1};
constexpr Lan::NodeAddress kDestination = {Lan::kNodeIdLocal, 2};
constexpr Lan::ResourceId kButton = {Lan::kResourceTypeChannel, 1U << 16};
constexpr Lan::AclEntry kGrant = {kButton, Lan::kPermissionActionTrigger};

uint32_t nowMs() { return esp_timer_get_time() / 1000; }
bool reached(uint32_t time) {
  return static_cast<int32_t>(nowMs() - time) >= 0;
}

struct Packet {
  uint8_t mac[6];
  uint16_t length;
  uint8_t data[kMtu];
};

class Radio : public Lan::DatagramPort {
 public:
  void start() {
    wifi_init_config_t wifi = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_wifi_init(&wifi));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_wifi_set_channel(kChannel, WIFI_SECOND_CHAN_NONE));
    ESP_ERROR_CHECK(esp_wifi_get_mac(WIFI_IF_STA, mac));
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(add(kBroadcast));
    queue_ = xQueueCreateStatic(8, sizeof(Packet), storage_, &queueControl_);
    configASSERT(queue_);
    instance_ = this;
    ESP_ERROR_CHECK(esp_now_register_recv_cb(receive));
  }

  bool take(Packet &packet) {
    return xQueueReceive(queue_, &packet, 0) == pdTRUE;
  }

  bool send(const uint8_t *to, const uint8_t *data, size_t length) {
    if (length > kMtu) return false;
    if (memcmp(to, kBroadcast, 6) && memcmp(to, unicast_, 6)) {
      if (esp_now_is_peer_exist(unicast_)) esp_now_del_peer(unicast_);
      memset(unicast_, 0, sizeof(unicast_));
      if (add(to) != ESP_OK) return false;
      memcpy(unicast_, to, sizeof(unicast_));
    }
    return esp_now_send(to, data, length) == ESP_OK;
  }

  bool sendUnicast(const Lan::Endpoint &endpoint, const uint8_t *data,
                   size_t length) override {
#ifdef SUPLAN_ESPNOW_FAULT_INJECTION
    if (dropAck) {
      dropAck = false;
      ESP_LOGI(kTag, "INJECT action ACK dropped");
      return true;
    }
#endif
    // Endpoint is opaque to Runtime. Pack the full six-byte MAC into it
    // reversibly within this datagram port.
    uint8_t to[6];
    Lan::putUint32(to, endpoint.address);
    Lan::putUint16(to + 4, endpoint.port);
    return send(to, data, length);
  }

  bool sendLocateMulticast(const uint8_t *data, size_t length) override {
    return send(kBroadcast, data, length);
  }

  int pollReceive(uint8_t *data, size_t capacity,
                  Lan::Endpoint *endpoint) override {
    if (!current) return 0;
    const auto *packet = current;
    current = nullptr;
    if (packet->length > capacity) return 0;
    endpoint->address = Lan::getUint32(packet->mac);
    endpoint->port = Lan::getUint16(packet->mac + 4);
    memcpy(data, packet->data, packet->length);
    return packet->length;
  }

  size_t maxDatagramPayload() const override { return kMtu; }
  uint32_t nowMs() const override { return ::nowMs(); }

  uint8_t mac[6] = {};
  const Packet *current = nullptr;
#ifdef SUPLAN_ESPNOW_FAULT_INJECTION
  bool dropAck = false;
#endif

 private:
  static void receive(const esp_now_recv_info_t *info, const uint8_t *data,
                      int length) {
    if (length <= 0 || length > static_cast<int>(kMtu)) return;
    Packet packet;
    memcpy(packet.mac, info->src_addr, sizeof(packet.mac));
    packet.length = length;
    memcpy(packet.data, data, length);
    xQueueSend(instance_->queue_, &packet, 0);
  }

  static esp_err_t add(const uint8_t *address) {
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, address, sizeof(peer.peer_addr));
    peer.ifidx = WIFI_IF_STA;
    peer.channel = kChannel;
    return esp_now_add_peer(&peer);
  }

  static Radio *instance_;
  uint8_t unicast_[6] = {};
  QueueHandle_t queue_ = nullptr;
  StaticQueue_t queueControl_;
  uint8_t storage_[8 * sizeof(Packet)];
};
Radio *Radio::instance_;

struct Setup {
  uint8_t role;  // 'a' or 'b'
  uint8_t gpio;
  uint8_t secret[Pair::kKeySize];
};

struct Relation {
  enum State : uint8_t { Empty = 0, Pending, Ready };
  uint8_t state;
  Pair::Transcript exchange;
  uint8_t peerKey[Pair::kKeySize];
  uint8_t pairKey[Pair::kKeySize];
};
static_assert(sizeof(Setup) == 34 && sizeof(Relation) == 109);

RTC_DATA_ATTR bool buttonWakeArmed = false;
RTC_DATA_ATTR bool waitingForRelease = false;

class StatusLed {
 public:
  void start() {
    rmt_tx_channel_config_t channel = {};
    channel.gpio_num = kRgbPin;
    channel.clk_src = RMT_CLK_SRC_DEFAULT;
    channel.resolution_hz = 10000000;  // 100 ns per tick.
    channel.mem_block_symbols = 48;  // ESP32-C6 RMT memory block size.
    channel.trans_queue_depth = 1;
    rmt_copy_encoder_config_t encoder = {};
    esp_err_t result = rmt_new_tx_channel(&channel, &channel_);
    if (result == ESP_OK) result = rmt_new_copy_encoder(&encoder, &encoder_);
    if (result == ESP_OK) result = rmt_enable(channel_);
    enabled_ = result == ESP_OK;
    if (!enabled_) {
      ESP_LOGW(kTag, "RGB_INIT_FAILED err=%s", esp_err_to_name(result));
    }
  }

  void set(uint8_t red, uint8_t green) {
    if (!enabled_) return;
    // WS2812B sends GRB, most significant bit first.
    const uint8_t grb[] = {green, red, 0};
    size_t index = 0;
    for (uint8_t value : grb) {
      for (uint8_t mask = 0x80; mask; mask >>= 1) {
        auto &pulse = symbols_[index++];
        const bool one = (value & mask) != 0;
        pulse.level0 = 1;
        pulse.duration0 = one ? 9 : 3;
        pulse.duration1 = one ? 3 : 9;
      }
    }
    // Both levels are low during the 300 us latch interval.
    symbols_[index].duration0 = 1500;
    symbols_[index].duration1 = 1500;
    rmt_transmit_config_t config = {};
    esp_err_t result = rmt_transmit(channel_, encoder_, symbols_,
                                     sizeof(symbols_), &config);
    if (result == ESP_OK) result = rmt_tx_wait_all_done(channel_, 20);
    if (result != ESP_OK) {
      enabled_ = false;
      ESP_LOGW(kTag, "RGB_TX_FAILED err=%s", esp_err_to_name(result));
    }
  }

 private:
  rmt_channel_handle_t channel_ = nullptr;
  rmt_encoder_handle_t encoder_ = nullptr;
  rmt_symbol_word_t symbols_[25] = {};
  bool enabled_ = false;
};

class Button : public Lan::ApplicationPort {
 public:
  void run() {
    esp_log_level_set(kTag, ESP_LOG_INFO);
    ESP_LOGI(kTag, "APP_START boot_ms=%" PRIu32, nowMs());
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(nvs_open("espnow_button", NVS_READWRITE, &store_));
    if (!load("setup", setup_) ||
        (setup_.role != 'a' && setup_.role != 'b') ||
        (isSource() && setup_.gpio > 7)) setup_ = {};
    if (!load("relation", relation_) ||
        (relation_.state != Relation::Pending &&
         relation_.state != Relation::Ready)) relation_ = {};
    const uint32_t wakeCauses = esp_sleep_get_wakeup_causes();
    const bool expectedButtonWake =
        isSource() && buttonWakeArmed &&
        esp_reset_reason() == ESP_RST_DEEPSLEEP;
    buttonWakeArmed = false;
    // The ROM may report a deep sleep reset even when the SDK reports no
    // wake cause. This example only arms the button as a wake source.
    const bool missingWakeCause =
        expectedButtonWake &&
        wakeCauses == (1U << ESP_SLEEP_WAKEUP_UNDEFINED);
    const bool wokeByButton = missingWakeCause ||
        (wakeCauses & (1U << ESP_SLEEP_WAKEUP_EXT1)) != 0;
    if (missingWakeCause) ESP_LOGW(kTag, "WAKE_CAUSE_FALLBACK");
    if (isSource()) {
      configureButton();
      if (wokeByButton && waitingForRelease) {
        // An earlier press outlasted its send window. This wake is release.
        vTaskDelay(pdMS_TO_TICKS(30) + 1);
        if (gpio_get_level(pin())) enterSleep(false);
        // Bounce has pulled the pin low again. Keep waiting for a release.
        enterSleep(true);
      }
    }
    led_.start();
    updateRoleLed();
    radio_.start();
    if (isSource() && wokeByButton && relation_.state == Relation::Ready) {
      deepSleep_ = true;
    } else {
      startConsole();
    }
    ESP_LOGI(kTag, "BOOT role=%c channel=%u mac=" MACSTR " paired=%u wake=%u",
             setup_.role ? setup_.role : '-', kChannel, MAC2STR(radio_.mac),
             relation_.state, wokeByButton);
    if (relation_.state == Relation::Ready) {
      installPeer();
      if (deepSleep_) {
        click();
      } else if (isSource()) {
        autoSleepAt_ = nowMs() + kServiceWindowMs;
        ESP_LOGI(kTag, "SERVICE_WINDOW ms=%" PRIu32, kServiceWindowMs);
      }
    }
    for (;;) {
      if (!deepSleep_) readConsole();
      Packet packet;
      for (int count = 0; count < 8 && radio_.take(packet); ++count) {
        dispatch(packet);
      }
      runtime_.iterate();
      if (pairing_ && reached(pairDeadline_)) {
        pairing_ = false;
        exchange_ = {};
        ESP_LOGI(kTag, "PAIR_WINDOW_CLOSED");
      }
      if (pairing_ && isSource() && reached(nextPairTx_)) {
        sendPair(relation_.state == Relation::Pending ? Pair::Commit :
                 Pair::Request, exchange_);
        nextPairTx_ = nowMs() + 250;
      }
      if (actionPending_ && reached(actionDeadline_)) {
        actionPending_ = false;
        ESP_LOGW(kTag, "ACTION_TIMEOUT elapsed_ms=%" PRIu32,
                 nowMs() - actionStarted_);
      }
      if (autoSleepAt_ && !actionPending_ && reached(autoSleepAt_)) armSleep();
      if (deepSleep_ && !actionPending_) finishSleep();
      vTaskDelay(1);
    }
  }

 private:
  template <typename T> bool load(const char *key, T &value) {
    size_t size = sizeof(value);
    const auto result = nvs_get_blob(store_, key, &value, &size);
    if (result == ESP_ERR_NVS_NOT_FOUND ||
        result == ESP_ERR_NVS_INVALID_LENGTH) {
      return false;
    }
    ESP_ERROR_CHECK(result);
    return size == sizeof(value);
  }

  template <typename T> bool save(const char *key, const T &value) {
    const auto result = nvs_set_blob(store_, key, &value, sizeof(value));
    if (result != ESP_OK) {
      ESP_LOGE(kTag, "NVS write %s: %s", key, esp_err_to_name(result));
      return false;
    }
    const auto commit = nvs_commit(store_);
    if (commit != ESP_OK) {
      ESP_LOGE(kTag, "NVS commit %s: %s", key, esp_err_to_name(commit));
      return false;
    }
    return true;
  }

  bool isSource() const { return setup_.role == 'a'; }
  gpio_num_t pin() const { return static_cast<gpio_num_t>(setup_.gpio); }

  void configureButton() {
    gpio_config_t config = {};
    config.pin_bit_mask = UINT64_C(1) << setup_.gpio;
    config.mode = GPIO_MODE_INPUT;
    config.pull_up_en = GPIO_PULLUP_ENABLE;
    ESP_ERROR_CHECK(gpio_config(&config));
  }

  void updateRoleLed() {
    led_.set(isSource() ? kLedBrightness : 0,
             setup_.role == 'b' ? kLedBrightness : 0);
  }

  [[noreturn]] void enterSleep(bool waitRelease) {
    led_.set(0, 0);
    waitingForRelease = waitRelease;
    // EXT1 holds this RTC pad configuration during deep sleep.
    ESP_ERROR_CHECK(rtc_gpio_pulldown_dis(pin()));
    ESP_ERROR_CHECK(rtc_gpio_pullup_en(pin()));
    ESP_ERROR_CHECK(esp_sleep_enable_ext1_wakeup_io(
        UINT64_C(1) << setup_.gpio,
        waitRelease ? ESP_EXT1_WAKEUP_ANY_HIGH : ESP_EXT1_WAKEUP_ANY_LOW));
    ESP_LOGI(kTag, "SLEEP wait_release=%d", waitRelease);
    fflush(stdout);
    buttonWakeArmed = true;
    esp_deep_sleep_start();
  }

  void armSleep() {
    autoSleepAt_ = 0;
    actionStarted_ = nowMs();
    releaseAt_ = 0;
    deepSleep_ = true;
  }

  void finishSleep() {
    if (gpio_get_level(pin())) {
      if (!releaseAt_) releaseAt_ = nowMs() + 30;
      if (reached(releaseAt_)) enterSleep(false);
    } else {
      releaseAt_ = 0;
    }
    if (reached(actionStarted_ + kSendWindowMs + 100)) {
      enterSleep(!gpio_get_level(pin()));
    }
  }

  static Lan::PeerContext context(const Pair::Transcript &exchange) {
    return {Lan::kAuthorityLocal, Lan::getUint64(exchange.initiator),
            kSource, kDestination, 1, 1};
  }

  void installPeer() {
    const auto peer = context(relation_.exchange);
    const bool destination = !isSource();
    runtime_.setLocalAddress(destination ? kDestination : kSource);
    if (isSource()) {
      uint8_t root[Pair::kKeySize];
      Supla::Crypto::ScopedWipe<decltype(root)> wipe(root);
      if (!load("root", root) ||
          !peers_.addPeerFromRoot(&peer, root, 1, &kGrant, 1, &peer_)) abort();
    } else if (!peers_.addPeer(&peer, relation_.peerKey, 1, &kGrant, 1,
                               &peer_, destination)) {
      abort();
    }
    ESP_LOGI(kTag, "LOCAL_READY authority=%08" PRIx32 "%08" PRIx32
             " resource=%" PRIu32,
             static_cast<uint32_t>(peer.authorityId >> 32),
             static_cast<uint32_t>(peer.authorityId), kButton.id);
  }

  void sendPair(Pair::Type type, const Pair::Transcript &exchange) {
    uint8_t frame[Pair::kMaxFrame];
    const size_t size = Pair::encode(crypto_, setup_.secret, type, exchange,
                                     relation_.peerKey, frame);
    const uint8_t *target = type == Pair::Request ? kBroadcast :
        isSource() ? exchange.destination : exchange.source;
    if (size && !radio_.send(target, frame, size)) {
      ESP_LOGW(kTag, "PAIR_TX_FAILED type=%u", type);
    }
  }

  void beginPair() {
    if (!setup_.role || relation_.state == Relation::Ready || pairing_) return;
    pairing_ = true;
    pairDeadline_ = nowMs() + kPairWindowMs;
    nextPairTx_ = nowMs();
    exchange_ = {};
    if (relation_.state == Relation::Pending) {
      exchange_ = relation_.exchange;
    } else if (isSource()) {
      memcpy(exchange_.source, radio_.mac, 6);
      if (!fillRandom(exchange_.initiator, Pair::kNonceSize) ||
          !context(exchange_).authorityId) abort();
    }
    ESP_LOGI(kTag, "PAIR_WINDOW_OPEN ms=%" PRIu32, kPairWindowMs);
  }

  void receivePair(const Packet &packet) {
    if (!setup_.role ||
        (!pairing_ && relation_.state != Relation::Ready)) return;
    if (relation_.state != Relation::Empty &&
        memcmp(packet.mac, isSource() ? relation_.exchange.destination :
                                       relation_.exchange.source, 6)) return;
    Pair::Type type;
    Pair::Transcript exchange;
    uint8_t key[Pair::kKeySize];
    Supla::Crypto::ScopedWipe<decltype(key)> wipe(key);
    if (!Pair::decode(crypto_, setup_.secret, packet.data, packet.length,
                      type, exchange, key)) return;
    if (isSource()) {
      if (pairing_ && !reached(pairDeadline_) &&
          !memcmp(packet.mac, exchange.destination, 6)) {
        receiveAtSource(type, exchange);
      }
    } else if (!memcmp(packet.mac, exchange.source, 6)) {
      receiveAtDestination(type, exchange, key);
    }
  }

  void receiveAtSource(Pair::Type type, const Pair::Transcript &exchange) {
    if (type == Pair::Challenge && relation_.state == Relation::Empty &&
        !memcmp(exchange.source, radio_.mac, 6) &&
        !memcmp(exchange.initiator, exchange_.initiator, Pair::kNonceSize)) {
      Lan::PeerMaterial material;
      Supla::Crypto::ScopedWipe<decltype(material)> wipeMaterial(material);
      uint8_t root[Pair::kKeySize];
      Supla::Crypto::ScopedWipe<decltype(root)> wipeRoot(root);
      const auto peer = context(exchange);
      Relation pending = {};
      Supla::Crypto::ScopedWipe<decltype(pending)> wipePending(pending);
      pending.state = Relation::Pending;
      pending.exchange = exchange;
      if (!fillRandom(root, sizeof(root)) ||
          !Lan::derivePeerMaterial(&peer, root, &material) ||
          !Pair::deriveCredential(setup_.secret, exchange, pending.pairKey)) {
        return;
      }
      memcpy(pending.peerKey, material.peerKey, sizeof(pending.peerKey));
      if (!save("root", root) || !save("relation", pending)) return;
      relation_ = pending;
      exchange_ = exchange;
      nextPairTx_ = nowMs();
    } else if (type == Pair::Stored && relation_.state == Relation::Pending &&
               Pair::same(exchange, relation_.exchange)) {
      relation_.state = Relation::Ready;
      if (!save("relation", relation_)) {
        relation_.state = Relation::Pending;
        return;
      }
      pairing_ = false;
      installPeer();
    }
  }

  void receiveAtDestination(Pair::Type type, const Pair::Transcript &exchange,
                            const uint8_t *key) {
    if (type == Pair::Commit && relation_.state == Relation::Ready &&
        Pair::same(exchange, relation_.exchange) &&
        constantTimeEqual(key, relation_.peerKey, Pair::kKeySize)) {
      sendPair(Pair::Stored, exchange);
      return;
    }
    if (!pairing_ || reached(pairDeadline_)) return;
    if (type == Pair::Request && context(exchange).authorityId) {
      if (!context(exchange_).authorityId) {
        Relation pending = {};
        pending.state = Relation::Pending;
        pending.exchange = exchange;
        memcpy(pending.exchange.destination, radio_.mac, 6);
        if (!fillRandom(pending.exchange.responder, Pair::kNonceSize)) abort();
        if (!save("relation", pending)) return;
        relation_ = pending;
        exchange_ = pending.exchange;
      }
      if (!memcmp(exchange.source, exchange_.source, 6) &&
          !memcmp(exchange.initiator, exchange_.initiator, Pair::kNonceSize)) {
        sendPair(Pair::Challenge, exchange_);
      }
    } else if (type == Pair::Commit && context(exchange_).authorityId &&
               Pair::same(exchange, exchange_)) {
      Relation ready = {};
      Supla::Crypto::ScopedWipe<decltype(ready)> wipeReady(ready);
      ready.state = Relation::Ready;
      ready.exchange = exchange;
      memcpy(ready.peerKey, key, sizeof(ready.peerKey));
      if (!Pair::deriveCredential(setup_.secret, exchange, ready.pairKey) ||
          !save("relation", ready)) return;
      relation_ = ready;
      pairing_ = false;
      installPeer();
#ifdef SUPLAN_ESPNOW_FAULT_INJECTION
      if (dropPairAck_) {
        dropPairAck_ = false;
        ESP_LOGI(kTag, "INJECT pairing confirmation dropped");
        return;
      }
#endif
      sendPair(Pair::Stored, exchange);
    }
  }

  void dispatch(const Packet &packet) {
    if (packet.length == sizeof(kProbe) &&
        !memcmp(packet.data, kProbe, sizeof(kProbe))) {
      ESP_LOGI(kTag, "RADIO_PROBE mac=" MACSTR, MAC2STR(packet.mac));
      if (relation_.state == Relation::Empty && !pairing_) {
        radio_.send(packet.mac, kReply, sizeof(kReply));
      }
    } else if (packet.length == sizeof(kReply) &&
               !memcmp(packet.data, kReply, sizeof(kReply))) {
      ESP_LOGI(kTag, "RADIO_REPLY mac=" MACSTR, MAC2STR(packet.mac));
    } else if (Pair::hasMarker(packet.data, packet.length)) {
      receivePair(packet);
    } else if (relation_.state == Relation::Ready) {
      const auto *peerMac = isSource() ? relation_.exchange.destination :
                                         relation_.exchange.source;
      if (memcmp(packet.mac, peerMac, 6)) return;
      radio_.current = &packet;
      runtime_.iterate();
      radio_.current = nullptr;
    }
  }

  void click() {
    if (!isSource() || relation_.state != Relation::Ready || actionPending_) {
      ESP_LOGW(kTag, "ACTION_NOT_READY");
      return;
    }
    constexpr uint32_t action = SUPLA_ACTION_CAP_SHORT_PRESS_x1;
    uint8_t payload[15] = {};
    payload[0] = Lan::kChannelNumberUnresolved;
    for (unsigned i = 0; i < 4; ++i) payload[1 + i] = action >> (8 * i);
    actionStarted_ = nowMs();
    actionDeadline_ = actionStarted_ + kSendWindowMs;
    actionPending_ = runtime_.publishAction(peer_, kButton, payload,
                                            sizeof(payload));
    ESP_LOGI(kTag, "ACTION_QUEUED accepted=%d", actionPending_);
  }

  static void startConsole() {
#if CONFIG_ESP_CONSOLE_UART_DEFAULT
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0, 256, 0, 0, nullptr, 0));
#else
    usb_serial_jtag_driver_config_t console = {
        .tx_buffer_size = 256, .rx_buffer_size = 256};
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&console));
#endif
  }

  static bool readConsoleByte(uint8_t *byte) {
#if CONFIG_ESP_CONSOLE_UART_DEFAULT
    return uart_read_bytes(UART_NUM_0, byte, 1, 0) == 1;
#else
    return usb_serial_jtag_read_bytes(byte, 1, 0) == 1;
#endif
  }

  void readConsole() {
    uint8_t byte;
    for (int i = 0; i < 96; ++i) {
      if (!readConsoleByte(&byte)) break;
      if (byte == '\r' || byte == '\n') {
        if (lineLength_ && !lineOverflow_) {
          line_[lineLength_] = '\0';
          command();
        }
        Supla::Crypto::secureClear(line_, sizeof(line_));
        lineLength_ = 0;
        lineOverflow_ = false;
      } else if (lineLength_ + 1 < sizeof(line_)) {
        line_[lineLength_++] = byte;
      } else {
        lineOverflow_ = true;
      }
    }
  }

  void command() {
    if (!strncmp(line_, "setup ", 6)) {
      setupCommand();
    } else if (!strcmp(line_, "probe")) {
      radio_.send(kBroadcast, kProbe, sizeof(kProbe));
    } else if (!strcmp(line_, "pair")) {
      beginPair();
    } else if (!strcmp(line_, "click")) {
      click();
    } else if (!strcmp(line_, "sleep") && isSource() &&
               relation_.state == Relation::Ready && !actionPending_) {
      armSleep();
    } else if (!strcmp(line_, "stay-awake") && isSource()) {
      autoSleepAt_ = 0;
      ESP_LOGI(kTag, "SERVICE_WINDOW held");
#ifdef SUPLAN_ESPNOW_FAULT_INJECTION
    } else if (!strcmp(line_, "drop-action-ack") && !isSource()) {
      dropActionAck_ = true;
    } else if (!strcmp(line_, "drop-pair-ack") && !isSource()) {
      dropPairAck_ = true;
#endif
    } else if (!strcmp(line_, "status")) {
      const auto &d = runtime_.diagnostics();
      ESP_LOGI(kTag, "STATUS role=%c paired=%u actions=%" PRIu32
               " retry=%" PRIu32 " duplicate=%" PRIu32,
               setup_.role ? setup_.role : '-', relation_.state, actions_,
               d.retryTx, d.dataDuplicate);
    } else if (!strcmp(line_, "reset-pairing")) {
      erase("relation");
      erase("root");
      ESP_ERROR_CHECK(nvs_commit(store_));
      esp_restart();
    } else {
      ESP_LOGI(kTag, "Commands: setup, probe, pair, click, sleep, status, "
               "stay-awake, reset-pairing");
#ifdef SUPLAN_ESPNOW_FAULT_INJECTION
      ESP_LOGI(kTag, "Fault injection: drop-action-ack, drop-pair-ack");
#endif
    }
  }

  void setupCommand() {
    if (relation_.state != Relation::Empty || pairing_) return;
    Setup candidate = {};
    Supla::Crypto::ScopedWipe<decltype(candidate)> wipe(candidate);
    char role;
    unsigned gpio;
    char secret[65] = {};
    Supla::Crypto::ScopedWipe<decltype(secret)> wipeSecret(secret);
    char extra;
    if (sscanf(line_, "setup %c %u %64[0-9a-fA-F]%c",
               &role, &gpio, secret, &extra) != 3 ||
        (role != 'a' && role != 'b') || gpio > 7 || strlen(secret) != 64) {
      ESP_LOGW(kTag, "SETUP_INVALID");
      return;
    }
    candidate.role = role;
    candidate.gpio = gpio;
    decodeHex(secret, candidate.secret, sizeof(candidate.secret));
    if (save("setup", candidate)) {
      setup_ = candidate;
      if (isSource()) configureButton();
      updateRoleLed();
      ESP_LOGI(kTag, "SETUP_SAVED role=%c gpio=%u", setup_.role, setup_.gpio);
    }
  }

  static void decodeHex(const char *text, uint8_t *data, size_t size) {
    for (size_t i = 0; i < size; ++i) {
      const char byte[] = {text[i * 2], text[i * 2 + 1], '\0'};
      data[i] = strtoul(byte, nullptr, 16);
    }
  }

  void erase(const char *key) {
    const auto result = nvs_erase_key(store_, key);
    if (result != ESP_ERR_NVS_NOT_FOUND) ESP_ERROR_CHECK(result);
  }

  bool readResource(const Lan::ResourceId &, bool *eventOnly, uint8_t *,
                    size_t, size_t *) override {
    *eventOnly = true;
    return false;
  }

  uint8_t dispatchControl(const Lan::ResourceId &, uint32_t, const uint8_t *,
                          size_t) override { return 31; }

  void receiveState(uint8_t, const Lan::ResourceId &, uint32_t,
                    const uint8_t *, size_t) override {}

  void receiveAction(uint8_t, const Lan::ResourceId &resource, uint32_t,
                     const uint8_t *payload, size_t) override {
    if (isSource() || resource.id != kButton.id ||
        payload[1] || payload[2] != (SUPLA_ACTION_CAP_SHORT_PRESS_x1 >> 8) ||
        payload[3] || payload[4]) return;
    ESP_LOGI(kTag, "ACTION_APPLIED single_click count=%" PRIu32, ++actions_);
#ifdef SUPLAN_ESPNOW_FAULT_INJECTION
    radio_.dropAck = dropActionAck_;
    dropActionAck_ = false;
#endif
  }

  void operationAcknowledged(uint8_t, const Lan::ResourceId &resource,
                             uint32_t sequence, uint8_t result) override {
    if (!actionPending_ || resource.id != kButton.id) return;
    ESP_LOGI(kTag, "ACTION_ACK seq=%" PRIu32 " result=%u elapsed_ms=%" PRIu32
             " retries=%" PRIu32, sequence, result, nowMs() - actionStarted_,
             runtime_.diagnostics().retryTx);
    actionPending_ = false;
  }

  void diagnostic(Lan::DiagnosticEvent event, uint8_t, const Lan::ResourceId &,
                  uint32_t) override {
    if (event == Lan::DiagnosticEvent::SessionEstablished) {
      ESP_LOGI(kTag, "SESSION_READY");
    }
  }

  Setup setup_ = {};
  Relation relation_ = {};
  Pair::Transcript exchange_ = {};
  nvs_handle_t store_ = 0;
  Radio radio_;
  StatusLed led_;
  Lan::MbedTlsCryptoPort crypto_;
  Lan::PeerTable peers_;
  Lan::Runtime runtime_{&crypto_, &radio_, this, &peers_, {},
                        SUPLA_PROTO_VERSION};
  uint32_t pairDeadline_ = 0;
  uint32_t nextPairTx_ = 0;
  uint32_t actionDeadline_ = 0;
  uint32_t actionStarted_ = 0;
  uint32_t releaseAt_ = 0;
  uint32_t autoSleepAt_ = 0;
  uint32_t actions_ = 0;
  size_t lineLength_ = 0;
  char line_[128] = {};
  uint8_t peer_ = 0;
  bool pairing_ = false;
  bool actionPending_ = false;
  bool deepSleep_ = false;
#ifdef SUPLAN_ESPNOW_FAULT_INJECTION
  bool dropActionAck_ = false;
  bool dropPairAck_ = false;
#endif
  bool lineOverflow_ = false;
};

Button button;

}  // namespace

extern "C" void app_main() { button.run(); }
