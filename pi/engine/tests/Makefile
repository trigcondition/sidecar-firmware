# pi/engine/tests/Makefile - the Pi engine's portable parts on the Mac: make -C pi/engine/tests (shim/: the few
# Circle headers guard.h needs). make -C pi/engine/tests content: bridge.cpp's self-test content (test_content.cpp)
# against the core's Mac port (make -C core engines first; the core library is built here as needed). Also the build's version stamp (tools/tests/test_gen_version.sh), the Pi 5 release kernel's flags (test_pi5_flags.sh: the gadget, no test mode) and the Rytm MIDI bridge's Mac relay (tools/tests/test_rytm_bridge.py).
$(shell ../../../tools/gen_version.sh)
CXX ?= c++
CXXFLAGS := -std=c++17 -O2 -g -Wall -Wextra -I.. -I../../../core -Ishim -fsanitize=address,undefined -fno-sanitize-recover=all
SRC := ../output.cpp ../midi_in.cpp ../emu_proto.cpp ../../../core/fx/out_measure.cpp
TESTS := $(patsubst %.cpp,build/%,$(filter-out test_content.cpp test_keys_ui.cpp test_tcp_closewait.cpp test_udp_unreach.cpp,$(wildcard test_*.cpp))) build/test_stor_fatfs_exfat build/test_stor_fatfs_lfn3 \
         build/test_keys_ui build/test_tcp_closewait build/test_udp_unreach
RMPSRC := ../../../teensy/libraries/RytmPlugins/src
CORE := ../../../core
ENG := $(CORE)/build/engines
include $(CORE)/engines/engines.mk
CORE_SRC := $(addprefix $(CORE)/,engine.cpp project_key.cpp lfo.cpp hooks.cpp notes.cpp voices.cpp sysex.cpp host_link.cpp slots.cpp pool/card_index.cpp \
            pool/pool.cpp pool/sample_ram_pool.cpp presets/libs.cpp host/platform_host.cpp host/newlib_rand.cpp)
.PHONY: all host clean content fatfs-mac
all: $(TESTS)
	@set -e; for t in $(TESTS); do ./$$t; done; ../../../tools/tests/test_gen_version.sh; ./test_pi5_flags.sh; ../../circle/test_make_sd_dual.sh; ./test_apply_chain.sh $(DWC_ROOT); ./test_hostap_in.sh; python3 ../../../tools/tests/test_rytm_bridge.py -q; python3 ../../../tools/tests/test_make_update.py -q; python3 ../../../tools/gen_lfo2_dst.py --check; echo "ALL PI PORTABLE TESTS PASS"
# make host: every portable test that needs no Circle checkout (all minus the DWC2 gadget EP0, the FatFs and the
# TCP close-wait and UDP tests, and test_apply_chain.sh), built from scratch if build/ is gone, then run; make all adds those
CIRCLE_TESTS := build/test_gadget_ep0 build/test_usb_unplug build/test_stor_fatfs build/test_stor_fatfs_exfat build/test_stor_fatfs_lfn3 build/test_rename_cut build/test_tcp_closewait build/test_udp_unreach
CIRCLE_TESTS += build/test_http_headers
HOST_TESTS := $(filter-out $(CIRCLE_TESTS),$(TESTS))
host: $(HOST_TESTS)
	@set -e; for t in $(HOST_TESTS); do ./$$t; done; ../../../tools/tests/test_gen_version.sh; ./test_pi5_flags.sh; ../../circle/test_make_sd_dual.sh; ./test_hostap_in.sh; python3 ../../../tools/tests/test_rytm_bridge.py -q; python3 ../../../tools/tests/test_make_update.py -q; python3 ../../../tools/gen_lfo2_dst.py --check; echo "ALL HOST PORTABLE TESTS PASS ($(words $(HOST_TESTS)) binaries)"
