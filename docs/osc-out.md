# OSC OUT

OSC OUT sends what the Sidecar and its box do (trigs, transport, pattern, scene, levels, ...) to an OSC client over UDP, for
visuals, lights or logging. It is a Sidecar setting, off by default. This page describes the portable layer in
`core/osc/` (OSC 1.0 on the wire, the address table, the session logic); the UDP task, settings and sources are the Pi's
(`pi/engine`). Tests: `core/tests/test_osc.cpp`.

## Wire

OSC 1.0, types `i`, `f` and `s` (a decoder skips `b`), big-endian, strings padded to 4. One UDP datagram is one message or one
bundle, at most **1400 bytes**. A datagram of one message is that message; more than one is a bundle with timetag 1
(at once). A long list (the state dump) splits at a message boundary into several datagrams in order. A decoder never reads
past the end of a datagram: a truncated or unknown message is skipped.

## Address table (proto 1)

Numbers are 1-based as on the panel, floats 0..1 unless stated. `<id>` is the device's `osc` word in its
`device::Profile` (`rytm`, `dt`, `a4`): lowercase, `[a-z0-9_-]`, at most 32 characters; clients treat it as opaque.

| Address | Arguments | When |
|---|---|---|
| `/sc/dev/<id>/trk/<n>/trig` | `i note, f velocity, f length_steps, f lead_ms` | at the trig |
| `/sc/dev/<id>/trk/<n>/end` | `i note, f length_steps` | at the note end |
| `/sc/dev/<id>/trk/<n>/mute` | `i muted` | on change |
| `/sc/dev/<id>/pattern` | `i bank, i pattern` | at the switch |
| `/sc/dev/<id>/pattern/next` | `i bank, i pattern, i at_bar` (`-1 -1 -1`: none) | when queued or cleared |
| `/sc/dev/<id>/scene` | `i scene` (0 none, 1..12) | on change |
| `/sc/dev/<id>/morph` | `f position, i a, i b` | while moving |
| `/sc/dev/<id>/macro/<n>` | `f value` | while moving |
| `/sc/dev/<id>/levels` | `f` per stem | stream |
| `/sc/dev/<id>/master` | `f left, f right` | stream |
| `/sc/dev/<id>/state/tracks` | `s` per track | in the dump |
| `/sc/transport` | `i state (0 stop, 1 play, 2 pause), f bpm` | on change, every bar |
| `/sc/pos` | `i bar, i beat, i step` | every step |
| `/sc/voice/levels` | `f` x 8 (the Sidecar voices V1..V8) | stream |
| `/sc/vis/<n>/trig`, `/sc/vis/<n>/val/<k>` | as a trig; `f value` | lanes |
| `/sc/hello/ack` | `s version, i proto, i ntracks, i nstems, i nlanes, i ndev` | answer to hello |
| `/sc/state/dev` | `s id, s model, i ntracks, i nstems, i features` | in the dump, one per device |
| `/sc/hb` | `i uptime_s` | 1 Hz |
| `/sc/pong` | `i token` | answer to ping |
| `/sc/bye` | none | the target is dropped for silence |

`features` is a bit set of the groups a device has: 1 trig, 2 end, 4 mute, 8 pattern (and next), 16 scene, 32 morph,
64 macro, 128 levels, 256 master, 512 state/tracks (the Rytm: 1023). The `/sc/state/dev` rows are authoritative; `ntracks` and `nstems` in
the ack are the first device's. A box other than the Rytm has trig and end only.

## Session

