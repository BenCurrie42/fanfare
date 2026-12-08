# Fanfare EP-B3

A VST3 plugin (plus a matching standalone app) that packages two of Fanfare's
built-in instruments:

- **E-Piano** — `EpPianoProcessor`: the Rhodes "Room 73" and Wurlitzer 200A
  physical models.
- **Organ** — `B3OrganProcessor`: tonewheel generator → scanner vibrato/chorus
  → AO-28 preamp → dual-rotor Leslie → master FX.

Both engines are compiled **directly from the app's sources**. Nothing in
`Source/Synth/` is copied, forked, or duplicated: this project includes
`../Source/Synth/EP/EpPianoProcessor.h` and `../Source/Synth/B3/*.h` as-is and
adds a `JuceHeader.h` shim so they build outside the Projucer project. Fixing a
bug or tuning a preset in Fanfare automatically lands in the plugin.

## Build

Requires JUCE 8.0.12 and CMake 3.22+.

**Windows** (from the Fanfare repo root):

```bash
cmake -S plugin -B plugin/build -G "Visual Studio 18 2026" -A x64 -DJUCE_ROOT=C:/JUCE
cmake --build plugin/build --config Release --target FanfareEPB3_VST3 FanfareEPB3_Standalone
```

**macOS:**

```bash
cmake -S plugin -B plugin/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DJUCE_ROOT="$HOME/JUCE"
cmake --build plugin/build --target FanfareEPB3_VST3 FanfareEPB3_Standalone FanfareEPB3_AU
ctest --test-dir plugin/build --output-on-failure
```

### Artefacts

| Target | Output |
| --- | --- |
| `FanfareEPB3_VST3` | `plugin/build/FanfareEPB3_artefacts/Release/VST3/Fanfare EP-B3.vst3` |
| `FanfareEPB3_Standalone` | `plugin/build/FanfareEPB3_artefacts/Release/Standalone/Fanfare EP-B3.exe` |
| `FanfareEPB3_AU` (macOS) | `plugin/build/FanfareEPB3_artefacts/Release/AU/Fanfare EP-B3.component` |

`COPY_PLUGIN_AFTER_BUILD` is off, so nothing is installed into your system
plugin folder without you asking.

## Tests

Two headless checks, wired into CTest:

```bash
cd plugin/build && ctest -C Release --output-on-failure
```

- **`render`** (`Tests/RenderTest.cpp`) — drives the processor offline. Asserts
  both engines produce audio, that output stays finite, that switching
  instruments does not let a held E-Piano note bleed into the organ, that
  `reset()` kills reverb tails, that state round-trips, and that factory preset
  recall reaches host-visible parameters. It also instantiates and paints the
  editor.
- **`vst3_load`** (`Tests/Vst3LoadTest.cpp`) — loads the *built* `.vst3` back
  through JUCE's VST3 hosting code, verifies every parameter in
  `Source/ParamSpecs.h` reaches the host, renders a note through both engines,
  opens the editor and round-trips state.

Run `render` after any change to the instrument headers. The E-Piano's
oversampled pickup non-linearities are sensitive to innocent-looking edits, and
these are the only regression tests the two engines have.

## How it is put together

| File | Role |
| --- | --- |
| `CMakeLists.txt` | VST3 + Standalone + AU targets, and the two test executables |
| `Source/JuceHeader.h` | Module shim that stands in for the Projucer-generated header |
| `Source/ParamSpecs.h` | One table of 52 parameters: range, default, and how each maps to the engine's `getState()` var |
| `Source/PluginProcessor.*` | Wraps both engines; APVTS ↔ atomic bridging, MIDI routing, panic on instrument switch, state, factory preset recall |
| `Source/PluginEditor.*` | E-Piano page (14 knobs + model switch) and Organ page (9 drawbars, percussion, scanner, preamp, Leslie, master FX), instrument tabs, factory preset menu |
| `Source/EpB3LookAndFeel.h` | Dark-panel / amber-accent styling |

Everything the app's `RackSlot` used to provide is replaced here: parameter
plumbing, per-engine `enabled` gating, gain staging, and note-kill on switch.

Parameter changes are forwarded to the engines only when the value actually
moves. That matters: `B3OrganProcessor::setLeslieMode()` has MIDI side effects,
so calling it every block would fight the player's mod wheel.

## Deliberately out of scope

- **B3 external VST3 insert slots** (`ExtSat`, `ExtLeslie`). Hosting plugins
  from inside a plugin is a support problem in AU sandboxes and in Logic, and
  scanning from a loaded plugin is exactly what Fanfare's out-of-process scanner
  exists to avoid. The native Leslie is fully present.
- **`ControllerProfile` drawbar CC auto-mapping.** The organ's built-in CC
  conventions and per-instance CC learn map still apply; the app's global
  keyboard-profile lookup is not wired up.
- **Fanfare's faceplate artwork** (`BoutiqueLookAndFeel`, the walnut-texture B3
  panel, the animated Leslie rotor). The plugin draws its own controls. Swapping
  in the real faceplates is a follow-up, not a blocker.
- **User presets shared with the app.** Factory presets are built in and always
  available; the plugin does not read `%APPDATA%/Fanfare/ep-presets`.

## Notes for host testing

JUCE's VST3 wrapper publishes one parameter per MIDI CC per channel
(2080 of them) so that sustain pedal and mod wheel arrive from hosts that
deliver CC as automation, as Cubase and Nuendo do. That is why a VST3 host shows
2133 parameters: 52 from this plugin, 1 wrapper bypass, 2080 CC. Removing it
would break the sustain pedal in Steinberg hosts.

## Licence

GPL v3, matching Fanfare — see [`../LICENSE`](../LICENSE). All code in
`Source/Synth/EP/` and `Source/Synth/B3/` is original Fanfare code; the cabinet
IR used by the organ is synthesised at runtime, not sampled. Building this
plugin links JUCE, whose dual-licence terms you also have to satisfy.
