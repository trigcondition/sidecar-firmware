# Sidecar | Expander: firmware

> **`dev` is the development branch: unstable, not a release.** It carries work after Sidecar 0.5.3 and can need matching
> builds of both repos; flash at your own risk; keep your 0.5.3 firmware for rollback. Use `main` for a release. Pull
> requests go to `dev` (see CONTRIBUTING.md).

The source of the Sidecar firmware: the engine that runs on a **Raspberry Pi 4B or Pi 5** on the USB port of an Analog
Rytm MKII, or of an Analog Four MKII, and adds voices, effects and a sequencer to it. One SD card boots both boards. The
Pi 4B is the main target, and the one the measurements are made on; the Pi 5 scales its HDMI picture.

**Questions, or want to show what you made? Join the community:** <https://trigcondition.github.io/sidecar-expander/about/community/>

> **Sidecar Mini (Teensy 4.1) is phased out.** It is frozen at 0.1.0: no new features. Its source stays in `teensy/`
> and in the history (commit `101a3fb`) for reference, and the 0.1.0 release stays downloadable.

This repository holds the source of **Sidecar 0.6.2**, a small fixes release for the Pi after 0.6.1. It updates the Pi from the web page
(Settings > Update, one `.scu` file; how it works and what to do after an SD card error: [docs/web-update.md](docs/web-update.md)).
**The Rytm firmware stays 0.6.0: there is nothing to flash.** Pi 0.6.2 with Rytm 0.6.0 is the pair
that belongs together. **What 0.6.2 fixes** since 0.6.1, in plain words:

- **Safer web page.** With the pairing switched off, other websites can no longer send commands to the Sidecar. Updating is advised.
- **A track on JUNO keeps the knobs you saved with its kit.** The Sidecar could put the CUT, RES, ENV, ATK, DEC and REL of the factory or
  list patch over your own settings in the kit you were working in: after a change of kit, pattern or project, at the first hit after a
  start, and on steps with a PAT lock or with an LFO on PAT. The saved kit was only touched if you saved it afterwards. The patch's own
  knobs still come when you choose a patch: turn PAT on the SRC page, pick a row in the bank list, or choose JUNO in the machine list. If
  the track has not played JUNO yet, they come with its first hit. Two JUNO tracks that share a voice (RS/CP, MT/HT, CH/OH, CY/CB) keep
  their knobs, and PAT sent by MIDI from outside no longer brings a patch's. A kit saved on 0.6.0 or 0.6.1 plays the JUNO knobs that are
  saved in it: if one sounds different now, choose its patch again and save the kit.
- **A change made in the first seconds after the Sidecar starts belongs to the kit you are in.** An LFO, insert, scene or XY setting changed
  before the project was read was saved as the project's default, and then showed up in other kits. Only in a project that had no such
  settings yet.
- **Step repeats in UPDN mode with a big chord no longer upset the sequencer.** A step with RTRG on, MODE UPDN and five or more notes
  over four octaves (six or more over three) ran out of room for its notes: it could play wrong notes or disturb the Sidecar.
- **No more notes left sounding until STOP.** Many fast step repeats on several tracks at once could leave a note on.
- **A lock set while you hold a trig goes on the step you see.** After the pattern got shorter than the page you were on, it went on a
  step of a page that was no longer shown.
- **An update that cannot be finished at once is tried again.** Before, the screen could stay on "TRIAL: MAKING IT PERMANENT" until a
  restart; now the Sidecar keeps trying, and the screens say when it needs a restart
  ([docs/web-update.md](docs/web-update.md)).

**What 0.6.1 fixed** since 0.6.0:

- **A MIDI keyboard on the Sidecar plays and records poly tracks of every machine.** On a poly track with JUNO, PLAITS, DAISYSP, DSP SAMPLE,
  MD, SAMPLER or a user machine the keys were silent and nothing was recorded. On the other machines RECORD + PLAY often recorded nothing
  with KEYBOARD ROUTE on SELECTED. The keyboard now follows the track selected on the Rytm, on any page.
- **An OSC target that is not on the network no longer restarts the Sidecar.** Only for OSC with a target address set by hand; OSC is
  off by default. Nothing is sent until the address can be reached.
- **The web page's commands refuse another site's name** (DNS rebinding over the USB-C cable). Use `http://sidecar.local` or the
  Sidecar's address, as before.
