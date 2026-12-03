// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <SuplaDevice.h>
#include <arduino_mock.h>
#include <board_mock.h>
#include <config_mock.h>
#include <element_mock.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <mqtt_mock.h>
#include <network_client_mock.h>
#include <network_mock.h>
#include <simple_time.h>
#include <srpc_mock.h>
#include <supla/clock/clock.h>
#include <supla/sensor/therm_hygro_press_meter.h>
#include <supla/storage/storage.h>
#include <timer_mock.h>

#include <string>

#include "supla/actions.h"
#include "supla/protocol/supla_srpc.h"

using ::testing::_;
using ::testing::AtLeast;
using ::testing::InSequence;
using ::testing::Return;

class DeviceStatusInterface {
 public:
  DeviceStatusInterface() {
    deviceStatusPtr = this;
  }
  virtual ~DeviceStatusInterface() {
    deviceStatusPtr = nullptr;
  }

  virtual void status(int status, std::string msg) = 0;

  static DeviceStatusInterface *deviceStatusPtr;
};

class DeviceStatusMock : public DeviceStatusInterface {
 public:
  MOCK_METHOD(void, status, (int status, std::string msg), (override));
};

DeviceStatusInterface *DeviceStatusInterface::deviceStatusPtr = nullptr;

void statusImpl(int status, const char *msg) {
  ASSERT_NE(DeviceStatusInterface::deviceStatusPtr, nullptr);
  DeviceStatusInterface::deviceStatusPtr->status(status, std::string(msg));
}

const char myCA1[] = "test CA1";
const char myCA2[] = "test CA2";

class FullStartupWithConfig : public ::testing::Test {
 protected:
  SrpcMock srpc;
  NetworkMock net;
  TimerMock timer;
  SimpleTime time;
  SuplaDeviceClass sd;
  ElementMock el1;
  ElementMock el2;
  BoardMock board;
  NetworkClientMock *client = nullptr;
  DeviceStatusMock statusMock;
  ConfigMock cfg;

  virtual void SetUp() {
    // Legacy startup scenarios have no persisted SupLAN records.
    // Probing these optional records is allowed; writes remain test-specific.
    EXPECT_CALL(cfg, getBlobSize(::testing::StrEq("sl-peers")))
        .Times(::testing::AnyNumber()).WillRepeatedly(Return(-1));
    EXPECT_CALL(cfg, getBlobSize(::testing::StrEq("sl-root")))
        .Times(::testing::AnyNumber()).WillRepeatedly(Return(-1));
    EXPECT_CALL(cfg, getBlobSize(::testing::StrEq("sl-identity")))
        .Times(::testing::AnyNumber()).WillRepeatedly(Return(-1));
    EXPECT_CALL(cfg, getBlobSize(::testing::StrEq("sl-migration")))
        .Times(::testing::AnyNumber()).WillRepeatedly(Return(-1));
    if (SuplaDevice.getClock()) {
      delete SuplaDevice.getClock();
    }
    client = new NetworkClientMock;  // it will be destroyed in
                                     // Supla::Protocol::SuplaSrpc
    sd.setStatusFuncImpl(statusImpl);
    Supla::Channel::resetToDefaults();
    sd.setSuplaCACert(myCA1);
    sd.setSupla3rdPartyCACert(myCA2);
    sd.setActivityTimeout(45);
    EXPECT_CALL(cfg, init()).WillOnce(Return(true));
    EXPECT_CALL(cfg, isConfigModeSupported()).WillRepeatedly(Return(true));
    EXPECT_CALL(net, isWifiConfigRequired()).WillRepeatedly(Return(true));
    EXPECT_CALL(srpc, srpc_dcs_async_get_user_localtime(_))
        .WillRepeatedly(Return(SUPLA_RESULT_TRUE));
  }

  virtual void TearDown() {
    if (SuplaDevice.getClock()) {
      delete SuplaDevice.getClock();
    }
    Supla::Channel::resetToDefaults();
    if (client && sd.getSrpcLayer() && sd.getSrpcLayer()->client == client) {
      client->expectStopOnDestruction();
    }
    client = nullptr;
  }
};

TEST_F(FullStartupWithConfig, WithConfigSslDisabled) {
  int dummy = 0;
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTER_IN_PROGRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTERED_AND_READY, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly([](char *server) {
    char temp[] = "mega.supla.org";
    memcpy(server, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly([](char *mail) {
    char temp[] = "ceo@supla.org";
    memcpy(mail, temp, strlen(temp));
    return true;
  });
  // ssl disabled in config is realized by setting port to 2015
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2015));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "ssid_test";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "pass_test";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_));
  EXPECT_CALL(el2, onRegistered(_));

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_));
  EXPECT_CALL(srpc, srpc_init(_)).WillOnce(Return(&dummy));
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23));

  // proto version at least 23 is enforced by s-d
  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);

  EXPECT_CALL(net, isReady()).WillRepeatedly(Return(true));
  EXPECT_CALL(net, setup()).Times(1);
  EXPECT_CALL(net, iterate()).Times(AtLeast(1));
  EXPECT_CALL(srpc, srpc_iterate(_)).WillRepeatedly(Return(SUPLA_RESULT_TRUE));
  EXPECT_CALL(*client, stop()).Times(0);

  EXPECT_CALL(*client, connected())
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(*client, connectImp(_, 2015)).WillRepeatedly(Return(1));
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(1);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected())
      .Times(AtLeast(1))
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(el2, iterateConnected()).Times(AtLeast(1));

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);
  //  EXPECT_CALL(el1, onSaveState()).Times(AtLeast(1));
  //  EXPECT_CALL(el2, onSaveState()).Times(AtLeast(1));

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);
  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTER_IN_PROGRESS);

  TSD_SuplaRegisterDeviceResult register_device_result{};
  register_device_result.result_code = SUPLA_RESULTCODE_TRUE;
  register_device_result.activity_timeout = 45;
  register_device_result.version = 20;
  register_device_result.version_min = 1;

  auto srpcLayer = sd.getSrpcLayer();
  srpcLayer->onRegisterResult(&register_device_result);
  time.advance(100);

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);

  for (int i = 0; i < 10; i++) {
    sd.iterate();
    time.advance(100);
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);
  EXPECT_EQ(client->getRootCACert(), nullptr);
}