build/%: %.cpp $(SRC) $(wildcard ../*.h) $(wildcard shim/circle/*.h) $(CORE)/fx/out.h $(CORE)/fx/out_mix.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< $(SRC)
# the remote UI service's portable part (remote_srv.cpp) against the protocol library's C files (ui/remote), with the real client
RMT := ../../ui/remote
RMT_C := $(RMT)/rmt_proto.c $(RMT)/rmt_views.c $(RMT)/rmt_cli.c $(RMT)/rmt_sha256.c
build/test_remote_srv: test_remote_srv.cpp ../remote_srv.cpp ../remote_srv.h $(RMT_C) $(wildcard $(RMT)/*.h) check.h
	@mkdir -p build/rmt
	for f in $(RMT_C); do cc -std=c11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -c $$f -o build/rmt/$$(basename $$f .c).o || exit 1; done
	$(CXX) $(CXXFLAGS) -o $@ test_remote_srv.cpp ../remote_srv.cpp build/rmt/*.o
# the remote UI's views with no display (remote_views_pi.cpp, the kernel's view section): a fake engine, the real service and client; links no LVGL
build/test_remote_views: test_remote_views.cpp ../remote_views_pi.cpp ../remote_views_pi.h ../remote_srv.cpp ../remote_srv.h $(RMT_C) $(wildcard $(RMT)/*.h) check.h
	@mkdir -p build/rmt
	for f in $(RMT_C); do cc -std=c11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -c $$f -o build/rmt/$$(basename $$f .c).o || exit 1; done
	$(CXX) $(CXXFLAGS) -DSIDECAR_SEQED=1 -o $@ test_remote_views.cpp ../remote_views_pi.cpp ../remote_srv.cpp build/rmt/*.o
# usb=mirror's descriptor and per-block helpers (mirror_desc.h) with the Overbridge block layout (ob_block.h)
build/test_mirror_desc: test_mirror_desc.cpp ../mirror_desc.h ../../../teensy/libraries/RytmHost/ob_block.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -I../../../teensy/libraries/RytmHost -o $@ $<
# the real ob_usb.cpp on a fake Circle (shim_ob/); copied, so its quoted includes find the shim's neighbours before the real ones
build/test_ob_usb: test_ob_usb.cpp ../ob_usb.cpp ../ob_usb.h ../ep_halt.h ../ob_follow.cpp ../ob_follow.h ../a4_in.cpp ../a4_in.h ../drift_src.h $(CORE)/device/a4.h ../output.cpp ../../../teensy/libraries/RytmHost/ob_block.h $(CORE)/device/digitakt.cpp $(CORE)/device/a4.cpp $(CORE)/device/device.h $(CORE)/fx/out.h $(CORE)/fx/out.cpp $(CORE)/fx/send_fx.h $(wildcard shim_ob/*.h) $(wildcard shim_ob/circle/*.h) $(wildcard shim_ob/circle/usb/*.h) check.h
	@mkdir -p build/ob_src
	cp ../ob_usb.cpp ../ob_usb.h ../ob_follow.cpp ../ob_follow.h build/ob_src/
	$(CXX) -std=c++17 -O2 -g -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=all -Ibuild/ob_src -Ishim_ob -I.. -I../../../core -I../../../teensy/libraries/RytmHost -o $@ test_ob_usb.cpp build/ob_src/ob_usb.cpp build/ob_src/ob_follow.cpp ../a4_in.cpp ../output.cpp $(CORE)/device/digitakt.cpp $(CORE)/device/a4.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out_measure.cpp -DOB_USB_TEST -DSIDECAR_USB_STRESS
# the looper's Pi side (test_loop_pi.cpp): the real ob_usb.cpp on the fake Circle, test_ob_usb.cpp's Bus, loop_keep.cpp on a temp folder
build/test_loop_pi: test_loop_pi.cpp test_ob_usb.cpp ../loop_keep.cpp ../loop_keep.h ../loop_plan.h ../loop_pi.h ../ob_usb.cpp ../ob_usb.h ../ep_halt.h ../ob_follow.cpp ../ob_follow.h ../a4_in.cpp ../a4_in.h ../drift_src.h $(CORE)/device/a4.h ../output.cpp ../output.h ../recorder.h $(CORE)/rec/rec_names.cpp $(CORE)/rec/rec_names.h $(CORE)/rec/rec_wav.h $(CORE)/device/digitakt.cpp $(CORE)/device/a4.cpp $(CORE)/device/device.h $(CORE)/fx/out.h $(CORE)/fx/out.cpp $(CORE)/loop/loop.h $(wildcard shim_ob/*.h) $(wildcard shim_ob/circle/*.h) $(wildcard shim_ob/circle/usb/*.h) check.h
	@mkdir -p build/loop_ob_src
	cp ../ob_usb.cpp ../ob_usb.h ../ob_follow.cpp ../ob_follow.h build/loop_ob_src/
	$(CXX) -std=c++17 -O2 -g -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=all -Ibuild/loop_ob_src -Ishim_ob -I.. -I../../../core -I../../../teensy/libraries/RytmHost -o $@ test_loop_pi.cpp build/loop_ob_src/ob_usb.cpp build/loop_ob_src/ob_follow.cpp ../a4_in.cpp ../output.cpp ../loop_keep.cpp $(CORE)/rec/rec_names.cpp $(CORE)/device/digitakt.cpp $(CORE)/device/a4.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out_measure.cpp -DOB_USB_TEST
# usb=mirror's box side: the same, built with CIRCLE_GADGET_MIRROR and RASPPI=4 (the xHC's Reset Endpoint), against the
# recording gadget of shim_ob/sidecar_gadget.h
build/test_ob_mirror: test_ob_mirror.cpp ../ob_usb.cpp ../ob_usb.h ../ep_halt.h ../ob_follow.cpp ../ob_follow.h ../a4_in.cpp ../a4_in.h ../mirror_desc.h ../drift_src.h $(CORE)/device/a4.h ../output.cpp ../../../teensy/libraries/RytmHost/ob_block.h $(CORE)/device/digitakt.cpp $(CORE)/device/a4.cpp $(CORE)/device/device.h $(CORE)/fx/out.h $(wildcard shim_ob/*.h) $(wildcard shim_ob/circle/*.h) $(wildcard shim_ob/circle/usb/*.h) check.h
	@mkdir -p build/ob_mirror_src
	cp ../ob_usb.cpp ../ob_usb.h ../ob_follow.cpp ../ob_follow.h build/ob_mirror_src/
	$(CXX) -std=c++17 -O2 -g -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=all -Ibuild/ob_mirror_src -Ishim_ob -I.. -I../../../core -I../../../teensy/libraries/RytmHost -o $@ test_ob_mirror.cpp build/ob_mirror_src/ob_usb.cpp build/ob_mirror_src/ob_follow.cpp ../a4_in.cpp ../output.cpp $(CORE)/device/digitakt.cpp $(CORE)/device/a4.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out_measure.cpp -DOB_USB_TEST -DCIRCLE_GADGET_MIRROR -DRASPPI=4
# usb=mirror's forwarded request and the box going away (mirror_ctl.h), as sidecar_gadget.cpp drives them
build/test_mirror_ctl: test_mirror_ctl.cpp ../mirror_ctl.h ../mirror_desc.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $<
# core/ui/tap_names.h on its own, no system header (rec_pi.cpp's include: the kernel build has no <new>); rec_pi.cpp
# includes it and declares tap_source_name nowhere by hand
build/test_tap_names: test_tap_names.cpp $(CORE)/ui/tap_names.h ../rec_pi.cpp
	@mkdir -p build
	grep -q '^#include "ui/tap_names.h"' ../rec_pi.cpp && ! grep -n 'tap_source_name *(int' ../rec_pi.cpp
	$(CXX) -std=c++17 -O2 -Wall -Wextra -nostdinc -nostdinc++ -I$(CORE) -o $@ $<
# the touch screen's two fingers between the drivers' handlers and the display's Update (pi/ui/touch_fingers.h)
build/test_touch_fingers: test_touch_fingers.cpp ../../ui/touch_fingers.h ../../ui/dsi_rotate.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $<
# the USB touch screen's descriptor parser and contact tracker (pi/circle/hid_digitizer.h, circle-touch.patch)
build/test_hid_digitizer: test_hid_digitizer.cpp ../../circle/hid_digitizer.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $<
# when a halted HID report endpoint is escalated to a device re-enumeration (pi/circle/hid_reenum.h,
# circle-hid-reenum2.patch): the timeline measured on the real panel, replayed
build/test_hid_reenum: test_hid_reenum.cpp ../../circle/hid_reenum.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $<
# the DWC2 gadget's bus suspend and resume (pi/circle/gadget_wake.h, circle-gadget-wake.patch)
build/test_gadget_wake: test_gadget_wake.cpp ../../circle/gadget_wake.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $<
# a USB reset's TX FIFO flush at IRQ level (pi/circle/gadget_flush.h, circle-gadget-reset.patch)
build/test_gadget_flush: test_gadget_flush.cpp ../../circle/gadget_flush.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $<
# the Pi 5's 640x480-without-EDID hint (pi/ui/display_hint.h) and the boot screen that shows it (sidecar_splash.c, C)
HINT_C := ../../ui/sidecar_splash.c ../../ui/sidecar_dot.c ../../ui/sidecar_dotfont.c ../../ui/sidecar_wordmark.c
build/test_display_hint: test_display_hint.cpp ../../ui/display_hint.h ../../ui/sidecar_splash.h $(HINT_C) check.h
	@mkdir -p build/hint
	for f in $(HINT_C); do $(CC) -O2 -g -Wall -fsanitize=address,undefined -fno-sanitize-recover=all -c $$f -o build/hint/$$(basename $$f .c).o || exit 1; done
	$(CXX) $(CXXFLAGS) -o $@ $< $(patsubst ../../ui/%.c,build/hint/%.o,$(HINT_C))
# the touch screen's 4-point calibration (pi/ui/touch_cal.c, Settings > Display)
build/test_touch_cal: test_touch_cal.cpp ../../ui/touch_cal.c ../../ui/touch_cal.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $<
# the stock-following pair's sources and the tables and laws they include (both rules below link them)
STOCKFX_DEPS := $(addprefix $(CORE)/fx/,stock_delay.cpp stock_delay.h stock_reverb.cpp stock_reverb.h stockfx_laws.h stockfx_tables.h)
# the send FX's Pi part with the core's (card-free) send FX
build/test_sendfx_pi: test_sendfx_pi.cpp ../sendfx_pi.cpp ../sendfx_pi.h ../spectrum_pi.cpp ../spectrum_pi.h ../spectrum.h $(CORE)/fx/send_fx.cpp $(CORE)/fx/send_fx.h $(CORE)/fx/voice_owner.h $(CORE)/fx/stutter_fx.h $(CORE)/fx/insert.cpp $(CORE)/fx/insert.h $(CORE)/fx/amp.cpp $(CORE)/fx/amp.h $(CORE)/fx/out.cpp $(CORE)/fx/out.h ../spsc.h $(CORE)/fx/stock_fx.cpp $(CORE)/fx/stock_fx.h $(STOCKFX_DEPS) check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../sendfx_pi.cpp ../spectrum_pi.cpp $(CORE)/fx/send_fx.cpp $(CORE)/fx/insert.cpp $(CORE)/fx/master.cpp $(CORE)/fx/amp.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out_measure.cpp $(CORE)/fx/stock_fx.cpp $(CORE)/fx/stock_delay.cpp $(CORE)/fx/stock_reverb.cpp
# the stock-following delay and reverb in sendfx_pi: off = the output bit for bit as before (a frozen hash); the override
build/test_stockfx_off: test_stockfx_off.cpp ../sendfx_pi.cpp ../sendfx_pi.h ../spectrum_pi.cpp ../spectrum_pi.h ../spectrum.h $(CORE)/fx/send_fx.cpp $(CORE)/fx/send_fx.h $(CORE)/fx/voice_owner.h $(CORE)/fx/insert.cpp $(CORE)/fx/insert.h $(CORE)/fx/amp.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out.h ../spsc.h $(CORE)/fx/stock_fx.cpp $(CORE)/fx/stock_fx.h $(STOCKFX_DEPS) check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../sendfx_pi.cpp ../spectrum_pi.cpp $(CORE)/fx/send_fx.cpp $(CORE)/fx/insert.cpp $(CORE)/fx/master.cpp $(CORE)/fx/amp.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out_measure.cpp $(CORE)/fx/stock_fx.cpp $(CORE)/fx/stock_delay.cpp $(CORE)/fx/stock_reverb.cpp
# the stock pair following the Rytm's FX report (`stockfx follow`) and the stock return after the 1/4 scale
build/test_stockfx_follow: test_stockfx_follow.cpp ../sendfx_pi.cpp ../sendfx_pi.h ../spectrum_pi.cpp ../spectrum_pi.h ../spectrum.h $(CORE)/fx/send_fx.cpp $(CORE)/fx/send_fx.h $(CORE)/fx/voice_owner.h $(CORE)/fx/insert.cpp $(CORE)/fx/insert.h $(CORE)/fx/amp.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out.h ../spsc.h $(CORE)/fx/stock_fx.cpp $(CORE)/fx/stock_fx.h $(CORE)/fx/stockfx_follow.h $(CORE)/mod/rytm_fxrep.h $(STOCKFX_DEPS) check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../sendfx_pi.cpp ../spectrum_pi.cpp $(CORE)/fx/send_fx.cpp $(CORE)/fx/insert.cpp $(CORE)/fx/master.cpp $(CORE)/fx/amp.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out_measure.cpp $(CORE)/fx/stock_fx.cpp $(CORE)/fx/stock_delay.cpp $(CORE)/fx/stock_reverb.cpp
# which track a shared voice plays, from the Rytm's MIDI bytes and the IN blocks to the send FX's and FX OFFLOAD's returns
build/test_voice_owner_pi: test_voice_owner_pi.cpp ../sendfx_pi.cpp ../sendfx_pi.h ../spectrum_pi.cpp ../spectrum_pi.h ../spectrum.h $(CORE)/fx/send_fx.cpp $(CORE)/fx/send_fx.h $(CORE)/fx/voice_owner.h $(CORE)/fx/insert.cpp $(CORE)/fx/insert.h $(CORE)/fx/amp.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out.h ../spsc.h $(CORE)/fx/stock_fx.cpp $(CORE)/fx/stock_fx.h $(CORE)/fx/stockfx_follow.h $(CORE)/fx/voice_owner.h $(CORE)/mod/rytm_owner.h $(CORE)/mod/rytm_fxrep.h $(STOCKFX_DEPS) check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../sendfx_pi.cpp ../spectrum_pi.cpp $(CORE)/fx/send_fx.cpp $(CORE)/fx/insert.cpp $(CORE)/fx/master.cpp $(CORE)/fx/amp.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out_measure.cpp $(CORE)/fx/stock_fx.cpp $(CORE)/fx/stock_delay.cpp $(CORE)/fx/stock_reverb.cpp
# the stock pair's return in the OUT fill's order (AddReturn holding it, the 1/4 scale, AddStockReturn, the PRE negation)
build/test_stockfx_return: test_stockfx_return.cpp ../sendfx_pi.cpp ../sendfx_pi.h ../spectrum_pi.cpp ../spectrum_pi.h ../spectrum.h $(CORE)/fx/send_fx.cpp $(CORE)/fx/send_fx.h $(CORE)/fx/voice_owner.h $(CORE)/fx/insert.cpp $(CORE)/fx/insert.h $(CORE)/fx/amp.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out.h ../spsc.h $(CORE)/fx/stock_fx.cpp $(CORE)/fx/stock_fx.h $(CORE)/mod/rytm_retgain.h $(STOCKFX_DEPS) check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../sendfx_pi.cpp ../spectrum_pi.cpp $(CORE)/fx/send_fx.cpp $(CORE)/fx/insert.cpp $(CORE)/fx/master.cpp $(CORE)/fx/amp.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out_measure.cpp $(CORE)/fx/stock_fx.cpp $(CORE)/fx/stock_delay.cpp $(CORE)/fx/stock_reverb.cpp
# the master FX: the OUT fill's crossfade, the ring to core 2 and back, bit for bit while bypassed, latency, cost
# the spectrum (spectrum.h: the tap, the FFT bands, the reader; spectrum_pi.cpp: the engine's taps) and its /ws topic, with
# the analysis's cost on the Mac (printed; the sanitizers make it slower than a plain -O2 build)
build/test_spectrum: test_spectrum.cpp ../spectrum.h ../spectrum_pi.cpp ../spectrum_pi.h ../ws_topics.h ../ws_session.h $(CORE)/fx/out.cpp $(CORE)/fx/out.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../spectrum_pi.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out_measure.cpp
build/test_masterfx_pi: test_masterfx_pi.cpp ../masterfx_pi.cpp ../masterfx_pi.h $(CORE)/fx/limiter.h $(CORE)/fx/master.cpp $(CORE)/fx/master.h $(CORE)/fx/send_fx.cpp $(CORE)/fx/send_fx.h $(CORE)/fx/voice_owner.h $(CORE)/fx/insert.cpp $(CORE)/fx/insert.h $(CORE)/fx/amp.cpp $(CORE)/fx/amp.h $(CORE)/fx/out.cpp $(CORE)/fx/out.h ../spsc.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../masterfx_pi.cpp $(CORE)/fx/master.cpp $(CORE)/fx/send_fx.cpp $(CORE)/fx/insert.cpp $(CORE)/fx/amp.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out_measure.cpp
# the recorder (WAV writer, ring, channel lists) on a temp folder
# (core/rec/rec_names.cpp: the parts shared with the Sidecar Mini's recorder, with the Mac's port of the core)
build/test_recorder: test_recorder.cpp ../recorder.cpp ../recorder.h ../rec_wav.h $(CORE)/rec/rec_wav.h $(CORE)/rec/rec_names.h $(CORE)/rec/rec_names.cpp ../spsc.h check.h
	@mkdir -p build
	$(CXX) -I$(CORE)/host $(CXXFLAGS) -DREC_HOST -o $@ $< ../recorder.cpp $(CORE)/rec/rec_names.cpp
# the takes' playback (WAV reader, ring, fades) on a temp folder
build/test_rec_play: test_rec_play.cpp ../rec_play.cpp ../rec_play.h $(CORE)/rec/rec_wav.h ../spsc.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -DREC_HOST -o $@ $< ../rec_play.cpp
# the web file browser (fsweb.cpp) on a temp folder, with the plugin loader's header/CRC check
build/test_fsweb: test_fsweb.cpp ../fsweb.cpp ../fsweb.h $(RMPSRC)/rmp_loader.cpp $(CORE)/lib/sha256.cpp check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -DFSWEB_HOST -I$(RMPSRC) -o $@ $< ../fsweb.cpp $(RMPSRC)/rmp_loader.cpp $(CORE)/lib/sha256.cpp
# the web update (update.cpp, docs/web-update.md) on a temp folder: checks, trial, commit, revert, power cuts at every write
build/test_update: test_update.cpp ../update.cpp ../update.h ../fsweb.cpp ../fsweb.h ../webnext_path.h $(RMPSRC)/rmp_loader.cpp $(CORE)/lib/sha256.cpp ../../../tools/make_update.py check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -DFSWEB_HOST -I$(RMPSRC) -o $@ $< ../update.cpp ../fsweb.cpp $(RMPSRC)/rmp_loader.cpp $(CORE)/lib/sha256.cpp
# the power supply's state (power_state.cpp): get_throttled and the Pi 5's max_current to the warning and /status
build/test_power_state: test_power_state.cpp ../power_state.cpp ../power_state.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../power_state.cpp
# the Wi-Fi settings (wifi_conf.cpp) on a temp folder
build/test_wifi_conf: test_wifi_conf.cpp ../wifi_conf.cpp ../wifi_conf.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../wifi_conf.cpp
# the Rytm MIDI bridge (midibridge.h, usbmidi_merge.h: header only), with the core's SHA-256 (its HMAC)
build/test_midibridge: test_midibridge.cpp ../midibridge.h ../usbmidi_merge.h ../usbmidi_pack.h $(CORE)/lib/sha256.cpp check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< $(CORE)/lib/sha256.cpp
# the pairing code (paircode.cpp) on a temp folder, with the core's SHA-256
# OSC OUT's Pi engine (osc_engine.cpp, osc_cfg.h) against core/osc: no Circle, no sockets (the fake Probe stands for the Rytm's state)
build/test_osc_pi: test_osc_pi.cpp ../osc_engine.cpp ../osc_cfg.cpp ../osc_engine.h ../osc_cfg.h ../spsc.h ../usbnet_cfg.h $(wildcard $(CORE)/osc/*.cpp) $(wildcard $(CORE)/osc/*.h) $(CORE)/device/device.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ test_osc_pi.cpp ../osc_engine.cpp ../osc_cfg.cpp $(CORE)/osc/wire.cpp $(CORE)/osc/addr.cpp $(CORE)/osc/session.cpp
build/test_paircode: test_paircode.cpp ../paircode.cpp ../paircode.h ../wifi_conf.cpp ../wifi_conf.h $(CORE)/lib/sha256.cpp check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../paircode.cpp ../wifi_conf.cpp $(CORE)/lib/sha256.cpp
# the web page's bundle endpoints (bundleweb.cpp) over core/bundle: linked with the core's Mac library (make -C core
# engines lib), its service worker (www/bundle-sw.js) built in as build.sh does
build/hosted/bundle_sw.h: ../www/bundle-sw.js
	@mkdir -p build/hosted
	perl -e 'local $$/; my $$s = <STDIN>; print "static const char BundleSw[] = R\"SIDECARSW($$s)SIDECARSW\";\n"' < $< > $@
build/test_bundleweb: test_bundleweb.cpp ../bundleweb.cpp ../bundleweb.h build/hosted/bundle_sw.h $(wildcard $(CORE)/bundle/*.h) check.h $(CORE)/build/libcore.dylib
	@mkdir -p build
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -DCORE_MSAMP=1 -I$(CORE)/host -I$(CORE) -I.. -Ibuild -I$(RMPSRC) \
	  -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ test_bundleweb.cpp ../bundleweb.cpp $(CORE)/build/libcore.dylib -Wl,-rpath,$(abspath $(CORE)/build)
# the web page's Pool tab JSON (poolweb.cpp, GET /pool) over core/lib/pools on the core's Mac library
build/test_poolweb: test_poolweb.cpp ../poolweb.cpp ../poolweb.h $(CORE)/lib/pools.h check.h $(CORE)/build/libcore.dylib
	@mkdir -p build
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -DCORE_MSAMP=1 -I$(CORE)/host -I$(CORE) -I.. \
	  -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ test_poolweb.cpp ../poolweb.cpp $(CORE)/build/libcore.dylib -Wl,-rpath,$(abspath $(CORE)/build)
# the web page's JUNO / 6-OP FM lists (presetweb.cpp, GET /presets) over core/presets' index on the core's Mac library
build/test_presetweb: test_presetweb.cpp ../presetweb.cpp ../presetweb.h $(CORE)/presets/preset_index.h check.h $(CORE)/build/libcore.dylib
	@mkdir -p build
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -DCORE_MSAMP=1 -I$(CORE)/host -I$(CORE) -I.. \
	  -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ test_presetweb.cpp ../presetweb.cpp $(CORE)/build/libcore.dylib -Wl,-rpath,$(abspath $(CORE)/build)
# 0.5.0: the display's MORPH page view (morph_pi.cpp) from the scenes (core/mod/scene.h) on the core's Mac library
build/test_morph_pi: test_morph_pi.cpp ../morph_pi.cpp ../morph_pi.h ../../ui/sidecar_morph.h $(CORE)/mod/scene.h check.h $(CORE)/build/libcore.dylib
	@mkdir -p build
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -DCORE_POLY=1 -DCORE_MSAMP=1 -I$(CORE)/host -I$(CORE) -I.. \
	  -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ test_morph_pi.cpp ../morph_pi.cpp $(CORE)/build/libcore.dylib -Wl,-rpath,$(abspath $(CORE)/build)
# the INSERT FX / MASTER FX views' touch bases and defaults (insfx_pi.cpp) on the core's Mac library. insfx_pi.cpp's own
# core_port.h is the Pi's (sniprintf = the newlib subset): the copy built here leaves it out, the core's Mac port has sniprintf
build/test_insfx_pi: test_insfx_pi.cpp ../insfx_pi.cpp ../insfx_pi.h ../../ui/sidecar_insfx.h ../../ui/sidecar_mfx.h check.h $(CORE)/build/libcore.dylib
	@mkdir -p build
	sed '/#include "core_port.h"/d' ../insfx_pi.cpp > build/insfx_pi_mac.cpp
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -DCORE_POLY=1 -DCORE_MSAMP=1 -I$(CORE)/host -I$(CORE) -I.. \
	  -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ test_insfx_pi.cpp build/insfx_pi_mac.cpp $(CORE)/build/libcore.dylib -Wl,-rpath,$(abspath $(CORE)/build)
# which VOICE knobs take a finger (voice_pi.cpp EditGate) on the core's Mac library; voice_pi.cpp's own core_port.h is the Pi's: left out
build/test_voice_gate: test_voice_gate.cpp ../voice_pi.cpp ../voice_pi.h ../../ui/sidecar_voice.h check.h $(CORE)/build/libcore.dylib
	@mkdir -p build
	sed '/#include "core_port.h"/d' ../voice_pi.cpp > build/voice_pi_mac.cpp
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -DCORE_POLY=1 -DCORE_MSAMP=1 -I$(CORE)/host -I$(CORE) -I.. -I$(ENG)/Plaits -I$(ENG)/Juno -I$(ENG)/DaisySP -I$(ENG)/Sampler -I$(CORE)/../sdk -I$(RMPSRC) \
	  -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ test_voice_gate.cpp build/voice_pi_mac.cpp ../seditview_pi.cpp ../../ui/rytm_pattern.c $(CORE)/build/libcore.dylib -Wl,-rpath,$(abspath $(CORE)/build)
# TBLB: the machine view's table B fields (wgview_pi.cpp Fill) on the core's Mac library. wgview_pi.cpp includes platform.h (the
# core's host/ one here); the sidecar_wgview_* state it asks the display for is the test's own (LVGL is not built here)
build/test_wgview_pi: test_wgview_pi.cpp ../wgview_pi.cpp ../wgview_pi.h ../../ui/sidecar_wgview.h check.h $(CORE)/build/libcore.dylib
	@mkdir -p build
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -DCORE_POLY=1 -DCORE_MSAMP=1 -I$(CORE)/host -I$(CORE) -I.. -I$(ENG)/Plaits -I$(ENG)/Juno -I$(ENG)/DaisySP -I$(ENG)/Sampler -I$(CORE)/../sdk -I$(RMPSRC) \
	  -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ test_wgview_pi.cpp ../wgview_pi.cpp $(CORE)/build/libcore.dylib -Wl,-rpath,$(abspath $(CORE)/build)
# 0.5.0: the display's LOOP page view (loopview_pi.cpp) from the looper (core/loop/loop.h) on the core's Mac library
build/test_loopview_pi: test_loopview_pi.cpp ../loopview_pi.cpp ../loopview_pi.h ../../ui/sidecar_loop.h $(CORE)/loop/loop.h check.h $(CORE)/build/libcore.dylib
	@mkdir -p build
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -DCORE_POLY=1 -DCORE_MSAMP=1 -I$(CORE)/host -I$(CORE) -I.. \
	  -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ test_loopview_pi.cpp ../loopview_pi.cpp $(CORE)/build/libcore.dylib -Wl,-rpath,$(abspath $(CORE)/build)
# 0.5.0: the display's XY page view (xypad_pi.cpp) from the XY pad (core/mod/xypad.h) on the core's Mac library
build/test_xypad_pi: test_xypad_pi.cpp ../xypad_pi.cpp ../xypad_pi.h ../../ui/sidecar_xy.h $(CORE)/mod/xypad.h check.h $(CORE)/build/libcore.dylib
	@mkdir -p build
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -DCORE_POLY=1 -DCORE_MSAMP=1 -I$(CORE)/host -I$(CORE) -I.. \
	  -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ test_xypad_pi.cpp ../xypad_pi.cpp $(CORE)/build/libcore.dylib -Wl,-rpath,$(abspath $(CORE)/build)
$(CORE)/build/libcore.dylib: $(wildcard $(CORE)/*.cpp $(CORE)/*/*.cpp $(CORE)/*.h $(CORE)/*/*.h)
	@test -f $(CORE)/build/libengines.a || { echo "bundleweb: run 'make -C core engines' first"; exit 1; }
	$(MAKE) -C $(CORE) lib
