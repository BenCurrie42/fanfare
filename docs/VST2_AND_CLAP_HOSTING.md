# VST 2.x and CLAP Hosting

Fanfare hosts two extra plug-in formats next to **VST3**, **AudioUnit** (macOS)
and **LV2**:

| Format | Implementation | Where the interface definitions come from |
|---|---|---|
| VST 2.4 | JUCE's own `juce::VSTPluginFormat` | `Source/Vst2SDK/pluginterfaces/vst2.x/` — Fanfare's clean-room headers (GPL-3.0) |
| CLAP | `FanfareClap::PluginFormat` (`Source/ClapPluginFormat.{h,cpp}`) | `free-audio/clap` 1.2.2, fetched at configure time (MIT) |

Both are ordinary `juce::AudioPluginFormat` subclasses. They are registered on
`FanfareEngine::formatManager` in the `FanfareEngine` constructor, exactly like
the JUCE built-in formats, so everything downstream — the channel-strip slots,
the searchable plug-in picker, MIDI learn and parameter mapping, the plug-in
manager, crash containment and `RigSerializer` — works without any format
specific code.

```
FanfareEngine::formatManager
├── juce::VST3PluginFormat                     (VST3)
├── juce::LV2PluginFormat                      (LV2)
├── juce::VSTPluginFormat                      (VST2, clean-room headers)
├── FanfareClap::PluginFormat                  (CLAP)
└── juce::AudioUnitPluginFormat                (AU, macOS only)
```

## Building

Nothing extra needs installing. `CMakeLists.txt`:

- points the `Fanfare` and `selftest` targets at `Source/Vst2SDK` and defines
  `JUCE_PLUGINHOST_VST=1`, which makes `juce_VSTPluginFormat` compile against
  Fanfare's own `aeffect.h` / `aeffectx.h`;
- fetches the CLAP headers with `FetchContent` (tag `1.2.2`, shallow clone) and
  defines `FANFARE_CLAP_HOSTING=1`.

To build without `.clap` support (no network at configure time, or you don't
want the extra format):

```bash
cmake -B build-win -G "Visual Studio 18 2026" -DJUCE_ROOT=C:/JUCE -DFANFARE_ENABLE_CLAP=OFF
```

When the CLAP headers cannot be found the option degrades to
`FANFARE_CLAP_HOSTING=0` and the app builds without `ClapPluginFormat.cpp`;
VST2 hosting is unconditional.
## Plug-in identifiers

One binary can expose several plug-ins (Waves-style VST2 shells, CLAP binaries
with more than one descriptor). Those are addressed with a `#` discriminator:

| Identifier | Meaning |
|---|---|
| `C:\Program Files\Common Files\VST3\Pro-Q 4.vst3` | plain path (single-plugin binary) |
| `C:\VST\WaveShell1-VST 14.0_x64.dll#2e2f7c1a` | VST2 shell, sub-plugin unique id in hex |
| `/Library/Audio/Plug-Ins/CLAP/u-he.clap#vital.clap` | CLAP plug-in id inside the binary |
| `AudioUnit:Synths/aumu,NiK8,NiMa` | AU (unchanged) |
| `http://example.org/plugin` | LV2 (unchanged) |

`FanfareConstants.h` owns the parsing helpers:

- `splitPluginIdentifier()` → `{ file, id }`
- `pluginFileFromIdentifier()` → on-disk file, `#id` stripped
- `isVst2PluginFile()` / `isClapPluginFile()`
- `pluginFormatTag()` → `(VST3)` / `(VST2)` / `(CLAP)` / `(LV2)` / `(AU)`
- `pluginExistsOnDisk()` — strips the discriminator before touching the file
  system, so a shell sub-plugin still resolves to its `.dll`