TEST_F(FullStartupWithConfig, WithConfigSslEnabledManually) {
  int dummy = 0;
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTER_IN_PROGRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTERED_AND_READY, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly([](char *server) {
    char temp[] = "mega.supla.org";
    memcpy(server, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly([](char *mail) {
    char temp[] = "ceo@supla.org";
    memcpy(mail, temp, strlen(temp));
    return true;
  });
  // ssl enabled in config is realized by setting port to 2016
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "ssid_test";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "pass_test";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_));
  EXPECT_CALL(el2, onRegistered(_));

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_));
  EXPECT_CALL(srpc, srpc_init(_)).WillOnce(Return(&dummy));
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23));

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);

  EXPECT_CALL(net, isReady()).WillRepeatedly(Return(true));
  EXPECT_CALL(net, setup()).Times(1);
  EXPECT_CALL(net, iterate()).Times(AtLeast(1));
  EXPECT_CALL(srpc, srpc_iterate(_)).WillRepeatedly(Return(SUPLA_RESULT_TRUE));
  EXPECT_CALL(*client, stop()).Times(0);

  EXPECT_CALL(*client, connected())
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(*client, connectImp(_, 2016)).WillRepeatedly(Return(1));
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(1);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected())
      .Times(AtLeast(1))
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(el2, iterateConnected()).Times(AtLeast(1));

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);
  //  EXPECT_CALL(el1, onSaveState()).Times(AtLeast(1));
  //  EXPECT_CALL(el2, onSaveState()).Times(AtLeast(1));

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);
  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTER_IN_PROGRESS);

  TSD_SuplaRegisterDeviceResult register_device_result{};
  register_device_result.result_code = SUPLA_RESULTCODE_TRUE;
  register_device_result.activity_timeout = 45;
  register_device_result.version = 20;
  register_device_result.version_min = 1;

  auto srpcLayer = sd.getSrpcLayer();
  srpcLayer->onRegisterResult(&register_device_result);
  time.advance(100);

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);

  for (int i = 0; i < 10; i++) {
    sd.iterate();
    time.advance(100);
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);
  EXPECT_EQ(client->getRootCACert(), myCA1);
}

TEST_F(FullStartupWithConfig, WithConfigSslEnabled) {
  int dummy = 0;
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTER_IN_PROGRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTERED_AND_READY, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly([](char *server) {
    char temp[] = "mega.supla.org";
    memcpy(server, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly([](char *mail) {
    char temp[] = "ceo@supla.org";
    memcpy(mail, temp, strlen(temp));
    return true;
  });
  // ssl enabled in config is realized by setting port to -1 (auto/default)
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(-1));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "ssid_test";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "pass_test";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_));
  EXPECT_CALL(el2, onRegistered(_));

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_));
  EXPECT_CALL(srpc, srpc_init(_)).WillOnce(Return(&dummy));
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23));

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);

  EXPECT_CALL(net, isReady()).WillRepeatedly(Return(true));
  EXPECT_CALL(net, setup()).Times(1);
  EXPECT_CALL(net, iterate()).Times(AtLeast(1));
  EXPECT_CALL(srpc, srpc_iterate(_)).WillRepeatedly(Return(SUPLA_RESULT_TRUE));
  EXPECT_CALL(*client, stop()).Times(0);

  EXPECT_CALL(*client, connected())
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(*client, connectImp(_, 2016)).WillRepeatedly(Return(1));
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(1);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected())
      .Times(AtLeast(1))
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(el2, iterateConnected()).Times(AtLeast(1));

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);
  //  EXPECT_CALL(el1, onSaveState()).Times(AtLeast(1));
  //  EXPECT_CALL(el2, onSaveState()).Times(AtLeast(1));

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);
  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTER_IN_PROGRESS);

  TSD_SuplaRegisterDeviceResult register_device_result{};
  register_device_result.result_code = SUPLA_RESULTCODE_TRUE;
  register_device_result.activity_timeout = 45;
  register_device_result.version = 20;
  register_device_result.version_min = 1;

  auto srpcLayer = sd.getSrpcLayer();
  srpcLayer->onRegisterResult(&register_device_result);
  time.advance(100);

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);

  for (int i = 0; i < 10; i++) {
    sd.iterate();
    time.advance(100);
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);
  EXPECT_EQ(client->getRootCACert(), myCA1);
}

TEST_F(FullStartupWithConfig, WithConfigSslEnabledPrivateServer) {
  int dummy = 0;
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTER_IN_PROGRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTERED_AND_READY, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly([](char *server) {
    char temp[] = "mega.supla.priv";
    memcpy(server, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly([](char *mail) {
    char temp[] = "ceo@supla.org";
    memcpy(mail, temp, strlen(temp));
    return true;
  });
  // ssl enabled in config is realized by setting port to -1 (auto/default)
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(-1));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "ssid_test";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "pass_test";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_));
  EXPECT_CALL(el2, onRegistered(_));

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_));
  EXPECT_CALL(srpc, srpc_init(_)).WillOnce(Return(&dummy));
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23));

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);

  EXPECT_CALL(net, isReady()).WillRepeatedly(Return(true));
  EXPECT_CALL(net, setup()).Times(1);
  EXPECT_CALL(net, iterate()).Times(AtLeast(1));
  EXPECT_CALL(srpc, srpc_iterate(_)).WillRepeatedly(Return(SUPLA_RESULT_TRUE));
  EXPECT_CALL(*client, stop()).Times(0);

  EXPECT_CALL(*client, connected())
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(*client, connectImp(_, 2016)).WillRepeatedly(Return(1));
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(1);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected())
      .Times(AtLeast(1))
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(el2, iterateConnected()).Times(AtLeast(1));

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);
  //  EXPECT_CALL(el1, onSaveState()).Times(AtLeast(1));
  //  EXPECT_CALL(el2, onSaveState()).Times(AtLeast(1));

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);
  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTER_IN_PROGRESS);

  TSD_SuplaRegisterDeviceResult register_device_result{};
  register_device_result.result_code = SUPLA_RESULTCODE_TRUE;
  register_device_result.activity_timeout = 45;
  register_device_result.version = 20;
  register_device_result.version_min = 1;

  auto srpcLayer = sd.getSrpcLayer();
  srpcLayer->onRegisterResult(&register_device_result);
  time.advance(100);

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);

  for (int i = 0; i < 10; i++) {
    sd.iterate();
    time.advance(100);
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);
  EXPECT_EQ(client->getRootCACert(), myCA2);
}

