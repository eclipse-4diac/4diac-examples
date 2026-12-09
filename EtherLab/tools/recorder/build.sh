#!/bin/sh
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

# Builds libec_recorder.so next to this script.
#
# Usage: build.sh [ECRT_INCLUDE_DIR]
#
# ECRT_INCLUDE_DIR is the folder with ecrt.h (default /usr/include). The recorder only uses types that are the same
# in EtherLab 1.6 and 1.7, so one build works with libethercat and with libfakeethercat.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
include=${1:-/usr/include}
[ -f "$include/ecrt.h" ] || { echo "build.sh: no ecrt.h in $include" >&2; exit 1; }
${CC:-cc} -std=c11 -O2 -Wall -Wextra -shared -fPIC -I"$include" -o "$here/libec_recorder.so" \
  "$here/ec_recorder.c" -ldl -lpthread
echo "build.sh: $here/libec_recorder.so"