`FanfareEngine::findFormatForPath()` falls through to an explicit format lookup
(`.clap` → CLAP, `.dll`/`.vst` → VST2, `.vst3` → VST3, `AudioUnit:` → AU,
URL/`.lv2` → LV2) after stripping the discriminator, and
`findPrimaryPluginDescription()` matches a `#<id>` identifier back to the
descriptor whose `uniqueId` it encodes.

## VST 2.x backend

### Why JUCE's implementation with our own headers

`juce::VSTPluginFormat` is the most complete VST2 host in existence: shell
plug-in handling, editor embedding, `GetTime`, chunk state, DPI scaling,
keyboard hooking. It only needs `<pluginterfaces/vst2.x/aeffect.h>` +
`aeffectx.h` to compile. Fanfare therefore ships its own clean-room
re-implementation of that interface and lets JUCE do the hosting.

`Source/Vst2SDK/pluginterfaces/vst2.x/aeffect.h` and `aeffectx.h` are **not**
Steinberg SDK files and are not derived from them: they reproduce only the
wire-level facts any host must match (member order and sizes of `AEffect`, the
callback signatures, the numeric dispatcher / host opcode values, string and
flag constants). No Steinberg source, comment or documentation text is copied,
and no Steinberg file is stored or redistributed — see `NOTICE.md`.

### Discovery

Handled by `juce::VSTPluginFormat`:

- resolves `VSTPluginMain`, then `main` (Windows) / `main_macho` (macOS);
- validates the magic number (`'VstP'`);
- enumerates shell plug-ins through `effShellGetNextPlugin` (`0x46`) and
  `audioMasterCurrentId`;
- drops binaries that crash the loader into the plug-in manager as disabled
  placeholders instead of losing them silently.

### Search paths

`FanfareConstants::getVst2SearchDirectories()`:

| Platform | Directories |
|---|---|
| Windows | `HKLM\Software\VST\VSTPluginsPath` (+ `Wow6432Node`), `%ProgramFiles%\Steinberg\VstPlugins`, `%ProgramFiles%\VstPlugins`, `%CommonProgramFiles%\VST2`, `%CommonProgramFiles%\VST`, every `VST_PATH` entry |
| macOS | `/Library/Audio/Plug-Ins/VST`, `~/Library/Audio/Plug-Ins/VST`, every `VST_PATH` entry |
| Linux | `/usr/lib/vst`, `/usr/local/lib/vst`, `~/.vst`, `VST_PATH` |

Plus every folder the user added in `Rig → Plugin manager...`
(`getCustomPluginDirectories()`).

### Audio, MIDI, state, editor

- **Audio** — `processReplacing` (float32), falling back to
  `processDoubleReplacing` when the plug-in only implements the double
  version. Any channel count and bus layout the plug-in declares is accepted.
- **MIDI** — `effProcessEvents` (`0x19`) with in-place sample offsets from the
  JUCE `MidiBuffer`, plus `audioMasterProcessEvents` for plug-ins that emit
  events.
- **State** — `effGetChunk` / `effSetChunk` (`0x17` / `0x18`) as an FXB-style
  blob, base64 encoded into the `PluginState` field `RigSerializer` already
  writes.
- **Editor** — `effEditGetRect` / `effEditOpen` / `effEditClose` embedded in a
  `juce::AudioProcessorEditor` (`HWND` on Windows, `NSView` on macOS),
  resize-on-idle from `effEditIdle`.
- **Transport** — `audioMasterGetTime` (`0x07`) returns a `VstTimeInfo` built
  from the host playhead: BPM, sample position, ppq position, transport state,
  time signature, so arpeggiators and tempo-synced delays lock to Fanfare's
  clock.

## CLAP backend

### Files

