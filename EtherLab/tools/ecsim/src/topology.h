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
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ecsim {

  struct BusDevice {
      uint16_t position;
      uint32_t vendorId;
      uint32_t productCode;
  };

  // What the controller-side process (FORTE) wrote to FAKE_EC_HOMEDIR/<master>/ when it activated:
  // <name>_slaves.json (devices) and <name>.conf (signals it publishes, i.e. its RxPDOs).
  struct Topology {
      std::vector<BusDevice> devices;
      std::map<std::pair<uint16_t, uint16_t>, unsigned int> publishedRxPdoBytes; // (position, PDO index) -> bytes
      std::string hash;
  };

  struct TopologyFiles {
      std::string slavesJson;
      std::string conf;

      // Modification stamp of both files, empty if one is missing.
      std::string stamp() const;
  };

  TopologyFiles topologyFiles(const std::string &paHomeDir, unsigned int paMaster, const std::string &paName);
  bool readTopology(const TopologyFiles &paFiles, Topology &paTopology, std::string &paError);

} // namespace ecsim
