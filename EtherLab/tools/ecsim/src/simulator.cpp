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
#include "simulator.h"

#include <cstring>

namespace ecsim {

  Simulator::Simulator(const EsiCatalog &paCatalog, const Wiring &paWiring, unsigned int paMaster) :
      mCatalog(paCatalog),
      mWiring(paWiring),
      mMaster(paMaster) {
  }

  Simulator::~Simulator() {
    if (mEcMaster != nullptr) {
      ecrt_release_master(mEcMaster);
    }
  }

  const Simulator::Location *Simulator::locate(const EntryRef &paRef) const {
    auto it = mLocations.find({paRef.position, paRef.index, paRef.subIndex});
    return it != mLocations.end() ? it->second.get() : nullptr;
  }

  bool Simulator::start(const Topology &paTopology, Setup &paSetup, std::string &paError) {
    mEcMaster = ecrt_request_master(mMaster);
    if (mEcMaster == nullptr) {
      paError = "ecrt_request_master failed";
      return false;
    }
    mDomain = ecrt_master_create_domain(mEcMaster);
    if (mDomain == nullptr) {
      paError = "ecrt_master_create_domain failed";
      return false;
    }

    std::vector<ec_pdo_entry_reg_t> registrations;
    for (const BusDevice &device : paTopology.devices) {
      ++paSetup.devices;
      const DeviceLayout *layout = mCatalog.find(device.productCode);
      if (layout == nullptr) {
        paSetup.unknown.push_back(device.position);
        continue;
      }
      // The controller writes RxPDOs on SM2 and reads TxPDOs on SM3; swapped here.
      auto rxPdos = std::make_unique<std::vector<ec_pdo_info_t>>();
      auto txPdos = std::make_unique<std::vector<ec_pdo_info_t>>();
      for (const Pdo &pdo : layout->pdos) {
        auto entries = std::make_unique<std::vector<ec_pdo_entry_info_t>>();
        for (const PdoEntry &entry : pdo.entries) {
          entries->push_back({entry.index, entry.subIndex, entry.bitLength});
          const Key key{device.position, entry.index, entry.subIndex};
          if (entry.index == 0 || mLocations.count(key) != 0) {
            continue;
          }
          auto location = std::make_unique<Location>(Location{0, 0, entry.bitLength});
          registrations.push_back({0, device.position, device.vendorId, device.productCode, entry.index,
                                   entry.subIndex, &location->offset, &location->bitPosition});
          mLocations.emplace(key, std::move(location));
        }
        (pdo.rx ? rxPdos : txPdos)->push_back({pdo.index, static_cast<unsigned int>(entries->size()), entries->data()});
        mEntryInfos.push_back(std::move(entries));

        if (pdo.rx) {
          auto published = paTopology.publishedRxPdoBytes.find({device.position, pdo.index});
          if (published != paTopology.publishedRxPdoBytes.end() && published->second != pdo.byteLength()) {
            paSetup.warnings.push_back("position " + std::to_string(device.position) + " PDO " +
                                       std::to_string(pdo.index) + ": controller publishes " +
                                       std::to_string(published->second) + " bytes, ESI gives " +
                                       std::to_string(pdo.byteLength()));
          }
        }
      }
      ec_sync_info_t syncs[] = {{2, EC_DIR_INPUT, static_cast<unsigned int>(rxPdos->size()),
                                 rxPdos->empty() ? nullptr : rxPdos->data(), EC_WD_DEFAULT},
                                {3, EC_DIR_OUTPUT, static_cast<unsigned int>(txPdos->size()),
                                 txPdos->empty() ? nullptr : txPdos->data(), EC_WD_DEFAULT},
                                {0xff, EC_DIR_INVALID, 0, nullptr, EC_WD_DEFAULT}};
      ec_slave_config_t *config =
          ecrt_master_slave_config(mEcMaster, 0, device.position, device.vendorId, device.productCode);
      if (config == nullptr || ecrt_slave_config_pdos(config, EC_END, syncs) != 0) {
        paError = "cannot configure device at position " + std::to_string(device.position);
        return false;
      }
      mPdoInfos.push_back(std::move(rxPdos));
      mPdoInfos.push_back(std::move(txPdos));
    }
    registrations.push_back({});
    if (ecrt_domain_reg_pdo_entry_list(mDomain, registrations.data()) != 0) {
      paError = "PDO entry registration failed";
      return false;
    }

    for (const Wire &wire : mWiring.wires) {
      const Location *from = locate(wire.from);
      const Location *to = locate(wire.to);
      if (from == nullptr || to == nullptr) {
        paSetup.warnings.push_back("wire " + formatRef(wire.from) + " -> " + formatRef(wire.to) +
                                   ": entry not in the bus configuration");
        continue;
      }
      mLinks.push_back(LinkStats{wire.from, wire.to, from->bitLength});
      mCopies.push_back({*from, *to, mLinks.size() - 1});
    }
    for (const Constant &constant : mWiring.constants) {
      if (const Location *to = locate(constant.to)) {
        mConstants.push_back({constant.to, *to, constant.value});
      } else {
        paSetup.warnings.push_back("set " + formatRef(constant.to) + ": entry not in the bus configuration");
      }
    }

    if (ecrt_master_activate(mEcMaster) != 0) {
      paError = "ecrt_master_activate failed";
      return false;
    }
    mData = ecrt_domain_data(mDomain);
    if (mData == nullptr && !mLocations.empty()) {
      paError = "no domain data";
      return false;
    }
    // Offsets are only valid after activation; refresh the copies made above.
    for (auto &copy : mCopies) {
      const LinkStats &link = mLinks[copy.link];
      copy.from = *locate(link.from);
      copy.to = *locate(link.to);
    }
    for (auto &constant : mConstants) {
      constant.location = *locate(constant.ref);
    }
    return true;
  }