| File | Role |
|---|---|
| `Source/ClapHostModule.{h,cpp}` | loads a `.clap` (DLL on Windows, bundle on macOS), calls `clap_entry->init()` once per binary and pairs it with `deinit()`, enumerates descriptors, maps a CLAP id to a `uniqueId` |
| `Source/ClapPluginFormat.{h,cpp}` | `juce::AudioPluginFormat`: discovery, `path#id` handling, search paths, instance creation |
| `Source/ClapPluginInstance.{h,cpp}` | `juce::AudioPluginInstance` audio/params/state/transport side |
| `Source/ClapPluginInstanceHost.cpp` | host callbacks (`clap_host_*`), event/stream callbacks, editor, factory |
| `Source/ClapPluginInstanceDetail.h` | private header shared by the two `.cpp` files |

### Discovery

`clap_entry` is resolved with `LoadLibrary` / `dlopen`; `init(path)` is called
before the factory is touched and `deinit()` when the last instance of that
binary goes away (the module is cached and reference counted, so twenty
instances of one binary share one `clap_entry`). Format resolution goes through
the plug-in factory (`CLAP_PLUGIN_FACTORY_ID`) and every descriptor is
enumerated, so a binary that ships several plug-ins shows up several times.
Scanning never instantiates a plug-in for descriptors alone, but it does create
one temporary instance per descriptor to fill in channel counts, latency and
`isInstrument` — the same trade-off JUCE's VST2 scanner makes.

### Search paths

`FanfareConstants::getClapSearchDirectories()`:

| Platform | Directories |
|---|---|
| Windows | `%CommonProgramFiles%\CLAP`, `%LOCALAPPDATA%\Programs\Common\CLAP`, every `CLAP_PATH` entry |
| macOS | `/Library/Audio/Plug-Ins/CLAP`, `~/Library/Audio/Plug-Ins/CLAP`, every `CLAP_PATH` entry |
| Linux | `/usr/lib/clap`, `~/.clap`, `CLAP_PATH` |

Plus the user's custom folders from the plug-in manager.

### Audio ports

`clap_plugin_audio_ports` is turned into JUCE buses (`withInput` / `withOutput`,
main ports marked as such). In-place processing is used when the plug-in
declares `in_place_pair` matching the output port and the channel counts agree;
otherwise the output is rendered into a scratch buffer that is copied back, so
plug-ins that refuse in-place still work inside Fanfare's shared strip buffers.

### Notes and MIDI

`clap_plugin_note_ports` decides the dialect per port. Plug-ins that advertise
`CLAP_NOTE_DIALECT_MIDI` get `clap_event_midi` (and `clap_event_midi_sysex`);
plug-ins that only speak `CLAP_NOTE_DIALECT_CLAP` get translated
`clap_event_note` / `clap_event_note_expression` events. Output events are
translated back into the outgoing `juce::MidiBuffer`, so CLAP arpeggiators and
MIDI effects feed the rest of the strip like any other plug-in.

### Parameters

`clap_plugin_params` entries become `juce::HostedAudioProcessorParameter`
subclasses (`PluginParameter`), which is the same base JUCE uses for VST3 and
AU parameters. Fanfare's MIDI learn, parameter mapping, scene snapshots and the
`PluginState` blob therefore pick CLAP parameters up automatically. Values are
delivered as `clap_event_param_value` at the start of the block, and
`clap_host_params` (`rescan`, `clear`, `request_flush`) is honoured.

### State

`clap_plugin_state` `save` / `load` is streamed through `clap_ostream_t` /
`clap_istream_t` callbacks into a `juce::MemoryBlock`, which is what
`getStateInformation` / `setStateInformation` hand to `RigSerializer`'s base64
blob.

### GUI

`clap_plugin_gui`, with `CLAP_WINDOW_API_WIN32` (`HWND`) and
`CLAP_WINDOW_API_COCOA` (`NSView`) embedding through `juce::HWNDComponent` and
`juce::NSViewComponentWithParent`. `can_resize`, `get_resize_hints`,
`adjust_size` and `set_scale` are used, and `clap_host_gui::request_resize`
bounces to the message thread before resizing the editor.

### Threading

