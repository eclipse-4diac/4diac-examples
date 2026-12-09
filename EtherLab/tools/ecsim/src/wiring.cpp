/*******************************************************************************
 * Copyright (c) 2026 MSR Software GmbH
 *
 * This program and the accompanying materials are made available under the
 * terms of the Eclipse Public License 2.0 which is available at
 * http://www.eclipse.org/legal/epl-2.0.
 *
 * SPDX-License-Identifier: EPL-2.0 AND CC0-1.0
 *
 * AI Disclosure: This file was largely generated with Anthropic Claude.
 * The AI-generated portions are made available under CC0-1.0.
 *
 * Contributors:
 *   Moritz Pflaum - initial implementation
 *******************************************************************************/
#include "wiring.h"

#include <cstdlib>
#include <fstream>
#include <sstream>

namespace ecsim {

  namespace {
    bool parseNumber(const std::string &paText, uint64_t &paValue) {
      char *end = nullptr;
      paValue = std::strtoull(paText.c_str(), &end, 0);
      return end != paText.c_str() && *end == '\0';
    }

    bool parseRef(const std::string &paText, EntryRef &paRef) {
      const size_t first = paText.find(':');
      const size_t second = paText.find(':', first == std::string::npos ? first : first + 1);
      uint64_t position = 0;
      uint64_t index = 0;
      uint64_t subIndex = 0;
      if (first == std::string::npos || second == std::string::npos || !parseNumber(paText.substr(0, first), position) ||
          !parseNumber(paText.substr(first + 1, second - first - 1), index) ||
          !parseNumber(paText.substr(second + 1), subIndex) || position > 0xffff || index > 0xffff ||
          subIndex > 0xff) {
        return false;
      }
      paRef = {static_cast<uint16_t>(position), static_cast<uint16_t>(index), static_cast<uint8_t>(subIndex)};
      return true;
    }
  } // namespace

  bool readWiring(const std::string &paPath, Wiring &paWiring, std::string &paError) {
    std::ifstream in(paPath);
    if (!in) {
      paError = "cannot open " + paPath;
      return false;
    }
    unsigned int lineNo = 0;
    for (std::string line; std::getline(in, line);) {
      ++lineNo;
      line = line.substr(0, line.find('#'));
      std::istringstream words(line);
      std::string keyword;
      std::string first;
      std::string second;
      if (!(words >> keyword)) {
        continue;
      }
      words >> first >> second;
      bool ok = false;
      if (keyword == "wire") {
        Wire wire{};
        ok = parseRef(first, wire.from) && parseRef(second, wire.to);
        if (ok) {
          paWiring.wires.push_back(wire);
        }
      } else if (keyword == "set") {
        Constant constant{};
        ok = parseRef(first, constant.to) && parseNumber(second, constant.value);
        if (ok) {
          paWiring.constants.push_back(constant);
        }
      }
      if (!ok) {
        paError = paPath + ":" + std::to_string(lineNo) + ": cannot parse '" + line + "'";
        return false;
      }
    }
    return true;
  }

} // namespace ecsim