TEST_F(FullStartupWithConfig, WithConfigSslEnabledCustomCA) {
  int dummy = 0;
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTER_IN_PROGRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTERED_AND_READY, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly([](char *server) {
    char temp[] = "mega.supla.org";
    memcpy(server, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly([](char *mail) {
    char temp[] = "ceo@supla.org";
    memcpy(mail, temp, strlen(temp));
    return true;
  });
  // ssl enabled in config is realized by setting port to -1 (auto/default)
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(-1));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 1;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        EXPECT_TRUE(false) << "Unexpected config key: " << key;
        return false;
      });
  EXPECT_CALL(cfg, getCustomCASize())
      .WillRepeatedly(Return(strlen("custom ca")));
  EXPECT_CALL(cfg, getCustomCA(_, _)).WillRepeatedly([](char *ca, int maxSize) {
    char temp[] = "custom ca";
    EXPECT_GE(maxSize, strlen(temp));
    memcpy(ca, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "ssid_test";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "pass_test";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_));
  EXPECT_CALL(el2, onRegistered(_));

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_));
  EXPECT_CALL(srpc, srpc_init(_)).WillOnce(Return(&dummy));
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23));

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);

  EXPECT_CALL(net, isReady()).WillRepeatedly(Return(true));
  EXPECT_CALL(net, setup()).Times(1);
  EXPECT_CALL(net, iterate()).Times(AtLeast(1));
  EXPECT_CALL(srpc, srpc_iterate(_)).WillRepeatedly(Return(SUPLA_RESULT_TRUE));
  EXPECT_CALL(*client, stop()).Times(0);

  EXPECT_CALL(*client, connected())
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(*client, connectImp(_, 2016)).WillRepeatedly(Return(1));
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(1);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected())
      .Times(AtLeast(1))
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(el2, iterateConnected()).Times(AtLeast(1));

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);
  //  EXPECT_CALL(el1, onSaveState()).Times(AtLeast(1));
  //  EXPECT_CALL(el2, onSaveState()).Times(AtLeast(1));

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);
  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTER_IN_PROGRESS);

  TSD_SuplaRegisterDeviceResult register_device_result{};
  register_device_result.result_code = SUPLA_RESULTCODE_TRUE;
  register_device_result.activity_timeout = 45;
  register_device_result.version = 20;
  register_device_result.version_min = 1;

  auto srpcLayer = sd.getSrpcLayer();
  srpcLayer->onRegisterResult(&register_device_result);
  time.advance(100);

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);

  for (int i = 0; i < 10; i++) {
    sd.iterate();
    time.advance(100);
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);
  EXPECT_STREQ(client->getRootCACert(), "custom ca");
}

TEST_F(FullStartupWithConfig, WithConfigSslEnabledCustomCASelectedButMissing) {
  int dummy = 0;
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTER_IN_PROGRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTERED_AND_READY, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly([](char *server) {
    char temp[] = "mega.supla.org";
    memcpy(server, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly([](char *mail) {
    char temp[] = "ceo@supla.org";
    memcpy(mail, temp, strlen(temp));
    return true;
  });
  // ssl enabled in config is realized by setting port to -1 (auto/default)
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(-1));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 1;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        EXPECT_TRUE(false) << "Unexpected config key: " << key;
        return false;
      });
  EXPECT_CALL(cfg, getCustomCASize()).WillRepeatedly(Return(0));
  EXPECT_CALL(cfg, getCustomCA(_, _)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "ssid_test";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "pass_test";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_));
  EXPECT_CALL(el2, onRegistered(_));

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_));
  EXPECT_CALL(srpc, srpc_init(_)).WillOnce(Return(&dummy));
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23));

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);

  EXPECT_CALL(net, isReady()).WillRepeatedly(Return(true));
  EXPECT_CALL(net, setup()).Times(1);
  EXPECT_CALL(net, iterate()).Times(AtLeast(1));
  EXPECT_CALL(srpc, srpc_iterate(_)).WillRepeatedly(Return(SUPLA_RESULT_TRUE));
  EXPECT_CALL(*client, stop()).Times(0);

  EXPECT_CALL(*client, connected())
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(*client, connectImp(_, 2016)).WillRepeatedly(Return(1));
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(1);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected())
      .Times(AtLeast(1))
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(el2, iterateConnected()).Times(AtLeast(1));

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);
  //  EXPECT_CALL(el1, onSaveState()).Times(AtLeast(1));
  //  EXPECT_CALL(el2, onSaveState()).Times(AtLeast(1));

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);
  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTER_IN_PROGRESS);

  TSD_SuplaRegisterDeviceResult register_device_result{};
  register_device_result.result_code = SUPLA_RESULTCODE_TRUE;
  register_device_result.activity_timeout = 45;
  register_device_result.version = 20;
  register_device_result.version_min = 1;

  auto srpcLayer = sd.getSrpcLayer();
  srpcLayer->onRegisterResult(&register_device_result);
  time.advance(100);

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);

  for (int i = 0; i < 10; i++) {
    sd.iterate();
    time.advance(100);
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);
  // "SUPLA" string is set as a dummy CA value (invalid), so connection in
  // production code will fail
  EXPECT_STREQ(client->getRootCACert(), "SUPLA");
}

