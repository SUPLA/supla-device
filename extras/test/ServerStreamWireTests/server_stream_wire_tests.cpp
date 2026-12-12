// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#include <gtest/gtest.h>
#include <supla-common/srpc.h>
#include <supla/suplan/resource_binding_manager.h>
#include <algorithm>
#include <cstring>
#include <vector>
// Logging sink only; frame decoding uses the actual shared implementation.
extern "C" void supla_vlog(int, const char *) {}
namespace {
struct Wire {
  std::vector<char> bytes;
  bool accepted = false;
  int calls = 0;
  unsigned int callId = 0;
  TSD_SuplaRemoteChannelState state = {};
  TSD_SuplaSetSuplanResourceBindings bindings = {};
  static int read(void *out, int count, void *context) {
    auto self = static_cast<Wire *>(context);
    const auto size = std::min(self->bytes.size(), static_cast<size_t>(count));
    memcpy(out, self->bytes.data(), size);
    self->bytes.erase(self->bytes.begin(), self->bytes.begin() + size);
    return size;
  }
  static int write(void *, int count, void *) { return count; }
  static void received(void *parser, unsigned int, unsigned int, void *context,
                        unsigned char) {
    auto self = static_cast<Wire *>(context);
    ++self->calls;
    TsrpcReceivedData data = {};
    self->accepted = srpc_getdata(parser, &data, 0) == SUPLA_RESULT_TRUE;
    self->callId = data.call_id;
    if (self->accepted && data.call_id == SUPLA_SD_CALL_REMOTE_CHANNEL_STATE) {
      ASSERT_NE(data.data.sd_remote_channel_state, nullptr);
      self->state = *data.data.sd_remote_channel_state;
    }
    if (self->accepted &&
        data.call_id == SUPLA_SD_CALL_SET_SUPLAN_RESOURCE_BINDINGS) {
      Supla::Device::ResourceBindingSnapshot view(
          data.data.sd_set_suplan_resource_bindings);
      EXPECT_EQ(view.context().SourceNodeId, 101u);
      EXPECT_EQ(view.aclRevision(), 2u);
      EXPECT_EQ(view.changeRevision(), 0x100000003ULL);
      EXPECT_EQ(view.count(), self->bindings.BindingCount);
      if (view.count()) {
        const auto last = view.binding(view.count() - 1);
        EXPECT_EQ(last.SourceChannelId, 1001u);
        EXPECT_EQ(last.TargetChannelId, 604u);
      }
    }
    srpc_rd_free(&data);
  }
  void run(size_t size, unsigned char version = SUPLA_SUPLAN_MIN_PROTO_VERSION,
           unsigned int call = SUPLA_SD_CALL_REMOTE_CHANNEL_STATE,
           unsigned char packetVersion = SUPLA_SUPLAN_MIN_PROTO_VERSION) {
    TSuplaDataPacket packet = {};
    memcpy(packet.tag, "SUPLA", SUPLA_TAG_SIZE);
    packet.version = packetVersion;
    packet.rr_id = 1;
    packet.call_id = call;
    packet.data_size = size;
    TSD_SuplaRemoteChannelState value = {};
    value.ChannelId = 1001;
    value.Channel.Number = 0xff;
    value.Channel.Type = SUPLA_CHANNELTYPE_THERMOMETER;
    value.Channel.Default = SUPLA_CHANNELFNC_THERMOMETER;
    if (call == SUPLA_SD_CALL_SET_SUPLAN_RESOURCE_BINDINGS) {
      memcpy(packet.data, &bindings, size);
    } else {
      memcpy(packet.data, &value, std::min(size, sizeof(value)));
    }
    const size_t length = sizeof(packet) - SUPLA_MAX_DATA_SIZE + size;
    auto start = reinterpret_cast<char *>(&packet);
    bytes.assign(start, start + length);
    bytes.insert(bytes.end(), {'S', 'U', 'P', 'L', 'A'});
    TsrpcParams params = {};
    params.data_read = read;
    params.data_write = write;
    params.on_remote_call_received = received;
    params.user_params = this;
    auto parser = srpc_init(&params);
    ASSERT_NE(parser, nullptr);
    srpc_set_proto_version(parser, version);
    EXPECT_EQ(srpc_iterate(parser), SUPLA_RESULT_TRUE);
    srpc_free(parser);
  }
};
TEST(SupLanBindingWire, ParserRequiresExactlyTheDeclaredEntries) {
  constexpr auto header =
      offsetof(TSD_SuplaSetSuplanResourceBindings, Bindings);
  for (int count : {0, 1, 2, SUPLA_SUPLAN_MAX_BINDINGS}) {
    Wire wire;
    wire.bindings.PeerContext.SourceNodeId = 101;
    wire.bindings.AclRevision = 2;
    wire.bindings.ChangeRevision = 0x100000003ULL;
    wire.bindings.BindingCount = count;
    if (count) wire.bindings.Bindings[count - 1] = {1001, 604};
    const auto size = header + count * sizeof(TSuplaSuplanResourceBinding);
    const auto parse = [&](size_t length) {
      wire.run(length, SUPLA_SUPLAN_MIN_PROTO_VERSION,
               SUPLA_SD_CALL_SET_SUPLAN_RESOURCE_BINDINGS);
      return wire.accepted;
    };
    EXPECT_TRUE(parse(size));
    EXPECT_FALSE(parse(size - 1));
    if (size < sizeof(wire.bindings)) EXPECT_FALSE(parse(size + 1));
  }
}
TEST(ServerStreamWire, ActualSrpcParserAcceptsExact40BytePayload) {
  Wire wire;
  wire.run(40);
  ASSERT_EQ(wire.calls, 1);
  ASSERT_TRUE(wire.accepted);
  EXPECT_EQ(wire.callId, SUPLA_SD_CALL_REMOTE_CHANNEL_STATE);
  EXPECT_EQ(wire.state.ChannelId, 1001);
  EXPECT_EQ(wire.state.Channel.Number, 0xff);
}
TEST(ServerStreamWire, SupLanRequiresMinimumVersionOnBothEnds) {
  Wire wire;
  constexpr auto supLanVersion = SUPLA_SUPLAN_MIN_PROTO_VERSION;
  wire.run(sizeof(TSD_SuplaRemoteChannelState), supLanVersion - 1);
  EXPECT_FALSE(wire.accepted);
  wire.run(sizeof(TSD_SuplaRemoteChannelState), supLanVersion,
           SUPLA_SD_CALL_REMOTE_CHANNEL_STATE, supLanVersion - 1);
  EXPECT_FALSE(wire.accepted);
  EXPECT_EQ(wire.calls, 2);
}
TEST(ServerStreamWire, NewerPacketsCanCarryLegacyCalls) {
  Wire wire;
  wire.run(0, 29, SUPLA_SD_CALL_DEVICE_SYNC_DONE);
  EXPECT_TRUE(wire.accepted);
  EXPECT_EQ(wire.callId, SUPLA_SD_CALL_DEVICE_SYNC_DONE);
  wire.run(sizeof(TSD_ChannelConfigFinished), 28,
           SUPLA_SD_CALL_CHANNEL_CONFIG_FINISHED);
  EXPECT_TRUE(wire.accepted);
  EXPECT_EQ(wire.callId, SUPLA_SD_CALL_CHANNEL_CONFIG_FINISHED);
  EXPECT_EQ(wire.calls, 2);
}
TEST(ServerStreamWire, ActualSrpcParserRejectsTruncatedAndOversizedPayload) {
  for (size_t size : {0, 1, 39, 41, 80}) {
    Wire wire;
    wire.run(size);
    ASSERT_EQ(wire.calls, 1);
    EXPECT_FALSE(wire.accepted) << size;
  }
}
}  // namespace
