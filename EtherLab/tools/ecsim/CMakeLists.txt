#*******************************************************************************
# Copyright (c) 2026 MSR Software GmbH
#
# This program and the accompanying materials are made available under the
# terms of the Eclipse Public License 2.0 which is available at
# http://www.eclipse.org/legal/epl-2.0.
#
# SPDX-License-Identifier: EPL-2.0 AND CC0-1.0
#
# AI Disclosure: This file was largely generated with Anthropic Claude.
# The AI-generated portions are made available under CC0-1.0.
#
# Contributors:
#   Moritz Pflaum - initial implementation
#*******************************************************************************
cmake_minimum_required(VERSION 3.16)
project(ecsim LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# libfakeethercat 1.6.x cannot register PDO entries by position, which FORTE does; use 1.7 (README.md).
set(ETHERLAB_PREFIX "/opt/etherlab-1.7" CACHE PATH "Install prefix of EtherLab 1.7 with libfakeethercat")
find_library(FAKEETHERCAT_LIB NAMES libfakeethercat.so.1 fakeethercat HINTS "${ETHERLAB_PREFIX}/lib" REQUIRED)
find_path(ECRT_INCLUDE_DIR ecrt.h HINTS "${ETHERLAB_PREFIX}/include" REQUIRED)
find_library(TINYXML_LIB tinyxml REQUIRED)
find_package(Threads REQUIRED)
find_path(TINYXML_INCLUDE_DIR tinyxml.h REQUIRED)

# EtherLab 1.6.x ships libfakeethercat.so.1.2.x, 1.7 ships .so.1.3.x.
file(REAL_PATH "${FAKEETHERCAT_LIB}" fakeEthercatReal)
if(fakeEthercatReal MATCHES "\\.so\\.1\\.([0-9]+)\\.")
  if(CMAKE_MATCH_1 LESS 3)
    message(FATAL_ERROR "${fakeEthercatReal} is from EtherLab 1.6; ecsim needs libfakeethercat of EtherLab 1.7 "
                        "(set ETHERLAB_PREFIX)")
  endif()
else()
  message(WARNING "Cannot tell the version of ${fakeEthercatReal}; ecsim needs libfakeethercat of EtherLab 1.7")
endif()
message(STATUS "ecsim: using ${fakeEthercatReal}")

add_executable(ecsim
  src/main.cpp
  src/esi.cpp
  src/topology.cpp
  src/wiring.cpp
  src/simulator.cpp
  src/stats.cpp)
target_include_directories(ecsim PRIVATE ${ECRT_INCLUDE_DIR} ${TINYXML_INCLUDE_DIR})
target_compile_options(ecsim PRIVATE -Wall -Wextra -Wpedantic)
target_link_libraries(ecsim PRIVATE ${FAKEETHERCAT_LIB} ${TINYXML_LIB} Threads::Threads)
