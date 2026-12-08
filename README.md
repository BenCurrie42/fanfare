<div align="center">

# Fanfare

### A Windows & macOS VST3 / VST2 / CLAP / AU / LV2 host for live performance

[![Latest Release](https://img.shields.io/github/v/release/openrig-host/fanfare?sort=date&cacheSeconds=900&color=ed786a&label=Latest%20Release)](https://github.com/openrig-host/fanfare/releases/latest)
[![Platform](https://img.shields.io/badge/platform-Windows%20x64%20%7C%20macOS%20Universal-blue.svg)](https://github.com/openrig-host/fanfare/releases)
[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](https://www.gnu.org/licenses/gpl-3.0.html)

A mixer-based Windows & macOS VST3 / VST2 / CLAP / AudioUnit / LV2 host and MIDI router for playing live. **Always free, and worth every penny.**

[Download](#download) · [Audio Demos](#hear-the-built-in-synths-b3-rhodes-and-wurli) · [Getting Started](GETTING_STARTED.md) · [Features](#features) · [How It Works](#how-it-works) · [VST3 Plugins](#vst3-plugins) · [Make It Yours](#make-it-yours)

<br/>

![Fanfare Live Mixer Interface](docs/fanfare_v1_82_console.jpg)

</div>

> ### No complicated signal routing diagrams. Just a console built to play.
>
> Most live hosts start with a blank canvas and a tangle of virtual patch cables. Fanfare gives you the mixer you already know: **strips, buses, and mains**.
>
> Every channel strip holds your instruments and plugins alongside built-in **audio DSP** (10-band EQ, compression, delay, chorus, reverb, IR loader, pedalboard) and **MIDI processors** (splits, transpose, arpeggiator, harmonizer, per-strip CC maps), feeding independent **FOH** and **IEM** mixes on a lock-free real-time engine with atomic, glitch-free song changes.
>
> DAWs are for writing. Node graphs are for wiring. **Fanfare is built to perform with you.**

---

## Hear the Built-in Synths, B3, Rhodes and Wurli

Although Fanfare is designed to drive your collection of VST instruments for live use, it comes with its own bread-and-butter synth modules that rival paid VSTs: Poloshirt - a DX7 sysex-compatible FM synth, Hairspray - a multi-oscillator intended to do Juno-ish stuff, Doo-B - a very usable B3 sim I'm quite proud of, and HotelBar, a rhodes+wurli electric piano sim. 

Have a listen! Zero external VSTs in these recordings. Every clip below was recorded straight out of Fanfare's built-in **24-bit FOH WAV Recorder** using only those four onboard stage instruments. This is me playing kind of sloppily, live to the recording, to show how they sound.

**[Open the interactive audio player →](https://openrig-host.github.io/fanfare/#listen)** *(GitHub README strips embedded `<audio>` tags, so click any clip below or open the interactive player above.)*

| Instrument | Demo | Length |
| :--- | :--- | ---: |
| **Doo-B Organ** *(91-Tonewheel B3 + Dual Leslie 122)* | [Doo-B B3 — With Just Enough Dirt](https://openrig-host.github.io/fanfare/audio/doo-b-b3.mp3) | 0:54 |
| **HotelBar Electric Piano** *(Room 73 Rhodes)* | [HotelBar Rhodes](https://openrig-host.github.io/fanfare/audio/hotelbar-rhodes.mp3) | 0:44 |
| **HotelBar Electric Piano** *(Room 200A Wurlitzer)* | [HotelBar Wurli — Clean & Fast Leslie](https://openrig-host.github.io/fanfare/audio/hotelbar-wurli.mp3) | 0:45 |
| **Poloshirt FM** *(16-Voice DX7 / DX21 / TX81Z)* | [Poloshirt FM — DX-7 Electric Piano](https://openrig-host.github.io/fanfare/audio/poloshirt-fm-dx7-piano.mp3) | 0:22 |
| **Hairspray Analog** *(16-Voice Analog + Wavetable)* | [Hairspray — 1984 Jump Brass](https://openrig-host.github.io/fanfare/audio/hairspray-jump.mp3) | 0:11 |
| **Hairspray Analog** *(16-Voice Analog + Wavetable)* | [Hairspray — Arpeggiated Polysynth](https://openrig-host.github.io/fanfare/audio/hairspray-polysynth.mp3) | 0:21 |
| **Hairspray Analog** *(16-Voice Analog + Wavetable)* | [Hairspray — Analog Pad](https://openrig-host.github.io/fanfare/audio/hairspray-analog-pad.mp3) | 0:26 |

---

## What is Fanfare?

Fanfare is a native **Windows & macOS** live-performance host built around a real mixer console (**strips, buses, and mains**) rather than blank patch-cable canvases. Load your VST3, VST2, CLAP, AudioUnit (macOS), or LV2 instruments alongside Fanfare's onboard synths, shape them with per-strip audio and MIDI processors, and send independent mixes to Front of House and your In-Ears.

### Mixer Architecture: Strips, Buses & Mains

- **24 fixed channel strips.** Every strip hosts up to 3 stacked instruments (plugins, built-in synths, or external MIDI-out) with per-strip Solo (`S`), Mute, and gain.
- **Four flagship onboard synths.** **Doo-B Organ** (91-tonewheel B3 + Dual Leslie 122), **HotelBar Electric Piano** (physical-modeling Room 73 Rhodes & Room 200A Wurlitzer), **Poloshirt FM** (32-voice DX7 SysEx-compatible FM), and **Hairspray** (analog/wavetable polysynth). Built to rival commercial plugins, completely free, and every knob, drawbar, and switch is CC-mappable from your controller.
- **Per-strip audio DSP.** Built-in 10-band EQ, compressor, stereo/tape delay, chorus, reverb, convolution IR loader, and a 12-slot NAM pedalboard on every strip.
- **Separate FOH & IEM buses.** Every strip feeds independent Front-of-House (`1-2`) and In-Ear Monitor (`3-4`) mixes, plus direct hardware outs (`5-8`) and bus-level Master FX.

### Precision MIDI & Keyboard Control

- **Knows your keyboard out of the box.** Pick from 75+ built-in Manufacturer/Keyboard CC templates (Yamaha CK/YC/Montage/Reface, Roland RD-2000/A-88MKII, Korg Nautilus/nanoKONTROL, Kurzweil K2700/Forte, Arturia KeyLab, Nektar, Nord, Novation, Behringer, and more) so every knob and fader is named automatically, and hardware drawbars drive the Doo-B Organ directly.
- **Per-strip MIDI processors.** Key-range splits, transpose, arpeggiators, octave harmonizers, and 8-pad WAV sample triggers stay locked to each strip.
- **Smart CC routing & learn.** Per-slot MIDI channel filtering, arm-then-wiggle CC learn, and latching switch mode for mutes, parameters, or A/B instrument swaps so your mod wheel only hits the sound you intend.
- **Hardware synths welcome.** Any strip slot can send filtered MIDI out to an external hardware module instead of hosting a plugin.

### Built for Zero-Drama Show Flow

- **Atomic song changes & setlist preloading.** Songs build in the background and swap atomically; if anything goes wrong, the current song keeps playing, and setlists preload the next song while you play.
- **No stuck notes.** Panic kills all MIDI within one audio block, and instrument swaps fade the old sound while releasing held notes cleanly.
- **Tablet Stage HUD & Remote Control.** Built-in web server lets any phone or tablet on your Wi-Fi switch songs/scenes, ride touch faders and mutes, control break music, and even interact with plugin UIs remotely via Plugin Mirror.
- **24-bit Mains WAV Recorder.** Lock-free, one-click recording straight off the FOH main bus so you can capture every gig, rehearsal, or soundcheck without a separate DAW.
- **One ~15 MB standalone executable.** All 4 onboard synths, strip DSP, 75+ controller templates, offline manual, and tablet HUD live inside a single portable ~15 MB `.exe` (or universal macOS `.app`) with zero external DLLs or bloat.
- **Break music & IEM click built in.** Dual-deck MP3 player with Xfade play/pause, playlists, BPM sync, YouTube grab, and cue trimming, plus an IEM-only click/count-in with MIDI Learn.

**It's not a DAW. It's built to perform with you.**

---

## Quick Start

1. **Install Fanfare.**
   - **Windows:** Install smoothly with no SmartScreen warning from the **[Microsoft Store](https://apps.microsoft.com/detail/9mw95413hg69?hl=en-US&gl=CA)**, or grab the latest `.exe` / `.msi` from **[GitHub Releases](https://github.com/openrig-host/fanfare/releases/latest)** (usually more current, as Microsoft certification takes a few days).
   - **macOS (New in v1.8!):** Grab the **Universal (`arm64` Apple Silicon + `x86_64` Intel)** `Fanfare.app` bundle from **[GitHub Releases](https://github.com/openrig-host/fanfare/releases/latest)** and drop it into Applications or your Desktop.
     - **First-launch Gatekeeper note:** Because the GitHub release isn't Apple-notarized, macOS may say *"Fanfare cannot be opened because Apple cannot check it for malicious software."* To allow it: **Right-click (or Control-click) `Fanfare.app` → Open → Open**, or open **System Settings → Privacy & Security → Open Anyway**.
     - **macOS Microphone Authorization:** macOS requires explicit Microphone permission before any audio app can receive audio from your USB audio interface (for `Monitor In` or full-duplex CoreAudio). Click **Allow** when macOS prompts *"Fanfare would like to access the microphone."* If you clicked Don't Allow or never saw the prompt, go to **System Settings → Privacy & Security → Microphone** and toggle **Fanfare** ON, then relaunch.
2. **Set up audio, MIDI & your keyboard CC map.** From the Startup Welcome screen or **`Rig → Audio & MIDI settings...`**, pick your **ASIO** driver (Windows) or **CoreAudio** interface (macOS) and enable your MIDI controller. Then click **`Keyboard CC maps...`** (or **`Rig → Controller profile...`**) to pick from **75+ built-in keyboard & controller templates** (Yamaha CK/YC/Montage/Reface, Roland RD-2000/A-88MKII, Korg Nautilus/nanoKONTROL, Kurzweil K2700/Forte, Arturia KeyLab, Nektar, Nord, Novation, Behringer, and more): every knob and fader is named automatically, and keyboards with a 9-drawbar row immediately control the **Doo-B Organ**.
3. **Load a song or fill a slot.** Pick a recent song on the Welcome screen, double-click a song in the left **Songs** sidebar, or click **`+`** on any channel strip slot to load a VST3 / VST2 / CLAP / AU plugin or any of Fanfare's 4 built-in instruments (**Doo-B Organ**, **HotelBar Electric Piano**, **Hairspray**, **Poloshirt FM**).
4. **Set key ranges and MIDI mappings.** Open the strip **`...`** menu for **Note range & transpose**, or click **`CC`** to open the CC Assignment Manager and apply your global **Controller Profile**.

> The full walkthrough is in **[GETTING_STARTED.md](GETTING_STARTED.md)** and the **[Stage Survival Manual](https://openrig-host.github.io/fanfare/manual.html)**. See **[ROADMAP.md](ROADMAP.md)** for what is shipping next.

---

## What's New in v1.86: Native VST2 & CLAP Hosting

- **VST 2.4 Hosting, Clean-Room:** Fanfare now hosts `.vst` / `.dll` VST2 plug-ins through JUCE's mature VST2 host, compiled against Fanfare's **own clean-room interface headers** (`Source/Vst2SDK/`) — no Steinberg SDK file is needed, bundled, or redistributed (see `NOTICE.md`). Scans `HKLM\Software\VST\VSTPluginsPath`, `Program Files\Steinberg\VstPlugins`, `Program Files\VstPlugins`, `Common Files\VST2`, `VST_PATH` and your custom folders; shell plug-ins (Waves and friends) are split into their individual plug-ins; transport sync works through `audioMasterGetTime`.
- **Native CLAP Hosting:** `.clap` plug-ins (CLAP 1.2, MIT headers) are hosted as a first-class format: multi-plug-in binaries, audio ports and buses, note ports (MIDI and CLAP dialects, including MPE), parameters exposed to **MIDI Learn / parameter mapping**, state saved into songs, embedded editors on Windows and macOS, and the strict CLAP main-thread/audio-thread contract honoured.
- **One picker, one plug-in manager, one rig format:** VST3, VST2, CLAP, LV2 and AU all appear in the same searchable picker with `(VST3)` / `(VST2)` / `(CLAP)` / `(LV2)` / `(AU)` badges, share the custom scan folders in `Rig → Plugin manager...`, and round-trip through existing song files.
- **Docs:** see [docs/VST2_AND_CLAP_HOSTING.md](docs/VST2_AND_CLAP_HOSTING.md) for how both back-ends are wired in, the identifier scheme, and the known gaps.

---

## What's New in v1.85: Per-Strip Solo, Controller Templates, B3 Drawbars & macOS Fixes

*Huge thanks to [@scottanious](https://github.com/scottanious/fanfare) for tracking down and fixing the macOS VST3 loading deadlock and Audio Unit window/bus issues in [PR #4](https://github.com/openrig-host/fanfare/pull/4)!*

- **Per-Strip Solo & Deck Transport Icons:** Press **`S`** on any channel strip (or the `S` hotkey on the focused strip) to solo it instantaneously without altering mute groups or saving solo state; solo-cut strips show an amber rim, and the MP3 decks now use universal play (`►`), pause (`❚❚`), and stop (`■`) icons matching the tablet HUD.
- **Controller Template Library & B3 Drawbar Awareness:** Start from 75+ built-in keyboard CC templates (Yamaha CK/YC/Montage/Reface, Roland RD-2000/A-88MKII, Korg Nautilus/nanoKONTROL, Kurzweil K2700/Forte, Arturia KeyLab, Nektar, Nord, Novation Launchkey, Behringer BCF2000, and more, plus user drop-in `.json` templates) in `Rig → Controller profile...`. Templates with a 9-drawbar row also teach the **Doo-B Organ** `Auto` CC mode to follow your board's physical sliders directly.
- **Optional Feedback Pipe:** `Suggest a controller...` (in the Controller Profile editor) and `Send a feature request...` (on the About screen) let you send one-way feedback without leaving Fanfare, with offline spooling and a remote kill switch (see `docs/privacy.html`).
- **Stage & Utility Polish:**
  - **MP3 Home-Strip Play/Pause:** Click the home-strip MP3 badge to Play/Resume or Pause with a smooth fade-out over your current `Xfade` duration (`Cut` pauses immediately); right-click still opens the MP3 player.
  - **IEM Click MIDI Learn:** Bind a MIDI CC in the Click popover (`Shift+Click` on `CLICK` or `Tools → IEM click / count-in...`) to toggle the click track on and off.
  - **Setlist `+ Song` Path Fix:** `+ Song` now works for songs saved outside the default Songs folder or moved into subfolders via **Move to Folder**.
- **macOS VST3 & Audio Unit Fixes (thanks to [@scottanious](https://github.com/scottanious/fanfare)):** Interactive macOS VST3 loads no longer deadlock on the message thread, Audio Unit editors open and resize within Fanfare's display bounds, and Audio Unit auxiliary bus layouts are preserved when setting sample rate and block size.

---

## What's New in v1.84: Live-Gig Stability, Off-Lock NAM/IR & Sample-Accurate Synths

- **Live-Gig Safety & Recovery:** Fixed the `engineWedged` buffer-clear ordering race, bounded `ScopedAudioQuietWindow` so a wedged DSP helper aborts cleanly instead of hanging the UI, fixed the Web API timeout use-after-free, and fixed Plugin Mirror going dark after its first stop.
- **Audio & DSP:** Moved `.nam` and `.wav` Cab IR loading off the audio lock (eliminating dropouts on preset/song loads), added sample-accurate MIDI sub-block dispatch to the Poly and FM synths, clamped FM sample rate, and added NaN scrubbing to `LushReverb`.
- **Data Integrity, Security & Docs:** Snapshots save history before overwriting, writes `.tmp` before rotating `.bak`, checks slot 4 in New Song reset, caps concurrent web connections with a 5s header deadline, verifies `yt-dlp` download integrity, and updates `privacy.html` and `NOTICE.md`.

---

## What's New in v1.83: MIDI Learn Overhaul, Live Mode & Stability Fixes

*Huge thanks to [@arinaitwedavi-art](https://github.com/arinaitwedavi-art/fanfare/tree/surface) for tracking down and fixing these MIDI learn, layout, and lifecycle issues in their Surface fork and sharing them back under GPLv3!*

- **MIDI Learn Overhaul:**
  - **Modeless CC Assignment Window:** Replaced the auto-dismissing `CallOutBox` popup with a proper modeless window, so clicking a plugin knob no longer closes the manager and disarms learn before your CC arrives.
  - **`Learn Ch:` Filter & `LAST CC` Button:** Filter MIDI Learn by channel (`Any` or `Ch 1–16`), fill in the last seen hardware CC with one click even when learn isn't armed (lock-free on the audio thread), and see `"Replaced CCx (was ...)"` conflict notices instead of silent overwrites.
  - **Quick Learn Parameter-Burst Fix & Lock-Free Fader/Mute/Swap CCs:** Snapshots parameter baselines on arm, ignores editor-open burst noise, and processes atomic fader/mute/swap CCs before taking `ccMappingLock` so incoming CCs are never dropped during UI edits.
- **Layout, Window & Live Mode (`Ctrl+L`):**
  - **Live Mode (`Ctrl+L`) & `View` Menu Toggles:** Hide the tool rail/sidebar and collapse unused strips in one keystroke, or independently toggle the tool rail, scene bar, and status bar (persisted in `ui_settings.json`).
  - **Responsive Chrome & Dark Windows Frame:** Lowered minimum window size to `760×520`, clamped Aux-return columns on short windows, dropped status-bar segments by priority instead of clipping audio-device text, hid the scene overflow chip when out of space, and applied dark Windows DWM border/caption colors.
- **Stage Behaviour & Engine Fixes:**
  - **Single-Instance & Cleaner Exit:** Launching Fanfare again brings the existing window forward instead of opening a second copy; removes the window from the desktop before teardown with an early `6 s` watchdog fallback; rotates `audio_underrun_log.txt` at 2 MB.
  - **Reopen Last Song & Clear Strip:** Automatically reopens your last loaded/saved song on startup (`reopenLastSong` in `ui_settings.json`), and adds **Clear strip (unload plugins + CCs)...** to the strip menu while keeping strip name and colour.
  - **Stage Companion WebSocket Push & 2-Channel Click Fallback:** Pushes mixer changes live to connected tablets over WebSocket (`notifyMixerChanged()`), and automatically routes the Click track to FOH when using a 2-channel interface with no dedicated IEM output pair.

---

## What's New in v1.82: Plugin Manager, LV2 Support, Searchable Picker & Synth Polish

*Special thanks to [@maarthome](https://github.com/maarthome) for the great ideas and feedback that shaped the Plugin Manager, searchable manufacturer/format picker, LV2 support, and built-in synth Minimize & Opacity controls!*

![Fanfare v1.82 Plugin Manager — Custom VST3 & LV2 Scan Folders, Search & Enable/Disable](docs/plugin_manager_v1_82.png)

- **Plugin Manager (`Rig → Plugin manager...`):** Add and remove custom **VST3 / LV2** scan folders alongside system defaults, search by plugin name/manufacturer/path, filter `All / Enabled / Disabled`, enable or disable any plugin individually (or `Enable All` / `Disable All`) to keep clutter out of your live picker, and run `Rescan Now` right from the manager.
- **Searchable Plugin Picker & One-Click Slot Removal:** Clicking any of a strip's 4 slots opens an auto-focused **Searchable Plugin Picker** with `All / Built-in / VST3 & LV2` tabs, a **Manufacturer** filter dropdown, direct `Browse .vst3...` loading, and a prominent **Remove / Clear Slot** button (plus **Remove / Clear layer** in layer right-click menus).
- **Native LV2 Plugin Support:** Fanfare now hosts and scans **LV2** plugins natively alongside **VST3** (and **AU** on macOS), with format badges in both the Plugin Manager and Plugin Picker.
- **Built-In Synth Minimize & Opacity Controls:** All 4 built-in synths (**Doo-B Organ**, **HotelBar EP**, **Hairspray**, and **Poloshirt FM**) now include a `_` **Minimize** button (docks to a compact 44–48 px bar at the bottom of the mixer so you can see the full console while keeping preset controls active) and a `100% / 82% / 65%` **Opacity** toggle.
- **Poloshirt FM 32-Voice Polyphony & Key-Sync / Sustain Fixes:** Doubled polyphony from 16 to **32 voices** for lush slow-release strings/pads, fixed Osc Key Sync resetting phases across already-playing notes, fixed Dual-layer voice aliasing, separated physically held vs. sustain-held notes, and cut default FM/Hairspray reverb wet mix by 50%.
- **Readable Narrow Strips, Bigger Scaling & Snake-Wise Pedalboard:** Compact narrow-strip layer rows keep plugin names and the `E` editor button crisp with full tooltips, Text Size scales up to **+60%** / UI Scale to **175%** with adaptive focused faders, the 12-slot Pedalboard meanders snake-wise across rows, and the startup splash holds cleanly for 2 seconds.

---

## What's New in v1.8: Native macOS, HotelBar Electric Pianos & Built-In FOH WAV Recorder

![HotelBar Electric Piano — Room 73 Rhodes & Room 200A Wurlitzer](docs/hotelbar_ep.jpg)

- **Native macOS Universal Build (`arm64` Apple Silicon + `x86_64` Intel).** Fanfare now runs natively on Mac! Built as a Universal binary with **CoreAudio & CoreMIDI**, full **VST3 and AudioUnit (AU)** plugin hosting, automatic **Windows-to-macOS VST3 song remapping** (bring your `.json` songs straight from Windows to Mac without rebuilding), macOS **App Nap / display-sleep prevention** (`IOPMAssertion`), native Mach/sysctl RAM telemetry, and clean macOS lifecycle handling.
- **HotelBar Electric Piano Overhaul (`Room 73` Rhodes & `Room 200A` Wurlitzer).** A completely rebuilt, gig-ready physical-modeling electric piano built into every strip slot with zero external plugins:
  - **Room 73 (Rhodes):** Phase-aligned clamped-free tine + coupled tonebar into a 2x-oversampled 3D magnetic dipole Faraday pickup — warm soft-velocity fundamental that swells into authentic tine bark at hard velocities, natural struck-tine decay, wooden keybed thump, glassy bell sparkle, and soft neoprene hammer attack.
  - **Room 200A (Wurlitzer):** Odd-harmonic electrostatic reed & comb model calibrated for authentic 200A bite, velocity-gated reed bark, sweet upper-register rolloff, snappy damper release, and dual 4"x8" speaker voicing.
  - **14 Vintage Controls & Onboard FX:** Symmetric 2x7 skirted-knob console (`VOLUME`, `TONE`, `BARK`, `DRIVE`, `DECAY`, `VEL CURVE`, `WIDTH`, `TREM RATE`, `TREM DEPTH`, `PHASER`, `CHORUS`, `LESLIE`, `DELAY`, `ROOM`) featuring 2x-oversampled asymmetric **Tube/Amp Drive**, optical stereo auto-pan **Tremolo**, 6-stage quadrature **Analog Phaser**, smooth **Juno Chorus**, full dual-rotor **Leslie 122** rotary speaker, warm tape **Ping-Pong Delay**, **Lush Room Reverb**, Mid/Side **Width**, and **12 factory presets** (*Mark II Ballad*, *Mark I Stage*, *Suitcase Trem*, *70s Phaser EP*, *Leslie Lounge*, *Bark City*, *Cranked Twin*, *Dyno EP*, *Wurli Clean*, *Wurli Bark*, *Wurli Leslie*, *Wurli Tremolo*).
- **Built-In FOH Main Output WAV Recorder & Audition Player (`REC` / `WAV`).** Capture your live rehearsal, soundcheck, or gig straight from the **Master FOH send** with one click on **`REC`** at the bottom of the Master section. Writes lock-free **24-bit stereo WAV** files off the audio thread with a live elapsed timer, paired with a built-in **`WAV` Take Manager & Audition Player** (custom take naming, recordings folder chooser, play/pause/stop/scrub through FOH & IEM, Load external WAV, Save As, Rename, Delete, and Reveal in Finder/Explorer).
- **Custom Synth UI Themes & Stage Stability Fixes.**
  - Refreshed hardware-inspired UI themes across Fanfare's built-in synths (**B3 Organ**, **Poloshirt / CoplanDX FM**, **Hairspray / BLEEP-216**, and **HotelBar EP**).
  - **4-in/2-out Sidechain Effect Crash Fix:** Effects exposing extra sidechain bus channels (such as NI Supercharger GT AU/VST3) now process safely in a wide scratch buffer with zeroed sidechain inputs.
  - **Plugin Unload & Replace Deadlock Fix:** Deferred plugin teardown outside the audio callback lock eliminates CoreAudio/AppKit and audio-thread freezes when replacing or clearing a slot.
  - **Clean macOS Exit & POSIX Crash Logger:** Fixed `AssetLoader` static teardown crash on macOS quit and added automatic POSIX signal backtrace logging (`~/Library/Fanfare/OpenRig_crash.txt`).

---

## What's New in v1.74: Lower CPU, Same Sound

- **B3 organ and convolution reverb use much less CPU, and sound identical.** The reverb now uses smaller, non-uniform partitions sized for your real audio buffer instead of 8,192-sample partitions (16K FFTs on every callback). The B3's tube preamp uses fast approximations accurate to below -115 dB, and its scanner chorus, Leslie chorus, and ping-pong delay use lookup tables instead of per-sample trig calls.
- **Startup "What's New" panel refreshed.** The Welcome screen's summary now covers the current release.
- **Engine hardening.** Settings, CPU topology, glitch telemetry, strip state, and the web host each live in their own module, with a wider `selftest` suite and an automated real-time safety scan of the audio path.

---

## Previous Highlights in v1.73: Snapshots Rail, Permanent Setlist Bar & B3 Upgrades

<p align="center">
  <img src="docs/snapshots_rail.png" alt="Fanfare v1.73 Far-Right Snapshots Rail, Dual VU Meters, IEM Click Track & Panic" width="360" />
</p>

- **Far-Right Vertical Snapshots Rail (`SNAPS`).** A stationary, collapsible vertical rail anchored to the far-right edge (84 px expanded / 22 px collapsed) that switches strip mutes, FOH/IEM volumes, key ranges, transpose, strip DSP, and CC/MIDI overrides in **0 ms** with zero VST reloads. Color-taggable (9 stage colors), explicit `+` capture and `UPD` save (never accidentally overwrites on click), `1`–`9` hotkeys, MIDI Program Change learn, and glitchless recall that lets held notes ring out when pitch/range didn't change.
- **Permanent Auto-Preloading Top Setlist Bar.** Decoupled from internal Snapshots so clicking a song never alters the bar; syncs directly with `SetlistManager` to preload the next song automatically with amber (loading) and green (ready) LED indicators.
- **Fanfare B3 Organ Upgrades.** Embedded real walnut wood-grain console texture, retuned 10-band studio voicing curve (warmer 31–125 Hz bottom end + extra 4–16 kHz high-drawbar shine), zero-cancellation Leslie `SPREAD` narrowing, and creamier Slow Leslie wall-reflection swirl.
- **Stage Survival Utilities.** One-click **`Reset Audio`** button in the bottom status bar (with 80 ms USB ASIO settle), **IEM-only Click Track / Count-In** (`Click` in top bar, never sent to FOH), and global **Backup Keyboard Input Remap** (`Rig → Backup Keyboard Map...`).

---

## What's New in v1.7: Tonewheel & Wavetable Edition

![Fanfare B3 91-Tonewheel Organ & Dual Leslie 122](docs/fanfare_b3_organ.jpg)

![BLEEP-216 20-Bank 64-Frame Wavetable Selector](docs/bleep_216_wavetables.jpg)

- **Fanfare B3 Built-In 91-Tonewheel Organ & Dual Leslie 122 (`v1.7`).** Every channel strip slot can now host a full native Hammond B3 & Dual Leslie 122 simulation housed in a vintage walnut and brushed-bronze hardware console — synchronous tonewheel gear ratios with magnetic reluctance waveform shaping and 12-bin shaft micro-flutter, 9-busbar palladium contact stagger key-click, generator crosstalk (`LEAK`), single-trigger post-scanner Harmonic Percussion, 8-stage LC Scanner Vibrato/Chorus with inductor saturation, 4x-oversampled AO-28 tube preamp with 120 Hz B+ ripple, Dual Asynchronous Leslie 122 with mono-to-stereo `SPREAD` (mono rotor swish + stereo room), `WARMTH`, `CHORUS`, and `ROOM`, Studio Wood Room convolution IR + 10-band voicing, 301 ms Ping-Pong `DELAY`, external `SAT VST` / `LESLIE VST` insert slots (with automatic Mod Wheel forwarding), custom named Drawbar CC Learn (`+ Learn / Edit Drawbar Map...`), `+12` octave transpose, toggleable 61-key waterfall manual (OFF by default), and the **`vibe coda`** default preset (`C1`, `0.28` warble).
- **BLEEP-216 20-Bank 64-Frame Wavetable Engine (`96 Presets`).** `OSC 1` and `OSC 2` in **BLEEP-216** now include **20 mipmapped 64-frame wavetable banks** (`CHOIR`, `GLASS`, `VSAIR`, `SHIMR`, `CELST`, `TINE`, `DX EP`, `CLAV`, `BELL`, `STEEL`, `FMCLG`, `SYNC`, `FOLD`, `RESO`, `SUPER`, `SUBGR`, `ORGAN`, `REED`, `FLUTE`, `BRASS`) with 7 Nyquist-safe mip levels, `PWM / SHAPE` wavetable morphing via `MAN`, `LFO`, `RATE`, or `ENV`, and **11 new Wavetable & Hybrid presets** (96 presets total).
- **Web Remote Live Plugin Mirror & macOS Build Prep.** Added an experimental bidirectional touch-enabled Live Plugin Mirror prototype in the Web Remote HUD, plus cross-platform Clang/macOS build preparation.
- **Recent Bugfixes & Strip UX Polish (v1.61–v1.7):**
  - **Live Rack IEM Fader Fix:** `sumToIemBus` now multiplies `iemLevel * iemOffset` so the rack IEM fader controls base level while DYN `IEM TRIM` acts as relative trim, with MIDI-CC learn writing `iemLevel` cleanly.
  - **Song JSON `extra` Preservation & Atomic Setlist Saves:** Unknown/newer top-level Song JSON fields survive save/load round-trips (`Song::extra`), and `SetlistManager::saveSetlist` now writes atomically via `.tmp` + `moveFileTo`.
  - **Live MIDI Status Readout & `KEY` Strip Action:** Top status bar shows live decoded MIDI events (while song load messages show in the preload status area), `KEY` moved to the Studio strip button row with amber active indicators, and Transpose (`-48..+48` st) is integrated directly into the Note Range dialog.
  - **Security, Stability & UI Fixes:** `yt-dlp` invocations hardened with `--` end-of-options separator, `fm` finished envelopes snap cleanly to zero without denormal grinding, dark-on-light library badge contrast fixed, 1 px keyboard focus ring added to Studio buttons, and passive `LAYER`/`8-WAVE` tags restyled cleanly in CoplanDX.

---

## Previous Highlights in v1.60: The 1984 Keyboard Rig Edition

**(A superpowered Juno-106 + DX7, but better, native and onboard)**

![BLEEP-216 Native 16-Voice Polyphonic Synthesizer](docs/bleep_216_synth.jpg)

- **CoplanDX Built-In Multi-Engine FM Synthesizer (`v1.60`).** Every channel strip slot can now host **CoplanDX** (`DX`) — a native 16-voice Yamaha FM synthesizer running five selectable hardware topologies: **DX7** (6-operator, 32 algorithms), **DX21 / DX100** (4-operator, 8 algorithms), **TX81Z** (4-operator, 13 algorithms, 8 multi-waveforms `W1`–`W8`), **DUAL 2x4 OP** (layered 4-op voices), and **DUAL 2x6 OP** (layered 6-op voices). Powered by Google's `msfa` phase-modulation kernel and paired with an onboard BBD Chorus, Stereo Delay, and 3-mode **LushReverb** (`ROOM`, `HALL`, `PLATE`) tank.
- **558 Categorized Vintage FM Presets + `.syx` Archive (`Source/Synth/Fm/FmPresetLibrary.inc` & `fm-sysex/`).** Ships with **558 authentic factory voices** extracted and converted from classic **DX7** (`ROM1A`–`ROM4B`), **DX100**, and **TX81Z** ROMs, sorted into 11 musical categories (*Piano & Keys*, *Organs*, *Bells & Mallets*, *Strings & Pads*, *Brass & Winds*, *Synth Leads*, *Bass*, *Guitars & Plucks*, *Voices & Choir*, *Drums & Percussion*, *SFX & Atmospheres*) with `[DX7]`, `[DX100]`, and `[TX81Z]` provenance badges, category-tailored Chorus/Delay/Reverb FX, user `.json` preset saving (`fm-presets/`), and direct `.syx` 32-voice bulk dump import.
- **BLEEP-216 Built-In 16-Voice Analog Polysynth (`68 Presets`).** A native, zero-dependency Juno/Jupiter-inspired polyphonic synthesizer (`SYN`) with dual band-limited PolyBLEP DCOs (`32'`–`2'`, Saw/Pulse/Tri/Saw+Pulse, Osc 2 semitone + fine detune, Manual/LFO/Rate PWM), dedicated Sub-Oscillator and Noise generator, pre-filter HPF, 12/24 dB Cytomic SVF resonant low-pass filter, dual ADSR envelopes, `POLY`/`MONO`/`LEG` voice modes, Portamento (`I`/`II`), up to **6-voice Stereo Unison Stack**, per-voice analog `DRIFT`, bucket-brigade **Chorus** (`I`, `II`, `I+II`, `CUST`), stereo **Delay**, and **LushReverb**.
- **3-Slot Multi-Synth Chain Stacking & 11 Hybrid "1984 Rig" Strips (`strips/`).** Each channel strip's 3 instrument slots (`1`, `2`, `3`) can independently host **BLEEP-216** (`SYN`), **CoplanDX** (`DX`), VST3 plugins, or external MIDI-OUT destinations — each with its own **Note Range** split (`Low`–`High`), **Level**, and **Bypass**. Includes **11 ready-to-play dual-engine `.orstrip` presets** (*01 FM Bell & Flute Pad* through *10 Space Chime & Nostalgia Flute*, plus *flute+fmxylo*) that pair crystalline FM mallets, vibes, chimes, and tubular bells with warm analog Juno flute and PWM pads on a single strip.
- **Fanfare Developer Blog (`docs/blog/`).** New gig-tested engineering blog covering 1980s multi-keyboard hardware rigs, Sunday post-gig dev sprints, accordion wireless routing, and building native synthesizers in under 15 MB.

---

## Previous Highlights (v1.52 – v1.55)

- **Rig Doctor: Setup Diagnostics & Surgical Repair (`v1.52`).** Open **`Tools → Rig doctor...`** (or right-click any song in the **Songs** sidebar → **`Diagnose & repair (Rig Doctor)...`**, or run **`tools/rig_doctor.ps1`** from PowerShell) to rehabilitate any setup `.json` that stops loading. Rig Doctor runs static schema/Base64/media validation, diffs every slot against its `.bak` backup to spotlight recent plugin or patch edits, scans `OpenRig_log.txt` for historical stalls, dry-runs every VST3 in isolation (`TEST ALL PLUGINS`) with millisecond timing and `PATCH FAULT` vs `STALLED` classification, and lets you surgically **`KEEP`**, **`OFF`** (disable), **`RESET`** (clear corrupt patch state), or **`REMOVE`** individual plugins while preserving 100% of your mixer faders, splits, CC maps, and scenes.
- **Deadlock-Free Two-Phase VST3 Loader & Segmented `[X/N]` Progress (`v1.52`).** Song transitions now run a non-overlapping two-phase build — sequential STA message-thread initialization for QML/UI-bound instruments (Native Instruments Komplete/Kontakt/Raum/Massive family, Spectrasonics, Toontrack, HALion) followed by parallel MTA worker builds — eliminating Win32/COM loader lock contention on complex multi-synth songs, paired with a discrete **`N`-segment LED progress bar** (`[X/N]`) and non-blocking **`Cancel`**.
- **Stage Ergonomics: Next-Up Capsule, `1–9` Scene Hotkeys & Live Status Bar (`v1.52`).** A clickable **`Next-Up`** preload capsule in the top bar mirrors background setlist readiness and fires the next song in one click; number keys **`1`–`9`** recall scenes directly (with a **`+N`** overflow menu on wide scene banks); and the bottom telemetry bar now displays your live audio device, sample rate, and buffer size alongside clickable, color-thresholded `CPU` (>70% amber / >90% red), `RAM`, `LAT`, and `XRUNS` segments.
- **Embedded 100% Offline Help Manual & MP3 Strip Indicator (`v1.51`).** All `Help` buttons work standalone from any directory (even a single `Fanfare.exe` on your Desktop with zero internet or companion folders) via built-in embedded assets, channel strips with loaded MP3 playlists display a dedicated clickable **`MP3`** badge button (never disguised as empty), and the Web Remote API, lock-free MIDI learn routing, and scene serialization are hardened end-to-end.

- **Studio Default Theme, Scarlett & 5 Studio Palettes (`View → Theme`).** Ultra-clean flat charcoal workspace with embedded **Source Sans 3** UI typography and crisp **JetBrains Mono** numeric readouts across five flat Studio themes — **`Studio`** (warm `#FFA02F` amber default), **`Studio Scarlett`** (synth-editor black + crimson red), **`Studio Sapphire`** (midnight slate + ice blue), **`Studio Jade`** (dark graphite + phosphor mint), and **`Studio Daylight`** (flat light paper) — plus classic **`Front Panel Dark`** and outdoor **`Front Panel Bright`**.
- **Vertical Ribbon Sidebar & Top Menu Bar.** A 40px icon rail switches the left drawer cleanly between **Songs**, **Strips**, **Setlist**, **Queue** (10 instant stage tiles), and a live **MIDI Monitor**, paired with a slim `File · View · Rig · Tools · Help` menu bar, centered `< Song Name >` switcher pill, live stage clock, and bottom monospace telemetry footer.
- **Startup Splash & Welcome Screen.** Bespoke stage-spotlight splash screen with live startup progress bar, followed by a toggleable **Welcome Screen** (`Show on startup`) featuring Recent Songs, `New song`, `Open song...`, `Build from strips...`, and one-click `Scan VST3 plug-ins...`.
- **Decluttered Stage Strips (`CC · DYN · ...`).** Preset saving/loading, note-range splits, MIDI FX, 8-pad sampler, MP3 deck, strip rename, and strip colors live cleanly inside the **`...`** menu (or right-click) so stray stage clicks never pop file dialogs beside live faders.
- **Global Controller Profiles (`Rig → Controller profile...`).** Define your physical keyboard's CCs *once* (saved in `%APPDATA%/Fanfare/controller_profile.json`, pre-seeded with Yamaha CK88 defaults) and apply them inside any strip's CC Manager with one click on **`Profile`**. **New:** start from a built-in keyboard template (Yamaha CK/YC, Arturia KeyLab, Nektar, Nord, Novation Launchkey, Korg nanoKONTROL, BCF2000 and 60+ more, each annotated with its source) via the **Template:** dropdown; templates that carry a 9-drawbar row (the CK's organ section, Nektar's Learn-Friendly faders, Nord's drawbar bank and others) also teach the B3 organ's `Auto` CC mode, so your hardware sliders play the drawbars directly. Keyboard missing? **`Suggest a controller...`** sends it to the developer (optional, one small message; see `docs/privacy.html`), as does **`Send a feature request...`** on the About screen.
- **Timestamped Save Version History.** Every Song, Setlist, and Strip save records rotating snapshots in `%APPDATA%/Fanfare/history/`; right-click any item in the Library Sidebar and choose **`Version history...`** to inspect and restore prior versions in one click.

---

## Features

### The Rack
- **24 fixed slots.** One instrument per slot, always in the same order.
- **FOH, IEM, and direct outs.** Separate FOH (1-2) and IEM (3-4) levels, mutes, and enables on every slot, plus direct hardware outputs (5, 6, 7, 8) for things like a vocal mic or a dry send.
- **Input channel modes.** Switch any slot between Stereo, Mono (L+R), Mono (Left), and Mono (Right).
- **Per-slot MIDI routing.** A global default, overridable per slot.
- **Instrument stacking.** Several instances of the same plugin in one slot, each with its own level, note range, and on/off.
- **Dark UI.** Hardware-style controls and no cable clutter.

### Songs, Scenes, and Setlists
- **Songs (Rigs).** Full patches saved as versioned JSON.
- **Scenes.** Verse, chorus, and bridge variations you can recall by hand or by MIDI.
- **Setlists.** Ordered song lists with one-click load and automatic preload of the next song.
- **Atomic transitions.** New rigs are built and checked off-thread, then swapped in all at once.
- **Automatic rollback.** If a load fails, the current rig keeps playing.
- **Clean-slate mode.** Fully unload the old rig before loading a heavy one.

### MIDI
- **Arm-then-wiggle CC learn.** Click Learn, move a control, done.
- **Latch mode (TOG).** Turn any binding into a toggle.
- **Mute toggles.** Bind strip mutes to a CC.
- **Instrument swap.** Flip between two loaded instruments without unloading either.
- **Long-press learn.** Hold MUTE, FOH, or IEM to start learning that control.
- **Scene triggers.** Assign a Program Change and channel to any scene.
- **MIDI monitor.** See exactly what your controller is sending.
- **MIDI out slots.** Send filtered MIDI to hardware instead of a plugin.

### DSP and Effects
![Channel Strip DSP](docs/channel_strip_dsp.png)

- **Channel strip on every slot.** Noise gate, 10-band Graphic EQ with **Independent** and **Curve-Link** (proportional neighbor contour) modes, compressor with live gain-reduction meter, stereo/ping-pong/mono/tape delay with Tap Tempo, chorus, reverb, per-strip **IEM Trim**, and convolution IR loader with **6 built-in synthesized acoustic spaces & tube cab** (plus custom `.wav` loading).
- **Musette detuner.** Accordion-style MM (2-reed) and MMM (3-reed) detuning that keeps the attack dry, plus **"TEMU Musette"**, a deliberately cheap, wildly out-of-tune setting for when the song needs it.
- **Direct hardware outs.** Send a slot straight to an interface output (for example, Out 5 on a UMC1820) while keeping its FOH and IEM sends independent.
- **Sampler with waveform editor.** Load a WAV and trim it to the sample.
- **Arpeggiator.** Up, Down, Up-Down, and Random, locked to BPM.
- **Octave harmonizer.** Add sub and upper octaves.
- **MIDI effects.** Transposer and more, per slot.
- **Master FX.** Reverb, EQ, and compression on the main buses.

### Between Sets
- **Dual-deck in-RAM break music player.** Six instant playlist banks, automatic BPM & downbeat detection, non-destructive In/Out cue trimming, Auto-DJ & Beat-Sync crossfades (`Vinyl Clean` or `Key-Lock`), Smart BPM Arrange, and a built-in **Broadcast Auto-Leveler (`LEVEL: ON`)** with live gain-reduction metering so track volumes stay consistent across your break set.
- **YouTube grab.** Paste a link and a 192 kbps MP3 lands right in your playlist.
- **Music library.** Built-in SQLite database with CSV, JSON, Extended M3U (with cue points), and `.db` snapshot export.
- **Gig notepad.** Notes for each show, right next to the rig.
- **Web remote.** Control it from a phone or tablet on the same network.

### Reliability
- **Panic button.** All Notes Off to every plugin in the next audio block.
- **Parallel loading.** Plugins load at the same time, with safe handling for plugins that need it.
- **Safe saves.** Files are written atomically and backed up automatically.
- **Crash containment.** A misbehaving VST3 doesn't take down the show.
- **Stage-proof USB hotplug & ASIO auto-recovery (New in v1.3).** When your bass player accidentally yanks your USB cable out of the computer, just put it back in, count to three, go back to playing, and smile at your bass player. Possibly the single most important update in Fanfare history!
- **Per-plugin isolation & Rig Doctor rehabilitation.** One plugin failing or timing out doesn't stop the audio — and if a third-party VST3 update or corrupt patch state ever makes a saved song stall, **Rig Doctor** (`Tools → Rig doctor...` or `tools/rig_doctor.ps1`) pinpoints the offending slot and rehabilitates the `.json` setup in place without losing your scenes or routing.
- **Rig migration.** Older rig files upgrade automatically. Files from newer versions are refused instead of half-loaded.

### Engine, CPU & USB Hotplug Reliability (New in v1.2 & v1.3)
- **Live USB Hotplug & Automatic ASIO Recovery (v1.3).** Fanfare detects disconnected or stalled ASIO interfaces and unplugged USB MIDI controllers, immediately sends All Notes Off so nothing hangs, protects `audio_settings.xml` from falling back to laptop speakers, and automatically reconnects your ASIO driver and MIDI inputs as soon as the USB cable is plugged back in.
- **Lock-free Parallel Work-Sharing DSP.** Persistent real-time DSP helper threads share active instrument slots with the ASIO audio thread itself using lock-free atomics. There are no mutexes, no heap allocations on the audio thread, and no `ThreadPool` dropped-job stalls. Active worker count scales automatically to one worker per physical Performance core.
- **Hybrid CPU Core Split (P-Cores for Audio, E-Cores for Everything Else).** On Intel 12th Gen and newer hybrid laptops, real-time ASIO and DSP threads are pinned exclusively to fast Performance cores while the UI, graphics rendering, plugin disk streaming, and background setlist preloading run on Efficiency cores. Preloading the next song never steals cycles from live audio.
- **CPU Core 0 Interrupt Shielding.** Keeps real-time audio off Core 0, where Windows and laptop firmware dump Wi-Fi, USB hub, ACPI, and battery-polling driver interrupts (DPCs).
- **Clean Priority Tiering Without MMCSS Storms.** Runs the host in `Above Normal` priority class (and automatically restores it if an ASIO driver elevates the process) so internal plugin background threads stay safely below Priority-15 DSP helpers and Priority-24 ASIO without triggering Windows MMCSS 80% CPU throttling.
- **In-App Engine & CPU Tuning Panel.** Open `Settings` and click `ENGINE & CPU TUNING` for plain-English controls covering Hybrid P-Core pinning, Core 0 shielding, Windows 11 EcoQoS blocking, Parallel vs. Sequential processing, and an AC power stage advisory so players on Intel Hybrid, AMD Ryzen, or older CPUs can dial in their machine.
- **One-Click XRUNS Telemetry, Thermal Guard & Milestone Update Check (v1.41).** False-positive counter spikes during audio driver startup and active song swaps are suppressed; click `XRUNS:` in the top bar anytime to zero the counter and inspect `audio_underrun_log.txt`. A background **CPU Thermal & Firmware Throttle Monitor** alerts you if stage heat or power caps clamp clock speeds, and a quiet one-shot **GitHub Milestone Update Checker** notifies you in the header only on major/minor releases (e.g. `v1.5` or `v2.0`) while failing silently offline.

### Where your data lives
Everything is under `%APPDATA%/Fanfare/`:

| Folder | Contents |
|---|---|
| `songs/` | Rig files (`.json`) |
| `sets/` | Setlists |
| `strips/` | Reusable channel strip bricks (`.orstrip`) |
| `history/` & `backups/` | Timestamped version history snapshots & rotating `.bak` copies |
| `settings/` | Preferences, audio setup, and global `controller_profile.json` |

The `.exe` is self-contained. Icons are built in, so there are no extra files to keep track of.

---

## How It Works

```
                       Keyboard
                                │ MIDI
                                ▼
        ┌──────────────────────────────────────┐
        │            Fanfare Engine            │
        │   ┌─────┬─────┬─────┬─────┬─────┐   │
        │   │ S0  │ S1  │ S2  │ S3  │ ... │   │  ← Linear rack
        │   │ Mon │Kbd  │Organ│VSTi │Aux  │   │     (no cables)
        │   └─────┴─────┴─────┴─────┴─────┘   │
        │         │ FOH       │ IEM            │  ← Dual bus
        │         ▼           ▼                │
        │   Master FOH    Master IEM           │
        │     FX bus        FX bus             │
        └──────┬──────────────┬────────────────┘
               │              │
               ▼              ▼
           FOH Out        IEM Out
```

**What happens when you change songs:**

1. `SetlistManager` calls `RigTransitioner::transitionToFile(nextSong)`.
2. `RigBuilder` loads the new rig's plugins in parallel on worker threads.
3. Each new plugin is tested with a silent `processBlock`.
4. The transitioner takes the lock, swaps pointers, and lets go.
5. The old rig unloads. The new one is live.
6. If anything failed along the way, the swap never happens and the current rig keeps playing.

---

## VST3 Plugins

Fanfare handles the quirks of the big plugin makers for you: Native Instruments and Roland plugins restore on the GUI thread, plugins that throw during load are caught and skipped, and plugins that hang are timed out. These are in the built-in plugin list and are used on stage:

| Plugin | Vendor | Type |
|---|---|---|
| **Hammond B-3X** | Hammond / SkyLabs | Tonewheel organ, with split and pedal note-range filters |
| **Kontakt 8** | Native Instruments | Sampler |
| **Super 8** | Native Instruments | Polysynth |
| **Supercharger GT** | Native Instruments | Tube compressor |
| **Omnisphere** | Spectrasonics | Synth |
| **UVI Workstation** | UVI | Sampler |
| **Syntronik 2** | IK Multimedia | Vintage synth collection |
| **JUNO-106** | Roland Cloud | Polysynth |
| **ZENOLOGY** | Roland Cloud | ZEN-Core synth |
| **XV-5080** | Roland Cloud | PCM rompler |
| **Jun-6 V** | Arturia | Polysynth |
| **Replika XT** | Native Instruments | Delay |
| **Chorus JUN-6** | Arturia | Chorus |
| **Pre 1973** | Arturia | Preamp |
| **Pre TridA** | Arturia | Preamp |
| **Bus EXCITER-104** | Arturia | Exciter |
| **Bus FORCE** | Arturia | Bus processor |
| **Bus PEAK** | Arturia | Limiter |
| **MixBox** | IK Multimedia | Channel strip and multi-FX |
| **Blue3 Organ** | Cherry Audio | Tonewheel organ |
| **PolyMax** | Universal Audio | Polysynth |
| **bx_meter (VU)** | Brainworx | Metering |
| **bx_console Focusrite SC** | Brainworx | Channel strip |
| **TR5 Metering** | IK Multimedia | Metering |
| **TR5 British Channel** | IK Multimedia | Channel strip |
| **TR5 White Channel** | IK Multimedia | Channel strip |
| **EZkeys 2** | Toontrack | Pianos |

### Hardware

Used on stage with:

- **MIDI controllers:** Yamaha CK88, Roland RD-88, Nektar LX61+, Arturia KeyLab 88 Essential. Any class-compliant USB MIDI keyboard works.
- **Audio interfaces (ASIO):** Yamaha Steinberg USB ASIO (CK88), Behringer UMC1820, Behringer UMC204HD, AKAI EIE Pro. Any interface with an ASIO driver works.

---

## Download

You have two ways to install Fanfare on Windows 10/11 (64-bit) with **ASIO support**:

- **Microsoft Store (Signed — No SmartScreen Warnings):** [**Get Fanfare Live on Microsoft Store**](https://apps.microsoft.com/detail/9mw95413hg69?hl=en-US&gl=CA)
  Installs smoothly with zero security warnings. Updates take a few days to clear Microsoft Store certification.
- **GitHub Releases (Most Current — Unsigned):** [**Download Latest from GitHub Releases**](https://github.com/openrig-host/fanfare/releases/latest)
  Always has the newest fixes and features first (`Fanfare.exe`, `.msi`, and portable `.zip`), **but is unsigned** and will trigger a Windows SmartScreen warning on installation (*More info → Run anyway*).

> GitHub Actions CI runs Windows and macOS verification builds and unit tests on every push to `trunk`. Official ASIO-enabled Windows releases are built locally and uploaded directly to GitHub Releases.

### Requirements
- Windows 10 or 11 (64-bit)
- An audio interface or sound card
- An **ASIO driver** for your interface (recommended for live use). Without one, Fanfare uses WASAPI.

### Building it yourself

> **ASIO SDK licensing:** Steinberg licenses the ASIO SDK under either its proprietary license or GPL v3, and Fanfare is GPL v3. JUCE 8.0.12 ships the three ASIO headers inside its audio module and uses them by default. They live at:
> ```
> C:\JUCE\modules\juce_audio_devices\native\asio\
> ```
> They have to be at that exact path, because that's the folder JUCE's audio module reads them from. Check that `asio.h`, `asiosys.h`, and `iasiodrv.h` are there. If they're missing, download the SDK from the [Steinberg Developer Portal](https://www.steinberg.net/developers/) and copy those three files in.

You'll need:
1. **Visual Studio 2022 or later** with the "Desktop development with C++" workload
2. **CMake** (bundled with Visual Studio)
3. **[JUCE 8](https://juce.com)** (8.0.12) installed at `C:\JUCE`, which includes the ASIO headers

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -DJUCE_ROOT=C:/JUCE
cmake --build build --config Release --target Fanfare selftest
```

Output is at `build\Fanfare_artefacts\Release\Fanfare.exe`.

For macOS builds, Visual Studio 2022 generator flags, and troubleshooting, see **[BUILDING.md](BUILDING.md)**.

---

## Make It Yours

**All the source is here. Fork it, change it, ship your own version.**

Fanfare was built with AI coding tools: [Antigravity](https://antigravity.dev) and KiloCode, using Gemini, Claude, Minimax, Zai, and Xiaomi models. You can keep going the same way.

1. **Get the source.** Use the green "Code" button and "Download ZIP", or `git clone`.
2. **Unzip it.**
3. **Open the folder in Antigravity**, or any AI coding agent that can work with C++ and JUCE.
4. **Ask for what you want.** For example:
   - *"Add a new VST to the plugin registry in FanfareEngine.h."*
   - *"Add a chord-detection panel that reads the held notes."*
   - *"Add a transpose knob to the channel strip."*
   - *"Port this to JUCE 9 when it comes out."*
   - *"Add support for my controller."*
5. **Keep going.** The agent sees the whole codebase, so it can make real changes.

You'll need the build setup from [BUILDING.md](BUILDING.md): Visual Studio and JUCE 8.

**Pull requests are welcome but not required.** If you distribute a modified version, though, the [GPL v3](LICENSE) requires you to publish your source.

---

## Philosophy

1. **Predictable beats flexible.** Slots are fixed. Routing is fixed. The same key makes the same sound every time.
2. **When something fails, nothing changes.** A failed song switch leaves the current rig playing. A crashed plugin leaves the other slots playing. The panic button works in the next audio block.
3. **Heavy lifting happens in the background.** Loading, preloading, and saving stay off the audio thread and out of your way.
4. **Your files are yours.** Rigs are JSON. Backups are automatic. No cloud, no account, no telemetry. Your setlist is a folder you can open, edit, and back up however you like.

---

## License

**Fanfare is licensed under the [GNU General Public License v3.0](LICENSE).**

GPL v3 was picked on purpose. Steinberg offers the ASIO SDK under GPL v3 as an alternative to its proprietary license, so licensing Fanfare the same way keeps the ASIO builds legal to share.

In practice:
- You can use, study, change, and share Fanfare, including the ASIO builds.
- If you **distribute** a modified version, as a binary or as source, you have to release your changes under GPL v3 too.
- The ASIO headers aren't stored in this repo. They ship inside JUCE, as described in [BUILDING.md](BUILDING.md).

## Credits

Built with [JUCE 8](https://juce.com).

Made with [Antigravity](https://antigravity.dev) and KiloCode, using [Gemini](https://deepmind.google/technologies/gemini/), [Claude](https://anthropic.com), Minimax, Zai, and Xiaomi.