CLAP separates `[main-thread]` and `[audio-thread]` strictly. Fanfare's host
never calls a main-thread function from the audio thread: it records the
request in an atomic flag and calls `clap_host::request_callback`, and
`clap_host::request_process` for the audio-thread side. `PluginInstance::
drainMainThreadWork()` runs on the JUCE message thread (via
`juce::AsyncUpdater`) and services restart, parameter rescan, latency and tail
changes, GUI resize, show/hide/close and flush.
`clap_host_thread_check::is_main_thread` / `is_audio_thread` report honestly,
and `clap_host_log`, `clap_host_state::mark_dirty`, `clap_host_latency` and
`clap_host_tail` are wired so plug-ins that care about being a well-behaved
guest are satisfied.

## Fanfare integration points

| File | Change |
|---|---|
| `CMakeLists.txt` | VST2 SDK include dir + `JUCE_PLUGINHOST_VST=1`; CLAP `FetchContent`, `FANFARE_ENABLE_CLAP`, `FANFARE_CLAP_HOSTING`; the four new sources on both targets |
| `JuceLibraryCode/AppConfig.h` | `JUCE_PLUGINHOST_VST 1` for Projucer parity |
| `Source/FanfareEngine.cpp` | registers `juce::VSTPluginFormat` and `FanfareClap::PluginFormat`; `scanForPlugins()` scans VST2 and CLAP folders (OS defaults + custom) and tags entries `(VST2)` / `(CLAP)`; `findFormatForPath()` and `findPrimaryPluginDescription()` understand `path#id` |
| `Source/FanfareEngine.h` | `pinDllInMemory()` pins the file half of an identifier |
| `Source/FanfareConstants.h` | identifier helpers, format tags, VST2/CLAP search directories, `pluginExistsOnDisk()` |
| `tools/selftest.cpp` | `--unit` checks for identifier parsing, format tagging, path detection, `findFormatForPath()` and rig round-tripping |
| `NOTICE.md` | CLAP (MIT) and the clean-room VST2 header statement |

## Tests

```bash
# Windows, from a local drive (UNC paths break the resource compiler)
cmake -B build-win -G "Visual Studio 18 2026" -DJUCE_ROOT=C:/JUCE
cmake --build build-win --config Release --parallel 8
build-win/Release/selftest.exe --unit
ctest --test-dir build-win -C Release --output-on-failure

# macOS Universal
cmake -B build-mac -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" -DJUCE_ROOT="$HOME/JUCE"
cmake --build build-mac --target Fanfare selftest -j
ctest --test-dir build-mac --output-on-failure
```

The `PluginHosts:` block in `selftest --unit` covers:

- `splitPluginIdentifier()` on plain paths, VST2 shells and CLAP ids,
  including paths that contain no `#`;
- `pluginFormatTag()` for `.vst3` / `.dll` / `.vst` / `.clap` / `.lv2` /
  `AudioUnit:`;
- `pluginExistsOnDisk()` with temporary `.clap` and `.dll` files, with and
  without a `#id` suffix;
- `findFormatForPath()` → CLAP, VST2 and VST3 for representative identifiers;
- `RigSerializer` round-tripping a `path#id` slot.

## Limitations

- **VST2 on macOS Universal** — JUCE's VST2 host loads `.vst` bundles through
  `CFBundle`; Universal builds need the plug-in to ship both slices or the
  system to be able to translate. This is a macOS/plug-in constraint, not a
  Fanfare one.
- **CLAP `clap_plugin_audio_ports_config`** (alternative port layouts) is not
  surfaced in the UI; the default configuration is used.
- **CLAP `clap_plugin_context_menu`, `clap_plugin_latency` at runtime,
  `clap_plugin_tail`** — latency and tail are honoured, context menus are not
  provided by the host yet.
- **CLAP `note_name` / `transport_control` / `voice_info`** host extensions are
  not implemented.
- VST2 plug-ins that ignore `effCanBeAutomated` still appear as parameters;
  Fanfare maps them exactly as it maps VST3 parameters.
