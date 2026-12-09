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
#include "esi.h"

#include <tinyxml.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace ecsim {

  uint32_t parseEcNumber(const char *paText) {
    if (paText == nullptr) {
      return 0;
    }
    if (paText[0] == '#' && (paText[1] == 'x' || paText[1] == 'X')) {
      return static_cast<uint32_t>(std::strtoul(paText + 2, nullptr, 16));
    }
    return static_cast<uint32_t>(std::strtoul(paText, nullptr, 0));
  }

  unsigned int Pdo::byteLength() const {
    unsigned int bits = 0;
    for (const auto &entry : entries) {
      bits += entry.bitLength;
    }
    return (bits + 7) / 8;
  }

  namespace {
    const char *childText(const TiXmlElement *paElement, const char *paName) {
      const TiXmlElement *child = paElement->FirstChildElement(paName);
      return child != nullptr ? child->GetText() : nullptr;
    }

    void readPdos(const TiXmlElement *paDevice, const char *paTag, bool paRx, DeviceLayout &paLayout) {
      for (const TiXmlElement *pdo = paDevice->FirstChildElement(paTag); pdo != nullptr;
           pdo = pdo->NextSiblingElement(paTag)) {
        if (pdo->Attribute("Sm") == nullptr) {
          continue;
        }
        Pdo result{static_cast<uint16_t>(parseEcNumber(childText(pdo, "Index"))), paRx, {}};
        for (const TiXmlElement *entry = pdo->FirstChildElement("Entry"); entry != nullptr;
             entry = entry->NextSiblingElement("Entry")) {
          const char *subIndex = childText(entry, "SubIndex");
          result.entries.push_back({static_cast<uint16_t>(parseEcNumber(childText(entry, "Index"))),
                                    static_cast<uint8_t>(subIndex != nullptr ? parseEcNumber(subIndex) : 0),
                                    static_cast<uint8_t>(parseEcNumber(childText(entry, "BitLen")))});
        }
        paLayout.pdos.push_back(std::move(result));
      }
    }
  } // namespace

  size_t EsiCatalog::load(const std::vector<std::string> &paDirectories) {
    for (const auto &directory : paDirectories) {
      std::error_code error;
      for (const auto &file : std::filesystem::directory_iterator(directory, error)) {
        if (file.path().extension() == ".xml") {
          loadFile(file.path().string());
        }
      }
      if (error) {
        std::fprintf(stderr, "ecsim: cannot read ESI directory %s: %s\n", directory.c_str(),
                     error.message().c_str());
      }
    }
    return mDevices.size();
  }

  void EsiCatalog::loadFile(const std::string &paPath) {
    TiXmlDocument document(paPath.c_str());
    if (!document.LoadFile()) {
      std::fprintf(stderr, "ecsim: cannot parse ESI %s\n", paPath.c_str());
      return;
    }
    const TiXmlElement *descriptions = document.RootElement()->FirstChildElement("Descriptions");
    const TiXmlElement *devices = descriptions != nullptr ? descriptions->FirstChildElement("Devices") : nullptr;
    if (devices == nullptr) {
      return;
    }
    for (const TiXmlElement *device = devices->FirstChildElement("Device"); device != nullptr;
         device = device->NextSiblingElement("Device")) {
      const TiXmlElement *type = device->FirstChildElement("Type");
      if (type == nullptr || type->Attribute("ProductCode") == nullptr) {
        continue;
      }
      const uint32_t productCode = parseEcNumber(type->Attribute("ProductCode"));
      if (mDevices.count(productCode) != 0) {
        continue;
      }
      DeviceLayout layout;
      layout.name = type->GetText() != nullptr ? type->GetText() : "";
      readPdos(device, "RxPdo", true, layout);
      readPdos(device, "TxPdo", false, layout);
      mDevices.emplace(productCode, std::move(layout));
    }
  }

  const DeviceLayout *EsiCatalog::find(uint32_t paProductCode) const {
    auto it = mDevices.find(paProductCode);
    return it != mDevices.end() ? &it->second : nullptr;
  }

} // namespace ecsim