From the client: `/sc/hello i port [s code]` (to the Sidecar's UDP port), `/vis/heartbeat` (any datagram counts), `/vis/scene s name`,
`/sc/ping i token`, `/sc/bye`.

- A hello makes the sender's address and `port` (clamped to 1024..65535) the **target**; a new hello replaces it. At most one hello a
  second is acted on (a refused hello does not use the slot).
- The reply is the state dump: `/sc/hello/ack`, a `/sc/state/dev` row per device, then per device the track names,
  `/sc/transport`, `/sc/pos`, `pattern`, `pattern/next`, `scene`, `morph`, the macros, the mutes, one `levels`, `master`, and
  `/sc/voice/levels`. The reply is much larger than the hello (about 30 times for the Rytm, several datagrams for more devices), which
  is acceptable because only a trusted or code-holding peer gets it and at most one dump goes out a second; a refused hello causes no send at all.
- A repeated hello from the target with the same port re-sends the dump and is not reset as a new session (any datagram from the
  target's address refreshes the heartbeat, a hello included). Dumps are limited to one a second; the dump is also sent when the
  box's link comes back.
- The target is dropped after `timeout` seconds without a datagram from its address (default 10): `/sc/bye` once, then silence; its
  `/vis/scene` name goes with it. A target from the settings (for a tool that cannot say hello) never times out, gets a dump when it
  is set and whenever it becomes the target again, answers ping and `/vis/scene`, and ignores `/sc/bye` (the settings own it).
- **Trust.** `Peer::kUsbC` is set from the **interface** a datagram arrived on (the USB-C network function), never from its source
  address: a Wi-Fi host can send any source address. A hello from that peer needs no code. Anyone else sends the pairing code as the
  second argument. Loopback is trusted only in the Mac host build (compiled with `SIDECAR_OSC_HOST_TRUST`, which core/Makefile
  defines and the Pi build never does; defining it together with `SIDECAR_PI` is an `#error`).
- **Pairing code.** Every hello from an untrusted peer, with a wrong code or none, is charged to the pairing gate before anything is
  compared: per peer one attempt a second, five failures lock the peer 1, 2, 4, 8, then 16 minutes, and a global backstop bounds guessing
  from many addresses (the web page's rules; `CodeGate` in `core/osc` mirrors them for the tests and the host build, the Pi may use the
  web gate itself through `Source::check_code`). The code is only as strong as that limiter. This layer never stores, copies or logs
  the code, and no reply or dump carries it.
  A hello with no code, or a malformed one (not digits, not the code's length), costs only the peer's one-a-second gap and is not counted as a guess
  (as on the web page: a client that forgets the code must not lock itself out); a well-formed wrong code counts. The OSC gate is separate from the
  web page's, so a flood of hellos can never lock web pairing. Because UDP source addresses can be forged, someone on the same Wi-Fi can provoke the
  lockout of a client's address (and drain the global bucket) with forged wrong hellos: a Wi-Fi client can be delayed, never the cable's peer, which is
  not charged. Use the cable, or a target set in the settings, where that matters.
- Heartbeat, `/sc/bye`, ping and `/vis/scene` are taken from the target's **address** (the client's listen port is not its source port).
  UDP has no better proof: a host that spoofs the target's address can end it with `/sc/bye` or keep a dead target alive.
- **Trigs** are sent as soon as they are known, with `lead_ms` = the time from now to the sound's target, and never more than the **announce window** `osc=lead:MS`
  (default 1000, 0..5000): a trig known further ahead (a slow track at a low tempo) is held and sent at (target - window), so `lead_ms` is never above the window. A client draws at
  `now + lead_ms`; it must not assume a lead from the kind of track. `osc=hold:on[:MS]` shortens the window for clients that cannot schedule (trigs, the Sidecar sequencer's as well as the Rytm's, are held until target - MS). `/end` is optional
  per source: a source that has no note-off never sends it, and `length_steps` 0 means unknown; a client must not wait for `/end`.
- **Cancel rules.** `/sc/transport` with state other than play (0 stop, 2 pause) means the client drops every pending trig it was told about; it is sent at once and before any other
  message of that pass, and the Pi sends none of the trigs it still held or had queued for after the stop. A change of `/sc/dev/<id>/pattern` means: drop that device's trigs announced for after
  the switch (the Pi drops its held ones). (Both clears are global: they hold for every held trig, which is the device's while one device is active.) A mute after an announce is not retracted in v1 (`/sc/dev/<id>/trk/<n>/cancel i key` is reserved for a later version).
- Ping is answered (`/sc/pong`) for the cable's peer and the target only, at most 50 a second with a burst of 8, and the pongs of
  one received bundle go out as one datagram.
- Streams are limited to the setting's rate (default 60 Hz), unchanged values are skipped, and each stream is sent at least once a
  second. A source offers **every pass** with the stream's current value, not only on change: a limited offer is not queued, so the value a
  fader stops on goes out with the next pass. Events are never limited, delayed or reordered.
- Times are microseconds; every difference is clamped at 0, so a clock read earlier than a datagram's stamp never drops a target.

## On the Pi

One UDP task on core 0 (`pi/engine/osc_pi.cpp`, as the DHCP server and the remote UI's service), listening on the `in` port (default 9001); everything it sends goes out
of the same socket. It starts with the network and does nothing while `osc` is off. The peer is decided by the interface the network stack runs on
(`usbnet_pi::Trusted`: the USB-C network, never an address; `pi/engine/tests/test_osc_pi.cpp` checks that a datagram carrying the cable's address on a Wi-Fi boot is not
trusted). The pairing code is the box's own (`paircode_pi`); with `paircode=0` in cmdline.txt OSC is open as the web page is.

**Settings** (off by default): the console and the web page's `/cmd`: `osc` prints the state; `osc=on|off`, `osc=in:9001`, `osc=port:9000` (a target given without a port),
`osc=target:IP:PORT|off` (a tool that cannot say hello), `osc=rate:60` (1..240), `osc=lead:1000` (the announce window, 0..5000 ms), `osc=timeout:10` (0: never), `osc=hold:on[:MS]|off`, `osc=lanes:1,4` (stored; the lanes are not in
this build). Kept in `/.rytm/osc.txt` (one `key=value` a line; cmdline.txt's `osc=1|0` and `oscin=PORT` win at boot and are not written to the card).

**A target that cannot be reached** (0.6.1: its address is not on the Sidecar's network and there is no router, as on the USB-C cable; or no link): nothing is sent to it, the log says so once, and
sending starts by itself when the network has a way to it. Asked before every datagram (`osc_cfg::can_reach`). Until 0.6.0 such a datagram stopped the Sidecar, and a saved target did so
at every start (`pi/circle/circle-udp-unreach.patch`).

**/status** has an `osc` object: `on`, `listen`, `target` (`ip:port` or empty), `aliveMs` (since the target's last datagram), `pktS` (datagrams sent in the last second), `sent`, `rx`,
`dropped` (ring full), `source` (`midi` or `report`: where Rytm-track trigs come from), `trigs` (`midi`, `report`, `seq` counts), `heard`, `channels` and `hint` (the Rytm's own tracks, below), `refused` (hellos refused) and `scene` (the client's `/vis/scene`).

**Sources.** Events at once: transport, `/sc/pos` (BD's step ticks while somebody listens: a clock-only track, `seq::kClockOsc`), pattern and `pattern/next` (the landing bar from the shown track's length: a bar is
16 steps, an approximation), the Rytm's scene (`2D 01 0F`), mutes (`seq::silenced`), then MORPH (`scene::fader_played`, A and B), the QUICK PERF knob as `macro/1`, the stems (IN 2..9) and MAIN L/R
(a peak follower on core 0 in the Overbridge IN completion: fast attack, about 100 ms release), the Sidecar voices' peaks, and trigs: the Sidecar sequencer's notes are announced when planned with
their real lead (`seq::set_trig_hook`; a step is known a step ahead, so the lead is up to about a step), and a Rytm track's trig comes from its MIDI notes (below; lead 0, `/end` at the note-off) unless the Sidecar sequencer owns the track. The look-ahead's early trig report has a stub
(`Engine::report`, tests only): it replaces the MIDI source once it appears. Not in this build: the MIDI-machine lanes, the web page and touch display rows, bands.

**The Rytm's own tracks: what it needs.** The Rytm sends a sequenced trig as a MIDI note on the link only when all of this holds [read in its OS, 1.73 and 1.74]:

- the track's **TRK n SEND MIDI** is on (menu TRIGS, FUNC + TRIG). It is a switch per track **and per pattern**: another pattern has its own twelve;
- **GLOBAL > MIDI CONFIG > PORT CONFIG > OUTPUT TO** has USB (MIDI+USB, the default). OUTPUT CH does not matter for sequenced trigs, only for the pads;
- the track has a channel (**GLOBAL > MIDI CONFIG > CHANNELS > TRACK n CHANNEL**, 1..12 by default) and is not muted, nor silenced by a SOLO;
- the trig plays the synth or the sample (a trig that only locks parameters sends nothing).

The Sidecar reads the channels and OUTPUT TO from the Rytm (a GLOBAL dump, 107 bytes: once when a client comes, 1 s after the Rytm's hello and after
a STOP, 300 ms after PLAY, and, at most three times, for a note that does not fit what was read; never by the clock, and not while a SysEx dump from the Rytm comes in), so changed channels give the right track (0.6.1; before, channel n was track n). Until it was read, channel n is track n. Two tracks on one channel cannot be told apart: the trigs are the first one's
that the Sidecar sequencer does not play. A pad gives a trig only with OUTPUT CH on TRK CH (on AUTO CH its note is on the AUTO CHANNEL;
a track set to that channel gives a trig for every pad). `osc`, the log and `/status` say what is missing:
`heard` (the tracks whose notes came since the client did), `channels` (`read` or `default`) and `hint` (one sentence, empty when nothing is known to be wrong; the tracks without a note after 8 s of a pattern are
asked about: SEND MIDI may be off there, or they have no trigs).

**Mac host build.** `core/build/sidecar_emu --osc 9001` (with `make -C core sidecar-emu`) is the same engine on a POSIX socket and the wall clock, against rytm-emu's Overbridge link; loopback is trusted there.
`tools/osc_probe.py` (standard library only) is the client for it: hello and the dump's order and size, the heartbeat, the stream's rate and arrival jitter, ping round trips, the repeated hello,
and with `--timeout-check` the silence timeout with its bye. A stock Rytm (no mods) gives MIDI trigs only; transport, pattern, scene and the clock need the mods' reports.
