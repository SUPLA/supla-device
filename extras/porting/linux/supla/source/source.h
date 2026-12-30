// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef EXTRAS_PORTING_LINUX_SUPLA_SOURCE_SOURCE_H_
#define EXTRAS_PORTING_LINUX_SUPLA_SOURCE_SOURCE_H_

#include <cstdint>
#include <string>
#include <vector>

namespace Supla {

namespace Source {
// A document snapshot owns its payload. received distinguishes an empty message
// from no message; fresh reflects optional source-specific expiration.
struct Document {
  std::string id;
  std::string content;
  bool received = false;
  bool fresh = true;
  uint32_t connection = 0;
};

class Source {
 public:
  virtual ~Source() {}
  virtual std::string getContent() = 0;
  // Ordinary sources expose one document named "default". Their legacy API
  // cannot distinguish missing from empty payloads; both fail JSON parsing.
  virtual std::vector<Document> getDocuments() {
    return {{"default", getContent(), true, true}};
  }
  virtual std::vector<std::string> getDocumentIds() const {
    return {"default"};
  }
  // Connection that supplied the payload, independent of parser refresh time.
  virtual uint32_t currentConnection() const { return 0; }
  virtual uint32_t lastContentConnection() const { return 0; }
  virtual bool isConnected() { return true; }
  // True if the last read returned a fallback after a failed source read.
  virtual bool lastReadUsedFallback() const { return false; }
};
};  // namespace Source
};  // namespace Supla

#endif  // EXTRAS_PORTING_LINUX_SUPLA_SOURCE_SOURCE_H_
