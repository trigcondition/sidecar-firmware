#!/bin/bash
# core/tests/check_lfo_feature.sh DEV.o RELEASE.o: the LFOs' trial switch leaves a feature string in the object (the one
# tools/make_update.py and pi/circle/make-sd-dual.sh look for in a kernel): the dev object (SIDECAR_LFO_RYTM=1) has it, the
# release object (SIDECAR_LFO_RYTM=0) has not. The string is read from core/sidecar_features.h through tools/lfo_rytm_feature.sh.
set -euo pipefail
cd "$(dirname "$0")"
F=$(../../tools/lfo_rytm_feature.sh)
[ -n "$F" ] || { echo "check_lfo_feature: no feature string"; exit 1; }
has() { { strings -a "$1" || true; } | grep -qF -- "$F"; }
has "$1" || { echo "check_lfo_feature: FAIL: the dev object $1 lacks '$F'"; exit 1; }
! has "$2" || { echo "check_lfo_feature: FAIL: the release object $2 has '$F'"; exit 1; }
echo "check_lfo_feature: ok ('$F' in the dev object only)"
