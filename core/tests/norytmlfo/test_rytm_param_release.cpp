// core/tests/norytmlfo/test_rytm_param_release.cpp - the Rytm parameter tests as a release has the core (SIDECAR_LFO_RYTM 0,
// core/sidecar_features.h): the same file, the trial switch's own cases left out and H4d on: the switch cannot turn on, no
// LFO takes a stock parameter, the XY pad and MIDI learn on them as ever. Built with -DSIDECAR_LFO_RYTM=0 (core/Makefile NORYTMLFO).
#include "../test_rytm_param.cpp"
static_assert(!SIDECAR_LFO_RYTM, "build with -DSIDECAR_LFO_RYTM=0");
