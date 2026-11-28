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
64 macro, 128 levels, 256 master, 512 state/tracks. The `/sc/state/dev` rows are authoritative; `ntracks` and `nstems` in
the ack are the first device's. A box other than the Rytm has trig and end only.

## Session

From the client: `/sc/hello i port [s code]` (to the Sidecar's UDP port), `/vis/heartbeat` (any datagram counts), `/vis/scene s name`,
`/sc/ping i token`, `/sc/bye`.

- A hello makes the sender's address and `port` (clamped to 1024..65535) the **target**; a new hello replaces it. At most one hello a
  second is acted on.
- The reply is the state dump: `/sc/hello/ack`, a `/sc/state/dev` row per device, then per device the track names,
  `/sc/transport`, `/sc/pos`, `pattern`, `pattern/next`, `scene`, `morph`, the macros, the mutes, one `levels`, `master`, and
  `/sc/voice/levels`.
- A repeated hello from the target with the same port re-sends the dump and changes nothing else (the client's recovery from a lost
  packet). Dumps are limited to one a second; the dump is also sent when the box's link comes back.
- The target is dropped after `timeout` seconds without a datagram from its address (default 10): `/sc/bye` once, then silence.
  A target from the settings (for a tool that cannot say hello) never times out.
- **Pairing:** a hello from the USB-C cable's peer needs no code (the cable is trusted as the web page is). Anyone else sends the
  pairing code as the second argument. The host build also trusts loopback. The code is compared only: this layer never stores,
  copies or logs it, and no reply or dump carries it.
- Streams are limited to the setting's rate (default 60 Hz), unchanged values are skipped, and each stream is sent at least once a
  second. Events are never limited, delayed or reordered.