  uint64_t Simulator::read(const Location &paLocation) const {
    const uint8_t *base = mData + paLocation.offset;
    uint64_t value = 0;
    if (paLocation.bitPosition == 0 && paLocation.bitLength % 8 == 0 && paLocation.bitLength <= 64) {
      std::memcpy(&value, base, paLocation.bitLength / 8); // little endian, as EtherCAT
      return value;
    }
    for (unsigned int bit = 0; bit < paLocation.bitLength && bit < 64; ++bit) {
      const unsigned int absolute = paLocation.bitPosition + bit;
      value |= static_cast<uint64_t>((base[absolute / 8] >> (absolute % 8)) & 1U) << bit;
    }
    return value;
  }

  void Simulator::write(const Location &paLocation, uint64_t paValue) {
    uint8_t *base = mData + paLocation.offset;
    if (paLocation.bitPosition == 0 && paLocation.bitLength % 8 == 0 && paLocation.bitLength <= 64) {
      std::memcpy(base, &paValue, paLocation.bitLength / 8);
      return;
    }
    for (unsigned int bit = 0; bit < paLocation.bitLength && bit < 64; ++bit) {
      const unsigned int absolute = paLocation.bitPosition + bit;
      const uint8_t mask = static_cast<uint8_t>(1U << (absolute % 8));
      if ((paValue >> bit) & 1U) {
        base[absolute / 8] |= mask;
      } else {
        base[absolute / 8] &= static_cast<uint8_t>(~mask);
      }
    }
  }

  void Simulator::cycle(int64_t paRealtimeNs) {
    ecrt_master_receive(mEcMaster);
    ecrt_domain_process(mDomain);
    if (mData != nullptr) {
      for (const Copy &copy : mCopies) {
        const uint64_t value = read(copy.from);
        write(copy.to, value);
        mLinks[copy.link].update(value, paRealtimeNs);
      }
      for (const auto &constant : mConstants) {
        write(constant.location, constant.value);
      }
    }
    ecrt_domain_queue(mDomain);
    ecrt_master_send(mEcMaster);
  }

} // namespace ecsim
