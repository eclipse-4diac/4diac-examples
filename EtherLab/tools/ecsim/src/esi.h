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
#include <vector>

namespace ecsim {

  struct PdoEntry {
      uint16_t index;
      uint8_t subIndex;
      uint8_t bitLength;
  };

  struct Pdo {
      uint16_t index;
      bool rx; // RxPdo: written by the EtherCAT controller, read by the simulator
      std::vector<PdoEntry> entries;

      unsigned int byteLength() const;
  };

  struct DeviceLayout {
      std::string name;
      std::vector<Pdo> pdos;
  };

  // PDO layouts of EtherCAT devices from ESI files, selected the way the FORTE EtherCAT module does it:
  // first <Device> with the product code, every RxPdo/TxPdo with an Sm attribute, all entries incl. padding.
  // FORTE also keys by the vendor ID; ecsim does not, so the ESI directories must not hold two vendors' devices
  // with the same product code.
  class EsiCatalog {
    public:
      // Reads all *.xml files in the directories; returns the number of devices found.
      size_t load(const std::vector<std::string> &paDirectories);
      const DeviceLayout *find(uint32_t paProductCode) const;

    private:
      void loadFile(const std::string &paPath);

      std::map<uint32_t, DeviceLayout> mDevices;
  };

  uint32_t parseEcNumber(const char *paText);

} // namespace ecsim