TEST_F(FullStartupWithConfig, WithConfigSslEnabledInsecure) {
  int dummy = 0;
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTER_IN_PROGRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTERED_AND_READY, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly([](char *server) {
    char temp[] = "mega.supla.org";
    memcpy(server, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly([](char *mail) {
    char temp[] = "ceo@supla.org";
    memcpy(mail, temp, strlen(temp));
    return true;
  });
  // ssl enabled in config is realized by setting port to -1 (auto/default)
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(-1));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 2;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        EXPECT_TRUE(false) << "Unexpected config key: " << key;
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "ssid_test";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "pass_test";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_));
  EXPECT_CALL(el2, onRegistered(_));

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_));
  EXPECT_CALL(srpc, srpc_init(_)).WillOnce(Return(&dummy));
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23));

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);

  EXPECT_CALL(net, isReady()).WillRepeatedly(Return(true));
  EXPECT_CALL(net, setup()).Times(1);
  EXPECT_CALL(net, iterate()).Times(AtLeast(1));
  EXPECT_CALL(srpc, srpc_iterate(_)).WillRepeatedly(Return(SUPLA_RESULT_TRUE));
  EXPECT_CALL(*client, stop()).Times(0);

  EXPECT_CALL(*client, connected())
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(*client, connectImp(_, 2016)).WillRepeatedly(Return(1));
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(1);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected())
      .Times(AtLeast(1))
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(el2, iterateConnected()).Times(AtLeast(1));

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);
  //  EXPECT_CALL(el1, onSaveState()).Times(AtLeast(1));
  //  EXPECT_CALL(el2, onSaveState()).Times(AtLeast(1));

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);
  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTER_IN_PROGRESS);

  TSD_SuplaRegisterDeviceResult register_device_result{};
  register_device_result.result_code = SUPLA_RESULTCODE_TRUE;
  register_device_result.activity_timeout = 45;
  register_device_result.version = 20;
  register_device_result.version_min = 1;

  auto srpcLayer = sd.getSrpcLayer();
  srpcLayer->onRegisterResult(&register_device_result);
  time.advance(100);

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);

  for (int i = 0; i < 10; i++) {
    sd.iterate();
    time.advance(100);
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);
  EXPECT_EQ(client->getRootCACert(), nullptr);
}

TEST_F(FullStartupWithConfig, OfflineModeOneProto) {
  delete client;
  client = nullptr;
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_UNKNOWN_SERVER_ADDRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_MISSING_CREDENTIALS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_OFFLINE_MODE, _)).Times(1);
    // enter cfg mode
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);
    // leave cfg mode after timeout
    EXPECT_CALL(statusMock, status(STATUS_OFFLINE_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly(Return(false));

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(2);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);

  // *******************
  // START CFG MODE
  // *******************
  sd.handleAction(0, Supla::ENTER_CONFIG_MODE);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // *******************
  // Leave config mode after 5 min (+1 min) timeout
  // *******************
  for (int i = 0; i < 6; i++) {
    sd.iterate();
    time.advance(60000);  // +60 s
  }

  // register in progress is not set again
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);
}

TEST_F(FullStartupWithConfig, OfflineModeProtoDisabled) {
  delete client;
  client = nullptr;
  int dummy = 0;
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_ALL_PROTOCOLS_DISABLED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_OFFLINE_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly(Return(false));

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(false));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_)).Times(0);
  EXPECT_CALL(srpc, srpc_init(_)).Times(0);
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23)).Times(0);

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(0);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);
}

TEST_F(FullStartupWithConfig, OfflineModeSuplaOnMqttOff) {
  delete client;
  client = nullptr;
  MqttMock mqtt(&sd);
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_UNKNOWN_SERVER_ADDRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_MISSING_CREDENTIALS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_OFFLINE_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));
  EXPECT_CALL(cfg, isMqttCommProtocolEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttPrefix(_)).Times(0);

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly(Return(false));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(0);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);
}

TEST_F(FullStartupWithConfig, OfflineModeSuplaOffMqttOff) {
  delete client;
  client = nullptr;
  int dummy = 0;
  MqttMock mqtt(&sd);
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_ALL_PROTOCOLS_DISABLED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_OFFLINE_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, isMqttCommProtocolEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttPrefix(_)).Times(0);

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly(Return(false));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_)).Times(0);
  EXPECT_CALL(srpc, srpc_init(_)).Times(0);
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23)).Times(0);

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(0);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);
}

TEST_F(FullStartupWithConfig, OfflineModeSuplaOffMqttOn) {
  delete client;
  client = nullptr;
  int dummy = 0;
  MqttMock mqtt(&sd);
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_UNKNOWN_SERVER_ADDRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_OFFLINE_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, isMqttCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));

  // Supla protocol configuration
  EXPECT_CALL(cfg, getSuplaServer(_)).Times(0);
  EXPECT_CALL(cfg, getEmail(_)).Times(0);
  EXPECT_CALL(cfg, getSuplaServerPort()).Times(0);
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          EXPECT_TRUE(false);
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly(Return(false));

  // MQTT protocol configuration
  EXPECT_CALL(cfg, getMqttPrefix(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttServerPort()).WillRepeatedly(Return(1883));
  EXPECT_CALL(cfg, isMqttTlsEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, isMqttRetainEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttQos()).WillRepeatedly(Return(0));
  EXPECT_CALL(cfg, isMqttAuthEnabled()).WillRepeatedly(Return(false));

  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_)).Times(0);
  EXPECT_CALL(srpc, srpc_init(_)).Times(0);
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23)).Times(0);

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(0);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);
}

TEST_F(FullStartupWithConfig, OfflineModeOneProtoWifiSsidSet) {
  delete client;
  client = nullptr;
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_UNKNOWN_SERVER_ADDRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_MISSING_CREDENTIALS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_OFFLINE_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });

  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "test_ssid";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly(Return(false));

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());

  // One setup when entering config mode and one when leaving it.
  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(2);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  // Keep the initial config-mode timestamp non-zero in the time mock.
  time.advance(1);
  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // Leave config mode after the five-minute inactivity timeout.
  for (int i = 0; i < 6; i++) {
    sd.iterate();
    time.advance(60000);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);

  // A partial StartOffline configuration must not re-enter config mode.
  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);
}

TEST_F(FullStartupWithConfig, OfflineModeOneProtoWifiSsidAndPassSet) {
  delete client;
  client = nullptr;
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_UNKNOWN_SERVER_ADDRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_MISSING_CREDENTIALS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });

  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "test_ssid";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "test_pass";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(1);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);
}

