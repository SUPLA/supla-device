// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright 2026 AC SOFTWARE SP. Z O.O.

#include <gtest/gtest.h>
#include <suplan_crypto_openssl.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <numeric>

#include "pairing.h"

namespace {

namespace Pair = ButtonPair;

template <size_t N>
std::array<uint8_t, (N - 1) / 2> bytes(const char (&hex)[N]) {
  std::array<uint8_t, (N - 1) / 2> result;
  for (size_t i = 0; i < result.size(); ++i) {
    const char pair[] = {hex[2 * i], hex[2 * i + 1], 0};
    result[i] = strtoul(pair, nullptr, 16);
  }
  return result;
}

class SupLanEspNowPairing : public ::testing::Test {
 protected:
  void SetUp() override {
    std::iota(secret.begin(), secret.end(), 0);
    std::iota(peerKey.begin(), peerKey.end(), 32);
    std::iota(transcript.source, transcript.source + 6, 1);
    std::iota(transcript.destination, transcript.destination + 6, 7);
    std::iota(transcript.initiator, transcript.initiator + 16, 13);
    std::iota(transcript.responder, transcript.responder + 16, 29);
  }

  Supla::SupLan::OpenSslCryptoPort crypto;
  std::array<uint8_t, 32> secret;
  std::array<uint8_t, 32> peerKey;
  std::array<uint8_t, 32> decoded;
  std::array<uint8_t, Pair::kMaxFrame> frame;
  Pair::Transcript transcript;
  Pair::Transcript received;
  Pair::Type type;
};

TEST_F(SupLanEspNowPairing, ByteExactChallengeCommitAndOwnershipCredential) {
  const auto challenge = bytes(
      "535001020102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d"
      "1e1f202122232425262728292a2b2c945aeaaa6d4f00baf403b7aa412b308d370"
      "51420211a95349858188e48eac026");
  const auto commit = bytes(
      "535001030102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d"
      "1e1f202122232425262728292a2b2ce1175b593db41b66cd3a6b9f3dbf754d8c"
      "25c8d5af2c1ff4301b6c486d7b1880cd338c0424b4c9659e7ff3e266ac10ed");
  const auto credential = bytes(
      "236e39d7df9c07be948dd9c9f7c84a25e885b244a42cd26cc1b068000bd33feb");
  const auto length = Pair::encode(crypto, secret.data(), Pair::Challenge,
                                   transcript, nullptr, frame.data());
  ASSERT_EQ(length, challenge.size());
  EXPECT_TRUE(std::equal(challenge.begin(), challenge.end(), frame.begin()));
  ASSERT_TRUE(Pair::decode(crypto, secret.data(), challenge.data(), length,
                           type, received, decoded.data()));
  EXPECT_EQ(type, Pair::Challenge);
  EXPECT_TRUE(Pair::same(transcript, received));

  ASSERT_EQ(Pair::encode(crypto, secret.data(), Pair::Commit, transcript,
                         peerKey.data(), frame.data()), frame.size());
  EXPECT_EQ(frame, commit);
  ASSERT_TRUE(Pair::decode(crypto, secret.data(), commit.data(), commit.size(),
                           type, received, decoded.data()));
  EXPECT_EQ(type, Pair::Commit);
  EXPECT_TRUE(Pair::same(transcript, received));
  EXPECT_EQ(peerKey, decoded);
  ASSERT_TRUE(Pair::deriveCredential(secret.data(), transcript,
                                      decoded.data()));
  EXPECT_EQ(credential, decoded);
}

TEST_F(SupLanEspNowPairing, RejectsWrongSecretModifiedFramesAndTruncation) {
  auto wrongSecret = secret;
  wrongSecret.front() ^= 1;
  for (const auto message : {Pair::Request, Pair::Challenge, Pair::Commit,
                              Pair::Stored}) {
    const auto length = Pair::encode(crypto, secret.data(), message,
                                     transcript, peerKey.data(), frame.data());
    ASSERT_GT(length, 0U);
    ASSERT_TRUE(Pair::decode(crypto, secret.data(), frame.data(), length,
                             type, received, decoded.data()));
    EXPECT_EQ(type, message);
    EXPECT_FALSE(Pair::decode(crypto, wrongSecret.data(), frame.data(), length,
                              type, received, decoded.data()));
    EXPECT_FALSE(Pair::decode(crypto, secret.data(), frame.data(), length - 1,
                              type, received, decoded.data()));
    for (size_t i = 0; i < length; ++i) {
      frame[i] ^= 1;
      EXPECT_FALSE(Pair::decode(crypto, secret.data(), frame.data(), length,
                                type, received, decoded.data())) << i;
      frame[i] ^= 1;
    }
  }
}

}  // namespace
