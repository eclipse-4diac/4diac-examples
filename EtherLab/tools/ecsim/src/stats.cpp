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
#include "stats.h"

#include <cinttypes>
#include <cstdio>

namespace ecsim {

  void LinkStats::update(uint64_t paValue, int64_t paNowNs) {
    if (changes != 0 && paValue == lastValue) {
      return;
    }
    if (changes != 0 && paNowNs - lastChangeNs > maxGapNs) {
      maxGapNs = paNowNs - lastChangeNs;
    }
    ++changes;
    lastValue = paValue;
    lastChangeNs = paNowNs;
  }

  void CycleStats::update(int64_t paLatenessNs, int64_t paWorkNs, int64_t paPeriodNs) {
    ++cycles;
    if (paLatenessNs > paPeriodNs / 2) {
      ++lateCycles;
    }
    if (paLatenessNs > maxLatenessNs) {
      maxLatenessNs = paLatenessNs;
    }
    workSumNs += paWorkNs;
    if (paWorkNs > workMaxNs) {
      workMaxNs = paWorkNs;
    }
  }

  std::string formatRef(const EntryRef &paRef) {
    char text[32];
    std::snprintf(text, sizeof(text), "%u:0x%04X:%u", paRef.position, paRef.index, paRef.subIndex);
    return text;
  }

  bool writeStatsJson(const std::string &paPath,
                      const StatsHeader &paHeader,
                      const CycleStats &paCycles,
                      const std::vector<LinkStats> &paLinks,
                      bool paWithLinks) {
    const std::string tmp = paPath + ".tmp";
    std::FILE *out = std::fopen(tmp.c_str(), "w");
    if (out == nullptr) {
      return false;
    }
    uint64_t changes = 0;
    size_t silent = 0;
    for (const auto &link : paLinks) {
      changes += link.changes;
      silent += link.changes == 0 ? 1 : 0;
    }
    std::fprintf(out,
                 "{\n  \"schema\": \"ecsim-stats/2\",\n  \"generation\": %u,\n  \"topology\": \"%s\",\n"
                 "  \"period_us\": %u,\n  \"window_start_ns\": %" PRId64 ",\n  \"window_end_ns\": %" PRId64 ",\n"
                 "  \"devices\": %zu,\n  \"unknown_devices\": %zu,\n",
                 paHeader.generation, paHeader.topology.c_str(), paHeader.periodUs, paHeader.windowStartNs,
                 paHeader.windowEndNs, paHeader.devices, paHeader.unknownDevices);
    std::fprintf(out,
                 "  \"cycles\": %" PRIu64 ",\n  \"late_cycles\": %" PRIu64 ",\n  \"max_lateness_us\": %.1f,\n"
                 "  \"work_avg_us\": %.1f,\n  \"work_max_us\": %.1f,\n"
                 "  \"links\": %zu,\n  \"links_without_change\": %zu,\n  \"changes\": %" PRIu64,
                 paCycles.cycles, paCycles.lateCycles, paCycles.maxLatenessNs / 1e3,
                 paCycles.cycles != 0 ? paCycles.workSumNs / 1e3 / static_cast<double>(paCycles.cycles) : 0.0,
                 paCycles.workMaxNs / 1e3, paLinks.size(), silent, changes);
    if (paWithLinks) {
      std::fprintf(out, ",\n  \"link_stats\": [");
      for (size_t i = 0; i < paLinks.size(); ++i) {
        const auto &link = paLinks[i];
        std::fprintf(out,
                     "%s\n    {\"from\": \"%s\", \"to\": \"%s\", \"bits\": %u, \"changes\": %" PRIu64
                     ", \"max_gap_us\": %.1f, \"last\": %" PRIu64 "}",
                     i != 0 ? "," : "", formatRef(link.from).c_str(), formatRef(link.to).c_str(), link.bitLength,
                     link.changes, link.maxGapNs / 1e3, link.lastValue);
      }
      std::fprintf(out, "\n  ]");
    }
    std::fprintf(out, "\n}\n");
    const bool ok = std::fclose(out) == 0;
    return ok && std::rename(tmp.c_str(), paPath.c_str()) == 0;
  }

} // namespace ecsim
