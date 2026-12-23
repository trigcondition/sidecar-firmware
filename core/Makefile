# core/Makefile - the engine core on the Mac (docs/core.md).
#   make -C core engines   once, and after the Teensy's engine libraries change: the curated engine sources into
#                          build/engines (engines/setup_engines.sh) and build/libengines.a
#   make -C core test      build and run every tests/test_*.cpp, tests/mc/test_*.cpp (two render cores: the
#                          engines and the core again with RYTM_RENDER_CORES=3, in build/mc) and tests/small/test_*.cpp
#                          (the Teensy's send FX set, RYTM_SENDFX_LARGE=0, in build/small); the last line says
#                          ALL CORE TESTS PASS
#   make -C core lib       build/libcore.dylib for Python (sim/coreengine.py, sim/tests/test_core_*.py)
# version.h (VERSION, the commit): regenerated when it changed; kept out of DEPS_H so a new commit does not rebuild every test
$(shell ../tools/gen_version.sh)
CXX      ?= c++
CC       ?= cc
B        := build
ENG      := $(B)/engines
include engines/engines.mk
RMPSRC   := ../teensy/libraries/RytmPlugins/src
# CORE_TEST_SEAMS: the tests' hooks (core/samp/sampler.cpp test_feed_seam): this Makefile's builds only, never the Pi's
# or another host's (they include host/core_port.h too)
CXXFLAGS := -std=c++17 -O2 -DCORE_TEST_SEAMS=1 -DCORE_UI_TOOLS=1 -DSIDECAR_OSC_HOST_TRUST=1 -DCORE_POLY=1 -DCORE_MSAMP=1 -DSIDECAR_MORPH=1 -DSIDECAR_LOOPER=1 -DSIDECAR_LFO_RYTM=1 -g -Wall -Wextra -Wno-unused-parameter -ffp-contract=fast -fPIC -I. -Ihost -I$(RMPSRC) -I../sdk $(ENG_INC) $(ENG_FLAGS)
CFLAGS   := -std=c99 -O2 -g -ffp-contract=fast -fPIC -w $(ENG_INC)
# The core's own sources (grows task by task) and the Mac port.
CORE_SRC := engine.cpp project_key.cpp md/md.cpp $(wildcard device/*.cpp) $(wildcard osc/*.cpp) $(wildcard bundle/*.cpp) lfo.cpp hooks.cpp notes.cpp voices.cpp poly.cpp inst.cpp inst_alloc.cpp keys.cpp sysex.cpp host_link.cpp slots.cpp fx/send_fx.cpp fx/send_fx_card.cpp fx/insert.cpp fx/insert_card.cpp fx/master.cpp fx/amp.cpp fx/out.cpp fx/out_measure.cpp fx/stock_delay.cpp fx/stock_reverb.cpp fx/stock_fx.cpp ui/canvas.cpp ui/widgets.cpp ui/pages.cpp ui/remote.cpp $(wildcard ui/page_*.cpp) $(wildcard seq/*.cpp) $(wildcard song/*.cpp) $(wildcard rec/*.cpp) pool/card_index.cpp pool/pool.cpp pool/pcache.cpp pool/sample_ram_pool.cpp pool/stream_budget.cpp presets/libs.cpp presets/preset_index.cpp msamp/sfz.cpp msamp/elmulti.cpp msamp/msamp.cpp msamp/sdtest.cpp msamp/cardq.cpp $(wildcard samp/*.cpp) $(wildcard wavetable/*.cpp) $(wildcard granular/*.cpp) $(wildcard stock/*.cpp) livein/livein.cpp midim/midim.cpp arp/arp.cpp $(wildcard chop/*.cpp) $(wildcard lib/*.cpp) $(wildcard fmt/*.cpp) $(wildcard store/*.cpp) $(wildcard mod/*.cpp) $(wildcard loop/*.cpp) host/platform_host.cpp host/newlib_rand.cpp \
            user/um.cpp user/lists.cpp host/um_host.cpp $(addprefix $(RMPSRC)/,rmp_loader.cpp rmp_manifest.cpp rmp_meta.cpp rmp_proto.cpp rmp_resolve.cpp rmp_slots.cpp rmp_presets.cpp rmp_pool.cpp)
TESTS    := $(patsubst tests/%.cpp,$(B)/%,$(wildcard tests/test_*.cpp))
ENG_OBJ  := $(patsubst $(ENG)/%,$(B)/eng-obj/%.o,$(ENG_SRC) $(ENG_C_SRC))
DEPS_H   := $(filter-out version.h,$(wildcard *.h */*.h host/*.h tests/*.h))
# Two render cores at once (the Pi engine's split) and a control core: engines and core built with RYTM_RENDER_CORES=3
MC       := $(B)/mc
MC_FLAGS := -DRYTM_RENDER_CORES=3
MC_OBJ   := $(patsubst $(ENG)/%,$(MC)/eng-obj/%.o,$(ENG_SRC) $(ENG_C_SRC))
# The core's objects, one set a configuration, compiled once: every test links them. A plain list and not an archive: modules
# register themselves in static constructors (fx/master.cpp's Hook), which an archive would leave out. ../ becomes _up/
CORE_O      := $(patsubst %.cpp,%.o,$(subst ../,_up/,$(CORE_SRC)))
CORE_OBJ    := $(addprefix $(B)/obj/,$(CORE_O))
MC_CORE_OBJ := $(addprefix $(MC)/obj/,$(CORE_O))
.SECONDARY:   # (make would delete the objects after a run as intermediates, and compile them all again the next)

.PHONY: engines test lib clean demo-wavegrain demo-insfx demo-tape demo-amp demo-livein demo-chop bundle-tool fuzz-fmt test-lib-san test-samp-san
# the format registry's fuzz target (tests/fuzz_fmt.cpp; docs/LIBRARY.md "Tests"): libFuzzer + ASan + UBSan with
# Homebrew's clang (FUZZ_CXX; brew install llvm) for FUZZ_SECS seconds (default 60) from the golden files; without it
# the same target under ASan + UBSan with its own driver (FUZZ_RUNS mutated inputs, default 200000)
FUZZ_CXX ?= /opt/homebrew/opt/llvm/bin/clang++
FUZZ_LLVM := $(patsubst %/bin/clang++,%,$(FUZZ_CXX))
FUZZ_SRC := tests/fuzz_fmt.cpp $(wildcard fmt/*.cpp) chop/slicemap.cpp lib/sha256.cpp lib/index_check.cpp lib/ref.cpp lib/pools_fmt.cpp seq/pattern.cpp song/json.cpp song/model.cpp \
            host/platform_host.cpp $(addprefix $(RMPSRC)/,rmp_slots.cpp rmp_resolve.cpp rmp_loader.cpp rmp_meta.cpp rmp_proto.cpp)
FUZZ_FLAGS := -std=c++17 -O1 -g -fno-sanitize-recover=all -DCORE_MSAMP=1 -DCORE_POLY=1 -I. -Ihost -I$(RMPSRC) $(ENG_INC) -Wl,-dead_strip
fuzz-fmt:
	@mkdir -p $(B)/fuzz/corpus
	@find tests/golden -type f -path '*/v*/*' -exec cp {} $(B)/fuzz/corpus/ \;
	@if [ -x "$(FUZZ_CXX)" ]; then \
	  $(FUZZ_CXX) $(FUZZ_FLAGS) -fsanitize=fuzzer,address,undefined -L$(FUZZ_LLVM)/lib/c++ -Wl,-rpath,$(FUZZ_LLVM)/lib/c++ -o $(B)/fuzz/fuzz_fmt $(FUZZ_SRC) && \
	  ./$(B)/fuzz/fuzz_fmt -max_total_time=$(or $(FUZZ_SECS),60) -max_len=65536 $(B)/fuzz/corpus; \
	else \
	  $(CXX) $(FUZZ_FLAGS) -fsanitize=address,undefined -DFUZZ_STANDALONE -o $(B)/fuzz/fuzz_fmt $(FUZZ_SRC) && \
	  ./$(B)/fuzz/fuzz_fmt tests/golden $(or $(FUZZ_RUNS),200000); \
	fi
# the library walk's depth test (tests/test_library_depth.cpp) with library.cpp and the test under ASan + UBSan: a plain
# build does not see an out-of-bounds close of the walk's level table, the sanitizers do (the rest are the plain objects)
SAN_DIR := $(B)/san
test-lib-san: $(CORE_OBJ) $(DEPS_H) $(B)/libengines.a
	@mkdir -p $(SAN_DIR)
	$(CXX) $(CXXFLAGS) -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Itests -o $(SAN_DIR)/test_library_depth tests/test_library_depth.cpp lib/library.cpp $(filter-out $(B)/obj/lib/library.o,$(CORE_OBJ)) $(B)/libengines.a
	./$(SAN_DIR)/test_library_depth
# the sampler's control side against its producer (tests/test_samp_race.cpp) with sampler.cpp and the test under ASan +
# UBSan (a write into a freed capture ring), then under TSan (the ring, its size and the take's settings unsynchronised)
test-samp-san: $(CORE_OBJ) $(DEPS_H) $(B)/libengines.a
	@mkdir -p $(SAN_DIR)
	$(CXX) $(CXXFLAGS) -O1 -fsanitize=address,undefined -fno-sanitize-recover=all -Itests -o $(SAN_DIR)/test_samp_race tests/test_samp_race.cpp samp/sampler.cpp $(filter-out $(B)/obj/samp/sampler.o,$(CORE_OBJ)) $(B)/libengines.a
	./$(SAN_DIR)/test_samp_race
	$(CXX) $(CXXFLAGS) -O1 -fsanitize=thread -Itests -o $(SAN_DIR)/test_samp_race_tsan tests/test_samp_race.cpp samp/sampler.cpp $(filter-out $(B)/obj/samp/sampler.o,$(CORE_OBJ)) $(B)/libengines.a
	TSAN_OPTIONS=halt_on_error=1 ./$(SAN_DIR)/test_samp_race_tsan
# WAVETABLE's and GRANULAR's demo renders (tests/demo/render_wavegrain.cpp) into OUT (default build/)
demo-wavegrain: $(B)/render_wavegrain
	./$(B)/render_wavegrain $(or $(OUT),$(B))
$(B)/render_wavegrain: tests/demo/render_wavegrain.cpp $(CORE_SRC) $(DEPS_H) $(B)/libengines.a
	$(CXX) $(CXXFLAGS) -Itests -o $@ $< $(CORE_SRC) $(B)/libengines.a
# the INSERT effects' and FX buses' demo (tests/demo/render_insfx.cpp) into OUT (default build/): insfx_demo.wav, the
# remote INSERT page as PPMs, the chains' CPU
demo-insfx: $(B)/render_insfx
	./$(B)/render_insfx $(or $(OUT),$(B))
$(B)/render_insfx: tests/demo/render_insfx.cpp $(CORE_SRC) $(DEPS_H) $(B)/libengines.a
	$(CXX) $(CXXFLAGS) -Itests -o $@ $< $(CORE_SRC) $(B)/libengines.a
# SPACE's (send FX TYPE 5, fx/tape_fx.h) demo (tests/demo/render_tape.cpp) into OUT (default build/): space_demo.wav
demo-tape: $(B)/render_tape
	./$(B)/render_tape $(or $(OUT),$(B))
$(B)/render_tape: tests/demo/render_tape.cpp $(CORE_SRC) $(DEPS_H) $(B)/libengines.a
	$(CXX) $(CXXFLAGS) -Itests -o $@ $< $(CORE_SRC) $(B)/libengines.a
# INSERT AMP's (core/fx/amp.h) demos (tests/demo/render_amp.cpp) into OUT (default build/): amp_demo.wav (a guitar-like
# line) and amp_kick_demo.wav (a 909-style kick -> AMP -> SPACE); capture A SYNTHETIC (not an amp) unless MODEL names a
# real A2-Lite .namb / .nam
demo-amp: $(B)/render_amp
	./$(B)/render_amp $(or $(OUT),$(B)) $(MODEL)
$(B)/render_amp: tests/demo/render_amp.cpp $(CORE_SRC) $(DEPS_H) $(B)/libengines.a
	$(CXX) $(CXXFLAGS) -Itests -o $@ $< $(CORE_SRC) $(B)/libengines.a
# LIVE IN's demo (tests/demo/render_livein.cpp) into OUT (default build/): livein_demo.wav, a synthetic guitar on AUDIO
# IN -> LIVE IN -> INSERT AMP (MODEL: a real A2-Lite .nam / .namb, else a SYNTHETIC capture) -> SPACE
demo-livein: $(B)/render_livein
	./$(B)/render_livein $(or $(OUT),$(B)) $(MODEL)
$(B)/render_livein: tests/demo/render_livein.cpp $(CORE_SRC) $(DEPS_H) $(B)/libengines.a
	$(CXX) $(CXXFLAGS) -Itests -o $@ $< $(CORE_SRC) $(B)/libengines.a
# CHOP's demo (tests/demo/render_chop.cpp) into OUT (default build/): chop_demo.wav, a synthetic break chopped by LAZY,
# then replayed in a new order, SHUFFLE, STUTTER, TAPE STOP / SPIN-UP, MORPH
demo-chop: $(B)/render_chop
	./$(B)/render_chop $(or $(OUT),$(B))
$(B)/render_chop: tests/demo/render_chop.cpp $(CORE_SRC) $(DEPS_H) $(B)/libengines.a
	$(CXX) $(CXXFLAGS) -Itests -o $@ $< $(CORE_SRC) $(B)/libengines.a
# the bundle job on a Mac over a card folder (tests/demo/bundle_tool.cpp; docs/BUNDLES.md "On a Mac")
bundle-tool: $(B)/bundle_tool
$(B)/bundle_tool: tests/demo/bundle_tool.cpp $(CORE_SRC) $(DEPS_H) $(B)/libengines.a
	$(CXX) $(CXXFLAGS) -o $@ $< $(CORE_SRC) $(B)/libengines.a
engines:
	engines/setup_engines.sh $(abspath $(ENG))
	$(MAKE) $(B)/libengines.a

$(B)/libengines.a: $(ENG_OBJ)
	@test -d $(ENG)/Plaits || { echo "core: run 'make -C core engines' first"; exit 1; }
	rm -f $@ && ar rcs $@ $^

$(B)/eng-obj/%.cc.o: $(ENG)/%.cc
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -w -c -o $@ $<
$(B)/eng-obj/%.cpp.o: $(ENG)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -w -c -o $@ $<
$(MC)/eng-obj/%.cc.o: $(ENG)/%.cc
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(MC_FLAGS) -w -c -o $@ $<
$(MC)/eng-obj/%.cpp.o: $(ENG)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(MC_FLAGS) -w -c -o $@ $<
$(MC)/eng-obj/%.c.o: $(ENG)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<
$(MC)/libengines.a: $(MC_OBJ)
	@test -d $(ENG)/Plaits || { echo "core: run 'make -C core engines' first"; exit 1; }
	rm -f $@ && ar rcs $@ $^
MC_TESTS := $(patsubst tests/mc/%.cpp,$(MC)/%,$(wildcard tests/mc/test_*.cpp))
$(MC)/obj/_up/%.o: ../%.cpp $(DEPS_H) | $(MC)/libengines.a
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(MC_FLAGS) -pthread -c -o $@ $<
$(MC)/obj/%.o: %.cpp $(DEPS_H) | $(MC)/libengines.a
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(MC_FLAGS) -pthread -c -o $@ $<
$(MC)/test_%: tests/mc/test_%.cpp $(MC_CORE_OBJ) $(DEPS_H) $(MC)/libengines.a
	$(CXX) $(CXXFLAGS) $(MC_FLAGS) -pthread -o $@ $< $(MC_CORE_OBJ) $(MC)/libengines.a

$(B)/eng-obj/%.c.o: $(ENG)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

# The Teensy's send FX set (RYTM_SENDFX_LARGE=0: CHORUS COMB CRUSH RINGMOD, 16-bit lines): tests/small, with the core
SMALL       := $(B)/small
SMALL_FLAGS := -DRYTM_SENDFX_LARGE=0
SMALL_TESTS := $(patsubst tests/small/%.cpp,$(SMALL)/%,$(wildcard tests/small/test_*.cpp))
SMALL_CORE_OBJ := $(addprefix $(SMALL)/obj/,$(CORE_O))
$(SMALL)/obj/_up/%.o: ../%.cpp $(DEPS_H) | $(B)/libengines.a
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(SMALL_FLAGS) -Itests -c -o $@ $<
$(SMALL)/obj/%.o: %.cpp $(DEPS_H) | $(B)/libengines.a
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(SMALL_FLAGS) -Itests -c -o $@ $<
$(SMALL)/test_%: tests/small/test_%.cpp $(SMALL_CORE_OBJ) $(DEPS_H) $(B)/libengines.a
	@mkdir -p $(SMALL)
	$(CXX) $(CXXFLAGS) $(SMALL_FLAGS) -Itests -o $@ $< $(SMALL_CORE_OBJ) $(B)/libengines.a

# The 0.5.0 shipping configuration of the scene morph (SIDECAR_MORPH 0, core/sidecar_features.h): the tests above run with
# the morph ON (their engine is still built and kept for 0.5.2); tests/nomorph runs the core with it off
NOMORPH       := $(B)/nomorph
NOMORPH_FLAGS := -USIDECAR_MORPH -DSIDECAR_MORPH=0
NOMORPH_TESTS := $(patsubst tests/nomorph/%.cpp,$(NOMORPH)/%,$(wildcard tests/nomorph/test_*.cpp))
NOMORPH_CORE_OBJ := $(addprefix $(NOMORPH)/obj/,$(CORE_O))
$(NOMORPH)/obj/_up/%.o: ../%.cpp $(DEPS_H) | $(B)/libengines.a
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(NOMORPH_FLAGS) -Itests -c -o $@ $<
$(NOMORPH)/obj/%.o: %.cpp $(DEPS_H) | $(B)/libengines.a
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(NOMORPH_FLAGS) -Itests -c -o $@ $<
$(NOMORPH)/test_%: tests/nomorph/test_%.cpp $(NOMORPH_CORE_OBJ) $(DEPS_H) $(B)/libengines.a
	@mkdir -p $(NOMORPH)
	$(CXX) $(CXXFLAGS) $(NOMORPH_FLAGS) -Itests -o $@ $< $(NOMORPH_CORE_OBJ) $(B)/libengines.a

# The 0.5.2 shipping configuration of the master looper (SIDECAR_LOOPER 0, core/sidecar_features.h): the tests above run with the
# looper ON (the engine is built and kept for the redesign); tests/nolooper runs the core with it off
NOLOOPER       := $(B)/nolooper
NOLOOPER_FLAGS := -USIDECAR_LOOPER -DSIDECAR_LOOPER=0
NOLOOPER_TESTS := $(patsubst tests/nolooper/%.cpp,$(NOLOOPER)/%,$(wildcard tests/nolooper/test_*.cpp))
NOLOOPER_CORE_OBJ := $(addprefix $(NOLOOPER)/obj/,$(CORE_O))
$(NOLOOPER)/obj/_up/%.o: ../%.cpp $(DEPS_H) | $(B)/libengines.a
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(NOLOOPER_FLAGS) -Itests -c -o $@ $<
$(NOLOOPER)/obj/%.o: %.cpp $(DEPS_H) | $(B)/libengines.a
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(NOLOOPER_FLAGS) -Itests -c -o $@ $<
$(NOLOOPER)/test_%: tests/nolooper/test_%.cpp $(NOLOOPER_CORE_OBJ) $(DEPS_H) $(B)/libengines.a
	@mkdir -p $(NOLOOPER)
	$(CXX) $(CXXFLAGS) $(NOLOOPER_FLAGS) -Itests -o $@ $< $(NOLOOPER_CORE_OBJ) $(B)/libengines.a

# The release configuration of the LFOs' stock-parameter targets (SIDECAR_LFO_RYTM 0, core/sidecar_features.h): the tests above
# run with the trial switch available (the dev builds); tests/norytmlfo runs the core as a release has it: the switch cannot turn on
NORYTMLFO       := $(B)/norytmlfo
NORYTMLFO_FLAGS := -USIDECAR_LFO_RYTM -DSIDECAR_LFO_RYTM=0
NORYTMLFO_TESTS := $(patsubst tests/norytmlfo/%.cpp,$(NORYTMLFO)/%,$(wildcard tests/norytmlfo/test_*.cpp))
NORYTMLFO_CORE_OBJ := $(addprefix $(NORYTMLFO)/obj/,$(CORE_O))
$(NORYTMLFO)/obj/_up/%.o: ../%.cpp $(DEPS_H) | $(B)/libengines.a
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(NORYTMLFO_FLAGS) -Itests -c -o $@ $<
$(NORYTMLFO)/obj/%.o: %.cpp $(DEPS_H) | $(B)/libengines.a
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(NORYTMLFO_FLAGS) -Itests -c -o $@ $<
$(NORYTMLFO)/test_%: tests/norytmlfo/test_%.cpp $(NORYTMLFO_CORE_OBJ) $(DEPS_H) $(B)/libengines.a
	@mkdir -p $(NORYTMLFO)
	$(CXX) $(CXXFLAGS) $(NORYTMLFO_FLAGS) -Itests -o $@ $< $(NORYTMLFO_CORE_OBJ) $(B)/libengines.a
# a release test that #includes its dev test (tests/norytmlfo/test_X_release.cpp: #include "../test_X.cpp") is built again
# when that file changes (2026-12-19: an edit of test_rytm_lfo2.cpp left the release binary stale)
$(foreach t,$(NORYTMLFO_TESTS),$(eval $(t): $(wildcard tests/$(patsubst %_release,%,$(notdir $(t))).cpp)))

# Every test run is its own target, so `make -j10 test` runs them side by side (2026-10-26: the one-after-another loop
# took ~45 min with the builds; every test works in its own mkdtemp folder). A run's output goes to <test>.log and is
# shown when the test fails; test-serial keeps the old ordered run with all output.
# OSC OUT's Pi trust rule: core/osc built WITHOUT SIDECAR_OSC_HOST_TRUST (the host build defines it in CXXFLAGS above), alone: loopback must
# not be trusted there. It needs nothing of the core but the headers.
OSC_NOHOST := $(B)/test_osc_nohost
$(OSC_NOHOST): tests/osc_nohost/test_osc_nohost.cpp $(wildcard osc/*.cpp) $(DEPS_H)
	@mkdir -p $(B)
	$(CXX) $(filter-out -DSIDECAR_OSC_HOST_TRUST=1,$(CXXFLAGS)) -Itests -o $@ tests/osc_nohost/test_osc_nohost.cpp $(wildcard osc/*.cpp)
ALL_TESTS := $(TESTS) $(MC_TESTS) $(SMALL_TESTS) $(NOMORPH_TESTS) $(NOLOOPER_TESTS) $(NORYTMLFO_TESTS) $(OSC_NOHOST)
# The tests that check a wall-clock bound (a control pass under the FIFO, a call under 50 us): run one at a time after
# the parallel batch, when nothing else loads the CPU (under -j10 test_library_stall measured a 2142 us pass, 1835 alone)
TIMING_TESTS := $(addprefix $(B)/,test_bundle_stall test_library_stall test_loadstall test_insert test_sat test_library test_tape \
                  test_send_fx test_srclib test_seqtop test_noteedit test_stereo test_msamp_load test_projload_cost)
# The Teensy's configuration (no CORE_POLY, no CORE_MSAMP: no built-in MD), compiled for syntax only on the files the
# MD change touched that build there today (voices.cpp, ui/remote.cpp, lfo.cpp and a few more already fail in that
# configuration on integ-1028, unrelated: not listed); core/mod (spec-050 1.7: kV and kFx only there)
TEENSY_CFG_SRC := md/md.cpp inst.cpp inst_alloc.cpp host_link.cpp notes.cpp ui/page_lfo.cpp livein/livein.cpp mod/kinds.cpp mod/mod.cpp
teensy-cfg:
	@for f in $(TEENSY_CFG_SRC); do $(CXX) -std=c++17 -fsyntax-only -Wall -Wno-unused-parameter -I. -Ihost -I$(RMPSRC) -I../sdk $(ENG_INC) $(ENG_FLAGS) $$f || exit 1; done
	@echo "teensy configuration: $(TEENSY_CFG_SRC) compile"
.PHONY: teensy-cfg
# the sources and flags of a test build, for tools/golden_a64.sh (the LFO golden built with the Pi's compiler flags)
print-src:
	@echo "CORE_SRC=$(CORE_SRC)"
	@echo "ENG_SRC=$(ENG_SRC)"
	@echo "ENG_C_SRC=$(ENG_C_SRC)"
	@echo "ENG_INC=$(ENG_INC)"
	@echo "ENG_FLAGS=$(ENG_FLAGS)"
	@echo "RMPSRC=$(RMPSRC)"
	@echo "HOT_O3=$(HOT_O3)"
	@echo "HOT_O3_ENG=$(HOT_O3_ENG)"
.PHONY: print-src
# the guard in osc/session.h: loopback trust together with the Pi build's SIDECAR_PI must not compile (and either alone must)
osc-guard:
	@echo '#include "osc/session.h"' > $(B)/osc_guard.cpp
	@$(CXX) -std=c++17 -I. -Ihost -fsyntax-only -DSIDECAR_OSC_HOST_TRUST=1 $(B)/osc_guard.cpp
	@$(CXX) -std=c++17 -I. -Ihost -fsyntax-only -DSIDECAR_PI=1 $(B)/osc_guard.cpp
	@if $(CXX) -std=c++17 -I. -Ihost -fsyntax-only -DSIDECAR_OSC_HOST_TRUST=1 -DSIDECAR_PI=1 $(B)/osc_guard.cpp 2>/dev/null; then echo "osc-guard: HOST_TRUST with SIDECAR_PI compiled"; exit 1; fi
	@echo "osc-guard: ok"
.PHONY: osc-guard
# the LFOs' trial switch's feature string (core/sidecar_features.h): in the dev object, not in the release one
lfo-feature: $(B)/obj/lfo.o $(NORYTMLFO)/obj/lfo.o
	@tests/check_lfo_feature.sh $(abspath $(B)/obj/lfo.o) $(abspath $(NORYTMLFO)/obj/lfo.o)
.PHONY: lfo-feature
test: teensy-cfg osc-guard lfo-feature $(patsubst %,%.run,$(filter-out $(TIMING_TESTS),$(ALL_TESTS))) $(TIMING_TESTS)
	@set -e; for t in $(TIMING_TESTS); do ./$$t > $$t.log 2>&1 || { cat $$t.log; echo "FAILED: $$t"; exit 1; }; done
	@echo "ALL CORE TESTS PASS"
%.run: %
	@./$< > $<.log 2>&1 || { cat $<.log; echo "FAILED: $<"; exit 1; }
test-serial: $(ALL_TESTS)
	@set -e; for t in $(ALL_TESTS); do ./$$t; done; echo "ALL CORE TESTS PASS"
.PHONY: test-serial

$(B)/obj/_up/%.o: ../%.cpp $(DEPS_H) | $(B)/libengines.a
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c -o $@ $<
$(B)/obj/%.o: %.cpp $(DEPS_H) | $(B)/libengines.a
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c -o $@ $<
$(B)/test_%: tests/test_%.cpp $(CORE_OBJ) $(DEPS_H) $(B)/libengines.a
	@mkdir -p $(B)
	$(CXX) $(CXXFLAGS) -o $@ $< $(CORE_OBJ) $(B)/libengines.a

# the Sidecar emulator: this engine and the Pi's output stage as a host for analog-emu's --ob-link (tools/sidecar_emu.cpp)
sidecar-emu: $(B)/sidecar_emu
$(B)/sidecar_emu: ../tools/sidecar_emu.cpp ../pi/engine/output.cpp ../pi/engine/osc_engine.cpp ../pi/engine/osc_cfg.cpp $(B)/libcore.dylib
	$(CXX) $(CXXFLAGS) -I../pi/engine -o $@ ../tools/sidecar_emu.cpp ../pi/engine/output.cpp ../pi/engine/osc_engine.cpp ../pi/engine/osc_cfg.cpp -L$(B) -lcore -Wl,-rpath,$(abspath $(B))

lib: $(B)/libcore.dylib
$(B)/libcore.dylib: host/core_c.cpp $(CORE_SRC) $(DEPS_H) $(B)/libengines.a
	@mkdir -p $(B)
	$(CXX) $(CXXFLAGS) -shared -install_name @rpath/libcore.dylib -o $@ host/core_c.cpp $(CORE_SRC) $(B)/libengines.a

clean:
	rm -rf $(B)