# touch2: the SCOPE page's provider (scope_pi.cpp) against a stand-in tap and selected track (the test's own)
build/test_scope_pi: test_scope_pi.cpp ../scope_pi.cpp ../scope_pi.h ../../ui/sidecar_scope.h check.h
	@mkdir -p build
	$(CXX) -I$(CORE)/host $(CXXFLAGS) -Wno-unused-parameter -o $@ $< ../scope_pi.cpp
# the touchscreen's spectrum view: the analysis, the peak trace, the taps, its kept line; bench-specview: the analysis's cost
# without the sanitizers
SPECVIEW := test_specview.cpp ../specview_pi.cpp $(CORE)/fx/out.cpp $(CORE)/fx/out_measure.cpp
build/test_specview: $(SPECVIEW) ../specview_pi.h ../specview.h ../spectrum.h ../pic_rate.h ../ui_spectrum.h ../../ui/sidecar_spectrum.h $(CORE)/fx/out.h check.h
	@mkdir -p build
	$(CXX) -I$(CORE)/host $(CXXFLAGS) -o $@ $(SPECVIEW)
.PHONY: bench-specview
bench-specview:
	@mkdir -p build
	$(CXX) -I$(CORE)/host $(CXXFLAGS) -fno-sanitize=all -o build/bench_specview $(SPECVIEW)
	build/bench_specview
