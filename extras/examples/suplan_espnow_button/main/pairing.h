// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 AC SOFTWARE SP. Z O.O.

#pragma once

#include <suplan/suplan_ports.h>

namespace ButtonPair {

constexpr size_t kMacSize = 6;
constexpr size_t kNonceSize = 16;
constexpr size_t kTranscriptSize = 2 * (kMacSize + kNonceSize);
constexpr size_t kKeySize = 32;
constexpr size_t kMaxFrame = 4 + kTranscriptSize + kKeySize + 16;

enum Type : uint8_t { Request = 1, Challenge, Commit, Stored };

struct Transcript {
  uint8_t source[kMacSize];
  uint8_t destination[kMacSize];
  uint8_t initiator[kNonceSize];
  uint8_t responder[kNonceSize];
};

bool hasMarker(const uint8_t *frame, size_t size);
size_t encode(Supla::SupLan::CryptoPort &crypto, const uint8_t *secret,
              Type type, const Transcript &exchange, const uint8_t *peerKey,
              uint8_t *frame);
bool decode(Supla::SupLan::CryptoPort &crypto, const uint8_t *secret,
            const uint8_t *frame, size_t size, Type &type,
            Transcript &exchange, uint8_t *peerKey);
bool deriveCredential(const uint8_t *secret, const Transcript &exchange,
                      uint8_t *pairKey);
bool same(const Transcript &left, const Transcript &right);

}  // namespace ButtonPair
