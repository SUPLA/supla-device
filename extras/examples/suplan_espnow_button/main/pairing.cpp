// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 AC SOFTWARE SP. Z O.O.

#include "pairing.h"

#include <string.h>
#include <supla/crypto.h>

namespace ButtonPair {
namespace {

using Supla::Crypto::constantTimeEqual;
using Supla::Crypto::hmacSha256;

constexpr uint8_t kMarker[] = {'S', 'P', 1};
constexpr size_t kHeader = sizeof(kMarker) + 1 + kTranscriptSize;
constexpr size_t kAuthenticatedSize = kHeader + kKeySize;

void encodeTranscript(const Transcript &exchange, uint8_t *data) {
  memcpy(data, exchange.source, kMacSize);
  memcpy(data + kMacSize, exchange.destination, kMacSize);
  memcpy(data + 2 * kMacSize, exchange.initiator, kNonceSize);
  memcpy(data + 2 * kMacSize + kNonceSize, exchange.responder, kNonceSize);
}

bool derive(const uint8_t *secret, const Transcript &exchange,
            uint8_t purpose, uint8_t *key) {
  uint8_t input[kHeader] = {'S', 'P', 1, purpose};
  encodeTranscript(exchange, input + 4);
  return hmacSha256(secret, kKeySize, input, sizeof(input), key);
}

}  // namespace

bool hasMarker(const uint8_t *frame, size_t size) {
  return size >= sizeof(kMarker) && !memcmp(frame, kMarker, sizeof(kMarker));
}

bool deriveCredential(const uint8_t *secret, const Transcript &exchange,
                      uint8_t *pairKey) {
  return derive(secret, exchange, 0x81, pairKey);
}

bool same(const Transcript &left, const Transcript &right) {
  uint8_t a[kTranscriptSize];
  uint8_t b[kTranscriptSize];
  encodeTranscript(left, a);
  encodeTranscript(right, b);
  return !memcmp(a, b, sizeof(a));
}

size_t encode(Supla::SupLan::CryptoPort &crypto, const uint8_t *secret,
              Type type, const Transcript &exchange, const uint8_t *peerKey,
              uint8_t *frame) {
  memcpy(frame, kMarker, sizeof(kMarker));
  frame[3] = type;
  encodeTranscript(exchange, frame + 4);
  if (type != Commit) {
    return hmacSha256(secret, kKeySize, frame, kHeader, frame + kHeader)
        ? kAuthenticatedSize : 0;
  }
  // This key is unique to the two fresh nonces and station MACs. A commit
  // retry reuses the same transcript and plaintext. The key has no other use.
  uint8_t key[kKeySize];
  Supla::Crypto::ScopedWipe<decltype(key)> wipe(key);
  const uint8_t nonce[12] = {};
  return derive(secret, exchange, 0x80, key) &&
      crypto.aes128CcmEncrypt(key, nonce, frame, kHeader, peerKey, kKeySize,
                              frame + kHeader, frame + kHeader + kKeySize)
      ? kMaxFrame : 0;
}

bool decode(Supla::SupLan::CryptoPort &crypto, const uint8_t *secret,
            const uint8_t *frame, size_t size, Type &type,
            Transcript &exchange, uint8_t *peerKey) {
  if (size < kHeader || !hasMarker(frame, size) ||
      frame[3] < Request || frame[3] > Stored) return false;

  type = static_cast<Type>(frame[3]);
  if (size != (type == Commit ? kMaxFrame : kAuthenticatedSize)) return false;
  memcpy(exchange.source, frame + 4, kMacSize);
  memcpy(exchange.destination, frame + 4 + kMacSize, kMacSize);
  memcpy(exchange.initiator, frame + 4 + 2 * kMacSize, kNonceSize);
  memcpy(exchange.responder, frame + 4 + 2 * kMacSize + kNonceSize, kNonceSize);

  uint8_t key[kKeySize];
  Supla::Crypto::ScopedWipe<decltype(key)> wipe(key);
  if (type != Commit) {
    return hmacSha256(secret, kKeySize, frame, kHeader, key) &&
        constantTimeEqual(key, frame + kHeader, sizeof(key));
  }
  const uint8_t nonce[12] = {};
  return derive(secret, exchange, 0x80, key) &&
      crypto.aes128CcmDecrypt(key, nonce, frame, kHeader, frame + kHeader,
                              kKeySize, frame + kHeader + kKeySize, peerKey);
}

}  // namespace ButtonPair
