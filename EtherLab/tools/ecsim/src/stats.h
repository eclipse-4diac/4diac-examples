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

#include "wiring.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ecsim {

  // Statistics of one wire. A change is a new value read from the controller output.
  struct LinkStats {
      EntryRef from;
      EntryRef to;
      uint8_t bitLength;
      uint64_t changes = 0;
      uint64_t lastValue = 0;
      int64_t lastChangeNs = -1;
      int64_t maxGapNs = 0;

      void update(uint64_t paValue, int64_t paNowNs);
  };

  struct CycleStats {
      uint64_t cycles = 0;
      uint64_t lateCycles = 0; // cycle started more than half a period late
      int64_t maxLatenessNs = 0;
      int64_t workSumNs = 0;
      int64_t workMaxNs = 0;

      void update(int64_t paLatenessNs, int64_t paWorkNs, int64_t paPeriodNs);
  };

  struct StatsHeader {
      unsigned int generation;
      std::string topology;
      unsigned int periodUs;
      int64_t windowStartNs; // CLOCK_REALTIME
      int64_t windowEndNs;
      size_t devices;
      size_t unknownDevices;
  };

  // Writes the statistics as JSON (fields: ../README.md); paWithLinks adds one object per wire.
  bool writeStatsJson(const std::string &paPath,
                      const StatsHeader &paHeader,
                      const CycleStats &paCycles,
                      const std::vector<LinkStats> &paLinks,
                      bool paWithLinks);

  std::string formatRef(const EntryRef &paRef);

} // namespace ecsim