- **A power cut while the Sidecar saves** or finishes an update could lose a file at the next start (rare). An import that was
  interrupted is finished at the next start and no longer deletes files saved in the meantime (docs/STORAGE.md, docs/BUNDLES.md).
- **OSC names the Rytm's own tracks right** when their track channels were changed in the Rytm's MIDI settings (docs/osc-out.md).
- **PERF locks on the send effects** no longer stay off after a USB hiccup at the start. They need 0.6.0 or newer on the Rytm and the Pi.

Known issue: on a poly track, or a track with SYN off, that has not played its own sound since the start, the Sidecar can keep the
previous machine after a change of machine or kit. With SYN on, hit the track's pad once.

Release notes: <https://trigcondition.github.io/sidecar-expander/release-notes/#sidecar-062>.

Sidecar 0.6.0 was a leaner Rytm, for the Pi and the Rytm (OS 1.74 only; see below for what the Pi does without the Rytm part).
**What 0.6.0 added** since 0.5.3, in plain words:

- **FX OFFLOAD**: the Pi plays the Rytm's own delay and reverb, so the Rytm has time to spare. It is on by default for a project
  that has never answered, when the Rytm can take it; the first time, the Rytm's PROJECT page opens with a notice (YES keeps it,
  NO goes back to the Rytm's own effects). It switches only while the Rytm is stopped.
- **PERF and scene locks on the send effects**: the Rytm's PERF macros and scenes move SFX 1 / SFX 2 and the SEND FX pages' knobs.
- **LFO 2**, a second Rytm-style LFO per track on the Rytm's LFO key (it runs while FX OFFLOAD is on). A kit takes LFO 2 rows only
  from its own file, not from the project's default LFO file; every row change goes to the black box with its source.
- **Slower knobs** on the Sidecar's pages (a number knob moves a unit per three counts), **the Rytm's pattern** (A01 to H16) in the
  bottom bar, and **two fingers on the XY page** (the pad also starts a little lower).
- **Rytm load** on the web page (Settings > Rytm load): the Rytm's mean and longest audio block, with a button to copy the numbers.
  Off until you switch it on.
- **The Sidecar LFOs take the track's own targets** by default (LINK gives them every target), with a FADE knob.
- **Fixed:** a 4 GB Raspberry Pi 5 that restarted by itself on the test builds (the Circle memory64 patch, `pi/circle/circle-bp-memory64.patch`).
- **Paired tracks use their own sends**: RS/CP, MT/HT, CH/OH and CY/CB share a voice, and every hit takes its own track's sends and pan.
- **BANK menu copy, paste and clear** of another pattern take its poly tracks along and leave the pattern you are in alone.
- **Samples load while you play** without every voice dropping out, and edits made while a project loads no longer land in the old one.
- **Fixed:** PLAITS' WAVETABLE model could read past its table at the end of its knobs (high notes), which muted the voice.
- The looper is still off (docs/looper.md).

**From 0.5.3 or older, update both:** the Pi to 0.6.2 and the Rytm to 0.6.0. The Pi keeps working with a Rytm on older firmware, without FX
OFFLOAD, LFO 2 and the load meter; a Rytm 0.6.0 on an older Pi was not tested.

Release notes: <https://trigcondition.github.io/sidecar-expander/release-notes/#sidecar-060>.

