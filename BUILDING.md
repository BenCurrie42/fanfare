# Building Fanfare from Source

Fanfare is a **JUCE 8 / C++17** standalone **Windows & macOS** application.
- **Windows:** Build via **Projucer → Visual Studio** (full-featured, ASIO support) or **CMake** (CI-friendly). Produces `Fanfare.exe`.
- **macOS (v1.8+):** Build via **CMake + Ninja** as a **Universal (`arm64` + `x86_64`)** `Fanfare.app` bundle with CoreAudio, CoreMIDI, VST3, and AudioUnit (AU) support.

## macOS Build (Universal Apple Silicon + Intel)

Requirements: Xcode Command Line Tools (`xcode-select --install`), CMake, Ninja (`brew install cmake ninja`), and JUCE 8 (e.g. `~/JUCE`).

```bash
cmake -B build-mac -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64" \
  -DJUCE_ROOT="$HOME/JUCE"
cmake --build build-mac --target Fanfare selftest -j
ctest --test-dir build-mac --output-on-failure
```

This produces `build-mac/Fanfare_artefacts/Release/Fanfare.app`. If you have a code-signing certificate named `Fanfare Local Dev` in your Keychain (or pass `-DFANFARE_CODESIGN_IDENTITY="..."`), CMake automatically signs the bundle with `installer/macos/entitlements.plist`.

## Windows Requirements

1. **Visual Studio 2022 or 2026** (Community is fine) with the
   **Desktop development with C++** workload. No other workloads needed.
2. **JUCE 8** (version 8.0.12; not JUCE 9), with the modules at exactly:

   ```
   C:\JUCE\modules\...
   ```

   Verify: `C:\JUCE\modules\juce_core\juce_core.h` exists.
   (CMake builds can use any location — pass `-DJUCE_ROOT=C:/path/to/JUCE`.)

3. **ASIO headers** *(only if you want ASIO)*: JUCE 8.0.12 ships `asio.h`,
   `asiosys.h`, and `iasiodrv.h` with its audio module and uses them by
   default. They live at:

   ```
   C:\JUCE\modules\juce_audio_devices\native\asio\
   ```

   (For CMake builds, the same folder inside your JUCE checkout.) They have to
   be there, because that's the folder JUCE reads them from. If your JUCE copy
   is missing them, download the SDK from
   <https://www.steinberg.net/developers/> and copy those three files in from
   its `common` folder. ASIO matters for live low-latency use; WASAPI works as
   a fallback.

## Option A — Visual Studio (recommended)

The Visual Studio project isn't kept in git; the Projucer generates it from
`Fanfare.jucer`.

1. Open `Fanfare.jucer` in the Projucer (it comes with JUCE) and save it
   (`Ctrl+S`). This writes `Builds\VisualStudio2026\Fanfare.sln`.
2. Open `Builds\VisualStudio2026\Fanfare.sln`.
3. Set configuration to **Release**, platform **x64**.
4. Build Solution (`Ctrl+Shift+B`).
5. Output: `Builds\VisualStudio2026\x64\Release\App\Fanfare.exe`.

After a Release build, Visual Studio runs `tools\postbuild_local.bat` if that
file exists, passing it the built `.exe` path. The file is gitignored, so you
can keep a personal copy-or-sync step there:

```bat
@echo off
set "DIST=D:\some\folder"
if not exist "%DIST%" exit /b 0
copy /Y "%~1" "%DIST%\"
```

Command line equivalent:

```powershell
msbuild "Builds\VisualStudio2026\Fanfare.sln" /p:Configuration=Release /p:Platform=x64 -maxCpuCount
```

On VS 2022, retarget the project to the v143 toolset if prompted
(VS 2026 uses v145).

> Repeat step 1 whenever source files are added or removed, or the module list
> changes.

## Option B — CMake

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -DJUCE_ROOT=C:/JUCE
cmake --build build --config Release
```

Output: `build\Fanfare_artefacts\Release\Fanfare.exe`.
**Note:** on Windows the CMake build turns on ASIO by itself when it finds
`modules/juce_audio_devices/native/asio` in the JUCE checkout; otherwise it
uses WASAPI/DirectSound.

## First launch

Open **Settings** (gear icon) → Audio Settings, pick your ASIO/WASAPI device,
set sample rate and buffer size, then scan your VST3 plugin folder
(`C:\Program Files\Common Files\VST3`). User data lives under
`%APPDATA%\Fanfare\`.

## Troubleshooting

| Symptom | Cause / Fix |
|---|---|
| `Cannot open include file: 'asio.h'` | The ASIO headers are missing from your JUCE copy — see requirement 3. The CMake build leaves ASIO out when it can't find them. |
| `Cannot open include file: 'juce_core.h'` | JUCE not at `C:\JUCE` — see requirement 2. |
| `#error "This project was last saved using an outdated version of the Projucer!"`, or missing `JUCE_WEBVIEW_INTEROP_LIBRARY_VERSION` | JUCE 9 is installed — use 8.0.12. |
| `unresolved external symbol` | Build **x64**, not Win32. |
| `MSB8020: build tools for v145 cannot be found` | Building on VS 2022 — retarget to v143. |
| `LNK1104` / `LNK1106` writing the exe | The app is still running — close it, delete the exe, rebuild. |
| Plugins don't appear | Scan `C:\Program Files\Common Files\VST3` in Settings. |
