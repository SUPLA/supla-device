// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SRC_SUPLA_CHANNELS_SERVER_STREAM_H_
#define SRC_SUPLA_CHANNELS_SERVER_STREAM_H_
#ifndef ARDUINO_ARCH_AVR

#include <supla/channels/remote_channel_manager.h>

namespace Supla {
namespace ServerStream {
// Call from the device loop or setup, including before begin(). Success
// records local demand only. Repeated calls share one direct subscription.
bool subscribe(uint32_t channelId);
bool isSubscribed(uint32_t channelId);
// Local release only. Server delivery may continue until disconnect.
// Independent ServerRemoteChannel handles retain their own demand.
void unsubscribe(uint32_t channelId);
ChannelAccessStatus accessStatus(uint32_t channelId);
// Borrowed view. Read immediately, before iterate() or changing demand.
ChannelState state(uint32_t channelId);

// One callback for all direct subscriptions. Updates (including loss of
// availability) coalesce per channel until dispatch. nullptr disables it.
using UpdateCallback = void (*)(uint32_t channelId);
void onUpdate(UpdateCallback callback);

namespace detail {
void reconcile(Device::RemoteChannelManager *manager, bool enable = true);
void notify(uint32_t channelId);
void dispatch();
}  // namespace detail
}  // namespace ServerStream
}  // namespace Supla
#endif
#endif  // SRC_SUPLA_CHANNELS_SERVER_STREAM_H_