TEST_F(FullStartupWithConfig, OfflineModeOneProtoWifiPassSet) {
  // When only password is configured, it is considered as empty config, because
  // password can't be cleared manually via www (only factory reset will clear
  // it).
  delete client;
  client = nullptr;
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_UNKNOWN_SERVER_ADDRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_MISSING_CREDENTIALS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_OFFLINE_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });

  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "test_pass";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(0);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_OFFLINE_MODE);
}

TEST_F(FullStartupWithConfig, OfflineModeOneProtoServerSet) {
  delete client;
  client = nullptr;
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_MISSING_CREDENTIALS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly([](char *server) {
    char temp[] = "server.supla.org";
    memcpy(server, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });

  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "test_pass";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(1);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  EXPECT_TRUE(sd.begin(18));

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
}

TEST_F(FullStartupWithConfig, OfflineModeOneProtoEmailSet) {
  delete client;
  client = nullptr;
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_UNKNOWN_SERVER_ADDRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly([](char *mail) {
    char temp[] = "server@supla.org";
    memcpy(mail, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });

  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "test_pass";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(1);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  EXPECT_TRUE(sd.begin(18));

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
}

TEST_F(FullStartupWithConfig, OfflineModeOneProtoFullCfgSetWifiEnabled) {
  int dummy = 0;
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTER_IN_PROGRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTERED_AND_READY, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly([](char *mail) {
    char temp[] = "server@supla.org";
    memcpy(mail, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly([](char *server) {
    char temp[] = "server.supla.org";
    memcpy(server, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });

  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "test_ssid";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "test_pass";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(1);
  EXPECT_CALL(el2, onRegistered(_)).Times(1);

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_));
  EXPECT_CALL(srpc, srpc_init(_)).WillOnce(Return(&dummy));
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23));
  EXPECT_CALL(srpc, srpc_free(_)).Times(1);

  EXPECT_CALL(net, isReady()).WillRepeatedly(Return(true));
  EXPECT_CALL(net, setup()).Times(3);
  EXPECT_CALL(net, iterate()).Times(AtLeast(1));
  EXPECT_CALL(srpc, srpc_iterate(_)).WillRepeatedly(Return(SUPLA_RESULT_TRUE));
  EXPECT_CALL(*client, stop()).Times(AtLeast(1));

  EXPECT_CALL(*client, connected())
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(*client, connectImp(_, 2016)).WillOnce(Return(1));
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(1);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(el2, iterateConnected())
      .Times(AtLeast(1))
      .WillRepeatedly(Return(true));

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  EXPECT_TRUE(sd.begin(18));
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTER_IN_PROGRESS);

  TSD_SuplaRegisterDeviceResult register_device_result{};
  register_device_result.result_code = SUPLA_RESULTCODE_TRUE;
  register_device_result.activity_timeout = 45;
  register_device_result.version = 20;
  register_device_result.version_min = 1;

  auto srpcLayer = sd.getSrpcLayer();
  srpcLayer->onRegisterResult(&register_device_result);
  time.advance(100);

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);

  for (int i = 0; i < 10; i++) {
    sd.iterate();
    time.advance(100);
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);

  // Enter config mode manually and leave it after inactivity.
  sd.handleAction(0, Supla::ENTER_CONFIG_MODE);
  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // Keep the test focused on the device-mode transition after the timeout.
  EXPECT_CALL(net, isReady()).WillRepeatedly(Return(false));
  for (int i = 0; i < 6; i++) {
    sd.iterate();
    time.advance(60000);
  }
  EXPECT_EQ(sd.getDeviceMode(), Supla::DEVICE_MODE_NORMAL);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getDeviceMode(), Supla::DEVICE_MODE_NORMAL);
}

TEST_F(FullStartupWithConfig, OfflineModeSuplaOffMqttOnEmailSet) {
  delete client;
  client = nullptr;
  // Supla proto is disabled, so config from Supla (email) is ignored)
  int dummy = 0;
  MqttMock mqtt(&sd);
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_UNKNOWN_SERVER_ADDRESS, _)).Times(1);
    //    EXPECT_CALL(statusMock, status(STATUS_MISSING_CREDENTIALS,
    //    _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_OFFLINE_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, isMqttCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly([](char *mail) {
    char temp[] = "server@supla.org";
    memcpy(mail, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });

  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "test_pass";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  // MQTT protocol configuration
  EXPECT_CALL(cfg, getMqttPrefix(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttServerPort()).WillRepeatedly(Return(1883));
  EXPECT_CALL(cfg, isMqttTlsEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, isMqttRetainEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttQos()).WillRepeatedly(Return(0));
  EXPECT_CALL(cfg, isMqttAuthEnabled()).WillRepeatedly(Return(false));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_)).Times(0);
  EXPECT_CALL(srpc, srpc_init(_)).Times(0);
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23)).Times(0);

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(0);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  EXPECT_TRUE(sd.begin(18));

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
}

