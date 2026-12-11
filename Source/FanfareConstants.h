#pragma once

#include <JuceHeader.h>

// Per-build bisect overrides (generated before each test build; optional).
#if __has_include("FanfareBisectFlags.h")
#include "FanfareBisectFlags.h"
#endif

// ==============================================================================
// Fanfare Constants
// Central location for all magic numbers and configuration values
// ==============================================================================

namespace FanfareConstants {

// ===== BISECT FLAGS (Oct 12, T14 Gen 3 storm investigation) =====
#ifndef FANFARE_PRIORITY_ELEVATION
#define FANFARE_PRIORITY_ELEVATION 1
#endif
#ifndef FANFARE_WORKING_SET_LOCK
#define FANFARE_WORKING_SET_LOCK 1
#endif
#ifndef FANFARE_CPU_SHELTER
#define FANFARE_CPU_SHELTER 1
#endif
#ifndef FANFARE_MMCSS
#define FANFARE_MMCSS 0
#endif
#ifndef FANFARE_EXEC_STATE_LOCK
#define FANFARE_EXEC_STATE_LOCK 1
#endif
#ifndef FANFARE_POWER_SCHEME_MGMT
#define FANFARE_POWER_SCHEME_MGMT 0
#endif
inline constexpr bool kPriorityElevationEnabled = FANFARE_PRIORITY_ELEVATION != 0;
inline constexpr bool kWorkingSetLockEnabled = FANFARE_WORKING_SET_LOCK != 0;
inline constexpr bool kCpuShelterEnabled = FANFARE_CPU_SHELTER != 0;
inline constexpr bool kMmcssEnabled = FANFARE_MMCSS != 0;
inline constexpr bool kExecStateLockEnabled = FANFARE_EXEC_STATE_LOCK != 0;
inline constexpr bool kPowerSchemeMgmtEnabled = FANFARE_POWER_SCHEME_MGMT != 0;

// --- Slot Configuration ---
constexpr int kNumSlots = 24;
constexpr int kNumFxSlotsPerBus = 3;
constexpr int kNumSetupButtons = 10;

// --- Audio Configuration ---
constexpr int kMaxInternalChannels = 32; // Internal buffer size for multi-out VST3s
constexpr int kDefaultInputChannels = 18; // Tascam US-1800 / Behringer UMC1820
constexpr int kDefaultOutputChannels = 8;
constexpr int kDefaultSampleRate = 44100;
constexpr int kDefaultBufferSize = 512;

// --- Default Hardware Input Mappings (Tascam US-1800) ---
constexpr int kMonitorInputChannel = 0;    // Hardware In 1
constexpr int kKeyboardInputChannel = 10;   // Hardware In 11 (previously RD88, now CK88)
constexpr int kAccordionInputChannel = 12; // Hardware In 13

// --- Output Bus Routing ---
constexpr int kDefaultFohOutputOffset = 0; // Channels 1+2
constexpr int kDefaultIemOutputOffset = 2; // Channels 3+4

// --- UI Configuration ---
constexpr int kDefaultWindowWidth = 1240;
constexpr int kDefaultWindowHeight = 760;
constexpr int kTimerIntervalMs = 50;
constexpr int kMeterSegments = 16;

// --- MIDI Configuration ---
constexpr int kDefaultMidiChannel = 1;
constexpr int kSustainPedalCC = 64;
constexpr int kMidiMaxVelocity = 127;
constexpr int kMidiMaxCCValue = 127;

// --- Arpeggiator Defaults ---
constexpr float kDefaultArpBpm = 120.0f;
constexpr int kDefaultArpOctavesUp = 1;
constexpr int kDefaultArpOctavesDown = 0;
constexpr float kDefaultArpGate = 0.9f;
constexpr int kDefaultArpPatternIdx = 0; // SimpleArpeggiator::Pattern::Up

// --- Reliability Configuration ---
constexpr int kMaxPluginExceptionsBeforeBypass = 5;

// --- Audio Callback Timing Telemetry ---
constexpr double kLateCallbackRatio = 1.5;      // audibly late, below the XRUN threshold
constexpr double kUnderrunCallbackRatio = 2.2;  // counted as an XRUN on the status bar
constexpr double kHeavyCallbackLoad = 0.7;      // callback used >70% of its block: DSP-bound
constexpr int kJitterReportIntervalMs = 30000;
constexpr int kMidiScratchBytes = 4096;
constexpr int kMidiHotplugProbeWindowMs = 8000; // keep polling WinMM briefly after a USB event
constexpr int kFirstAudioCallbackTimeoutMs = 3000; // an open device with no callback by now is silent

// --- CK88 (Roland) Default CCs ---
constexpr int kCk88SlotIndex = 1;
constexpr int kCk88ModWheelCC = 9;     // CK88 mod wheel (non-standard)
constexpr int kCk88SustainCC = 64;     // Sustain pedal
constexpr int kCk88ChorusCC = 93;      // Chorus / delay knob 1
constexpr int kCk88ReverbCC = 92;      // Reverb / delay knob 2
constexpr int kCk88Drawbar16CC = 77;   // 16' drawbar
constexpr int kCk88Drawbar513CC = 78;  // 5-1/3' drawbar
constexpr int kCk88Drawbar8CC = 79;    // 8' drawbar
constexpr int kCk88Drawbar4CC = 80;    // 4' drawbar
constexpr int kCk88Drawbar223CC = 81;  // 2-2/3' drawbar
constexpr int kCk88Drawbar2CC = 82;    // 2' drawbar
constexpr int kCk88Drawbar135CC = 83;  // 1-3/5' drawbar
constexpr int kCk88Drawbar113CC = 85;  // 1-1/3' drawbar
constexpr int kCk88Drawbar1CC = 86;    // 1' drawbar

// --- Consolidated Paths ---
inline juce::File getAppDirectory() {
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Fanfare");
}
inline juce::File getVst3Directory() {
#if JUCE_MAC
    return juce::File("/Library/Audio/Plug-Ins/VST3");
#elif JUCE_LINUX
    return juce::File("/usr/lib/vst3");
#else
    juce::File progFiles = juce::File::getSpecialLocation(juce::File::globalApplicationsDirectory);
    juce::File vst3Dir = progFiles.getChildFile("Common Files").getChildFile("VST3");
    if (vst3Dir.exists() && vst3Dir.isDirectory())
        return vst3Dir;
    return juce::File("C:\\Program Files\\Common Files\\VST3");
#endif
}
inline juce::Array<juce::File> getVst3SearchDirectories() {
    juce::Array<juce::File> dirs;
#if JUCE_MAC
    dirs.add(juce::File("/Library/Audio/Plug-Ins/VST3"));
    dirs.add(juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                 .getChildFile("Library/Audio/Plug-Ins/VST3"));
#else
    dirs.add(getVst3Directory());
#endif
    return dirs;
}
inline bool isAudioUnitIdentifier(const juce::String& path) {
    return path.trim().startsWithIgnoreCase("AudioUnit:");
}
inline bool isLv2Identifier(const juce::String& path) {
    const auto t = path.trim();
    return t.startsWithIgnoreCase("http://") || t.startsWithIgnoreCase("https://") ||
           t.startsWithIgnoreCase("urn:") || t.endsWithIgnoreCase(".lv2");
}

// ===== Plugin identifiers =====
// A plugin identifier is either a plain path ("C:/VST3/Foo.vst3",
// "AudioUnit:Synths/aumu,NiK8,NiMa") or, when one binary exposes several
// plugins, "<path>#<id>":
//   - VST2 shell DLLs (Waves, Play, ...)  -> "<path>#<uniqueId in hex>"
//   - CLAP binaries                       -> "<path>#<clap plugin id>"
struct PluginIdentifier {
    juce::String file; // on-disk file/bundle the plugin lives in
    juce::String id;   // sub-plugin discriminator, empty when there is none
};

inline PluginIdentifier splitPluginIdentifier(const juce::String& identifier) {
    PluginIdentifier out;
    const juce::String trimmed = identifier.trim();
    const int hash = trimmed.lastIndexOfChar('#');
    // Paths never contain '#' on Windows or macOS, so the last '#' is the
    // discriminator separator. AU/LV2 identifiers never carry one.
    if (hash > 0 && hash < trimmed.length() - 1) {
        out.file = trimmed.substring(0, hash);
        out.id = trimmed.substring(hash + 1);
    } else {
        out.file = trimmed;
    }
    return out;
}

inline juce::String pluginFileFromIdentifier(const juce::String& identifier) {
    if (isAudioUnitIdentifier(identifier) || isLv2Identifier(identifier))
        return identifier.trim();
    return splitPluginIdentifier(identifier).file;
}

inline bool isVst2PluginFile(const juce::String& path) {
    const juce::String f = pluginFileFromIdentifier(path);
    return f.endsWithIgnoreCase(".vst") || f.endsWithIgnoreCase(".dll") ||
           f.endsWithIgnoreCase(".so") || f.endsWithIgnoreCase(".vst2");
}

inline bool isClapPluginFile(const juce::String& path) {
    return pluginFileFromIdentifier(path).endsWithIgnoreCase(".clap");
}

// Short human-readable tag appended to a scanned plugin's display name.
inline juce::String pluginFormatTag(const juce::String& identifier) {
    if (isAudioUnitIdentifier(identifier))
        return "(AU)";
    if (isLv2Identifier(identifier))
        return "(LV2)";
    const juce::String f = pluginFileFromIdentifier(identifier);
    if (f.endsWithIgnoreCase(".vst3"))
        return "(VST3)";
    if (isClapPluginFile(f))
        return "(CLAP)";
    if (isVst2PluginFile(f))
        return "(VST2)";
    return {};
}

inline bool pluginExistsOnDisk(const juce::String& path) {
    const juce::String trimmed = path.trim();
    if (trimmed.isEmpty())
        return false;
    if (isAudioUnitIdentifier(trimmed) || isLv2Identifier(trimmed))
        return true;
    // Strip a "#<id>" discriminator before touching the file system.
    return juce::File(pluginFileFromIdentifier(trimmed)).exists();
}

// ===== VST2 / CLAP search paths =====
inline juce::Array<juce::File> getEnvSearchDirectories(const char* envVar) {
    juce::Array<juce::File> dirs;
    const juce::String raw = juce::SystemStats::getEnvironmentVariable(envVar, {});
    juce::StringArray parts;
#if JUCE_WINDOWS
    parts.addTokens(raw, ";", "");
#else
    parts.addTokens(raw, ":", "");
#endif
    for (const auto& p : parts) {
        const juce::String trimmed = p.trim().unquoted();
        if (trimmed.isNotEmpty())
            dirs.addIfNotAlreadyThere(juce::File(trimmed));
    }
    return dirs;
}

// %CommonProgramFiles% ("C:\Program Files\Common Files") - the folder VST3 and
// CLAP use for machine-wide plug-ins. JUCE has no special location for it.
inline juce::File getCommonProgramFilesDirectory() {
    const juce::String env =
        juce::SystemStats::getEnvironmentVariable("CommonProgramFiles", {});
    if (env.isNotEmpty())
        return juce::File(env.unquoted());
    return juce::File::getSpecialLocation(juce::File::globalApplicationsDirectory)
        .getChildFile("Common Files");
}

inline juce::Array<juce::File> getVst2SearchDirectories() {
    juce::Array<juce::File> dirs;
#if JUCE_MAC
    dirs.add(juce::File("/Library/Audio/Plug-Ins/VST"));
    dirs.add(juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                 .getChildFile("Library/Audio/Plug-Ins/VST"));
#elif JUCE_LINUX
    dirs.add(juce::File("/usr/lib/vst"));
    dirs.add(juce::File("/usr/local/lib/vst"));
    dirs.add(juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                 .getChildFile(".vst"));
#else
    // HKLM\Software\VST\VSTPluginsPath is the de-facto Windows convention.
    for (const auto& regPath : {"HKEY_LOCAL_MACHINE\\Software\\VST",
                                "HKEY_LOCAL_MACHINE\\Software\\Wow6432Node\\VST"}) {
        const juce::String value = juce::WindowsRegistry::getValue(regPath,
                                                                   "VSTPluginsPath");
        if (value.isNotEmpty())
            dirs.addIfNotAlreadyThere(juce::File(value.unquoted()));
    }
    const juce::File programFiles =
        juce::File::getSpecialLocation(juce::File::globalApplicationsDirectory);
    dirs.addIfNotAlreadyThere(programFiles.getChildFile("Steinberg").getChildFile("VstPlugins"));
    dirs.addIfNotAlreadyThere(programFiles.getChildFile("VstPlugins"));
    const juce::File commonFiles = getCommonProgramFilesDirectory();
    dirs.addIfNotAlreadyThere(commonFiles.getChildFile("VST2"));
    dirs.addIfNotAlreadyThere(commonFiles.getChildFile("VST"));
#endif
    for (const auto& d : getEnvSearchDirectories("VST_PATH"))
        dirs.addIfNotAlreadyThere(d);
    return dirs;
}

inline juce::Array<juce::File> getClapSearchDirectories() {
    juce::Array<juce::File> dirs;
#if JUCE_MAC
    dirs.add(juce::File("/Library/Audio/Plug-Ins/CLAP"));
    dirs.add(juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                 .getChildFile("Library/Audio/Plug-Ins/CLAP"));
#elif JUCE_LINUX
    dirs.add(juce::File("/usr/lib/clap"));
    dirs.add(juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                 .getChildFile(".clap"));
#else
    const juce::File commonFiles = getCommonProgramFilesDirectory();
    dirs.addIfNotAlreadyThere(commonFiles.getChildFile("CLAP"));
    const juce::String localAppData =
        juce::SystemStats::getEnvironmentVariable("LOCALAPPDATA", {});
    if (localAppData.isNotEmpty())
        dirs.addIfNotAlreadyThere(juce::File(localAppData)
                                      .getChildFile("Programs")
                                      .getChildFile("Common")
                                      .getChildFile("CLAP"));
#endif
    for (const auto& d : getEnvSearchDirectories("CLAP_PATH"))
        dirs.addIfNotAlreadyThere(d);
    return dirs;
}
inline juce::File getSongsDirectory() {
    return getAppDirectory().getChildFile("songs");
}
inline juce::File getSetsDirectory() {
    return getAppDirectory().getChildFile("sets");
}
inline juce::File getBackupsDirectory() {
    return getAppDirectory().getChildFile("backups");
}
inline juce::File getSettingsDirectory() {
    return getAppDirectory().getChildFile("settings");
}

} // namespace FanfareConstants
