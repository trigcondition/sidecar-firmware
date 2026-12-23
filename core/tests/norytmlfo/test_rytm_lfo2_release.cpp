// core/tests/norytmlfo/test_rytm_lfo2_release.cpp - LFO 2 as a release has the core (SIDECAR_LFO_RYTM 0,
// core/sidecar_features.h): LFO 2 is a release feature, not the trial switch for the stock parameters, so the same file
// runs unchanged: the kit file, every send, the poll. Built with -DSIDECAR_LFO_RYTM=0 (core/Makefile NORYTMLFO).
#include "../test_rytm_lfo2.cpp"
static_assert(!SIDECAR_LFO_RYTM, "build with -DSIDECAR_LFO_RYTM=0");
