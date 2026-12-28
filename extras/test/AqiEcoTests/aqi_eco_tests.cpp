// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#include <gmock/gmock.h>
#include <network_client_mock.h>
#include <simple_time.h>
#include <supla/protocol/aqi.eco.h>

#include <string>

namespace {
using testing::_;
using testing::Return;
using testing::StrEq;

class AqiEcoTests : public testing::Test {
 protected:
  SimpleTime time;
  char token[33] = "0123456789abcdef0123456789abcdef";
  char host[16] = "example.invalid";
  // AQIECO owns the client returned by the test ClientBuilder.
  NetworkClientMock *client = new testing::StrictMock<NetworkClientMock>();
  Supla::Protocol::AQIECO sender{nullptr, token, 120, host, 1};
  Supla::Channel sensor;

  void SetUp() override {
    sensor.setType(SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR);
    sender.addSensor(Supla::TEMP, &sensor);
    sender.addSensor(Supla::HUMI, &sensor);
  }
};

TEST_F(AqiEcoTests, SendsValidHumidityAfterInvalidTemperature) {
  sensor.setNewValue(-275.0, 0.0);
  std::string request;
  EXPECT_CALL(*client, connectImp(StrEq(host), 443)).WillOnce(Return(1));
  EXPECT_CALL(*client, writeImp(_, _))
      .WillRepeatedly([&](const uint8_t *data, size_t size) {
        request.append(reinterpret_cast<const char *>(data), size);
        return size;
      });
  EXPECT_CALL(*client, available()).WillRepeatedly(Return(1));
  EXPECT_CALL(*client, readImp(_, 1))
      .WillOnce(testing::DoAll(testing::SetArgPointee<0>('X'), Return(1)));
  ASSERT_TRUE(sender.sendData());
  const auto separator = request.find("\r\n\r\n");
  ASSERT_NE(separator, std::string::npos);
  const size_t length = request.size() - separator - 4;
  EXPECT_NE(request.find("Content-Length: " + std::to_string(length) +
                         "\r\n\r\n"), std::string::npos);
  StaticJsonDocument<768> report;
  ASSERT_FALSE(deserializeJson(report, request.c_str() + separator + 4));
  JsonArray readings = report["sensordatavalues"];
  ASSERT_EQ(readings.size(), 1u);
  EXPECT_EQ(readings[0]["value_type"], "BME280_humidity");
  EXPECT_EQ(readings[0]["value"], 0);
}

TEST_F(AqiEcoTests, SkipsConnectionWithoutValidReadings) {
  sensor.setNewValue(-275.0, -1.0);
  EXPECT_FALSE(sender.sendData());
  sensor.setNewValue(20.0, 50.0);
  sensor.setStateOffline();
  EXPECT_FALSE(sender.sendData());
}
}  // namespace
