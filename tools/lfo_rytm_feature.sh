#!/bin/bash
# Prints the feature string of the LFOs' trial switch (SIDECAR_LFO_RYTM), from core/sidecar_features.h: the one place it is
# written. A build with the switch compiles it in (core/lfo.cpp); a release kernel must not carry it (tools/make_update.py,
# pi/circle/make-sd-dual.sh, core/tests/check_lfo_feature.sh).
set -euo pipefail
sed -n 's/^#define SIDECAR_LFO_RYTM_FEATURE "\([^"]*\)".*/\1/p' "$(dirname "$0")/../core/sidecar_features.h"
