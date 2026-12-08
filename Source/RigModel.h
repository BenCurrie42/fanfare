#pragma once

#include "FanfareConstants.h"
#include "Scene.h"
#include "StripState.h"
#include "OnLoadMidiAction.h"
#include <JuceHeader.h>
#include <vector>
#include <set>
#include <optional>

namespace Fanfare {

struct PluginState {
    juce::String name;
    juce::String path;
    juce::String stateBase64;
    int uid = 0;

    // Per-instrument stacking properties
    int lowNote = 0;
    int highNote = 127;
    float level = 1.0f;
    bool enabled = true;
    int midiChannel = 0; // 0 = Strip, 1..16 = channel override

    // MIDI OUT target (instead of hosting a plugin). When isMidiOut is true
    // this chain slot forwards its filtered MIDI to the named hardware/software
    // output device instead of instantiating a VST. `path`/`state` stay empty.
    bool isMidiOut = false;
    juce::String midiOutDevice;  // device identifier (MidiOutput::getAvailableDevices)
    int midiOutChannel = 1;      // 1..16

    // Built-in SYN-106 Polysynth instance in this chain slot (0..2).
    bool isSynth = false;
    juce::var synthState;

    // Built-in CoplanDX (FM) instance in this chain slot (0..2).
    bool isFm = false;
    juce::var fmState;

    // Built-in B3 organ instance in this chain slot (0..2).
    bool isB3 = false;
    juce::var b3State;

    // Built-in HotelBar E-piano instance in this chain slot (0..2).
    bool isEp = false;
    juce::var epState;

    // Built-in 12-slot Pedalboard FX chain
    bool isPedalboard = false;
    juce::var pedalboardState;

    // Parallel FX blend (false = Series in-place, true = Parallel wet blend)
    bool parallel = false;
};

struct CCMapping {
    int cc = -1;
    int chainIndex = -1;
    juce::String paramId;
    int parameterIndex = -1;
    float minValue = 0.0f;
    float maxValue = 1.0f;
    bool invert = false;
    bool toggle = false;
};

struct CCPassthrough {
    int incomingCC = -1;
    int outgoingCC = -1;
};

struct SamplerSlotSettings {
    juce::String wavPath;
    int rootNote = 60;
    int keyLow = 0;
    int keyHigh = 127;
    float pitchOffsetSemitones = 0.0f;
    float volume = 1.0f;
    float startRatio = 0.0f;
    float endRatio = 1.0f;
    bool isLooping = false;
    int volumeCC = -1;
    float attackSec = 0.005f;
    float decaySec = 0.25f;
    float sustainLevel = 1.0f;
    float releaseSec = 0.15f;
};

struct SamplerSettings {
    bool enabled = false;
    SamplerSlotSettings slots[8];
};

struct Mp3SectionMarkerSettings {
    juce::String name;
    double timeSeconds = 0.0;
};

struct Mp3TrackSettings {
    juce::String path;
    juce::String title;
    double duration = 0.0;
    std::vector<Mp3SectionMarkerSettings> markers;
};

struct Mp3PlayerSettings {
    std::vector<Mp3TrackSettings> tracks;
    int loopMode = 0;
    bool shuffle = false;
    float gain = 1.0f;
    int playerMode = 0;       // 0 = DjBreak, 1 = BackingTrack
    int splitRouting = 0;     // 0 = Stereo, 1 = L:FOH R:IEM, 2 = R:FOH L:IEM
    int pitchSemitones = 0;   // -6..+6
    int countInBars = 0;      // 0..2
    bool quantizeMarkers = true;
    juce::String boundTrackPath;
    std::vector<Mp3SectionMarkerSettings> boundMarkers;
};

// Native synth (FanfareSynthProcessor). The full patch rides as a single
// JSON var produced/consumed by the processor's getState()/applyState().
struct SynthSettings {
    bool enabled = false;
    juce::var state;
};

// Native FM synth (FmSynthProcessor). Same pattern: one JSON var.
struct FmSettings {
    bool enabled = false;
    juce::var state;
};

struct SongSlot {
    juce::String name;
    int iconIndex = 0;
    juce::Colour channelColor{0xff2a2a2a};
    float level = 0.8f;
    bool fohEnabled = true;
    bool iemEnabled = true;
    bool fadersLinked = true;
    bool bypassed = false;
    int inputChannelIndex = -1;
    bool inputStereo = false;
    float aux1Send = 0.0f;
    float aux2Send = 0.0f;
    float iemOffset = 1.0f;
    int transposeOctaves = 0;
    int transposeSemitones = 0;
    float velocityCurve = 0.0f;
    int velocityMin = 1;
    int velocityMax = 127;
    bool allowSustain = true;
    bool allowModWheel = true;
    bool allowPitchBend = true;
    bool allowAftertouch = true;
    bool allowProgramChange = true;
    int lowNote = 0;
    int highNote = 127;
    std::set<int> allowedCCs;
    int fohCC = -1;
    int iemCC = -1;
    int muteCC = -1;
    int swapCC = -1; // alternates which of swapA/swapB chain slots is enabled
    int swapA = -1;
    int swapB = -1;
    int midiChannelOverride = -1; // -1 means use global default
    juce::StringArray midiInputDevices; // empty = All MIDI Inputs
    bool sharedSustain = false;         // true = accept CC64 sustain from any keyboard
    int outputTarget = -1;        // -1 = FOH/IEM buses, 0..N = subgroup, >=100 = direct hardware out

    ChannelStripSettings strip;
    std::vector<CCMapping> ccMappings;
    std::vector<CCPassthrough> ccPassthroughs;

    using ArpParams = Fanfare::ArpParams;
    using HarmParams = Fanfare::HarmParams;

    ArpParams arpeggiator;
    HarmParams harmonizer;
    SamplerSettings sampler;
    Mp3PlayerSettings mp3Player;
    SynthSettings synth;
    FmSettings fm;

    std::vector<PluginState> chain;
    int visibleChainSlots = 3;
};

using SlotState = ::SlotState;
using Scene = ::Scene;

struct NoteTab {
    juce::String title;
    juce::String content;
    juce::String pdfPath;
    int pdfPage = 0;
};

struct SongClickSettings {
    std::optional<double> bpm;
    std::optional<int> beatsPerBar;
};

struct Song {
    juce::String name;
    float fohMasterLevel = 1.0f;
    float iemMasterLevel = 1.0f;
    int fohOutputOffset = 0;
    int iemOutputOffset = 2;
    int defaultMidiChannel = 1;
    SongClickSettings click;
    std::vector<PluginState> fohFx;
    std::vector<PluginState> iemFx;
    std::vector<SongSlot> slots;
    std::vector<Scene> scenes;
    int currentSceneIndex = 0;
    std::vector<NoteTab> notes;
    std::vector<OnLoadMidiAction> onLoadMidi;
    int activeNoteTabIndex = 0;
    float noteFontSize = 20.0f;
    bool noteIsMonospace = true;
    bool freshBuild = false;
    // Top-level JSON keys the struct doesn't model are stashed here by
    // RigSerializer so a save->load round trip never silently drops them.
    juce::var extra;
};

struct Set {
    juce::String name;
    std::vector<juce::String> songNames; // Or we can store paths/references
    std::vector<Song> songs;
};

} // namespace Fanfare