Sidecar 0.5.3 was the fixes release after 0.5.2: heavy projects lag less (the Rytm side, issue #64), a quiet Rytm until a Sidecar
says hello, project switches without the long keep / trash question, send FX kept after a Pi-only reboot, and PRE send FX in phase
(<https://trigcondition.github.io/sidecar-expander/release-notes/#sidecar-053>).

Sidecar 0.5.2 was the feature release after 0.5.1.2: MORPH with scene edit on the Rytm's own pages, SIDECHAIN with a key band and MON,
WAVETABLE v2 with MAKE WT, the MIDI page's learn rows, CHORD REC, the pixel accent with a header status strip, and the first
re-hello (<https://trigcondition.github.io/sidecar-expander/release-notes/#sidecar-052>).

Sidecar 0.5.1.2 was a small Pi-only fix after 0.5.1.1 (the Rytm files stayed 0.5.1.1's). Its fixes: FILL opens after the Pi starts
or updates while the Rytm is already on (the Pi claims the keys on the first Rytm message it hears and again about every 2 s), the
CONNECTED screen no longer stays up or comes back, and `/status` shows `hellos` and `capsKnown`
(<https://trigcondition.github.io/sidecar-expander/release-notes/#sidecar-0512>).

Sidecar 0.5.1.1 was the fixes release after 0.5.1 (a fourth number: it sits between 0.5.1 and
0.5.2). It updates the Pi from the web page (Settings > Update, one `.scu` file) on a Pi that runs 0.5.1 or 0.5.0, and the Rytm
side has two small elemod files to flash (the Pi 0.5.1.1 also runs with the Rytm still on 0.5.0). **What 0.5.1.1 adds** since
0.5.1, in plain words:

- **Download the black box** from Settings > About in the web page: one file to send with a bug report, secrets masked.
- **Lag diagnostics:** a "Lag now" marker and the Rytm's report timing in the black box; loading a project no longer holds
  the control pass for 10 ms.
- **Catalog audio previews:** listen to a community machine in the catalog before you install it (the browser streams it).
- **Plugin API 2 `pool_info` / `pool_read`** now take the SAMPLES list code (`bank * 128 + row`, banks A..H) as well as bank A's
  slot 1..127; slot values 128..1016 used to mean the host's internal line and now mean the list code (128 is bank B's OFF).
  No known plugin used them. The SDK has `rmp_pool_code` and `rmp_pool_code_of_knob`.
- **Fixes:** PLAITS SPEECH no longer drones after stop when HARM moves into a word bank; the remote UI sends no SRC frames
  while the Rytm's machine list covers the view; UP + T5 opens the FX page (Send FX), as the sidebar's FX key does; no endless
  loop when POOL is opened from a PRESET page, and DONE returns to where it came from; FILL's undo and the pattern writer
  survive the Rytm repeating its project report; SPACE has no runaway hiss before the tape has heard a signal; the library
  walk no longer writes past its level table at 12 folder levels deep.
- **Versions** may have a fourth number: the update check and the web page's version note read it (0.5.1 < 0.5.1.1 < 0.5.2 < 0.5.3 < 0.6.0 < 0.6.1 < 0.6.2);
  plugins and the catalog keep three numbers (docs/versioning.md).

Sidecar 0.5.1 added the new touchscreen themes (SIDECAR in the GRID layout language, GRID, and the contrast options High blue,
High green and Viper) with sections and sub-page rows, HOME as Overview and Perform, bigger touch targets and touch controls, the
**catalog** in the web page, the **BP303** bass machine, the headless remote service on the USB-C cable (the protocol is open,
docs/remote-ui.md), and a fix for a USB-C cable pulled in the middle of traffic. Sidecar 0.5.0 added the SAMPLER machine, a better CHOP, SAMPLE EDIT, FILL,
the Rytm's own parameters on the XY pad, MIDI learn and poly-track p-locks, A and B LFOs, user send effects, the MIST texture machine,
the new web page (web-next), updating from the web page and SD card images. MORPH, sidechain, the MIDI page's learn
rows and a new WAVETABLE came in 0.5.2.
The release notes have each item's status: <https://trigcondition.github.io/sidecar-expander/release-notes/#sidecar-0511>.

- Release and binaries: <https://github.com/trigcondition/sidecar-firmware/releases/tag/v0.6.2> (the update file);
  the SD card images, the Pi card files, the user machines and effects, the starter content and the release zip are 0.6.0's:
  <https://github.com/trigcondition/sidecar-firmware/releases/tag/v0.6.0>; 0.1.0 and
  0.2.0: <https://github.com/trigcondition/sidecar-expander/releases>
- Documentation, the browser patcher and the web console: <https://trigcondition.github.io/sidecar-expander/>
- The Rytm side (the OS mods the Sidecar talks to) and the A4 mod: [sidecar-mods](https://github.com/trigcondition/sidecar-mods),
  its 0.6.0 release, the one that goes with 0.6.2 (OS 1.74 only): <https://github.com/trigcondition/sidecar-mods/releases/tag/v0.6.0>

> **Unofficial, experimental software.** Not affiliated with, endorsed by or supported by Elektron. No Elektron
> firmware, and nothing extracted from it, is in this repository.

## Layout

| path | what |
|---|---|
| `core/` | the engine core: voices, machines, send FX, LFOs, presets, the remote pages' UI, the recorder, the device profiles; host tests in `core/tests` |
| `teensy/` | Sidecar Mini, frozen at 0.1.0 (for reference): the `voiceloop` sketch, USB host to the Rytm, the plugin loader (`libraries/RytmPlugins`), the Overbridge block codec (`libraries/RytmHost`), setup scripts for the engine libraries |
| `pi/` | Sidecar: the bare-metal engine on Circle (`pi/engine`, `pi/circle`), the display UI (`pi/ui`), Linux experiments (`pi/linux`) |
| `plugins/` | user machine plugins (`.a64.rmp` on the Pi): the six starter machines `sc_*` (MIT), NUSAW, VOX, HUSH1, RAFFO, BP303 (MIT ports), MD (`mdkit`), SOPHIE (`sophie`, MIT), MODEL E (`modele`, GPL-2.0-or-later, its own licence notes), MIST (`mist`, Plugin API 3, MIT), the user effects `ufx_*` (PHASER, BBD, NIMBUS, GALACTIC; PINGPONG as the example), Noise Plethora packages, test plugins |
| `third_party/` | vendored third-party sources: mdkit (CC0 1.0, the MD machine), TONE3000's NAM A2-Lite engine (MIT, the AMP insert) |
| `sdk/` | the plugin SDK: ABI header, linker scripts, the Teensy Audio shim |
| `sim/` | the Mac-side simulator, protocol and end-to-end tools (some need the emulator, [analog-emu](https://github.com/trigcondition/analog-emu)) |
| `web/` | the Sidecar Mini web console (WebSerial), frozen at 0.1.0 |
| `content/` | the starter content generator (Juno-106 and DX7 patch libraries) |
| `tools/` | packaging, version, plugin pack/install, the portable test runner |
| `docs/` | design notes and measurements |

The version is in `VERSION` (`docs/versioning.md`).

## Build

Third-party engine sources (Mutable Instruments Plaits, DaisySP, Circle, LVGL, ...) are not vendored: the setup scripts
clone each at a pinned commit into git-ignored folders; mdkit and TONE3000's NAM engine are vendored in `third_party/`, ModelDigi in `plugins/modele/third_party/`. See `NOTICE`.

- Engine core on macOS: `make -C core engines && make -C core test` (the last line says `ALL CORE TESTS PASS`).
- Sidecar (Pi 4B and Pi 5): Docker, `pi/engine/build.sh` (`docs/pi-engine.md`, `docs/pi5.md`); one SD card for both boards: `pi/circle/make-sd-dual.sh`.
- Sidecar Mini, frozen at 0.1.0: arduino-cli with Teensyduino, `teensy/run_sketch.sh` (`docs/TEENSY-FIRST-TEST.md`); build it from commit `101a3fb`.
- Plugins: `make -C plugins/sc_acid` and so on (`docs/plugins.md`).
- Starter content: `content/make_content.sh`.

The build scripts were written on macOS; some use BSD `sed -i ''` and macOS tool paths.

## Tests

```
tools/run_portable_tests.sh                  # Linux or macOS: no hardware, no firmware, no cross toolchain
make -C core engines && make -C core test    # macOS
```

Both run on every pull request (`.github/workflows/test.yml`).

## Written offer of source

The released binaries (Sidecar for Pi 4B and Pi 5, version 0.6.2; Sidecar Mini, version 0.1.0) contain GPL and LGPL code, among it Circle
(GPL-3.0-or-later, with its `addon/rp1dsi` display driver linked into the Pi 5 kernel) and the Teensyduino core and SPI library
(LGPL-2.1). The complete corresponding source of version 0.6.2 is this repository at tag `v0.6.2` (of Sidecar Mini 0.1.0: commit `101a3fb`), plus the third-party
sources the build scripts fetch at the pinned commits named in `NOTICE` (Circle with `pi/circle/*.patch`). For three years
from the release, anyone who received a binary can also ask for it on a physical medium for the cost of that medium, or for
the materials needed to relink the Teensy firmware with a modified LGPL part: open an issue in this repository.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). AI coding agents: read [AGENTS.md](AGENTS.md) first.

## Licence

GPL-2.0-or-later (`LICENSE`), except where a file says otherwise; third-party parts and their licences: `NOTICE`,
`THIRD_PARTY_LICENSES`, `licenses/`. The Pi binaries are distributed under GPL-3.0-or-later (they link Circle, and
WAVETABLE's warps and filters in `core/wavetable/wavetable.cpp` are derived from Vital by Matt Tytel,
GPL-3.0-or-later; `NOTICE`).
