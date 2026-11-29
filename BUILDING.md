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
2. **JUCE 8**, with the modules at exactly:

   ```
   C:\JUCE\modules\...
   ```

   Verify: `C:\JUCE\modules\juce_core\juce_core.h` exists.
   (CMake builds can use any location — pass `-DJUCE_ROOT=C:/path/to/JUCE`.)

3. **Steinberg ASIO SDK** *(Projucer route only, only if you want ASIO)*:
   free from <https://www.steinberg.net/developers/> — copy the headers from
   the SDK's `common` folder into:

   ```
   C:\JUCE\modules\juce_audio_devices\native\asio\
   ```

   (`asio.h`, `asiosys.h`, `iasiodrv.h` must exist there.) ASIO matters for
   live low-latency use; WASAPI works as a fallback.

## Option A — Visual Studio (recommended)

1. Open `Builds\VisualStudio2026\Fanfare.sln`.
2. Set configuration to **Release**, platform **x64**.
3. Build Solution (`Ctrl+Shift+B`).
4. Output: `Builds\VisualStudio2026\x64\Release\App\Fanfare.exe`.
5. Automatic Cloud Distribution: Post-build automatically copies the newest `Fanfare.exe` and `Fanfare.pdb` to `E:\My Drive\Fanfare - Latest versions` (Google Drive).

Command line equivalent:

```powershell
msbuild "Builds\VisualStudio2026\Fanfare.sln" /p:Configuration=Release /p:Platform=x64 -maxCpuCount
```

On VS 2022, retarget the project to the v143 toolset if prompted
(VS 2026 uses v145).

> The committed `JuceLibraryCode\` wrapper and generated project already match
> the source — you only need the Projucer app if you change the module list
> or add source files (`Fanfare.jucer`).

## Option B — CMake

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -DJUCE_ROOT=C:/JUCE
cmake --build build --config Release
```

Output: `build\Fanfare_artefacts\Release\Fanfare.exe`.
**Note:** the CMake path has ASIO disabled (the Steinberg SDK can't be
distributed or fetched by CI). WASAPI/DirectSound cover a release build.

## First launch

Open **Settings** (gear icon) → Audio Settings, pick your ASIO/WASAPI device,
set sample rate and buffer size, then scan your VST3 plugin folder
(`C:\Program Files\Common Files\VST3`). User data lives under
`%APPDATA%\Fanfare\`.

## Troubleshooting

| Symptom | Cause / Fix |
|---|---|
| `Cannot open include file: 'asio.h'` | ASIO SDK headers missing — see requirement 3, or build via CMake (no ASIO). |
| `Cannot open include file: 'juce_core.h'` | JUCE not at `C:\JUCE` — see requirement 2. |
| `unresolved external symbol` | Build **x64**, not Win32. |
| `MSB8020: build tools for v145 cannot be found` | Building on VS 2022 — retarget to v143. |
| `LNK1104` / `LNK1106` writing the exe | The app is still running — close it, delete the exe, rebuild. |
| Plugins don't appear | Scan `C:\Program Files\Common Files\VST3` in Settings. |