# the storage layer (docs/STORAGE.md): the volumes' state machine and rules, the bench on a simulated drive and a temp folder
# the first boot's grow of the SD image (sdgrow.cpp) on in-memory disks laid out by sdimg_fixture.h
build/test_sdgrow: test_sdgrow.cpp ../sdgrow.cpp ../sdgrow.h sdimg_fixture.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../sdgrow.cpp
build/test_stor_vol: test_stor_vol.cpp ../stor_vol.cpp ../stor_vol.h ../stor_out.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../stor_vol.cpp
build/test_stor_bench: test_stor_bench.cpp ../stor_bench.cpp ../stor_bench.h ../stor_vol.cpp ../stor_vol.h ../stor_out.h check.h
	@mkdir -p build
	$(CXX) $(CXXFLAGS) -o $@ $< ../stor_bench.cpp ../stor_vol.cpp
# FatFs on file images (test_stor_fatfs.cpp): Circle's addon/fatfs sources (CIRCLE_BUILD: pi/circle/build, or the main
# checkout's from a worktree), copied into build/fatfs-{fat,exfat} with the host's changes (no lock, f_mkfs, no clock,
# LFN on the stack); exfat: the STOR_EXFAT switch's two (pi/engine/build.sh: FF_FS_EXFAT 1, FF_LBA64 1).
# make fatfs-mac: the same against images macOS makes (hdiutil: MBR / GPT x FAT32 / exFAT), removed after
CIRCLE_BUILD ?= $(firstword $(wildcard ../../circle/build/circle) $(shell git -C ../../.. worktree list --porcelain 2>/dev/null | sed -n '1s/^worktree //p')/pi/circle/build/circle)
FATFS_SRC ?= $(if $(filter %/circle,$(CIRCLE_BUILD)),$(CIRCLE_BUILD),$(CIRCLE_BUILD)/circle)/addon/fatfs
FATFS_HOST := -e 's/^\#define FF_FS_REENTRANT.*/\#define FF_FS_REENTRANT 0/' -e 's/^\#define FF_USE_MKFS.*/\#define FF_USE_MKFS 1/' \
	      -e 's/^\#define FF_FS_NORTC.*/\#define FF_FS_NORTC 1/' -e 's/^\#define FF_USE_LFN.*/\#define FF_USE_LFN 1/'