TEST_F(FullStartupWithConfig, OfflineModeSuplaOnMqttOnEmailSet) {
  delete client;
  client = nullptr;
  MqttMock mqtt(&sd);
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_UNKNOWN_SERVER_ADDRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));
  EXPECT_CALL(cfg, isMqttCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly([](char *mail) {
    char temp[] = "server@supla.org";
    memcpy(mail, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });

  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "test_pass";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  // MQTT protocol configuration
  EXPECT_CALL(cfg, getMqttPrefix(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttServerPort()).WillRepeatedly(Return(1883));
  EXPECT_CALL(cfg, isMqttTlsEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, isMqttRetainEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttQos()).WillRepeatedly(Return(0));
  EXPECT_CALL(cfg, isMqttAuthEnabled()).WillRepeatedly(Return(false));

  EXPECT_CALL(mqtt, disconnect()).Times(1);

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(1);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  EXPECT_TRUE(sd.begin(18));

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
}

TEST_F(FullStartupWithConfig, OfflineModeSuplaOnMqttOffMqttServerSet) {
  delete client;
  client = nullptr;
  MqttMock mqtt(&sd);
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    EXPECT_CALL(statusMock, status(STATUS_UNKNOWN_SERVER_ADDRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_MISSING_CREDENTIALS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_OFFLINE_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));
  EXPECT_CALL(cfg, isMqttCommProtocolEnabled()).WillRepeatedly(Return(false));

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });

  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "test_pass";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  // MQTT protocol configuration
  EXPECT_CALL(cfg, getMqttPrefix(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttServer(_)).WillRepeatedly([](char *server) {
    char temp[] = "server.mqtt.supla.org";
    memcpy(server, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getMqttServerPort()).WillRepeatedly(Return(1883));
  EXPECT_CALL(cfg, isMqttTlsEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, isMqttRetainEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttQos()).WillRepeatedly(Return(0));
  EXPECT_CALL(cfg, isMqttAuthEnabled()).WillRepeatedly(Return(false));

  EXPECT_CALL(mqtt, disconnect()).Times(0);

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(0);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  EXPECT_TRUE(sd.begin(18));

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
}

TEST_F(FullStartupWithConfig, OfflineModeSuplaOnMqttOnMqttPassSet) {
  // MQTT password is ignored in configuration check because it can't
  // be cleared on www.
  delete client;
  client = nullptr;
  MqttMock mqtt(&sd);
  sd.setInitialMode(Supla::InitialMode::StartOffline);
  {
    InSequence s;
    // Supla config check
    EXPECT_CALL(statusMock,
                status(STATUS_UNKNOWN_SERVER_ADDRESS, "Missing server address"))
        .Times(1);
    EXPECT_CALL(statusMock,
                status(STATUS_MISSING_CREDENTIALS, "Missing email address"))
        .Times(1);
    // Mqtt config check
    EXPECT_CALL(
        statusMock,
        status(STATUS_UNKNOWN_SERVER_ADDRESS, "MQTT: Missing server address"))
        .Times(1);
    EXPECT_CALL(statusMock,
                status(STATUS_MISSING_CREDENTIALS, "MQTT: Missing username"))
        .Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_OFFLINE_MODE, _)).Times(1);
  }

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));
  EXPECT_CALL(cfg, isMqttCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });

  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char temp[] = "";
    memcpy(ssid, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "test_pass";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  // MQTT protocol configuration
  EXPECT_CALL(cfg, getMqttPrefix(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttServerPort()).WillRepeatedly(Return(1883));
  EXPECT_CALL(cfg, isMqttTlsEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, isMqttRetainEnabled()).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttQos()).WillRepeatedly(Return(0));
  EXPECT_CALL(cfg, isMqttAuthEnabled()).WillRepeatedly(Return(true));
  EXPECT_CALL(cfg, getMqttUser(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getMqttPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "mqtt_pass_test";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(mqtt, disconnect()).Times(0);

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());

  EXPECT_CALL(net, isReady()).Times(0);
  EXPECT_CALL(net, setup()).Times(0);
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  EXPECT_CALL(board, deviceSoftwareReset()).Times(0);

  EXPECT_TRUE(sd.begin(18));

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
}

TEST_F(FullStartupWithConfig, NotConfiguredModeFactoryDefaultStart) {
  delete client;
  client = nullptr;
  sd.setInitialMode(Supla::InitialMode::StartInNotConfiguredMode);
  {
    InSequence s;
    // default startup
    EXPECT_CALL(statusMock, status(STATUS_UNKNOWN_SERVER_ADDRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_MISSING_CREDENTIALS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_NOT_CONFIGURED_MODE, _)).Times(1);

    // trigger cfg mode via handleAction (i.e. button)
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);

    // leave cfg mode after timeout
    EXPECT_CALL(statusMock, status(STATUS_NOT_CONFIGURED_MODE, _)).Times(1);

    // trigger cfg mode via handleAction (i.e. button) again
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);

    // leave cfg mode after timeout
    EXPECT_CALL(statusMock, status(STATUS_NOT_CONFIGURED_MODE, _)).Times(1);

    // trigger cfg mode via handleAction (i.e. button) third time
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);

    // device reset
    EXPECT_CALL(statusMock, status(STATUS_SOFTWARE_RESET, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly(Return(false));

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());

  EXPECT_TRUE(sd.begin());
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_NOT_CONFIGURED_MODE);

  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_NOT_CONFIGURED_MODE);

  // *******************
  // START CFG MODE
  // *******************
  EXPECT_CALL(net, isReady()).WillRepeatedly(Return(true));
  // first setup() is called on cfg mode enter, sedond on cfg mode leave
  // another two for another round with cfg mode
  // last one (5th) is called on another cfg mode, but we leave it with
  // device reset
  EXPECT_CALL(net, setup()).Times(5);
  // Network::iterate is not called in cfg mode
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  sd.handleAction(0, Supla::ENTER_CONFIG_MODE);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // *******************
  // Leave config mode after 5 min (+1 min) timeout
  // *******************

  for (int i = 0; i < 6; i++) {
    sd.iterate();
    time.advance(60000);  // +60 s
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_NOT_CONFIGURED_MODE);

  // *******************
  // START CFG MODE again
  // *******************
  sd.handleAction(0, Supla::ENTER_CONFIG_MODE);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // *******************
  // Simulate user interaction with web interface... timeout restarted.
  // *******************

  for (int i = 0; i < 100; i++) {
    sd.iterate();
    // this will restart timeout for cfg mode and device will not leave cfg
    sd.restartCfgModeTimeout(false);
    time.advance(60000);  // +60 s
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // *******************
  // Leave config mode after 5 min (+1 min) timeout
  // *******************

  for (int i = 0; i < 6; i++) {
    sd.iterate();
    time.advance(60000);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_NOT_CONFIGURED_MODE);

  // *******************
  // START CFG MODE third time
  // *******************
  sd.handleAction(0, Supla::ENTER_CONFIG_MODE);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // *******************
  // Simulate user interaction with web interface with 'restart required'
  // *******************

  for (int i = 0; i < 50; i++) {
    sd.iterate();
    // this will restart timeout for cfg mode and device will not leave cfg
    sd.restartCfgModeTimeout(true);
    time.advance(60000);  // +60 s
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);
  EXPECT_CALL(board, deviceSoftwareReset()).Times(1);
  EXPECT_CALL(cfg, commit()).Times(1);

  // leave config mode after timeout + restart
  for (int i = 0; i < 6; i++) {
    sd.iterate();
    time.advance(60000);
  }
  //  EXPECT_EQ(sd.getCurrentStatus(), STATUS_NOT_CONFIGURED_MODE);
}

