# plugins/ufx_pingpong/Makefile - PINGPONG, the example Plugin API 3 user effect (pingpong.c; MIT).
#   make a64        ufx_pingpong.a64.rmp (aarch64-none-elf-gcc from PATH, else the rytm-circle Docker image)
#   make fixtures   also copied to core/tests/api3_pkgs (core/tests/test_api3.cpp loads it; CI has no AArch64 compiler)
NAME := ufx_pingpong
SRCS := pingpong.c
include ../../sdk/rmp/plugin.mk
fixtures: a64
	cp ufx_pingpong.a64.rmp ../../core/tests/api3_pkgs/
.PHONY: fixtures

# host tests: the plugin's render built native (no AArch64 compiler needed) against the host-side harness
#   make host-test
# -ffp-contract=off: the render hashes (test_pingpong.cpp) must not depend on the compiler's fused multiply-adds
HT_FLAGS := -O2 -ffp-contract=off -DRMP_NATIVE -I../../sdk -I../../sdk/rmp
build/host/pingpong.o: pingpong.c manifest.json
	@mkdir -p build/host
	cc -std=c11 $(HT_FLAGS) -c -o $@ pingpong.c
build/host/test_pingpong: test_pingpong.cpp build/host/pingpong.o
	c++ -std=c++17 $(HT_FLAGS) -o $@ test_pingpong.cpp build/host/pingpong.o -lm
host-test: build/host/test_pingpong
	python3 check_manifest.py
	./build/host/test_pingpong
.PHONY: host-test