STOR_EXFAT_SED := -e 's/^\#define FF_FS_EXFAT.*/\#define FF_FS_EXFAT 1/' -e 's/^\#define FF_LBA64.*/\#define FF_LBA64 1/'
build/fatfs-%/ff.h: $(FATFS_SRC)/ff.c $(FATFS_SRC)/ffconf.h
	@test -f $(FATFS_SRC)/ff.c || { echo "fatfs: no $(FATFS_SRC) (CIRCLE_BUILD=.../pi/circle/build)"; exit 1; }
	@mkdir -p $(dir $@)
	cp $(FATFS_SRC)/ff.c $(FATFS_SRC)/ff.h $(FATFS_SRC)/diskio.h $(FATFS_SRC)/ffunicode.c $(dir $@)
	sed $(FATFS_HOST) $(if $(filter exfat,$*),$(STOR_EXFAT_SED),) $(FATFS_SRC)/ffconf.h > $(dir $@)ffconf.h
FATFS_DEPS = test_stor_fatfs.cpp ../stor_vol.cpp ../stor_vol.h check.h
# the DWC2 gadget's EP0 and endpoint cancel (test_gadget_ep0.cpp): Circle's dwusbgadgetendpoint*.cpp with the Pi 4
# gadget patch stack (pi/engine/build.sh's order, up to circle-gadget-unplug.patch), copied into build/dwc and patched
# there, on a fake register file (shim_dwc/)
DWC_ROOT := $(if $(filter %/circle,$(CIRCLE_BUILD)),$(CIRCLE_BUILD),$(CIRCLE_BUILD)/circle)
DWC_PATCHES := $(addprefix ../../circle/,circle-gadget.patch circle-gadget-wake.patch circle-gadget-reset.patch \
	       circle-gadget-mirror.patch circle-gadget-softconnect.patch circle-gadget-stray.patch \
	       circle-gadget-unplug.patch)
