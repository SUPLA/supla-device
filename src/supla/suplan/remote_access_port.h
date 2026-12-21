// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later
#ifndef SRC_SUPLA_SUPLAN_REMOTE_ACCESS_PORT_H_
#define SRC_SUPLA_SUPLAN_REMOTE_ACCESS_PORT_H_
#include <supla-common/proto.h>
namespace Supla {
struct RemoteChannelKey;
namespace Device {
class RemoteChannelManager;
class RemoteAccessPort {
 public:
  virtual ~RemoteAccessPort() = default;
  virtual bool prepareBackend(uint8_t, RemoteChannelManager *) {
    return false;
  }
  virtual bool ensure(const TDS_SuplaEnsureResourceAccess &) { return false; }
  // ENSURE_RESULT has no resource/correlation ID. Cancellation must drain or
  // quarantine the old wire reply before another request can be admitted.
  // SuplaSrpc preserves its pending-response tombstone until reply/disconnect.
  virtual void cancelEnsure() {}
#ifdef __linux__
  // Diagnostics only. Do not reenter the manager from the receive path.
  virtual void onRemoteSnapshot(const RemoteChannelKey &, uint32_t) {}
#endif
};
}  // namespace Device
}  // namespace Supla
#endif  // SRC_SUPLA_SUPLAN_REMOTE_ACCESS_PORT_H_