TEST_F(FullStartupWithConfig, NotConfiguredInitialModeWithPartialConfig) {
  delete client;
  client = nullptr;
  sd.setInitialMode(Supla::InitialMode::StartInNotConfiguredMode);
  {
    InSequence s;
    // default startup
    EXPECT_CALL(statusMock, status(STATUS_MISSING_CREDENTIALS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_NOT_CONFIGURED_MODE, _)).Times(1);

    // trigger cfg mode via handleAction (i.e. button)
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);

    // leave cfg mode after timeout
    EXPECT_CALL(statusMock, status(STATUS_NOT_CONFIGURED_MODE, _)).Times(1);

    // trigger cfg mode via handleAction (i.e. button) again
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);

    // leave cfg mode after timeout
    EXPECT_CALL(statusMock, status(STATUS_NOT_CONFIGURED_MODE, _)).Times(1);

    // trigger cfg mode via handleAction (i.e. button) third time
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);

    // device reset
    EXPECT_CALL(statusMock, status(STATUS_SOFTWARE_RESET, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char newSsid[] = "SuplaWifi";
    memcpy(ssid, newSsid, sizeof(newSsid));
    return true;
  });
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly([](char *server) {
    char temp[] = "mega.supla.org";
    memcpy(server, temp, sizeof(temp));
    return true;
  });

  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly(Return(false));

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(0);
  EXPECT_CALL(el2, onRegistered(_)).Times(0);

  EXPECT_CALL(timer, initTimers());

  EXPECT_TRUE(sd.begin());
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_NOT_CONFIGURED_MODE);

  EXPECT_CALL(srpc, srpc_iterate(_)).Times(0);
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _)).Times(0);

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected()).Times(0);
  EXPECT_CALL(el2, iterateConnected()).Times(0);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_NOT_CONFIGURED_MODE);

  // *******************
  // START CFG MODE
  // *******************
  EXPECT_CALL(net, isReady()).WillRepeatedly(Return(true));
  // first setup() is called on cfg mode enter, sedond on cfg mode leave
  // another two for another round with cfg mode
  // last one (5th) is called on another cfg mode, but we leave it with
  // device reset
  EXPECT_CALL(net, setup()).Times(5);
  // Network::iterate is not called in cfg mode
  EXPECT_CALL(net, iterate()).Times(AtLeast(0));
  sd.handleAction(0, Supla::ENTER_CONFIG_MODE);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // *******************
  // Leave config mode after 5 min (+1 min) timeout
  // *******************

  for (int i = 0; i < 6; i++) {
    sd.iterate();
    time.advance(60000);  // +60 s
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_NOT_CONFIGURED_MODE);

  // *******************
  // START CFG MODE again
  // *******************
  sd.handleAction(0, Supla::ENTER_CONFIG_MODE);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // *******************
  // Simulate user interaction with web interface... timeout restarted.
  // *******************

  for (int i = 0; i < 100; i++) {
    sd.iterate();
    // this will restart timeout for cfg mode and device will not leave cfg
    sd.restartCfgModeTimeout(false);
    time.advance(60000);  // +60 s
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // *******************
  // Leave config mode after 5 min (+1 min) timeout
  // *******************

  for (int i = 0; i < 6; i++) {
    sd.iterate();
    time.advance(60000);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_NOT_CONFIGURED_MODE);

  // *******************
  // START CFG MODE third time
  // *******************
  sd.handleAction(0, Supla::ENTER_CONFIG_MODE);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // *******************
  // Simulate user interaction with web interface with 'restart required'
  // *******************

  for (int i = 0; i < 50; i++) {
    sd.iterate();
    // this will restart timeout for cfg mode and device will not leave cfg
    sd.restartCfgModeTimeout(true);
    time.advance(60000);  // +60 s
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);
  EXPECT_CALL(board, deviceSoftwareReset()).Times(1);
  EXPECT_CALL(cfg, commit()).Times(1);

  // leave config mode after timeout + restart
  for (int i = 0; i < 6; i++) {
    sd.iterate();
    time.advance(60000);
  }
  //  EXPECT_EQ(sd.getCurrentStatus(), STATUS_NOT_CONFIGURED_MODE);
}