build/dwc/.patched: $(DWC_PATCHES) ../../circle/gadget_wake.h ../../circle/gadget_flush.h
	@test -f $(DWC_ROOT)/lib/usb/gadget/dwusbgadgetendpoint0.cpp || { echo "test_gadget_ep0: no Circle at $(DWC_ROOT) (CIRCLE_BUILD=.../pi/circle/build)"; exit 1; }
	@rm -rf build/dwc && mkdir -p build/dwc/lib/usb
	@cp -R $(DWC_ROOT)/include build/dwc/ && cp -R $(DWC_ROOT)/lib/usb/gadget build/dwc/lib/usb/
	@cp ../../circle/gadget_wake.h build/dwc/include/circle/usb/gadget/gadgetwake.h
	@cp ../../circle/gadget_flush.h build/dwc/include/circle/usb/gadget/gadgetflush.h
	@cd build/dwc && for p in $(DWC_PATCHES); do patch -s -p1 < ../../$$p || exit 1; done
	@touch $@
# the real OnTransferDropped bodies of CSidecarMIDIEP, CNcmEP and CMirrorEP (the text between the braces), included by the
# test's stand-ins (they name the members as the classes do): a changed body is compiled and run, a renamed one fails here
build/drop_midi.inc: DROPCLS := CSidecarMIDIEP
build/drop_ncm.inc: DROPCLS := CNcmEP
build/drop_mirror.inc: DROPCLS := CMirrorEP
build/drop_%.inc: ../sidecar_gadget.cpp
	@mkdir -p build
	@awk -v cls=$(DROPCLS) 'index($$0, "void " cls "::OnTransferDropped (boolean bIn)") == 1 {f=1; next} f && !s && /^\{$$/ {s=1; next} f && s && /^\}$$/ {exit} f && s {print}' ../sidecar_gadget.cpp > $@
	@test -s $@ || { echo "test_gadget_ep0: no $(DROPCLS)::OnTransferDropped in sidecar_gadget.cpp"; exit 1; }
# What the web server keeps of a request's address, Host, Origin and Referer (test_http_headers.cpp): Circle's real HTTP daemon with
# the circle-http-*.patch chain, in the order of build.sh, and once without each of the last two: the cases a patch cures must fail there.
HTTP_PATCHES := $(patsubst %,../../circle/circle-http-%.patch,origin auth case ws toolong longuri)
build/test_http_headers: test_http_headers.cpp ../wifi_conf.cpp ../wifi_conf.h check.h $(HTTP_PATCHES) $(DWC_ROOT)/lib/net/httpdaemon.cpp
	@set -e; W=build/http; for v in toolong longuri full; do \
	    mkdir -p $$W/$$v/lib/net; cp -R $(DWC_ROOT)/include $$W/$$v/; cp $(DWC_ROOT)/lib/net/*.cpp $$W/$$v/lib/net/; \
	    for p in $(abspath $(HTTP_PATCHES)); do case $$p in *-$$v.patch) ;; *) (cd $$W/$$v && patch -s -F0 -p1 < $$p);; esac; done; \
	    $(CXX) $(TCP_FLAGS) -fsanitize=address -I$$W/$$v/include -I. -o $$W/test_$$v test_http_headers.cpp ../wifi_conf.cpp $$W/$$v/lib/net/httpdaemon.cpp $$W/$$v/lib/net/ipaddress.cpp; done; \
	  CASE=works $$W/test_toolong; CASE=works $$W/test_longuri; \
	  for t in toolong-origin toolong-referer toolong-host longuri-path longuri-params; do v=$${t%-*}; t=$${t#*-}; \
	    if CASE=$$t $$W/test_$$v >/dev/null 2>$$W/err; then echo "test_http_headers: $$t passes without circle-http-$$v.patch"; exit 1; fi; \
	    echo "  test_http_headers: without circle-http-$$v.patch $$t fails as required: $$(head -1 $$W/err)"; done; \
	  cp $$W/test_full $@
# a USB MIDI device unplugged, on Circle's own USB host code (test_usb_unplug.cpp): the clean Circle's lib/usb and headers in
# build/usb, patched with build.sh's USB patches in build.sh's order (read from it: a patch it does not apply is not here), built for
# both boards on a fake controller (shim_usb/). "make build/test_usb_unplug_base": the same without circle-midi-unplug.patch (fails)
USBU_SKIP := gadget|fatfs|mdns|http|tcp|rp1dsi|memory64
USBU_LIST := $(shell sed -n 's,.*patch -p1 < /repo/pi/circle/\(circle-[a-z0-9-]*\.patch\).*,\1,p' ../build.sh | grep -vE '$(USBU_SKIP)')
USBU_SRC := $(addprefix lib/usb/,usbdevice.cpp usbfunction.cpp usbendpoint.cpp usbrequest.cpp usbhostcontroller.cpp usbconfigparser.cpp usbstring.cpp \
	    usbmidi.cpp usbmidihost.cpp xhciusbdevice.cpp xhciendpoint.cpp xhciring.cpp xhcislotmanager.cpp xhcirootport.cpp) \
	    $(addprefix lib/,device.cpp devicenameservice.cpp numberpool.cpp ptrlist.cpp classallocator.cpp)
USBU_DEPS = test_usb_unplug.cpp ../build.sh $(addprefix ../../circle/,$(USBU_LIST)) $(wildcard shim_usb/*.h shim_usb/circle/*.h shim_usb/circle/usb/*.h shim_usb/circle/sched/*.h)
define USBU_BUILD
	@test -f $(DWC_ROOT)/lib/usb/usbmidihost.cpp || { echo "test_usb_unplug: no Circle at $(DWC_ROOT) (CIRCLE_BUILD=.../pi/circle/build)"; exit 1; }
	@rm -rf $@_src && mkdir -p $@_src/lib
	@cp -R $(DWC_ROOT)/include $@_src/ && cp -R $(DWC_ROOT)/lib/usb $@_src/lib/ && cp $(filter-out lib/usb/%,$(USBU_SRC:%=$(DWC_ROOT)/%)) $@_src/lib/
	@cd $@_src && for p in $(1); do patch -s -p1 < ../../../../circle/$$p || exit 1; done
	@rm -f $(patsubst shim_usb/%,$@_src/include/%,$(wildcard shim_usb/*.h shim_usb/circle/*.h shim_usb/circle/usb/*.h shim_usb/circle/sched/*.h))
	for b in 4 5; do $(CXX) -std=c++17 -O1 -g -w -DAARCH=64 -DRASPPI=$$b -fsanitize=address,undefined -fno-sanitize=alignment -fno-sanitize-recover=all \
	  -Ishim_usb -I$@_src/include -o $@_$$b test_usb_unplug.cpp $(USBU_SRC:%=$@_src/%) || exit 1; done
	@printf '#!/bin/sh\nset -e\n"$$0_4"; "$$0_5"\n' > $@ && chmod +x $@
endef
build/test_usb_unplug: $(USBU_DEPS)
	$(call USBU_BUILD,$(USBU_LIST))
build/test_usb_unplug_base: $(USBU_DEPS)
	$(call USBU_BUILD,$(filter-out circle-midi-unplug.patch,$(USBU_LIST)))
build/test_gadget_ep0: test_gadget_ep0.cpp ../mirror_ep.h ../ep_stop.h ../sidecar_gadget.cpp build/dwc/.patched build/drop_midi.inc build/drop_ncm.inc build/drop_mirror.inc $(wildcard shim_dwc/*.h shim_dwc/circle/*.h shim_dwc/circle/usb/*.h shim_dwc/circle/usb/gadget/*.h) check.h
	@# the stand-ins stop an endpoint as the real classes do (the descriptor's number and direction): the statement is in the source
	@grep -q 'ep_stop::stop (\*this, GetEPNumber (), GetDirection () == DirectionIn);' ../sidecar_gadget.cpp || { echo "test_gadget_ep0: CSidecarMIDIEP::Stop changed (the stand-in CMidiTestEP follows it)"; exit 1; }
	@grep -q 'ep_stop::stop (\*this, m_nEP, m_Role != RoleOut);' ../sidecar_gadget.cpp || { echo "test_gadget_ep0: CNcmEP::Stop changed (CNcmTestEP follows it)"; exit 1; }
	@# the stop times are logged where a real bus suspend reaches them (LogStats), not in CSidecarGadget::OnSuspend (UpdatePlugAndPlay / SoftConnect only)
	@grep -q '^	LogSuspendStops (pLogger);' ../sidecar_gadget.cpp || { echo "test_gadget_ep0: LogStats does not call LogSuspendStops"; exit 1; }
	@awk '/^void CSidecarGadget::OnSuspend/ {f=1} f && /ep_stop::take/ {bad=1} f && /^}/ {f=0} END {exit bad}' ../sidecar_gadget.cpp || { echo "test_gadget_ep0: CSidecarGadget::OnSuspend takes the stop stats again (a bus suspend never calls it)"; exit 1; }
	@# the real dwusbgadget.cpp (the suspended-state acknowledgement of the OUT EP's EP disabled) compiles against the patched headers
	@grep -q 'DWHCI_DEV_OUT_EP_INT_EP_DISABLED);.*circle-gadget-unplug' build/dwc/lib/usb/gadget/dwusbgadget.cpp || { echo "test_gadget_ep0: dwusbgadget.cpp has no suspended-state EP disabled ack"; exit 1; }
	$(CXX) -std=c++17 -fsyntax-only -w -Ibuild/dwc/include build/dwc/lib/usb/gadget/dwusbgadget.cpp
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=all \
	  -Ishim_dwc -Ibuild/dwc/include -I. -I.. -o $@ $< build/dwc/lib/usb/gadget/dwusbgadgetendpoint.cpp \
	  build/dwc/lib/usb/gadget/dwusbgadgetendpoint0.cpp
build/test_stor_fatfs: build/fatfs-fat/ff.h $(FATFS_DEPS)
	cc -O1 -g -w -c -o build/fatfs-fat/ff.o build/fatfs-fat/ff.c && cc -O1 -g -w -c -o build/fatfs-fat/ffunicode.o build/fatfs-fat/ffunicode.c
	$(CXX) $(CXXFLAGS) -Ibuild/fatfs-fat -o $@ test_stor_fatfs.cpp ../stor_vol.cpp build/fatfs-fat/ff.o build/fatfs-fat/ffunicode.o
# the power cut inside a rename, after each sector write (fat_card.h): the core's Mac library with its card on that FatFs
build/test_rename_cut: test_rename_cut.cpp fat_card.cpp fat_card.h ../fat_twin.cpp ../fat_twin.h ../update.cpp ../fsweb.cpp ../wifi_conf.cpp build/fatfs-fat/ff.h check.h $(CORE)/build/libcore.dylib
	cc -O1 -g -w -c -o build/fatfs-fat/ff.o build/fatfs-fat/ff.c && cc -O1 -g -w -c -o build/fatfs-fat/ffunicode.o build/fatfs-fat/ffunicode.c
	$(CXX) -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -DCORE_POLY=1 -DCORE_MSAMP=1 -DFSWEB_HOST -I$(CORE)/host -I$(CORE) -I.. -Ibuild/fatfs-fat -I$(RMPSRC) -I$(ENG)/Plaits -I$(ENG)/Juno -I$(ENG)/DaisySP -I$(ENG)/Sampler -I$(CORE)/../sdk \
	  -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ test_rename_cut.cpp fat_card.cpp ../fat_twin.cpp ../update.cpp ../fsweb.cpp ../wifi_conf.cpp build/fatfs-fat/ff.o build/fatfs-fat/ffunicode.o \
	  $(CORE)/build/libcore.dylib -Wl,-rpath,$(abspath $(CORE)/build)
# the Pi's FF_USE_LFN 3 (ff_memalloc: dir_clear's 32 KB zero-fill buffer) instead of the host's 1
build/fatfs-lfn3/ff.h: $(FATFS_SRC)/ff.c $(FATFS_SRC)/ffconf.h
	@mkdir -p $(dir $@)
	cp $(FATFS_SRC)/ff.c $(FATFS_SRC)/ff.h $(FATFS_SRC)/diskio.h $(FATFS_SRC)/ffunicode.c $(dir $@)
	sed $(FATFS_HOST) -e 's/^\#define FF_USE_LFN.*/\#define FF_USE_LFN 3/' $(FATFS_SRC)/ffconf.h > $(dir $@)ffconf.h
