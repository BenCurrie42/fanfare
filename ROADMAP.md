# Roadmap

The README says what Fanfare is. This file says what comes next. Statuses
are honest and dated. **Done** means it shipped in a release. **In flight**
means the code exists but is not on trunk. **Planned** means decided and
not started. **Open** questions get answered when the work starts.

Audited against trunk v1.89 (`1.8.90`) on 2026-12-07.

## 0. Reliability first

Players will not risk a gig on an app that can drop the show, however good
the extras. The reliability package comes before the new features below.

| What players need | Status | Where it stands |
|---|---|---|
| A failed load never stops the current rig | **Done** | Song changes are atomic with automatic rollback; setlists preload; a failed transition leaves the current rig playing |
| A panic button that works | **Done** | All held MIDI off within one audio block |
| A plugin scan that cannot hang | **Done** | Out-of-process `--scan-plugin` worker with watchdog timeout and auto-quarantine, layered on top of the persistent plugin description cache (v1.89). |
| A crashing plugin cannot take the show down | **Partly** | Load-time dead-man's-pedal quarantine and out-of-process scan shipped in v1.89. Mid-set runtime sandboxing is a separate future architecture project. |
| The speakers are safe no matter what happens | **Done** | Zero-latency stereo-linked brickwall `MasterOutputLimiter` on FOH (`-0.3 dBFS`) and IEM (`-0.5 dBFS`) with pre-limiter NaN/Inf guard (v1.89). |
| A slow load never opens a silent gap | **Partly** | Loading overlays paint instantly, but NAM and IR loads still hold the audio lock (2026-12-03 evaluation) |

## 1. Out-of-process plugin scanning, load quarantine, and master limiter

**The idea:** a plugin that misbehaves misbehaves alone. Scan hangs and
crashes stay in a disposable worker process, load-time crashes are
quarantined automatically on next start, and a brickwall limiter protects
FOH and IEM outputs.

- **Done (v1.89):** out-of-process plugin scanning (`Fanfare.exe --scan-plugin`)
  with a per-plugin watchdog timeout and automatic quarantine on crash or
  hang (`OutOfProcessPluginScanner`).
- **Done (v1.89):** dead-man's-pedal crash-on-load quarantine
  (`PluginQuarantine` + `loading_plugin_pedal.json`). A plugin that crashes
  while loading is automatically disabled and marked `QUARANTINED` in the
  Plugin Manager on the next start, skipped by `Enable All`, and never
  loaded again until explicitly re-enabled.
- **Done (v1.89):** zero-latency stereo-linked brickwall `MasterOutputLimiter`
  on FOH and IEM with pre-limiter NaN/Inf protection.
- **Planned (separate architecture project):** true mid-set runtime crash
  isolation (out-of-process live audio hosting with shared-memory IPC and
  reparented plugin UIs). Kept separate from the scan/load/limiter package
  so it does not risk the real-time audio engine or delay shipping.

## 2. Done: per-strip solo (v1.85)

Shipped in v1.85 (`ebf4bfa`). An `S` beside `MUTE` on every strip. Only bus
sums are gated, so release is instant. Group rules follow the audible path.
Solo hits FOH and IEM together, so it lands in the main WAV recording;
direct hardware outs are untouched.

## 3. Done: controller template library (v1.85)

Shipped in v1.85 (`ebf4bfa`, `ControllerTemplateLibrary.h`): JSON v1 schema,
75 embedded factory templates, plus user drop-in folders in
`<appdata>/Fanfare/controller_templates/` and `controller_templates/` next
to the executable.

## 4. On-Load MIDI and the feedback channel

Shipped: outgoing MIDI (Program Change, CC, SysEx) fires per song and per
scene on load, from the Rig menu or a scene tile's right click.

Next: template requests and feature requests through the feedback endpoint
that is already live server side. The app side has not started.

## 5. Worth taking from the fork

The `surface` fork branch carries three clean ideas:

- **Two-way MIDI CC feedback** (`MidiFeedbackBus`, 96 lines) so motor
  faders and LEDs follow the app.
- **WiringView**, read only: the routing as a diagram, for "what is this
  strip actually connected to".
- **Settings tabs** with accent and font pickers.

Do not port its IEM to FOH fold. It puts the click on FOH and writes to
outputs 1+2 instead of `fohOff`.

## 6. Ideas, not started

None of these is committed to a date.

- **Chord and lyric charts.** The sheet on the music stand moves into the
  app: a ChordPro chart per song, shown large, following the song as it
  plays. The gig notepad is the natural home for it.
- **Stems.** Backing tracks today are the dual-deck player. The
  MultiTracks way is one song split into stems (click, drums, bass, pads),
  locked together, each with its own level, mute and output. Open
  question: memory versus streaming. Holding 45 minutes of audio in RAM is
  not the Fanfare way.
- **Undo.** Every rig edit steps back one move. Nothing in a live rig
  should be irreversible.

## Not planned (for now, with reasons)

- **Linux.** macOS Universal just landed. Revisit if enough players ask.
- **A patch-cable node graph.** The mixer is the identity of the app.
  WiringView above is the diagram people actually ask for.
- **Practice mode and gamified warmups.** Fanfare is a gig tool.
- **Multitrack per-strip recording.** The FOH WAV recorder covers the gig.

## Releases

No fixed day. A version bumps when something real lands; patch numbers
like 1.8.41 stay reserved for fixes-only releases. Windows ships from the
Microsoft Store (signed) and GitHub Releases. macOS ships from GitHub
Releases as `Fanfare-v<version>-macOS-Universal.zip`.
