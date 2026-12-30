// SPDX-FileCopyrightText: AC SOFTWARE SP. Z O.O.
// SPDX-License-Identifier: GPL-2.0-or-later

#ifndef EXTRAS_PORTING_LINUX_SUPLA_PARSER_JSON_H_
#define EXTRAS_PORTING_LINUX_SUPLA_PARSER_JSON_H_

#include <supla/source/source.h>

#include <map>
#include <set>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>

#include "parser.h"

namespace Supla {
namespace Parser {
class Json : public Parser {
 public:
  explicit Json(Supla::Source::Source *, bool multiDocument = false);
  void addKey(const std::string &key, int index) override;
  void addOptionalKey(const std::string &key, int index) override;
  virtual ~Json();

  bool refreshSource() override;

  double getValue(const std::string &key) override;
  std::variant<int, bool, std::string> getStateValue(
      const std::string &key) override;

  bool isBasedOnIndex() override;
  bool isValid() override;
  bool isSourceValid() override;

  std::optional<NumberOrText> getNumberOrText(
      const std::string &key) const override;

 protected:
  bool hasPartialSnapshot() const override {
    return multiDocument && !documents.empty();
  }
  bool matchesConnection(const std::string &key, uint32_t id) const override;
  const nlohmann::json& valueAt(const std::string& key) const;
  std::string validateDocumentMapping(const std::string &key) const;
  std::set<std::string> optionalDocuments;
  bool sourceValid = false;
  bool multiDocument = false;
  struct ParsedDocument {
    nlohmann::json value;
    uint32_t connection;
  };
  std::map<std::string, ParsedDocument> documents;

  nlohmann::json json;
};
};  // namespace Parser
};  // namespace Supla
#endif  // EXTRAS_PORTING_LINUX_SUPLA_PARSER_JSON_H_