build/test_stor_fatfs_lfn3: build/fatfs-lfn3/ff.h $(FATFS_DEPS)
	cc -O1 -g -w -c -o build/fatfs-lfn3/ff.o build/fatfs-lfn3/ff.c && cc -O1 -g -w -c -o build/fatfs-lfn3/ffunicode.o build/fatfs-lfn3/ffunicode.c
	$(CXX) $(CXXFLAGS) -Ibuild/fatfs-lfn3 -o $@ test_stor_fatfs.cpp ../stor_vol.cpp build/fatfs-lfn3/ff.o build/fatfs-lfn3/ffunicode.o
build/test_stor_fatfs_exfat: build/fatfs-exfat/ff.h $(FATFS_DEPS)
	cc -O1 -g -w -c -o build/fatfs-exfat/ff.o build/fatfs-exfat/ff.c && cc -O1 -g -w -c -o build/fatfs-exfat/ffunicode.o build/fatfs-exfat/ffunicode.c
	$(CXX) $(CXXFLAGS) -Ibuild/fatfs-exfat -o $@ test_stor_fatfs.cpp ../stor_vol.cpp build/fatfs-exfat/ff.o build/fatfs-exfat/ffunicode.o
MACIMG := build/macimg
fatfs-mac: build/test_stor_fatfs build/test_stor_fatfs_exfat
	@rm -rf $(MACIMG); mkdir -p $(MACIMG)
	hdiutil create -quiet -size 64m -fs "MS-DOS FAT32" -layout MBRSPUD -volname SIDECAR -o $(MACIMG)/fat32-mbr.dmg
	hdiutil create -quiet -size 64m -fs "MS-DOS FAT32" -layout GPTSPUD -volname SIDECAR -o $(MACIMG)/fat32-gpt.dmg
	hdiutil create -quiet -size 64m -fs ExFAT -layout MBRSPUD -volname SIDECAR -o $(MACIMG)/exfat-mbr.dmg
	hdiutil create -quiet -size 64m -fs ExFAT -layout GPTSPUD -volname SIDECAR -o $(MACIMG)/exfat-gpt.dmg
	./build/test_stor_fatfs $(MACIMG) && ./build/test_stor_fatfs_exfat $(MACIMG); s=$$?; rm -rf $(MACIMG); exit $$s
content: build/test_content
	./build/test_content
# Linked with the core's Mac library (make -C core lib, as test_bundleweb), compiled with its feature flags: a list of
# core sources and flags of its own here drifted from core/Makefile's (CORE_POLY, CORE_MSAMP and every new .cpp) and the
# target stopped building. The engines' headers too (core/build/engines: make -C core engines copies them).
CONTENT_FLAGS := -std=c++17 -O1 -g -Wall -Wextra -Wno-unused-parameter -ffp-contract=fast -DCORE_POLY=1 -DCORE_MSAMP=1 \
  -I$(CORE) -I$(CORE)/host -I$(RMPSRC) $(ENG_INC) $(ENG_FLAGS)
