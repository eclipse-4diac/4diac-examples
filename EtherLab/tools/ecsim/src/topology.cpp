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
#include "topology.h"

#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <regex>
#include <sstream>

namespace ecsim {

  TopologyFiles topologyFiles(const std::string &paHomeDir, unsigned int paMaster, const std::string &paName) {
    const std::string dir = paHomeDir + "/" + std::to_string(paMaster) + "/";
    return {dir + paName + "_slaves.json", dir + paName + ".conf"};
  }

  std::string TopologyFiles::stamp() const {
    struct stat a {};
    struct stat b {};
    if (stat(slavesJson.c_str(), &a) != 0 || stat(conf.c_str(), &b) != 0) {
      return {};
    }
    std::ostringstream out;
    out << a.st_mtim.tv_sec << '.' << a.st_mtim.tv_nsec << ':' << a.st_size << '/' << b.st_mtim.tv_sec << '.'
        << b.st_mtim.tv_nsec << ':' << b.st_size;
    return out.str();
  }

  namespace {
    bool readFile(const std::string &paPath, std::string &paContent) {
      std::ifstream in(paPath, std::ios::binary);
      if (!in) {
        return false;
      }
      std::ostringstream buffer;
      buffer << in.rdbuf();
      paContent = buffer.str();
      return true;
    }
  } // namespace

  bool readTopology(const TopologyFiles &paFiles, Topology &paTopology, std::string &paError) {
    std::string slaves;
    std::string conf;
    if (!readFile(paFiles.slavesJson, slaves) || !readFile(paFiles.conf, conf)) {
      paError = "missing " + paFiles.slavesJson + " or " + paFiles.conf;
      return false;
    }
    paTopology = {};

    // The files are written by libfakeethercat with a fixed layout; a line-based parse is enough.
    static const std::regex positionLine(R"re(^\s*"(0x[0-9A-Fa-f]+)":\s*\{)re");
    static const std::regex vendorLine(R"re(^\s*"vendor_id":\s*(\d+))re");
    static const std::regex productLine(R"re(^\s*"product_id":\s*(\d+))re");
    std::istringstream slavesIn(slaves);
    BusDevice current{0, 0, 0};
    bool inDevice = false;
    for (std::string line; std::getline(slavesIn, line);) {
      std::smatch match;
      if (std::regex_search(line, match, positionLine) && line.find("slaves") == std::string::npos) {
        current = {static_cast<uint16_t>(std::strtoul(match[1].str().c_str(), nullptr, 16)), 0, 0};
        inDevice = true;
      } else if (inDevice && std::regex_search(line, match, vendorLine)) {
        current.vendorId = static_cast<uint32_t>(std::strtoul(match[1].str().c_str(), nullptr, 10));
      } else if (inDevice && std::regex_search(line, match, productLine)) {
        current.productCode = static_cast<uint32_t>(std::strtoul(match[1].str().c_str(), nullptr, 10));
        paTopology.devices.push_back(current);
        inDevice = false;
      }
    }

    static const std::regex signalLine(R"re(Name:\s*"/FakeEtherCAT/\d+/([0-9A-Fa-f]{8})/([0-9A-Fa-f]{4})")re");
    static const std::regex lengthLine(R"re(^\s*Length:\s*(\d+))re");
    std::istringstream confIn(conf);
    std::pair<uint16_t, uint16_t> key{0, 0};
    bool haveSignal = false;
    for (std::string line; std::getline(confIn, line);) {
      std::smatch match;
      if (std::regex_search(line, match, signalLine)) {
        key = {static_cast<uint16_t>(std::strtoul(match[1].str().c_str(), nullptr, 16)),
               static_cast<uint16_t>(std::strtoul(match[2].str().c_str(), nullptr, 16))};
        haveSignal = true;
      } else if (haveSignal && std::regex_search(line, match, lengthLine)) {
        paTopology.publishedRxPdoBytes[key] = static_cast<unsigned int>(std::strtoul(match[1].str().c_str(), nullptr, 10));
        haveSignal = false;
      }
    }

    char hash[17];
    std::snprintf(hash, sizeof(hash), "%016zx", std::hash<std::string>{}(slaves + '\n' + conf));
    paTopology.hash = hash;
    return true;
  }

} // namespace ecsim
