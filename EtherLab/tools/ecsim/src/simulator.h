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

#include "esi.h"
#include "stats.h"
#include "topology.h"
#include "wiring.h"

#include <ecrt.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

namespace ecsim {

  // Field side of one FakeEtherCAT bus: configures the devices of the controller's topology with swapped sync
  // manager directions, reads the controller outputs (RxPDOs) and writes its inputs (TxPDOs) as the wiring says.
  class Simulator {
    public:
      struct Setup {
          size_t devices = 0;
          std::vector<uint16_t> unknown; // positions without ESI layout
          std::vector<std::string> warnings;
      };

      Simulator(const EsiCatalog &paCatalog, const Wiring &paWiring, unsigned int paMaster);
      ~Simulator();
      Simulator(const Simulator &) = delete;
      Simulator &operator=(const Simulator &) = delete;

      bool start(const Topology &paTopology, Setup &paSetup, std::string &paError);
      void cycle(int64_t paRealtimeNs);

      std::vector<LinkStats> &links() {
        return mLinks;
      }

    private:
      struct Location {
          unsigned int offset;
          unsigned int bitPosition;
          uint8_t bitLength;
      };
      struct Copy {
          Location from;
          Location to;
          size_t link;
      };
      struct ConstantWrite {
          EntryRef ref;
          Location location;
          uint64_t value;
      };
      using Key = std::tuple<uint16_t, uint16_t, uint8_t>;

      uint64_t read(const Location &paLocation) const;
      void write(const Location &paLocation, uint64_t paValue);
      const Location *locate(const EntryRef &paRef) const;

      const EsiCatalog &mCatalog;
      const Wiring &mWiring;
      unsigned int mMaster;
      ec_master_t *mEcMaster = nullptr;
      ec_domain_t *mDomain = nullptr;
      uint8_t *mData = nullptr;

      // ecrt keeps pointers into these until activation
      std::vector<std::unique_ptr<std::vector<ec_pdo_entry_info_t>>> mEntryInfos;
      std::vector<std::unique_ptr<std::vector<ec_pdo_info_t>>> mPdoInfos;
      std::map<Key, std::unique_ptr<Location>> mLocations;

      std::vector<Copy> mCopies;
      std::vector<ConstantWrite> mConstants;
      std::vector<LinkStats> mLinks;
  };

} // namespace ecsim