TEST_F(FullStartupWithConfig, NotConfiguredInitialModeFullyConfigured) {
  int dummy = 0;
  sd.setInitialMode(Supla::InitialMode::StartInNotConfiguredMode);
  {
    InSequence s;
    // default startup
    //    EXPECT_CALL(statusMock, status(STATUS_MISSING_CREDENTIALS,
    //    _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_INITIALIZED, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTER_IN_PROGRESS, _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTERED_AND_READY, _)).Times(1);

    // trigger cfg mode via handleAction (i.e. button)
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);

    // leave cfg mode after timeout
    //    EXPECT_CALL(statusMock, status(STATUS_REGISTER_IN_PROGRESS,
    //    _)).Times(1);
    EXPECT_CALL(statusMock, status(STATUS_REGISTERED_AND_READY, _)).Times(1);

    // trigger cfg mode via handleAction (i.e. button) third time
    EXPECT_CALL(statusMock, status(STATUS_CONFIG_MODE, _)).Times(1);

    // device reset
    EXPECT_CALL(statusMock, status(STATUS_SOFTWARE_RESET, _)).Times(1);
  }

  EXPECT_CALL(cfg, getDeviceName(_)).WillRepeatedly(Return(false));
  EXPECT_CALL(cfg, getGUID(_)).WillRepeatedly([](char *guid) {
    char GUID[SUPLA_GUID_SIZE] = {1};
    memcpy(guid, GUID, SUPLA_GUID_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getAuthKey(_)).WillRepeatedly([](char *auth) {
    char AUTHKEY[SUPLA_AUTHKEY_SIZE] = {2};
    memcpy(auth, AUTHKEY, SUPLA_AUTHKEY_SIZE);
    return true;
  });
  EXPECT_CALL(cfg, getDeviceMode())
      .WillRepeatedly(Return(Supla::DEVICE_MODE_NOT_SET));
  EXPECT_CALL(cfg, getEmail(_)).WillRepeatedly([](char *mail) {
    char temp[] = "ceo@supla.org";
    memcpy(mail, temp, strlen(temp));
    return true;
  });
  EXPECT_CALL(cfg, getSuplaServerPort()).WillRepeatedly(Return(2016));
  EXPECT_CALL(cfg, saveIfNeeded()).Times(AtLeast(1));
  EXPECT_CALL(cfg, getUInt8(_, _))
      .WillRepeatedly([](const char *key, uint8_t *buf) {
        if (strcmp(key, "security_level") == 0) {
          *buf = 0;
          return true;
        }
        if (strcmp(key, "timesync_auto") == 0) {
          *buf = 1;
          return true;
        }
        return false;
      });
  EXPECT_CALL(cfg, getWiFiSSID(_)).WillRepeatedly([](char *ssid) {
    char newSsid[] = "SuplaWifi";
    memcpy(ssid, newSsid, sizeof(newSsid));
    return true;
  });
  EXPECT_CALL(cfg, getSuplaServer(_)).WillRepeatedly([](char *server) {
    char temp[] = "mega.supla.org";
    memcpy(server, temp, sizeof(temp));
    return true;
  });

  EXPECT_CALL(cfg, getWiFiPassword(_)).WillRepeatedly([](char *pass) {
    char temp[] = "pass_test";
    memcpy(pass, temp, strlen(temp));
    return true;
  });

  EXPECT_CALL(cfg, isSuplaCommProtocolEnabled()).WillRepeatedly(Return(true));
  EXPECT_CALL(cfg, isMqttCommProtocolEnabled()).WillRepeatedly(Return(false));

  EXPECT_CALL(el1, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el2, onLoadConfig(_)).Times(1);
  EXPECT_CALL(el1, onInit()).Times(1);
  EXPECT_CALL(el2, onInit()).Times(1);
  EXPECT_CALL(el1, onRegistered(_)).Times(2);
  EXPECT_CALL(el2, onRegistered(_)).Times(2);

  EXPECT_CALL(timer, initTimers());
  EXPECT_CALL(srpc, srpc_params_init(_));
  EXPECT_CALL(srpc, srpc_init(_)).WillOnce(Return(&dummy));
  EXPECT_CALL(srpc, srpc_set_proto_version(&dummy, 23));

  EXPECT_TRUE(sd.begin());
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_INITIALIZED);

  EXPECT_CALL(net, setup()).Times(AtLeast(1));
  EXPECT_CALL(net, iterate()).Times(AtLeast(1));
  EXPECT_CALL(net, isReady()).WillRepeatedly(Return(true));
  EXPECT_CALL(srpc, srpc_iterate(_)).WillRepeatedly(Return(SUPLA_RESULT_TRUE));
  EXPECT_CALL(*client, stop()).Times(2);
  EXPECT_CALL(srpc, srpc_free(_)).Times(1);

  EXPECT_CALL(*client, connected())
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(*client, connectImp(_, 2016)).WillRepeatedly(Return(1));

  int registerCounter = 0;
  EXPECT_CALL(srpc, srpc_ds_async_registerdevice_in_chunks(_, _))
      .WillRepeatedly([&](auto &&, auto &&) {
        registerCounter++;
        return SUPLA_RESULT_TRUE;
      });

  EXPECT_CALL(el1, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el2, iterateAlways()).Times(AtLeast(1));
  EXPECT_CALL(el1, iterateConnected())
      .Times(AtLeast(1))
      .WillOnce(Return(false))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(el2, iterateConnected()).Times(AtLeast(1));
  EXPECT_EQ(registerCounter, 0);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTER_IN_PROGRESS);
  EXPECT_EQ(registerCounter, 1);

  TSD_SuplaRegisterDeviceResult register_device_result{};
  register_device_result.result_code = SUPLA_RESULTCODE_TRUE;
  register_device_result.activity_timeout = 45;
  register_device_result.version = 20;
  register_device_result.version_min = 1;

  auto srpcLayer = sd.getSrpcLayer();
  srpcLayer->onRegisterResult(&register_device_result);
  time.advance(100);

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);

  for (int i = 0; i < 15; i++) {
    sd.iterate();
    time.advance(100);
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);

  // *******************
  // START CFG MODE
  // *******************
  sd.handleAction(0, Supla::ENTER_CONFIG_MODE);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // *******************
  // Leave config mode after 5 min (+1 min) timeout
  // *******************
  for (int i = 0; i < 6; i++) {
    sd.iterate();
    time.advance(60000);  // +60 s
  }

  // register in progress is not set again
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);
  EXPECT_EQ(registerCounter, 2);

  srpcLayer->onRegisterResult(&register_device_result);
  time.advance(100);

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_REGISTERED_AND_READY);

  // *******************
  // START CFG MODE again
  // *******************
  sd.handleAction(0, Supla::ENTER_CONFIG_MODE);

  for (int i = 0; i < 5; i++) {
    sd.iterate();
    time.advance(100);
  }
  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);

  // *******************
  // Simulate user interaction with web interface with 'restart required'
  // *******************

  for (int i = 0; i < 50; i++) {
    sd.iterate();
    // this will restart timeout for cfg mode and device will not leave cfg
    sd.restartCfgModeTimeout(true);
    time.advance(60000);  // +60 s
  }

  EXPECT_EQ(sd.getCurrentStatus(), STATUS_CONFIG_MODE);
  EXPECT_CALL(board, deviceSoftwareReset()).Times(1);
  EXPECT_CALL(cfg, commit()).Times(1);

  // leave config mode after timeout + restart
  for (int i = 0; i < 6; i++) {
    sd.iterate();
    time.advance(60000);
  }
  //  EXPECT_EQ(sd.getCurrentStatus(), STATUS_NOT_CONFIGURED_MODE);
}
