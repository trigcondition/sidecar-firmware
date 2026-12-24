#!/bin/bash
# pi/circle/test_make_sd_dual.sh: make-sd-dual.sh refuses a kernel with the LFOs' trial switch (a dev build), so a release
# card cannot carry it. Fake kernels with the version stamp, the Pi 5 lines and the gadget line; no card is written.
# Run: pi/circle/test_make_sd_dual.sh
set -euo pipefail
cd "$(dirname "$0")"
fail() { echo "test_make_sd_dual: FAIL: $*"; exit 1; }
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
F=$(../../tools/lfo_rytm_feature.sh); [ -n "$F" ] || fail "no feature string"
STAMP='==== rytm-pi engine ==== Sidecar 0.6.0 (abc1234), x'
printf '%s\n' "$STAMP" > "$T/k4"
printf '%s\nboard: Raspberry Pi 5 build (kernel_2712.img)\ngadget: USB-C Sidecar\n' "$STAMP" > "$T/k5"
echo sdboot > "$T/sdb"
mkdir -p "$T/build/circle/boot"
for f in start4.elf fixup4.dat bcm2711-rpi-4-b.dtb armstub8-rpi4.bin bcm2712-rpi-5-b.dtb bcm2712d0-rpi-5-b.dtb bcm2712d0.dtbo LICENCE.broadcom COPYING.linux; do echo x > "$T/build/circle/boot/$f"; done
# the Wi-Fi firmware step must find its files already (no download): fake ones, it stops later at the licence text
mkdir -p "$T/build/circle/addon/wlan/firmware" "$T/build/fw5"
echo "FIRMWARE ?= fake" > "$T/build/circle/addon/wlan/firmware/Makefile"
for x in bin txt clm_blob; do echo x > "$T/build/fw5/brcmfmac43455-sdio.raspberrypi,5-model-b.$x"; done
echo x > "$T/build/fw5/copyright-fake"
run() { OUT=$T/out CIRCLE_BUILD=$T/build bash ./make-sd-dual.sh "$1" "$T/sdb" "$2" 2>&1 || true; }
O=$(run "$T/k4" "$T/k5"); grep -q "LFO trial switch" <<<"$O" && fail "a clean kernel pair was refused for the LFO switch: $O"
printf '%s\n' "$F" >> "$T/k4"; O=$(run "$T/k4" "$T/k5"); grep -q "LFO trial switch" <<<"$O" || fail "the Pi 4 kernel with the feature string was not refused: $O"
printf '%s\n' "$STAMP" > "$T/k4"; printf '%s\n' "$F" >> "$T/k5"; O=$(run "$T/k4" "$T/k5"); grep -q "LFO trial switch" <<<"$O" || fail "the Pi 5 kernel with the feature string was not refused: $O"
printf '%s\n' "$STAMP" 'usbstress: x' > "$T/k4"; O=$(run "$T/k4" "$T/k5"); grep -q "USB stress test build" <<<"$O" || fail "a USB_STRESS=1 kernel was not refused: $O"
echo "test_make_sd_dual: ok"
