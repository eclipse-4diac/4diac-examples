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
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ecsim {

  // Process data object of one EtherCAT device: bus position + PDO entry (index:subindex).
  struct EntryRef {
      uint16_t position;
      uint16_t index;
      uint8_t subIndex;
  };

  struct Wire {
      EntryRef from; // entry of an RxPdo (written by the controller)
      EntryRef to;   // entry of a TxPdo (read by the controller)
  };

  struct Constant {
      EntryRef to;
      uint64_t value;
  };

  struct Wiring {
      std::vector<Wire> wires;
      std::vector<Constant> constants;
  };

  // Format, one statement per line, '#' starts a comment:
  //   wire <pos>:<index>:<sub> <pos>:<index>:<sub>   copy an output entry to an input entry every cycle
  //   set  <pos>:<index>:<sub> <value>                hold an input entry at a value
  // Numbers are decimal or 0x hex, e.g. "wire 2:0x7030:1 1:0x6030:1".
  bool readWiring(const std::string &paPath, Wiring &paWiring, std::string &paError);

} // namespace ecsim