# (bridge::tick calls the display's MORPH / XY / SONG pages' Tick: their portable halves linked too; test_content has
# its own song_pi::Tick)
BRIDGE_SRC := ../bridge.cpp ../morph_pi.cpp ../loopview_pi.cpp ../xypad_pi.cpp ../song_pi.cpp
build/test_content: test_content.cpp $(BRIDGE_SRC) ../bridge.h check.h $(CORE)/build/libcore.dylib
	@mkdir -p build
	$(CXX) $(CONTENT_FLAGS) -o $@ $< $(filter-out ../song_pi.cpp,$(BRIDGE_SRC)) $(CORE)/build/libcore.dylib -Wl,-rpath,$(abspath $(CORE)/build)
# bridge::keys_ui (Settings > MIDI on the touchscreen, 0.5.0): the same build as content's
build/test_keys_ui: test_keys_ui.cpp $(BRIDGE_SRC) ../bridge.h check.h $(CORE)/build/libcore.dylib
	@mkdir -p build
	$(CXX) $(CONTENT_FLAGS) -I.. -o $@ $< $(BRIDGE_SRC) $(CORE)/build/libcore.dylib -Wl,-rpath,$(abspath $(CORE)/build)
# Circle's TCP close handling (test_tcp_closewait.cpp): the real lib/net/tcpconnection.cpp and its helpers (netbuffer, queues,
# checksum, RTO calculator) copied from the Circle tree by tcp_trees.sh into one tree per patch set under a work folder: "full" with
# every pi/circle/circle-tcp-*.patch applied, "base" with none and "no-<name>" with all but one; the timer, event, logger and
# network layer are stubs (shim_tcp/). The test must pass on "full" and FAIL on every other tree: so each patch is what some
# scenario tests, and a patch that is missing from the build is caught. A Circle that fixes something itself makes the patch not
# apply, which stops here and says so. build.sh must apply every patch (its apply_chain.sh line is checked below).
TCP_FILES := lib/net/tcpconnection.cpp lib/net/netbuffer.cpp lib/net/netbufferqueue.cpp lib/net/ipaddress.cpp lib/net/reassemblyqueue.cpp \
             lib/net/retranstimeoutcalc.cpp lib/net/netconnection.cpp lib/net/checksumcalculator.cpp lib/ptrlist.cpp
TCP_PATCHES := $(wildcard ../../circle/circle-tcp-*.patch)
TCP_FLAGS := -std=c++17 -O1 -g -w -DRASPPI=4 -DAARCH=64 -D__circle__=1 -DSTDLIB_SUPPORT=0
# Everything the recipe writes lives in a work folder of its own (build/tcp.<pid>), removed at the end, and the test binary is
# put in place by one rename: two makes in the same folder (or a make -j) cannot take each other's trees or binary away.
build/test_tcp_closewait: test_tcp_closewait.cpp shim_tcp/tcp_stubs.cpp shim_tcp/tcp_host.h check.h tcp_trees.sh $(TCP_PATCHES) $(DWC_ROOT)/lib/net/tcpconnection.cpp
	@test -f $(DWC_ROOT)/lib/net/tcpconnection.cpp || { echo "test_tcp_closewait: no Circle at $(DWC_ROOT) (CIRCLE_BUILD=.../pi/circle/build)"; exit 1; }
	@mkdir -p build
	@# build.sh puts the chain in through apply_chain.sh (test_apply_chain.sh checks the order): every patch must be on that line
	@for n in closewait finretx timeouts; do \
	  grep '^\$$PC/apply_chain.sh ' ../build.sh | grep -q "circle-tcp-$$n.patch" || { echo "test_tcp_closewait: build.sh does not apply circle-tcp-$$n.patch"; exit 1; }; done
	@set -e; W=build/tcp.$$$$; trap 'rm -rf $$W' EXIT; rm -rf $$W; mkdir -p $$W; \
	  ./tcp_trees.sh $(DWC_ROOT) $$W/src $(TCP_FILES); \
	  for v in $$(ls $$W/src | grep -vx pristine); do \
	    $(CXX) $(TCP_FLAGS) -I$$W/src/$$v/include -I. -o $$W/test_$$v test_tcp_closewait.cpp shim_tcp/tcp_stubs.cpp $(addprefix $$W/src/$$v/,$(TCP_FILES)); done; \
	  for v in $$(ls $$W/src | grep -vx pristine | grep -vx full); do \
	    if $$W/test_$$v >/dev/null 2>$$W/$$v.err; then echo "test_tcp_closewait: the test passes on the tree '$$v' (a patch is not tested)"; exit 1; fi; \
	    echo "  test_tcp_closewait: $$v fails as required: $$(head -1 $$W/$$v.err)"; done; \
	  cp $$W/test_full $$W/out && mv -f $$W/out $@
# A UDP datagram that cannot be sent (test_udp_unreach.cpp), against Circle's real network code copied from the tree, with and without
# pi/circle/circle-udp-unreach.patch: every scenario passes with it, and all but "works" fail without it. The Circle tree is only read.
UDP_FILES := $(addprefix lib/net/,socket.cpp netsocket.cpp transportlayer.cpp netconnection.cpp udpconnection.cpp tcpconnection.cpp tcprejector.cpp \
             reassemblyqueue.cpp retranstimeoutcalc.cpp networklayer.cpp icmphandler.cpp igmphandler.cpp routecache.cpp linklayer.cpp arphandler.cpp \
             netbuffer.cpp netbufferqueue.cpp netqueue.cpp netconfig.cpp ipaddress.cpp checksumcalculator.cpp) lib/macaddress.cpp lib/ptrarray.cpp lib/ptrlist.cpp
UDP_PATCH := ../../circle/circle-udp-unreach.patch
build/test_udp_unreach: test_udp_unreach.cpp shim_tcp/udp_stubs.cpp shim_tcp/udp_host.h check.h $(UDP_PATCH) $(DWC_ROOT)/lib/net/udpconnection.cpp
	@test -f $(DWC_ROOT)/lib/net/udpconnection.cpp || { echo "test_udp_unreach: no Circle at $(DWC_ROOT) (CIRCLE_BUILD=.../pi/circle/build)"; exit 1; }
	@mkdir -p build
	@set -e; W=build/udp.$$$$; trap 'rm -rf $$W' EXIT; rm -rf $$W; \
	  for v in base full; do mkdir -p $$W/$$v/lib/net; cp -R $(DWC_ROOT)/include $$W/$$v/; for f in $(UDP_FILES); do cp $(DWC_ROOT)/$$f $$W/$$v/$$f; done; done; \
	  (cd $$W/full && patch -s -F0 -p1 < $(abspath $(UDP_PATCH))); \
	  for v in base full; do $(CXX) $(TCP_FLAGS) -fsanitize=address -I$$W/$$v/include -I. -o $$W/test_$$v test_udp_unreach.cpp shim_tcp/udp_stubs.cpp $(addprefix $$W/$$v/,$(UDP_FILES)); done; \
	  $$W/test_base works; \
	  for t in noroute connected readdress log; do \
	    if $$W/test_base $$t >/dev/null 2>$$W/err; then echo "test_udp_unreach: $$t passes without the patch"; exit 1; fi; \
	    echo "  test_udp_unreach: without the patch $$t fails as required: $$(head -1 $$W/err)"; done; \
	  cp $$W/test_full $$W/out && mv -f $$W/out $@
clean:
	rm -rf build
