/*
  ==============================================================================

    OpenRig Engine
    The heart of the Sovereign Live Performance Rig.

  ==============================================================================
*/

#pragma once

#include "Logger.h"
#include "SlotPatchRemain.h"
#include "ChannelStripProcessor.h"
#include "SimpleArpeggiator.h"
#include "OctaveHarmonizer.h"
#include "SamplerProcessor.h"
#include "Mp3PlayerProcessor.h"
#include "FanfareSynthProcessor.h"
#include "Synth/Fm/FmSynthProcessor.h"
#include "Synth/B3/B3OrganProcessor.h"
#include "Synth/EP/EpPianoProcessor.h"
#include "PedalboardProcessor.h"
#include <atomic>
#include <map>
#include <memory>
#include <set>
#include <vector>

/**
 * A RackSlot represents a single channel strip in the OpenRig host.
 * It can hold a VST3 plugin or act as a raw hardware input.
 */
class RackSlot {
public:
  RackSlot(const juce::String &name) : slotName(name) {
    setDefaultCCs();
    mp3Player.addListener(&mp3AutoUnbypassListener);
  }
  ~RackSlot() {
    mp3Player.removeListener(&mp3AutoUnbypassListener);
  }

  std::function<void(juce::AudioPluginInstance *)> onBeforePluginDestroyed;

  void prepare(double sampleRate, int maxBlockSize = 8192) {
    lastSampleRate = sampleRate;
    strip.prepare(sampleRate, maxBlockSize);
    arpeggiator.prepare(sampleRate);
    harmonizer.prepare(sampleRate);
    sampler.prepare(sampleRate);
    for (int i = 0; i < kMaxChainSlots; ++i) {
      chainSynths[i].prepare(sampleRate, maxBlockSize);
      chainFms[i].prepare(sampleRate, maxBlockSize);
      chainB3s[i].prepare(sampleRate, maxBlockSize);
      chainEps[i].prepare(sampleRate, maxBlockSize);
    }
    for (int i = 0; i < kMaxChainSlots; ++i)
      chainPedalboards[i].prepareToPlay(sampleRate, maxBlockSize);
    mp3Player.prepare(sampleRate, maxBlockSize);

    // Pre-allocate scratch buffer for summed instrument rendering (audio-thread safe)
    int allocSize = juce::jmax(maxBlockSize, 8192);
    scratchBuffer.setSize(64, allocSize);
    scratchBuffer.setSize(32, juce::jmax(1, maxBlockSize), false, false, true);
    filteredMidiScratch.ensureSize(2048);
    harmonyScratch.ensureSize(2048);
    passthroughScratch.ensureSize(2048);
    mixerCCScratch.ensureSize(2048);
    synthMidiScratch.ensureSize(2048);
    injectedMidi.ensureSize(2048);
    for (int i = 0; i < kMaxChainSlots; ++i)
      midiOutChain[i].ensureSize(1024);
    scratchBuffer.clear();
  }

  // --- Audio Logic ---
  SimpleArpeggiator& getArpeggiator() { return arpeggiator; }
  OctaveHarmonizer& getHarmonizer() { return harmonizer; }
  SamplerProcessor& getSampler() { return sampler; }
  Mp3PlayerProcessor& getMp3Player() { return mp3Player; }
  FanfareSynthProcessor& getSynth(int chainIdx = 0) {
    return chainSynths[juce::jlimit(0, kMaxChainSlots - 1, chainIdx)];
  }
  const FanfareSynthProcessor& getSynth(int chainIdx = 0) const {
    return chainSynths[juce::jlimit(0, kMaxChainSlots - 1, chainIdx)];
  }
  FmSynthProcessor& getFmSynth(int chainIdx = 0) {
    return chainFms[juce::jlimit(0, kMaxChainSlots - 1, chainIdx)];
  }
  const FmSynthProcessor& getFmSynth(int chainIdx = 0) const {
    return chainFms[juce::jlimit(0, kMaxChainSlots - 1, chainIdx)];
  }
  B3OrganProcessor& getB3Organ(int chainIdx = 0) {
    return chainB3s[juce::jlimit(0, kMaxChainSlots - 1, chainIdx)];
  }
  const B3OrganProcessor& getB3Organ(int chainIdx = 0) const {
    return chainB3s[juce::jlimit(0, kMaxChainSlots - 1, chainIdx)];
  }
  EpPianoProcessor& getEpPiano(int chainIdx = 0) {
    return chainEps[juce::jlimit(0, kMaxChainSlots - 1, chainIdx)];
  }
  const EpPianoProcessor& getEpPiano(int chainIdx = 0) const {
    return chainEps[juce::jlimit(0, kMaxChainSlots - 1, chainIdx)];
  }
  Fanfare::PedalboardProcessor& getPedalboard(int chainIdx = 0) {
    return chainPedalboards[juce::jlimit(0, kMaxChainSlots - 1, chainIdx)];
  }
  const Fanfare::PedalboardProcessor& getPedalboard(int chainIdx = 0) const {
    return chainPedalboards[juce::jlimit(0, kMaxChainSlots - 1, chainIdx)];
  }

  static constexpr int kMaxChainSlots = 4;

  // Per-plugin-chain-slot settings for instrument stacking & FX chains
  struct ChainSlotSettings {
    std::atomic<int> lowNote{0};
    std::atomic<int> highNote{127};
    std::atomic<float> level{1.0f};
    std::atomic<bool> enabled{true};
    std::atomic<int> midiChannel{0}; // 0 = Strip (inherit), 1..16 = specific MIDI channel
    std::atomic<bool> parallel{false}; // false = Series (in-place), true = Parallel blend
  };

  int getVisibleChainSlots() const noexcept { return kMaxChainSlots; }
  void setVisibleChainSlots(int) noexcept {}

  // A chain slot can alternatively act as a MIDI OUT destination (forwarding
  // filtered MIDI to a hardware/software output) instead of hosting a plugin.
  // deviceIndex/channel are read on the audio thread (atomics); the device
  // name/identifier strings are only touched on the message thread.
  struct ChainMidiOut {
    std::atomic<bool> isMidiOut{false};
    std::atomic<int> deviceIndex{-1}; // index into the engine's MidiOutput vector
    std::atomic<int> channel{1};      // 1..16
  };

  ChainSlotSettings& getChainSlotSettings(int index) {
    static ChainSlotSettings fallback;
    if (index >= 0 && index < kMaxChainSlots)
      return chainSettings[index];
    return fallback;
  }

  // --- Chain-slot MIDI OUT configuration (message-thread setters/accessors) ---
  bool isChainSlotMidiOut(int i) const {
    return (i >= 0 && i < kMaxChainSlots) ? chainMidiOut[i].isMidiOut.load() : false;
  }
  int getChainSlotMidiOutDeviceIndex(int i) const {
    return (i >= 0 && i < kMaxChainSlots) ? chainMidiOut[i].deviceIndex.load() : -1;
  }
  int getChainSlotMidiOutChannel(int i) const {
    return (i >= 0 && i < kMaxChainSlots) ? chainMidiOut[i].channel.load() : 1;
  }
  const juce::String& getChainSlotMidiOutIdentifier(int i) const {
    static const juce::String empty;
    return (i >= 0 && i < kMaxChainSlots) ? chainMidiOutIdentifier[i] : empty;
  }
  juce::String getChainSlotMidiOutName(int i) const {
    return (i >= 0 && i < kMaxChainSlots) ? chainMidiOutName[i] : juce::String();
  }

  // Resolve a chain slot to a MIDI OUT destination (engine opens the device and
  // passes back its stable index). Stores identifier/name for display/serialize.
  void setChainSlotMidiOut(int i, int deviceIndex, int channel,
                           const juce::String &deviceIdentifier,
                           const juce::String &deviceName) {
    if (i < 0 || i >= kMaxChainSlots)
      return;
    clearChainSlotSynth(i);
    clearChainSlotFm(i);
    clearChainSlotB3(i);
    clearChainSlotEp(i);
    invalidateCachedCCParams(i);
    chainIsInstrument[i].store(false);
    // Ensure no plugin occupies this slot (mutually exclusive), swapping out under pluginLock.
    std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
    {
      juce::SpinLock::ScopedLockType sl(pluginLock);
      if (i < (int)pluginChain.size())
        oldPlugin = std::move(pluginChain[i]);
    }
    if (oldPlugin) {
      if (onBeforePluginDestroyed)
        onBeforePluginDestroyed(oldPlugin.get());
      FanfareLog::safeExecutePluginCall([&]() {
        oldPlugin->releaseResources();
        oldPlugin.reset();
      }, "setChainSlotMidiOut releaseResources/reset");
    }
    chainMidiOut[i].isMidiOut.store(true);
    chainMidiOut[i].deviceIndex.store(deviceIndex);
    chainMidiOut[i].channel.store(juce::jlimit(1, 16, channel));
    chainMidiOutIdentifier[i] = deviceIdentifier;
    chainMidiOutName[i] = deviceName.isEmpty() ? deviceIdentifier : deviceName;
  }

  void clearChainSlotMidiOut(int i) {
    if (i < 0 || i >= kMaxChainSlots)
      return;
    chainMidiOut[i].isMidiOut.store(false);
    chainMidiOut[i].deviceIndex.store(-1);
    chainMidiOut[i].channel.store(1);
    chainMidiOutIdentifier[i].clear();
    chainMidiOutName[i].clear();
  }

  // --- Chain-slot Built-in Synth (SYN-106) configuration ---
  bool isChainSlotSynth(int i) const {
    return (i >= 0 && i < kMaxChainSlots) ? chainIsSynth[i].load() : false;
  }

  bool hasAnySynthSlot() const {
    for (int i = 0; i < kMaxChainSlots; ++i)
      if (chainIsSynth[i].load() || chainSynths[i].enabled.load() ||
          chainIsFm[i].load() || chainFms[i].enabled.load() ||
          chainIsB3[i].load() || chainB3s[i].enabled.load() ||
          chainIsEp[i].load() || chainEps[i].enabled.load())
        return true;
    return false;
  }

  // --- Chain-slot Built-in FM synth (CoplanDX) configuration ---
  bool isChainSlotFm(int i) const {
    return (i >= 0 && i < kMaxChainSlots) ? chainIsFm[i].load() : false;
  }

  void setChainSlotFm(int i, bool active, const juce::var &state = juce::var()) {
    if (i < 0 || i >= kMaxChainSlots)
      return;
    invalidateCachedCCParams(i);
    if (active) {
      clearChainSlotMidiOut(i);
      clearChainSlotSynth(i);
      clearChainSlotB3(i);
      clearChainSlotEp(i);
      std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
      {
        juce::SpinLock::ScopedLockType sl(pluginLock);
        if (i < (int)pluginChain.size())
          oldPlugin = std::move(pluginChain[i]);
      }
      if (oldPlugin) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(oldPlugin.get());
        FanfareLog::safeExecutePluginCall([&]() {
          oldPlugin->releaseResources();
          oldPlugin.reset();
        }, "setChainSlotFm releaseResources/reset");
      }
      if (state.isObject()) {
        chainFms[i].applyState(state);
        for (const auto &id : chainFms[i].ccMappableParams()) {
          const int cc = chainFms[i].getCCForParam(id);
          if (cc >= 0) allowCC(cc);
        }
      }
      pendingChainFmReset[i].store(false, std::memory_order_release);
      chainFms[i].enabled.store(true);
      chainIsFm[i].store(true);
      chainIsInstrument[i].store(true);
    } else {
      chainIsFm[i].store(false);
      chainFms[i].enabled.store(false);
      pendingChainFmReset[i].store(true, std::memory_order_release);
      if (getPluginInstance(i) == nullptr && !chainIsSynth[i].load() &&
          !chainIsB3[i].load() && !chainIsEp[i].load())
        chainIsInstrument[i].store(false);
    }
  }

  void clearChainSlotFm(int i) { setChainSlotFm(i, false); }

  // --- Chain-slot Built-in B3 organ configuration ---
  bool isChainSlotB3(int i) const {
    return (i >= 0 && i < kMaxChainSlots) ? chainIsB3[i].load() : false;
  }

  void setChainSlotB3(int i, bool active, const juce::var &state = juce::var()) {
    if (i < 0 || i >= kMaxChainSlots)
      return;
    invalidateCachedCCParams(i);
    if (active) {
      clearChainSlotMidiOut(i);
      clearChainSlotSynth(i);
      clearChainSlotFm(i);
      clearChainSlotEp(i);
      std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
      {
        juce::SpinLock::ScopedLockType sl(pluginLock);
        if (i < (int)pluginChain.size())
          oldPlugin = std::move(pluginChain[i]);
      }
      if (oldPlugin) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(oldPlugin.get());
        FanfareLog::safeExecutePluginCall([&]() {
          oldPlugin->releaseResources();
          oldPlugin.reset();
        }, "setChainSlotB3 releaseResources/reset");
      }
      if (state.isObject()) {
        chainB3s[i].applyState(state);
        for (const auto &kv : chainB3s[i].getAllCCMappings()) {
          if (kv.second >= 0) allowCC(kv.second);
        }
      }
      pendingChainB3Reset[i].store(false, std::memory_order_release);
      chainB3s[i].enabled.store(true);
      chainIsB3[i].store(true);
      chainIsInstrument[i].store(true);
      for (int cc : {1, 7, 9, 11, 64,
                     12, 13, 14, 15, 16, 17, 18, 19, 20,
                     21, 22, 23, 24, 25, 26, 27, 28, 29,
                     70, 71, 72, 73, 74, 75, 76,
                     77, 78, 79, 80, 81, 82, 83, 85, 86})
        allowCC(cc);
    } else {
      chainIsB3[i].store(false);
      chainB3s[i].enabled.store(false);
      pendingChainB3Reset[i].store(true, std::memory_order_release);
      if (getPluginInstance(i) == nullptr && !chainIsSynth[i].load() &&
          !chainIsFm[i].load() && !chainIsEp[i].load())
        chainIsInstrument[i].store(false);
    }
  }
  void clearChainSlotB3(int i) { setChainSlotB3(i, false); }

  // --- Chain-slot Built-in E-piano (HotelBar) configuration ---
  bool isChainSlotEp(int i) const {
    return (i >= 0 && i < kMaxChainSlots) ? chainIsEp[i].load() : false;
  }

  void setChainSlotEp(int i, bool active, const juce::var &state = juce::var()) {
    if (i < 0 || i >= kMaxChainSlots)
      return;
    invalidateCachedCCParams(i);
    if (active) {
      clearChainSlotMidiOut(i);
      clearChainSlotSynth(i);
      clearChainSlotFm(i);
      clearChainSlotB3(i);
      std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
      {
        juce::SpinLock::ScopedLockType sl(pluginLock);
        if (i < (int)pluginChain.size())
          oldPlugin = std::move(pluginChain[i]);
      }
      if (oldPlugin) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(oldPlugin.get());
        FanfareLog::safeExecutePluginCall([&]() {
          oldPlugin->releaseResources();
          oldPlugin.reset();
        }, "setChainSlotEp releaseResources/reset");
      }
      if (state.isObject()) {
        chainEps[i].applyState(state);
        for (const auto &id : chainEps[i].ccMappableParams()) {
          const int cc = chainEps[i].getCCForParam(id);
          if (cc >= 0) allowCC(cc);
        }
      }
      pendingChainEpReset[i].store(false, std::memory_order_release);
      chainEps[i].enabled.store(true);
      chainIsEp[i].store(true);
      chainIsInstrument[i].store(true);
      for (int cc : {1, 7, 11, 16, 64, 74, 75})
        allowCC(cc);
    } else {
      chainIsEp[i].store(false);
      chainEps[i].enabled.store(false);
      pendingChainEpReset[i].store(true, std::memory_order_release);
      if (getPluginInstance(i) == nullptr && !chainIsSynth[i].load() &&
          !chainIsFm[i].load() && !chainIsB3[i].load())
        chainIsInstrument[i].store(false);
    }
  }
  void clearChainSlotEp(int i) { setChainSlotEp(i, false); }

  // --- Chain-slot Built-in 12-Pedal FX Board ---
  bool isChainSlotPedalboard(int i) const {
    return (i >= 0 && i < kMaxChainSlots) ? chainIsPedalboard[i].load() : false;
  }

  void setChainSlotPedalboard(int i, bool active) {
    if (i < 0 || i >= kMaxChainSlots)
      return;
    invalidateCachedCCParams(i);
    if (active) {
      clearChainSlotMidiOut(i);
      clearChainSlotSynth(i);
      clearChainSlotFm(i);
      clearChainSlotB3(i);
      clearChainSlotEp(i);
      clearChainSlotPedalboard(i);
      chainPedalboards[i].clearAll();
      std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
      {
        juce::SpinLock::ScopedLockType sl(pluginLock);
        if (i < (int)pluginChain.size() && pluginChain[i])
          oldPlugin = std::move(pluginChain[i]);
      }
      if (oldPlugin) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(oldPlugin.get());
        FanfareLog::safeExecutePluginCall([&]() {
          oldPlugin->releaseResources();
          oldPlugin.reset();
        }, "setChainSlotPedalboard releaseResources/reset");
      }
      chainPedalboards[i].enabled.store(true);
      chainIsPedalboard[i].store(true);
      chainIsInstrument[i].store(false);
    } else {
      chainIsPedalboard[i].store(false);
      chainPedalboards[i].enabled.store(false);
    }
  }

  void clearChainSlotPedalboard(int i) { setChainSlotPedalboard(i, false); }

  int getFirstSynthChainSlot() const {
    for (int i = 0; i < kMaxChainSlots; ++i)
      if (chainIsSynth[i].load())
        return i;
    for (int i = 0; i < kMaxChainSlots; ++i)
      if (chainSynths[i].enabled.load())
        return i;
    return -1;
  }

  void setChainSlotSynth(int i, bool active,
                         const juce::var &state = juce::var()) {
    if (i < 0 || i >= kMaxChainSlots)
      return;
    invalidateCachedCCParams(i);
    if (active) {
      clearChainSlotMidiOut(i);
      clearChainSlotFm(i);
      clearChainSlotB3(i);
      clearChainSlotEp(i);
      std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
      {
        juce::SpinLock::ScopedLockType sl(pluginLock);
        if (i < (int)pluginChain.size())
          oldPlugin = std::move(pluginChain[i]);
      }
      if (oldPlugin) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(oldPlugin.get());
        FanfareLog::safeExecutePluginCall([&]() {
          oldPlugin->releaseResources();
          oldPlugin.reset();
        }, "setChainSlotSynth releaseResources/reset");
      }
      if (state.isObject()) {
        chainSynths[i].applyState(state);
        for (int p = 0; p < FanfareSynthProcessor::kNumParams; ++p) {
          const int cc = chainSynths[i].getCCForParamIndex(p);
          if (cc >= 0) allowCC(cc);
        }
      }
      pendingChainSynthReset[i].store(false, std::memory_order_release);
      chainSynths[i].enabled.store(true);
      chainIsSynth[i].store(true);
      chainIsInstrument[i].store(true);
    } else {
      chainIsSynth[i].store(false);
      chainSynths[i].enabled.store(false);
      pendingChainSynthReset[i].store(true, std::memory_order_release);
      if (getPluginInstance(i) == nullptr && !chainIsFm[i].load() &&
          !chainIsB3[i].load() && !chainIsEp[i].load())
        chainIsInstrument[i].store(false);
    }
  }

  void clearChainSlotSynth(int i) { setChainSlotSynth(i, false); }

  // Per-chain-slot outgoing MIDI buffers (filled in processBlock, drained by engine).
  const juce::MidiBuffer& getMidiOutChainBuffer(int i) const {
    return midiOutChain[juce::jlimit(0, kMaxChainSlots - 1, i)];
  }


  void processBlock(juce::AudioBuffer<float> &slotBuffer,
                    juce::MidiBuffer &midiMessages) {
    juce::ScopedNoDenormals noDenormals;

    if (pendingBypassReset.exchange(false, std::memory_order_acq_rel)) {
      arpeggiator.reset();
      harmonizer.reset();
      sampler.reset();
      for (int i = 0; i < kMaxChainSlots; ++i) {
        chainSynths[i].reset();
        chainFms[i].reset();
        chainB3s[i].reset();
        chainEps[i].reset();
      }
    }
    for (int i = 0; i < kMaxChainSlots; ++i) {
      if (pendingChainSynthReset[i].exchange(false, std::memory_order_acq_rel) &&
          !chainIsSynth[i].load())
        chainSynths[i].reset();
      if (pendingChainFmReset[i].exchange(false, std::memory_order_acq_rel) &&
          !chainIsFm[i].load())
        chainFms[i].reset();
      if (pendingChainB3Reset[i].exchange(false, std::memory_order_acq_rel) &&
          !chainIsB3[i].load())
        chainB3s[i].reset();
      if (pendingChainEpReset[i].exchange(false, std::memory_order_acq_rel) &&
          !chainIsEp[i].load())
        chainEps[i].reset();
    }

    if (bypassed.load() && !patchRemain.isDraining()) {
      leftPeak.store(0.0f);
      rightPeak.store(0.0f);
      cpuUsage.store(0.0f);
      for (int i = 0; i < kMaxChainSlots; ++i)
        chainCpuUsage[i].store(0.0f);
      {
        juce::SpinLock::ScopedTryLockType sl(injectedMidiLock);
        if (sl.isLocked()) {
          injectedMidi.clear();
        }
      }
      for (int i = 0; i < kMaxChainSlots; ++i)
        midiOutChain[i].clear();
      // Preserve panic requests across bypass so un-bypass never resurrects held voices.
      for (const auto metadata : midiMessages) {
        const auto m = metadata.getMessage();
        if (m.isController() && (m.getControllerNumber() == 120 || m.getControllerNumber() == 123)) {
          unbypassPanicPending.store(true);
          for (int i = 0; i < kMaxChainSlots; ++i) {
            if (chainMidiOut[i].isMidiOut.load() && chainSettings[i].enabled.load()) {
              const int outCh = chainMidiOut[i].channel.load();
              midiOutChain[i].addEvent(juce::MidiMessage::controllerEvent(outCh, 64, 0), 0);
              midiOutChain[i].addEvent(juce::MidiMessage::controllerEvent(outCh, 123, 0), 0);
              midiOutChain[i].addEvent(juce::MidiMessage::controllerEvent(outCh, 120, 0), 0);
            }
          }
          break;
        }
      }
      return;
    }

    auto startTime = juce::Time::getHighResolutionTicks();
    double totalBlockSecs = (double)slotBuffer.getNumSamples() / lastSampleRate;

    if (unbypassPanicPending.exchange(false))
      appendPanic(midiMessages, 0);

    // 1. Merge injected MIDI from harmony routers (thread-safe, non-blocking try-lock)
    {
      juce::SpinLock::ScopedTryLockType sl(injectedMidiLock);
      if (sl.isLocked() && !injectedMidi.isEmpty()) {
        midiMessages.addEvents(injectedMidi, 0, -1, 0);
        injectedMidi.clear();
      }
    }

    // Apply CC to parameter/level mappings FIRST, before plugins consume the
    // messages. Track which CCs were consumed by a live parameter mapping so
    // the raw un-inverted MIDI CC isn't also forwarded into the plugin's
    // internal MIDI handler (e.g. Blue3 drawbar CCs fighting [INV]).
    bool consumedParamCCs[128] = {};
    applyCCMappings(midiMessages, consumedParamCCs);
    applyVelocityAndEventFilters(midiMessages);

    for (int i = 0; i < kMaxChainSlots; ++i) {
      if (chainIsPedalboard[i].load(std::memory_order_relaxed) &&
          chainSettings[i].enabled.load(std::memory_order_relaxed)) {
        chainPedalboards[i].processControlMidi(midiMessages);
      }
    }

    // Mixer-assigned and parameter-consumed CCs are dropped from the MIDI
    // stream before plugins see it (unless explicitly routed via passthrough).
    stripMixerCCs(midiMessages, consumedParamCCs);

    // Remap passthrough CCs so the plugin sees the outgoing CC number
    applyCCPassthrough(midiMessages);

    // Arpeggiator (before plugin chain)
    arpeggiator.processBlock(midiMessages, slotBuffer.getNumSamples());

    // Sampler (before plugin chain)
    sampler.processBlock(slotBuffer, midiMessages);

    // MP3 Player audio streaming
    mp3Player.processBlock(slotBuffer);

    // Legacy standalone synth fallback (when enabled directly on slot 0 without
    // being bound as a chain-slot instrument). Chain-slot synths (0..2) are
    // processed inside the chain loop below with per-slot note range & level.
    if (!chainIsSynth[0].load() && chainSynths[0].enabled.load()) {
      synthMidiScratch.clear();
      int lo = lowNote.load();
      int hi = highNote.load();
      for (const auto meta : midiMessages) {
        auto msg = meta.getMessage();
        if (msg.isNoteOnOrOff()) {
          int n = msg.getNoteNumber();
          if (n >= lo && n <= hi)
            synthMidiScratch.addEvent(msg, meta.samplePosition);
        } else {
          synthMidiScratch.addEvent(msg, meta.samplePosition);
        }
      }
      chainSynths[0].processBlock(slotBuffer, synthMidiScratch);
    }
    if (!chainIsFm[0].load() && chainFms[0].enabled.load()) {
      synthMidiScratch.clear();
      int lo = lowNote.load();
      int hi = highNote.load();
      for (const auto meta : midiMessages) {
        auto msg = meta.getMessage();
        if (msg.isNoteOnOrOff()) {
          int n = msg.getNoteNumber();
          if (n >= lo && n <= hi)
            synthMidiScratch.addEvent(msg, meta.samplePosition);
        } else {
          synthMidiScratch.addEvent(msg, meta.samplePosition);
        }
      }
      chainFms[0].processBlock(slotBuffer, synthMidiScratch);
    }
    if (!chainIsB3[0].load() && chainB3s[0].enabled.load()) {
      synthMidiScratch.clear();
      int lo = lowNote.load();
      int hi = highNote.load();
      for (const auto meta : midiMessages) {
        auto msg = meta.getMessage();
        if (msg.isNoteOnOrOff()) {
          int n = msg.getNoteNumber();
          if (n >= lo && n <= hi)
            synthMidiScratch.addEvent(msg, meta.samplePosition);
        } else {
          synthMidiScratch.addEvent(msg, meta.samplePosition);
        }
      }
      chainB3s[0].processBlock(slotBuffer, synthMidiScratch);
    }
    if (!chainIsEp[0].load() && chainEps[0].enabled.load()) {
      synthMidiScratch.clear();
      int lo = lowNote.load();
      int hi = highNote.load();
      for (const auto meta : midiMessages) {
        auto msg = meta.getMessage();
        if (msg.isNoteOnOrOff()) {
          int n = msg.getNoteNumber();
          if (n >= lo && n <= hi)
            synthMidiScratch.addEvent(msg, meta.samplePosition);
        } else {
          synthMidiScratch.addEvent(msg, meta.samplePosition);
        }
      }
      chainEps[0].processBlock(slotBuffer, synthMidiScratch);
    }

    // Harmonizer with redirection support: generated harmony notes go to harmonyScratch
    harmonyScratch.clear();
    harmonizer.processBlock(midiMessages, slotBuffer.getNumSamples(),
                            &harmonyScratch, getTransposeSemis());

    int target = harmonizer.harmonyTargetSlot.load();
    if (target >= 0 && !harmonyScratch.isEmpty() && midiRouteCallback)
      midiRouteCallback(target, harmonyScratch);

    // 1. Process VST Chain — instruments are summed in parallel, effects run in series.
    // A chain slot may also be a MIDI OUT target (no plugin); its filtered MIDI
    // is captured into midiOutChain[] for the engine to forward to hardware.
    for (int i = 0; i < kMaxChainSlots; ++i)
      midiOutChain[i].clear();

    {
      // Try-lock: if the UI is swapping a plugin in this chain, skip plugin
      // processing for this block instead of blocking the real-time thread,
      // while still allowing channel strip FX and metering below to run.
      juce::SpinLock::ScopedTryLockType pcl(pluginLock);
      if (pcl.isLocked()) {
        int chainLen = juce::jmax((int)pluginChain.size(), kMaxChainSlots);
      for (int i = 0; i < chainLen; ++i) {
        if (i < kMaxChainSlots && chainMidiOut[i].isMidiOut.load()) {
          if (i == drainSlot.load())
            drainSlot.store(-1); // MIDI-out slots don't fade
          if (chainSettings[i].enabled.load()) {
            int low = chainSettings[i].lowNote.load();
            int high = chainSettings[i].highNote.load();
            int outCh = chainMidiOut[i].channel.load();

            for (const auto metadata : midiMessages) {
              auto msg = metadata.getMessage();
              if (msg.isNoteOnOrOff()) {
                int note = msg.getNoteNumber();
                if (note >= low && note <= high) {
                  midiOutChain[i].addEvent(
                      msg.isNoteOn()
                          ? juce::MidiMessage::noteOn(outCh, note, msg.getVelocity())
                          : juce::MidiMessage::noteOff(outCh, note, msg.getVelocity()),
                      metadata.samplePosition);
                }
              } else if (msg.isController()) {
                int ccNum = msg.getControllerNumber();
                if (isCCAllowed(ccNum) || ccNum == 120 || ccNum == 121 || ccNum == 123) {
                  midiOutChain[i].addEvent(
                      juce::MidiMessage::controllerEvent(outCh, ccNum, msg.getControllerValue()),
                      metadata.samplePosition);
                }
              } else if (msg.isPitchWheel()) {
                midiOutChain[i].addEvent(
                    juce::MidiMessage::pitchWheel(outCh, msg.getPitchWheelValue()),
                    metadata.samplePosition);
              } else if (msg.isAftertouch()) {
                midiOutChain[i].addEvent(
                    juce::MidiMessage::aftertouchChange(outCh, msg.getNoteNumber(),
                                                        msg.getAfterTouchValue()),
                    metadata.samplePosition);
              } else if (msg.isChannelPressure()) {
                midiOutChain[i].addEvent(
                    juce::MidiMessage::channelPressureChange(outCh, msg.getChannelPressureValue()),
                    metadata.samplePosition);
              }
            }
          }
          continue; // not a plugin slot
        }

        if (i < kMaxChainSlots && chainIsSynth[i].load()) {
          if (i == drainSlot.load() && !chainSynths[i].enabled.load())
            drainSlot.store(-1);
          if (chainSynths[i].enabled.load() &&
              (chainSettings[i].enabled.load() || i == drainSlot.load())) {
            auto plugStartTime = juce::Time::getHighResolutionTicks();
            int numCh = juce::jmax(2, slotBuffer.getNumChannels());
            int numSamp = slotBuffer.getNumSamples();
            if (scratchBuffer.getNumChannels() != numCh ||
                scratchBuffer.getNumSamples() != numSamp)
              scratchBuffer.setSize(numCh, numSamp, false, false, true);
            scratchBuffer.clear(0, numSamp);

            filterMidiForLayer(i, midiMessages, filteredMidiScratch);
            float instGain = chainSettings[i].level.load();

            if (i == enablePanicSlot.load()) {
              enablePanicSlot.store(-1);
              appendPanic(filteredMidiScratch, 0);
            }
            if (i == drainSlot.load() && !drainPanicSent.exchange(true))
              appendPanic(filteredMidiScratch, 0);

            chainSynths[i].processBlock(scratchBuffer, filteredMidiScratch);
            scratchBuffer.applyGain(instGain);

            if (i == drainSlot.load()) {
              scratchBuffer.applyGain(drainGain.load());
              float step = (float)numSamp /
                           (float)(0.08 * juce::jmax(8000.0, lastSampleRate));
              float g = drainGain.load() - step;
              if (g <= 0.0f) {
                drainGain.store(0.0f);
                drainSlot.store(-1);
              } else {
                drainGain.store(g);
              }
            }

            for (int ch = 0; ch < slotBuffer.getNumChannels(); ++ch) {
              if (ch < scratchBuffer.getNumChannels())
                slotBuffer.addFrom(ch, 0, scratchBuffer, ch, 0, numSamp);
            }

            auto plugElapsed =
                juce::Time::getHighResolutionTicks() - plugStartTime;
            double plugElapsedSecs =
                (double)plugElapsed /
                juce::Time::getHighResolutionTicksPerSecond();
            float plugLoad = (totalBlockSecs > 0.0)
                                 ? (float)(plugElapsedSecs / totalBlockSecs)
                                 : 0.0f;
            chainCpuUsage[i].store(0.92f * chainCpuUsage[i].load() +
                                   0.08f * plugLoad);
          } else {
            chainCpuUsage[i].store(0.92f * chainCpuUsage[i].load());
          }
          continue;
        }

        if (i < kMaxChainSlots && chainIsFm[i].load()) {
          if (i == drainSlot.load() && !chainFms[i].enabled.load())
            drainSlot.store(-1);
          if (chainFms[i].enabled.load() &&
              (chainSettings[i].enabled.load() || i == drainSlot.load())) {
            auto plugStartTime = juce::Time::getHighResolutionTicks();
            int numCh = juce::jmax(2, slotBuffer.getNumChannels());
            int numSamp = slotBuffer.getNumSamples();
            if (scratchBuffer.getNumChannels() != numCh ||
                scratchBuffer.getNumSamples() != numSamp)
              scratchBuffer.setSize(numCh, numSamp, false, false, true);
            scratchBuffer.clear(0, numSamp);

            filterMidiForLayer(i, midiMessages, filteredMidiScratch);
            float instGain = chainSettings[i].level.load();

            if (i == enablePanicSlot.load()) {
              enablePanicSlot.store(-1);
              appendPanic(filteredMidiScratch, 0);
            }
            if (i == drainSlot.load() && !drainPanicSent.exchange(true))
              appendPanic(filteredMidiScratch, 0);

            chainFms[i].processBlock(scratchBuffer, filteredMidiScratch);
            scratchBuffer.applyGain(instGain);

            if (i == drainSlot.load()) {
              scratchBuffer.applyGain(drainGain.load());
              float step = (float)numSamp /
                           (float)(0.08 * juce::jmax(8000.0, lastSampleRate));
              float g = drainGain.load() - step;
              if (g <= 0.0f) {
                drainGain.store(0.0f);
                drainSlot.store(-1);
              } else {
                drainGain.store(g);
              }
            }

            for (int ch = 0; ch < slotBuffer.getNumChannels(); ++ch) {
              if (ch < scratchBuffer.getNumChannels())
                slotBuffer.addFrom(ch, 0, scratchBuffer, ch, 0, numSamp);
            }

            auto plugElapsed =
                juce::Time::getHighResolutionTicks() - plugStartTime;
            double plugElapsedSecs =
                (double)plugElapsed /
                juce::Time::getHighResolutionTicksPerSecond();
            float plugLoad = (totalBlockSecs > 0.0)
                                 ? (float)(plugElapsedSecs / totalBlockSecs)
                                 : 0.0f;
            chainCpuUsage[i].store(0.92f * chainCpuUsage[i].load() +
                                   0.08f * plugLoad);
          } else {
            chainCpuUsage[i].store(0.92f * chainCpuUsage[i].load());
          }
          continue;
        }

        if (i < kMaxChainSlots && chainIsB3[i].load()) {
          if (i == drainSlot.load() && !chainB3s[i].enabled.load())
            drainSlot.store(-1);
          if (chainB3s[i].enabled.load() &&
              (chainSettings[i].enabled.load() || i == drainSlot.load())) {
            auto plugStartTime = juce::Time::getHighResolutionTicks();
            int numCh = juce::jmax(2, slotBuffer.getNumChannels());
            int numSamp = slotBuffer.getNumSamples();
            if (scratchBuffer.getNumChannels() != numCh ||
                scratchBuffer.getNumSamples() != numSamp)
              scratchBuffer.setSize(numCh, numSamp, false, false, true);
            scratchBuffer.clear(0, numSamp);

            filterMidiForLayer(i, midiMessages, filteredMidiScratch);
            float instGain = chainSettings[i].level.load();

            if (i == enablePanicSlot.load()) {
              enablePanicSlot.store(-1);
              B3OrganProcessor &bp = chainB3s[i];
              bp.requestPanic();
            }
            if (i == drainSlot.load() && !drainPanicSent.exchange(true)) {
              chainB3s[i].requestPanic();
            }

            chainB3s[i].processBlock(scratchBuffer, filteredMidiScratch);
            scratchBuffer.applyGain(instGain);

            if (i == drainSlot.load()) {
              scratchBuffer.applyGain(drainGain.load());
              float step = (float)numSamp /
                           (float)(0.08 * juce::jmax(8000.0, lastSampleRate));
              float g = drainGain.load() - step;
              if (g <= 0.0f) {
                drainGain.store(0.0f);
                drainSlot.store(-1);
              } else {
                drainGain.store(g);
              }
            }

            for (int ch = 0; ch < slotBuffer.getNumChannels(); ++ch) {
              if (ch < scratchBuffer.getNumChannels())
                slotBuffer.addFrom(ch, 0, scratchBuffer, ch, 0, numSamp);
            }

            auto plugElapsed =
                juce::Time::getHighResolutionTicks() - plugStartTime;
            double plugElapsedSecs =
                (double)plugElapsed /
                juce::Time::getHighResolutionTicksPerSecond();
            float plugLoad = (totalBlockSecs > 0.0)
                                 ? (float)(plugElapsedSecs / totalBlockSecs)
                                 : 0.0f;
            chainCpuUsage[i].store(0.92f * chainCpuUsage[i].load() +
                                   0.08f * plugLoad);
          } else {
            chainCpuUsage[i].store(0.92f * chainCpuUsage[i].load());
          }
          continue;
        }

        if (i < kMaxChainSlots && chainIsEp[i].load()) {
          if (i == drainSlot.load() && !chainEps[i].enabled.load())
            drainSlot.store(-1);
          if (chainEps[i].enabled.load() &&
              (chainSettings[i].enabled.load() || i == drainSlot.load())) {
            auto plugStartTime = juce::Time::getHighResolutionTicks();
            int numCh = juce::jmax(2, slotBuffer.getNumChannels());
            int numSamp = slotBuffer.getNumSamples();
            if (scratchBuffer.getNumChannels() != numCh ||
                scratchBuffer.getNumSamples() != numSamp)
              scratchBuffer.setSize(numCh, numSamp, false, false, true);
            scratchBuffer.clear(0, numSamp);

            filterMidiForLayer(i, midiMessages, filteredMidiScratch);
            float instGain = chainSettings[i].level.load();

            if (i == enablePanicSlot.load()) {
              enablePanicSlot.store(-1);
              chainEps[i].requestPanic();
            }
            if (i == drainSlot.load() && !drainPanicSent.exchange(true))
              chainEps[i].requestPanic();

            chainEps[i].processBlock(scratchBuffer, filteredMidiScratch);
            scratchBuffer.applyGain(instGain);

            if (i == drainSlot.load()) {
              scratchBuffer.applyGain(drainGain.load());
              float step = (float)numSamp /
                           (float)(0.08 * juce::jmax(8000.0, lastSampleRate));
              float g = drainGain.load() - step;
              if (g <= 0.0f) {
                drainGain.store(0.0f);
                drainSlot.store(-1);
              } else {
                drainGain.store(g);
              }
            }

            for (int ch = 0; ch < slotBuffer.getNumChannels(); ++ch) {
              if (ch < scratchBuffer.getNumChannels())
                slotBuffer.addFrom(ch, 0, scratchBuffer, ch, 0, numSamp);
            }

            auto plugElapsed =
                juce::Time::getHighResolutionTicks() - plugStartTime;
            double plugElapsedSecs =
                (double)plugElapsed /
                juce::Time::getHighResolutionTicksPerSecond();
            float plugLoad = (totalBlockSecs > 0.0)
                                 ? (float)(plugElapsedSecs / totalBlockSecs)
                                 : 0.0f;
            chainCpuUsage[i].store(0.92f * chainCpuUsage[i].load() +
                                   0.08f * plugLoad);
          } else {
            chainCpuUsage[i].store(0.92f * chainCpuUsage[i].load());
          }
          continue;
        }

        if (i < kMaxChainSlots && chainIsPedalboard[i].load()) {
          auto &pb = chainPedalboards[i];
          if (pb.enabled.load() && chainSettings[i].enabled.load()) {
            auto plugStartTime = juce::Time::getHighResolutionTicks();
            const bool isPar = chainSettings[i].parallel.load(std::memory_order_relaxed);
            const float fxLevel = chainSettings[i].level.load(std::memory_order_relaxed);
            if (isPar) {
              const int numCh = slotBuffer.getNumChannels();
              const int numSamp = slotBuffer.getNumSamples();
              if (scratchBuffer.getNumChannels() < numCh || scratchBuffer.getNumSamples() != numSamp)
                scratchBuffer.setSize(numCh, numSamp, false, false, true);
              juce::AudioBuffer<float> pbBuf(scratchBuffer.getArrayOfWritePointers(), numCh, numSamp);
              for (int ch = 0; ch < numCh; ++ch)
                pbBuf.copyFrom(ch, 0, slotBuffer, ch, 0, numSamp);
              pb.processBlock(pbBuf, midiMessages);
              for (int ch = 0; ch < numCh; ++ch)
                slotBuffer.addFrom(ch, 0, pbBuf, ch, 0, numSamp, fxLevel);
            } else {
              pb.processBlock(slotBuffer, midiMessages);
            }
            auto plugElapsed = juce::Time::getHighResolutionTicks() - plugStartTime;
            double plugElapsedSecs =
                (double)plugElapsed / juce::Time::getHighResolutionTicksPerSecond();
            float plugLoad = (totalBlockSecs > 0.0)
                                 ? (float)(plugElapsedSecs / totalBlockSecs)
                                 : 0.0f;
            chainCpuUsage[i].store(0.92f * chainCpuUsage[i].load() + 0.08f * plugLoad);
          } else {
            chainCpuUsage[i].store(0.92f * chainCpuUsage[i].load());
          }
          continue;
        }

        if (i >= (int)pluginChain.size())
          continue;

        auto &plugin = pluginChain[i];
        if (i == drainSlot.load() &&
            (!plugin || !(i < kMaxChainSlots && chainIsInstrument[i].load())))
          drainSlot.store(-1); // only instrument slots drain; FX hard-cut
        if (plugin &&
            (chainSettings[i].enabled.load() || i == drainSlot.load())) {
          auto plugStartTime = juce::Time::getHighResolutionTicks();
          try {
            bool isInstrument = (i < kMaxChainSlots) ? chainIsInstrument[i].load() : plugin->getPluginDescription().isInstrument;
            if (isInstrument) {
              // VST3 spec: the host must supply valid buffers for every
              // ACTIVE output bus. Multi-output instruments (HALion) keep
              // aux buses active, so process them into a scratch buffer as
              // wide as the plugin asked for; only the stereo pair is summed
              // into the strip below.
              int numCh = juce::jmax(slotBuffer.getNumChannels(),
                                     juce::jmax(plugin->getTotalNumInputChannels(),
                                                plugin->getTotalNumOutputChannels()));
              int numSamp = slotBuffer.getNumSamples();
              if (scratchBuffer.getNumChannels() != numCh || scratchBuffer.getNumSamples() != numSamp)
                scratchBuffer.setSize(numCh, numSamp, false, false, true);
              scratchBuffer.clear(0, numSamp);

                filterMidiForLayer(i, midiMessages, filteredMidiScratch);
                float instGain = (i < kMaxChainSlots) ? chainSettings[i].level.load() : 1.0f;

                // One-shot panic right after enabling (clears anything stale)
                // and once at drain start (releases held voices of the side
                // being swapped out).
                if (i == enablePanicSlot.load()) {
                  enablePanicSlot.store(-1);
                  appendPanic(filteredMidiScratch, 0);
                }
                if (i == drainSlot.load() && !drainPanicSent.exchange(true))
                  appendPanic(filteredMidiScratch, 0);

                bool callOk = FanfareLog::safeExecutePluginCall([&]() {
                  plugin->processBlock(scratchBuffer, filteredMidiScratch);
                }, "processBlock (slot instrument)", i);

                if (!callOk) {
                  scratchBuffer.clear(0, numSamp);
                  int errs = consecutivePluginErrors.fetch_add(1, std::memory_order_relaxed) + 1;
                  if (errs >= FanfareConstants::kMaxPluginExceptionsBeforeBypass) {
                    if (i < kMaxChainSlots) {
                      chainSettings[i].enabled.store(false);
                      if (drainSlot.load() == i)
                        drainSlot.store(-1);
                      recordFlightEvent(i, "ERROR: Instrument faulted max consecutive times -> AUTO-DISABLED");
                    } else {
                      bypassed.store(true);
                      recordFlightEvent(i, "ERROR: Plugin faulted max consecutive times -> AUTO-BYPASSED");
                    }
                  }
                } else {
                  consecutivePluginErrors.store(0, std::memory_order_relaxed);
                }

                // One-shot MIDI flow trace: fires on the first block that
                // actually carries events, proving notes reach this plugin (lock-free RT flight ring).
                if (callOk && filteredMidiScratch.getNumEvents() > 0 && !midiTraceLogged.exchange(true)) {
                  recordFlightEvent(i, "TRACE: first non-empty MIDI block reached slot instrument");
                }
                scratchBuffer.applyGain(instGain);

                // Swap drain: fade the disabled instrument to silence so a
                // held chord dies musically instead of clicking off.
                if (i == drainSlot.load()) {
                  scratchBuffer.applyGain(drainGain.load());
                  float step =
                      (float)numSamp / (float)(0.08 * juce::jmax(8000.0, lastSampleRate));
                  float g = drainGain.load() - step;
                  if (g <= 0.0f) {
                    drainGain.store(0.0f);
                    drainSlot.store(-1);
                  } else {
                    drainGain.store(g);
                  }
                }

                for (int ch = 0; ch < slotBuffer.getNumChannels(); ++ch) {
                  if (ch < scratchBuffer.getNumChannels())
                    slotBuffer.addFrom(ch, 0, scratchBuffer, ch, 0, slotBuffer.getNumSamples());
                }
              } else {
                if (i == enablePanicSlot.load())
                  enablePanicSlot.store(-1);
                const int slotCh = slotBuffer.getNumChannels();
                const int reqCh = juce::jmax(slotCh,
                                             juce::jmax(plugin->getTotalNumInputChannels(),
                                                        plugin->getTotalNumOutputChannels()));
                const int numSamp = slotBuffer.getNumSamples();
                const bool isParallel = chainSettings[i].parallel.load(std::memory_order_relaxed);
                const float fxLevel = chainSettings[i].level.load(std::memory_order_relaxed);
                bool callOk = false;
                if (reqCh > slotCh || isParallel) {
                  // Wide sidechain buffer OR parallel blend: copy input into scratchBuffer,
                  // process, then either replace (series) or add scaled wet (parallel).
                  if (scratchBuffer.getNumChannels() < reqCh || scratchBuffer.getNumSamples() != numSamp)
                    scratchBuffer.setSize(reqCh, numSamp, false, false, true);
                  juce::AudioBuffer<float> fxView(scratchBuffer.getArrayOfWritePointers(), reqCh, numSamp);
                  for (int ch = 0; ch < slotCh; ++ch)
                    fxView.copyFrom(ch, 0, slotBuffer, ch, 0, numSamp);
                  for (int ch = slotCh; ch < reqCh; ++ch)
                    fxView.clear(ch, 0, numSamp);
                  callOk = FanfareLog::safeExecutePluginCall([&]() {
                    plugin->processBlock(fxView, midiMessages);
                  }, isParallel ? "processBlock (slot effect parallel)" : "processBlock (slot effect wide)", i);
                  if (callOk) {
                    if (isParallel) {
                      for (int ch = 0; ch < slotCh; ++ch)
                        slotBuffer.addFrom(ch, 0, fxView, ch, 0, numSamp, fxLevel);
                    } else {
                      for (int ch = 0; ch < slotCh; ++ch)
                        slotBuffer.copyFrom(ch, 0, fxView, ch, 0, numSamp);
                    }
                  }
                } else {
                  callOk = FanfareLog::safeExecutePluginCall([&]() {
                    plugin->processBlock(slotBuffer, midiMessages);
                  }, "processBlock (slot effect)", i);
                }
                if (!callOk) {
                  slotBuffer.clear();
                  int errs = consecutivePluginErrors.fetch_add(1, std::memory_order_relaxed) + 1;
                  if (errs >= FanfareConstants::kMaxPluginExceptionsBeforeBypass) {
                    bypassed.store(true);
                    recordFlightEvent(i, "ERROR: Effect plugin faulted max consecutive times -> AUTO-BYPASSED");
                  }
                } else {
                  consecutivePluginErrors.store(0, std::memory_order_relaxed);
                }
              }
            } catch (...) {
              int errs = consecutivePluginErrors.fetch_add(1) + 1;
              if (errs >= FanfareConstants::kMaxPluginExceptionsBeforeBypass) {
                bypassed.store(true);
                recordFlightEvent(i, "ERROR: Plugin threw max consecutive exceptions in processBlock -> AUTO-BYPASSED");
              }
            }

            if (i < kMaxChainSlots) {
              auto plugElapsed = juce::Time::getHighResolutionTicks() - plugStartTime;
              double plugElapsedSecs =
                  (double)plugElapsed / juce::Time::getHighResolutionTicksPerSecond();
              float plugLoad =
                  (totalBlockSecs > 0.0) ? (float)(plugElapsedSecs / totalBlockSecs) : 0.0f;
              chainCpuUsage[i].store(0.92f * chainCpuUsage[i].load() + 0.08f * plugLoad);
            }
          } else if (i < kMaxChainSlots) {
            chainCpuUsage[i].store(0.92f * chainCpuUsage[i].load());
          }
        }
      }
    }

    // 2. Process Channel Strip (Gate -> EQ -> Comp)
    strip.processBlock(slotBuffer);

    // Capture peaks for the meters
    leftPeak.store(slotBuffer.getMagnitude(0, 0, slotBuffer.getNumSamples()));
    if (slotBuffer.getNumChannels() > 1)
      rightPeak.store(slotBuffer.getMagnitude(1, 0, slotBuffer.getNumSamples()));
    else
      rightPeak.store(leftPeak.load());

    // MIDI flash logic
    if (!midiMessages.isEmpty()) {
      midiActivity.store(true);
      for (const auto metadata : midiMessages) {
        auto m = metadata.getMessage();
        if (m.isNoteOn()) {
          lastMidiNote.store(m.getNoteNumber(), std::memory_order_relaxed);
          break;
        }
      }
    }

    // Calculate DSP CPU percentage (ratio of process time to block time)
    auto elapsed = juce::Time::getHighResolutionTicks() - startTime;
    double elapsedSecs =
        (double)elapsed / juce::Time::getHighResolutionTicksPerSecond();
    float currentLoad =
        (totalBlockSecs > 0.0) ? (float)(elapsedSecs / totalBlockSecs) : 0.0f;

    // Smooth the load with a one-pole low-pass filter
    cpuUsage.store(0.92f * cpuUsage.load() + 0.08f * currentLoad);
  }

  // --- Incoming MIDI injection (harmony routing target) ---
  void injectMidi(const juce::MidiBuffer &buffer) {
    juce::SpinLock::ScopedTryLockType sl(injectedMidiLock);
    if (!sl.isLocked())
      return;
    injectedMidi.addEvents(buffer, 0, -1, 0);
  }

  void setMidiRouteCallback(
      std::function<void(int, const juce::MidiBuffer &)> cb) {
    midiRouteCallback = std::move(cb);
  }

  // --- Metering ---
  float getLeftPeak() const { return leftPeak.load(); }
  float getRightPeak() const { return rightPeak.load(); }
  float getCpuUsage() const { return cpuUsage.load(); }
  float getChainCpuUsage(int chainIndex) const {
    if (chainIndex >= 0 && chainIndex < kMaxChainSlots)
      return chainCpuUsage[chainIndex].load();
    return 0.0f;
  }
  bool getAndClearMidiActivity() {
    return midiActivity.exchange(false);
  }
  int getAndClearLastMidiNote() {
    return lastMidiNote.exchange(-1, std::memory_order_relaxed);
  }

  // --- Summing ---
  void sumToBuses(const juce::AudioBuffer<float> &slotBuffer,
                  juce::AudioBuffer<float> &fohBus,
                  juce::AudioBuffer<float> &iemBus,
                  juce::AudioBuffer<float> &aux1,
                  juce::AudioBuffer<float> &aux2,
                  int activeSamples = -1) {
    if (!isAudioActive())
      return;

    int numSamples = (activeSamples >= 0)
                         ? juce::jmin(activeSamples, slotBuffer.getNumSamples())
                         : slotBuffer.getNumSamples();
    int channelsToSum =
        (slotBuffer.getNumChannels() < 2) ? slotBuffer.getNumChannels() : 2;

    float fohBase = fohLevel.load();
    float iemFader = iemLevel.load(); // IEM fader is the IEM bus base level
    float offset = iemOffset.load();
    float iemBase = iemFader * offset; // bus level = IEM fader x IEM trim

    float a1Level = aux1SendLevel.load();
    float a2Level = aux2SendLevel.load();

    for (int ch = 0; ch < channelsToSum; ++ch) {
      const float *ptr = slotBuffer.getReadPointer(ch);

      if (fohEnabled.load() && ch < fohBus.getNumChannels())
        fohBus.addFromWithRamp(ch, 0, ptr, numSamples, lastFohLevel, fohBase);

      if (iemEnabled.load() && ch < iemBus.getNumChannels())
        iemBus.addFromWithRamp(ch, 0, ptr, numSamples, lastIemLevel, iemBase);

      // Post-fader Aux sends
      if (ch < aux1.getNumChannels())
        aux1.addFrom(ch, 0, ptr, numSamples, fohBase * a1Level);
      if (ch < aux2.getNumChannels())
        aux2.addFrom(ch, 0, ptr, numSamples, fohBase * a2Level);
    }

    lastFohLevel = fohBase;
    lastIemLevel = iemBase;
  }

  void sumToFohBusOnly(const juce::AudioBuffer<float> &slotBuffer,
                       juce::AudioBuffer<float> &fohBus,
                       juce::AudioBuffer<float> &aux1,
                       juce::AudioBuffer<float> &aux2,
                       int activeSamples = -1) {
    if (!isAudioActive())
      return;

    int numSamples = (activeSamples >= 0)
                         ? juce::jmin(activeSamples, slotBuffer.getNumSamples())
                         : slotBuffer.getNumSamples();
    int channelsToSum = (slotBuffer.getNumChannels() < 2) ? slotBuffer.getNumChannels() : 2;

    float fohBase = fohLevel.load();
    float a1Level = aux1SendLevel.load();
    float a2Level = aux2SendLevel.load();

    for (int ch = 0; ch < channelsToSum; ++ch) {
      const float *ptr = slotBuffer.getReadPointer(ch);

      if (fohEnabled.load() && ch < fohBus.getNumChannels())
        fohBus.addFromWithRamp(ch, 0, ptr, numSamples, lastFohLevel, fohBase);

      if (ch < aux1.getNumChannels())
        aux1.addFrom(ch, 0, ptr, numSamples, fohBase * a1Level);
      if (ch < aux2.getNumChannels())
        aux2.addFrom(ch, 0, ptr, numSamples, fohBase * a2Level);
    }

    lastFohLevel = fohBase;
  }

  void sumToIemBus(const juce::AudioBuffer<float> &slotBuffer,
                   juce::AudioBuffer<float> &iemBus,
                   int activeSamples = -1) {
    if (!isAudioActive() || !iemEnabled.load())
      return;

    int numSamples = (activeSamples >= 0)
                         ? juce::jmin(activeSamples, slotBuffer.getNumSamples())
                         : slotBuffer.getNumSamples();
    int channelsToSum = (slotBuffer.getNumChannels() < 2) ? slotBuffer.getNumChannels() : 2;

    float iemFader = iemLevel.load(); // IEM fader is the IEM bus base level
    float offset = iemOffset.load();
    float iemBase = iemFader * offset; // bus level = IEM fader x IEM trim

    for (int ch = 0; ch < channelsToSum; ++ch) {
      const float *ptr = slotBuffer.getReadPointer(ch);
      if (ch < iemBus.getNumChannels()) {
        iemBus.addFromWithRamp(ch, 0, ptr, numSamples, lastIemLevel, iemBase);
      }
    }
    lastIemLevel = iemBase;
  }

  void sumToSubgroup(const juce::AudioBuffer<float> &slotBuffer,
                     juce::AudioBuffer<float> &destBuffer,
                     juce::AudioBuffer<float> &aux1,
                     juce::AudioBuffer<float> &aux2,
                     int activeSamples = -1) {
    if (!isAudioActive())
      return;

    int numSamples = (activeSamples >= 0)
                         ? juce::jmin(activeSamples, slotBuffer.getNumSamples())
                         : slotBuffer.getNumSamples();
    int channelsToSum =
        (slotBuffer.getNumChannels() < 2) ? slotBuffer.getNumChannels() : 2;

    float fohBase = fohLevel.load();
    float a1Level = aux1SendLevel.load();
    float a2Level = aux2SendLevel.load();

    for (int ch = 0; ch < channelsToSum; ++ch) {
      const float *ptr = slotBuffer.getReadPointer(ch);
      if (fohEnabled.load() && ch < destBuffer.getNumChannels()) {
        destBuffer.addFromWithRamp(ch, 0, ptr, numSamples, lastFohLevel, fohBase);
      }
      if (ch < aux1.getNumChannels())
        aux1.addFrom(ch, 0, ptr, numSamples, fohBase * a1Level);
      if (ch < aux2.getNumChannels())
        aux2.addFrom(ch, 0, ptr, numSamples, fohBase * a2Level);
    }

    lastFohLevel = fohBase;
  }

  void setOutputTarget(int target) { outputTarget.store(target); }
  int getOutputTarget() const { return outputTarget.load(); }

  bool isDirectHardwareOut() const {
    int t = outputTarget.load(std::memory_order_relaxed);
    return t >= 100;
  }
  bool isDirectHardwareOutStereo() const {
    int t = outputTarget.load(std::memory_order_relaxed);
    return t >= 200;
  }
  int getDirectHardwareOutChannel() const {
    int t = outputTarget.load(std::memory_order_relaxed);
    if (t >= 200) return t - 200;
    if (t >= 100) return t - 100;
    return -1;
  }
  bool isSubgroupTarget() const {
    int t = outputTarget.load(std::memory_order_relaxed);
    return t >= 0 && t < 100;
  }

  // --- Mix Controls ---
  void setChannelLevel(float newLevel) {
    // Legacy: sets both FOH and IEM to same level
    float clamped = juce::jlimit(0.0f, 1.0f, newLevel);
    fohLevel.store(clamped);
    iemLevel.store(clamped);
  }
  float getChannelLevel() const { return fohLevel.load(); }

  // Separate FOH/IEM level controls
  void setFohLevel(float level) {
    fohLevel.store(juce::jlimit(0.0f, 1.0f, level));
  }
  float getFohLevel() const { return fohLevel.load(); }

  void setIemLevel(float level) {
    iemLevel.store(juce::jlimit(0.0f, 1.0f, level));
  }
  float getIemLevel() const { return iemLevel.load(); }

  // Fader linking (chain)
  void setFadersLinked(bool linked) { fadersLinked.store(linked); }
  bool areFadersLinked() const { return fadersLinked.load(); }

  void setFohEnabled(bool enabled) { fohEnabled.store(enabled); }
  bool isFohEnabled() const { return fohEnabled.load(); }

  void setIemEnabled(bool enabled) { iemEnabled.store(enabled); }
  bool isIemEnabled() const { return iemEnabled.load(); }

  void setInputActive(bool active) { inputActive.store(active); }
  bool isInputActive() const { return inputActive.load(); }

  // Channel Strip Accessors
  FanfareDSP::ChannelStripProcessor &getStrip() { return strip; }

  // Aux Sends & IEM Offset
  void setAux1Send(float level) {
    aux1SendLevel.store(juce::jlimit(0.0f, 1.0f, level));
  }
  float getAux1Send() const { return aux1SendLevel.load(); }
  void setAux2Send(float level) {
    aux2SendLevel.store(juce::jlimit(0.0f, 1.0f, level));
  }
  float getAux2Send() const { return aux2SendLevel.load(); }

  void setIemOffset(float offset) {
    iemOffset.store(juce::jlimit(0.0f, 2.0f, offset));
  }
  float getIemOffset() const { return iemOffset.load(); }

  // Manual mute and PANIC: silence the strip immediately.
  void setBypass(bool shouldBypass) {
    patchRemain.cancelDrain();
    const bool prev = bypassed.exchange(shouldBypass);
    if (prev != shouldBypass) {
      pendingBypassReset.store(true, std::memory_order_release);
      unbypassPanicPending.store(true, std::memory_order_release);
    }
  }
  bool isBypassed() const { return bypassed.load(); }

  // Scene recall: the strip stops taking new notes at once, but keeps rendering
  // what it is already holding until the notes are released and the tail has
  // decayed. Deliberately does not set pendingBypassReset/unbypassPanicPending,
  // which would flush exactly the voices Patch Remain is meant to preserve.
  void setBypassSoft(bool shouldBypass) {
    if (shouldBypass) {
      if (!bypassed.load()) {
        bypassed.store(true);
        patchRemain.startDrain();
      }
    } else {
      patchRemain.cancelDrain();
      bypassed.store(false);
    }
  }
  bool isDraining() const noexcept { return patchRemain.isDraining(); }
  // Audible/must be rendered: either the strip is live, or it is still
  // finishing the notes it was holding when the scene muted it.
  bool isAudioActive() const noexcept { return !bypassed.load() || isDraining(); }
  Fanfare::SlotPatchRemain &getPatchRemain() noexcept { return patchRemain; }
  const Fanfare::SlotPatchRemain &getPatchRemain() const noexcept { return patchRemain; }

  // Solo is a listening tool, not mix state: it is never written to a song and
  // is cleared whenever a song loads. While any non-muted strip is soloed the
  // engine only sums soloed strips (and the subgroups they feed) to the buses.
  void setSoloed(bool shouldSolo) { soloed.store(shouldSolo); }
  bool isSoloed() const { return soloed.load(); }
  // Engine-owned, updated once per block: true when this strip is not muted
  // but is silenced because another strip is soloed. Only the UI reads it.
  void setSoloCut(bool cut) { soloCut.store(cut); }
  bool isSoloCut() const { return soloCut.load(); }

  // CC to Level mapping
  void mapCCToLevel(int ccNum) {
    levelCC = ccNum;
    if (ccNum >= 0 && ccNum < 128)
      allowedCCs[ccNum].store(true);
  }
  void unmapLevelCC() { levelCC = -1; }
  int getLevelCC() const { return levelCC; }

  // Per-strip sustain sharing: when false (default), only MIDI devices assigned
  // to this strip can control CC64 sustain. When true, CC64 sustain pedals from
  // any connected keyboard will hold notes on this strip (notes still remain
  // isolated to this strip's assigned MIDI devices).
  void setSharedSustain(bool enabled) noexcept {
    sharedSustain.store(enabled, std::memory_order_relaxed);
  }
  bool isSharedSustainEnabled() const noexcept {
    return sharedSustain.load(std::memory_order_relaxed);
  }

  // Note range filtering (0-127, inclusive)
  void setNoteRange(int low, int high) {
    int lo = juce::jlimit(0, 127, low);
    int hi = juce::jlimit(0, 127, high);
    if (hi < lo) hi = lo;
    lowNote.store(lo);
    highNote.store(hi);
  }
  int getLowNote() const { return lowNote.load(); }
  int getHighNote() const { return highNote.load(); }
  bool isNoteInRange(int noteNum) const {
    if (noteNum >= 0 && noteNum < 128 &&
        sampler.enabled.load(std::memory_order_relaxed) &&
        sampler.hasActivePadForNote(noteNum)) {
      return true;
    }
    bool anyLayerOccupied = false;
    for (int c = 0; c < kMaxChainSlots; ++c) {
      const bool occ = chainIsInstrument[c].load(std::memory_order_relaxed) ||
                       chainIsSynth[c].load(std::memory_order_relaxed) ||
                       chainIsFm[c].load(std::memory_order_relaxed) ||
                       chainIsB3[c].load(std::memory_order_relaxed) ||
                       chainIsEp[c].load(std::memory_order_relaxed) ||
                       chainMidiOut[c].isMidiOut.load(std::memory_order_relaxed);
      if (occ) {
        anyLayerOccupied = true;
        if (chainSettings[c].enabled.load(std::memory_order_relaxed) &&
            noteNum >= chainSettings[c].lowNote.load(std::memory_order_relaxed) &&
            noteNum <= chainSettings[c].highNote.load(std::memory_order_relaxed)) {
          return true;
        }
      }
    }
    if (anyLayerOccupied && !sampler.enabled.load(std::memory_order_relaxed))
      return false;
    return noteNum >= lowNote.load() && noteNum <= highNote.load();
  }

  void syncStripNoteRangeFromLayers() {
    int minLow = 127;
    int maxHigh = 0;
    bool anyActive = false;
    for (int c = 0; c < kMaxChainSlots; ++c) {
      const bool occ = chainIsInstrument[c].load(std::memory_order_relaxed) ||
                       chainIsSynth[c].load(std::memory_order_relaxed) ||
                       chainIsFm[c].load(std::memory_order_relaxed) ||
                       chainIsB3[c].load(std::memory_order_relaxed) ||
                       chainIsEp[c].load(std::memory_order_relaxed) ||
                       chainMidiOut[c].isMidiOut.load(std::memory_order_relaxed);
      if (occ && chainSettings[c].enabled.load(std::memory_order_relaxed)) {
        minLow = juce::jmin(minLow, chainSettings[c].lowNote.load(std::memory_order_relaxed));
        maxHigh = juce::jmax(maxHigh, chainSettings[c].highNote.load(std::memory_order_relaxed));
        anyActive = true;
      }
    }
    if (!anyActive || minLow > maxHigh) {
      setNoteRange(0, 127);
    } else {
      setNoteRange(minLow, maxHigh);
    }
  }

  // Transpose (in octaves, -4..+4). Applied to note-on/off after range check.
  int getTransposeOctaves() const { return transposeOctaves.load(); }
  void setTransposeOctaves(int oct) {
    transposeOctaves.store(juce::jlimit(-4, 4, oct));
  }

  // Transpose (in semitones, -11..+11). Applied to note-on/off after range check.
  int getTransposeSemitones() const { return transposeSemitones.load(); }
  void setTransposeSemitones(int semis) {
    transposeSemitones.store(juce::jlimit(-11, 11, semis));
  }

  // Total transpose as a single -48..+48 value (octaves*12 + semitones).
  int getTransposeSemis() const {
    return getTransposeOctaves() * 12 + getTransposeSemitones();
  }
  void setTransposeSemis(int semis) {
    semis = juce::jlimit(-48, 48, semis);
    int oct = semis / 12;       // truncates toward zero (C++ integer div)
    int rem = semis - oct * 12; // in [-11, 11]
    setTransposeOctaves(oct);
    setTransposeSemitones(rem);
  }

  void setInputChannelIndex(int index) { inputChannelIndex.store(index); }
  int getInputChannelIndex() const { return inputChannelIndex.load(); }
  void setInputStereo(bool stereo) { inputStereo.store(stereo); }
  bool isInputStereo() const { return inputStereo.load(); }

  juce::String getName() const {
    juce::SpinLock::ScopedLockType sl(nameLock);
    return slotName;
  }
  void setName(const juce::String &newName) {
    juce::SpinLock::ScopedLockType sl(nameLock);
    slotName = newName;
  }
  void setNameManual(const juce::String &newName) {
    const juce::String trimmed = newName.trim();
    {
      juce::SpinLock::ScopedLockType sl(nameLock);
      slotName = trimmed;
    }
    nameIsAuto.store(trimmed.isEmpty(), std::memory_order_relaxed);
  }
  void setNameAuto(bool v) noexcept { nameIsAuto.store(v, std::memory_order_relaxed); }
  bool isNameAuto() const noexcept { return nameIsAuto.load(std::memory_order_relaxed); }

  juce::String getChainLayerShortName(int chainIndex) const {
    if (chainIndex >= 0 && chainIndex < kMaxChainSlots) {
      if (chainIsSynth[chainIndex].load()) return "Hairspray";
      if (chainIsFm[chainIndex].load())    return "Poloshirt FM";
      if (chainIsB3[chainIndex].load())    return "Doo-B Organ";
      if (chainIsEp[chainIndex].load())    return "HotelBar EP";
    }
    if (chainIndex >= 0 && chainIndex < kMaxChainSlots && chainIsPedalboard[chainIndex].load())
      return "Pedalboard";
    juce::SpinLock::ScopedLockType pcl(pluginLock);
    if (chainIndex >= 0 && chainIndex < (int)pluginChain.size()) {
      if (const auto *p = pluginChain[chainIndex].get())
        return p->getName();
    }
    return {};
  }

  void refreshAutoNameIfSoleInstrument(const juce::String &fallbackSlotName = {}) {
    if (!nameIsAuto.load(std::memory_order_relaxed))
      return;
    int activeCount = 0;
    juce::String soleName;
    for (int c = 0; c < kMaxChainSlots; ++c) {
      const juce::String n = getChainLayerShortName(c);
      if (n.isNotEmpty()) {
        ++activeCount;
        soleName = n;
      }
    }
    if (activeCount == 1)
      setName(soleName);
    else if (activeCount == 0 && fallbackSlotName.isNotEmpty())
      setName(fallbackSlotName);
  }

  // Channel icon type (for visual identification)
  void setIconIndex(int index) { iconIndex = index; }
  int getIconIndex() const { return iconIndex; }

  // Channel color (for visual identification)
  void setChannelColor(const juce::Colour &color) { channelColor = color; }
  juce::Colour getChannelColor() const { return channelColor; }

  void invalidateCachedCCParams(int chainIndex) {
    juce::SpinLock::ScopedLockType lock(ccMappingLock);
    for (auto &pair : ccParameterMappings) {
      if (pair.second.chainIndex == chainIndex) {
        pair.second.cachedParam = nullptr;
      }
    }
  }

  void invalidateAllCachedCCParams() {
    juce::SpinLock::ScopedLockType lock(ccMappingLock);
    for (auto &pair : ccParameterMappings) {
      pair.second.cachedParam = nullptr;
    }
  }

  // --- Plugin Management ---
  void setPluginInChain(
      int chainIndex,
      std::unique_ptr<juce::AudioPluginInstance> newPlugin,
      std::vector<std::unique_ptr<juce::AudioPluginInstance>> *deferredReap = nullptr) {
    if (chainIndex < 0 || chainIndex >= kMaxChainSlots)
      return;
    if (chainIndex >= visibleChainSlots.load(std::memory_order_relaxed))
      visibleChainSlots.store(chainIndex + 1, std::memory_order_relaxed);

    clearChainSlotSynth(chainIndex);
    clearChainSlotFm(chainIndex);
    clearChainSlotB3(chainIndex);
    clearChainSlotEp(chainIndex);
    clearChainSlotPedalboard(chainIndex);
    midiTraceLogged.store(false); // re-arm the one-shot MIDI trace
    invalidateCachedCCParams(chainIndex);

    bool isInst = newPlugin ? newPlugin->getPluginDescription().isInstrument : false;
    chainIsInstrument[chainIndex].store(isInst);
    if (newPlugin && hostPlayHead != nullptr)
      newPlugin->setPlayHead(hostPlayHead);

    std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
    {
      juce::SpinLock::ScopedLockType sl(pluginLock);
      if (chainIndex < (int)pluginChain.size()) {
        oldPlugin = std::move(pluginChain[chainIndex]);
        pluginChain[chainIndex] = std::move(newPlugin);
      } else {
        while ((int)pluginChain.size() < chainIndex)
          pluginChain.push_back(nullptr);
        pluginChain.push_back(std::move(newPlugin));
      }
    }

    if (oldPlugin) {
      if (deferredReap != nullptr) {
        // Caller is responsible for closing any editor & destroying outside audio/callback locks.
        deferredReap->push_back(std::move(oldPlugin));
      } else {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(oldPlugin.get());
        FanfareLog::safeExecutePluginCall([&]() {
          oldPlugin->releaseResources();
          oldPlugin.reset();
        }, "oldPlugin releaseResources/reset");
      }
    }
  }

  void clearChain(std::vector<std::unique_ptr<juce::AudioPluginInstance>> *deferredReap = nullptr) {
    invalidateAllCachedCCParams();
    std::vector<std::unique_ptr<juce::AudioPluginInstance>> oldPlugins;
    {
      juce::SpinLock::ScopedLockType sl(pluginLock);
      oldPlugins.swap(pluginChain);
    }
    for (auto &p : oldPlugins) {
      if (p) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(p.get());
        if (deferredReap != nullptr) {
          deferredReap->push_back(std::move(p));
        } else {
          FanfareLog::safeExecutePluginCall([&]() {
            p->releaseResources();
            p.reset();
          }, "pluginChain releaseResources/reset");
        }
      }
    }
    for (int i = 0; i < kMaxChainSlots; ++i) {
      clearChainSlotMidiOut(i);
      clearChainSlotSynth(i);
      clearChainSlotFm(i);
      clearChainSlotB3(i);
      clearChainSlotEp(i);
      clearChainSlotPedalboard(i);
      chainPedalboards[i].clearAll();
      chainSettings[i].midiChannel.store(0);
      chainSettings[i].parallel.store(false);
    }
    visibleChainSlots.store(kMaxChainSlots, std::memory_order_relaxed);
  }

  void clearChainPreserve(
      const std::set<int> &chainIndicesToPreserve,
      std::vector<std::unique_ptr<juce::AudioPluginInstance>> *deferredReap = nullptr) {
    invalidateAllCachedCCParams();
    std::vector<std::unique_ptr<juce::AudioPluginInstance>> oldPlugins;
    {
      juce::SpinLock::ScopedLockType sl(pluginLock);
      for (int i = 0; i < (int)pluginChain.size(); ++i) {
        if (pluginChain[i]) {
          if (chainIndicesToPreserve.find(i) == chainIndicesToPreserve.end()) {
            oldPlugins.push_back(std::move(pluginChain[i]));
            pluginChain[i] = nullptr;
          }
        }
      }
    }
    for (auto &p : oldPlugins) {
      if (p) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(p.get());
        if (deferredReap != nullptr) {
          deferredReap->push_back(std::move(p));
        } else {
          FanfareLog::safeExecutePluginCall([&]() {
            p->releaseResources();
            p.reset();
          }, "pluginChain preserve releaseResources/reset");
        }
      }
    }
  }

  bool hasPlugins() const {
    juce::SpinLock::ScopedLockType pcl(pluginLock);
    return !pluginChain.empty();
  }
  bool hasActivePlugins() const {
    for (int i = 0; i < kMaxChainSlots; ++i) {
      if ((chainIsSynth[i].load() && chainSynths[i].enabled.load()) ||
          (chainIsFm[i].load() && chainFms[i].enabled.load()) ||
          (chainIsB3[i].load() && chainB3s[i].enabled.load()) ||
          (chainIsEp[i].load() && chainEps[i].enabled.load()) ||
          chainMidiOut[i].isMidiOut.load())
        return true;
    }
    if (chainSynths[0].enabled.load() || chainFms[0].enabled.load() || chainB3s[0].enabled.load() ||
        chainEps[0].enabled.load() || sampler.enabled.load())
      return true;
    juce::SpinLock::ScopedTryLockType pcl(pluginLock);
    if (!pcl.isLocked())
      return false;
    for (const auto &p : pluginChain) {
      if (p != nullptr)
        return true;
    }
    return false;
  }

  juce::String getPluginName(int chainIndex) const {
    if (chainIndex >= 0 && chainIndex < kMaxChainSlots && chainIsSynth[chainIndex].load()) {
      const auto &sy = chainSynths[chainIndex];
      const juce::String pName = sy.getCurrentPresetName();
      return (sy.enabled.load() ? "HAIRSPRAY POLYSYNTH: " : "HAIRSPRAY POLYSYNTH (OFF): ") +
             (pName.isNotEmpty() ? pName : "Init Patch");
    }
    if (chainIndex >= 0 && chainIndex < kMaxChainSlots && chainIsFm[chainIndex].load()) {
      const auto &fm = chainFms[chainIndex];
      const juce::String pName = fm.getCurrentPresetName();
      return (fm.enabled.load() ? "POLOSHIRT FM: " : "POLOSHIRT FM (OFF): ") +
             (pName.isNotEmpty() ? pName : "INIT VOICE");
    }
    if (chainIndex >= 0 && chainIndex < kMaxChainSlots && chainIsB3[chainIndex].load()) {
      const auto &b3 = chainB3s[chainIndex];
      const juce::String pName = b3.getCurrentPresetName();
      return (b3.enabled.load() ? "DOO-B: " : "DOO-B (OFF): ") +
             (pName.isNotEmpty() ? pName : "INIT");
    }
    if (chainIndex >= 0 && chainIndex < kMaxChainSlots && chainIsEp[chainIndex].load()) {
      const auto &ep = chainEps[chainIndex];
      const juce::String pName = ep.getCurrentPresetName();
      return (ep.enabled.load() ? "HOTELBAR: " : "HOTELBAR (OFF): ") +
             (pName.isNotEmpty() ? pName : "INIT");
    }
    if (chainIndex >= 0 && chainIndex < kMaxChainSlots && chainIsPedalboard[chainIndex].load()) {
      const auto &pb = chainPedalboards[chainIndex];
      const int cnt = pb.getActivePedalCount();
      return (pb.enabled.load() ? "PEDALBOARD (" : "PEDALBOARD OFF (") +
             juce::String(cnt) + " FX)";
    }
    juce::SpinLock::ScopedLockType pcl(pluginLock);
    if (chainIndex >= 0 && chainIndex < (int)pluginChain.size()) {
      if (const auto *p = pluginChain[chainIndex].get())
        return p->getName();
    }
    return "";
  }

  void setPlayHead(juce::AudioPlayHead *ph) {
    hostPlayHead = ph;
    juce::SpinLock::ScopedLockType sl(pluginLock);
    for (auto &p : pluginChain) {
      if (p)
        p->setPlayHead(ph);
    }
  }

  juce::AudioPluginInstance *getPluginInstance(int chainIndex) {
    juce::SpinLock::ScopedLockType pcl(pluginLock);
    if (chainIndex >= 0 && chainIndex < (int)pluginChain.size())
      return pluginChain[chainIndex].get();
    return nullptr;
  }

  juce::String getPluginPath(int chainIndex) const {
    juce::SpinLock::ScopedLockType pcl(pluginLock);
    if (chainIndex >= 0 && chainIndex < (int)pluginChain.size()) {
      if (const auto *p = pluginChain[chainIndex].get()) {
        auto desc = p->getPluginDescription();
        return desc.fileOrIdentifier;
      }
    }
    return "";
  }

  int getChainSize() const {
    // Effective chain length: covers populated plugin slots AND midi-out slots
    // so serialization/UI/export include midi-out destinations past pluginChain.
    int sz = 0;
    {
      juce::SpinLock::ScopedLockType pcl(pluginLock);
      sz = (int)pluginChain.size();
    }
    for (int i = 0; i < kMaxChainSlots; ++i) {
      if (chainMidiOut[i].isMidiOut.load() || chainIsSynth[i].load() ||
          chainIsFm[i].load() || chainIsB3[i].load() ||
          chainIsEp[i].load()) {
        if (i >= sz) sz = i + 1;
      }
      if (chainIsPedalboard[i].load() && i >= sz)
        sz = i + 1;
    }
    return sz;
  }

  // --- CC Filter ---
  // By default, only sustain pedal (CC64) passes through
  void setAllowedCCs(const std::set<int> &ccs) {
    for (int i = 0; i < 128; ++i)
      allowedCCs[i].store(false);
    for (int cc : ccs) {
      if (cc >= 0 && cc < 128)
        allowedCCs[cc].store(true);
    }
  }

  std::set<int> getAllowedCCs() const {
    std::set<int> ccs;
    for (int i = 0; i < 128; ++i) {
      if (allowedCCs[i].load())
        ccs.insert(i);
    }
    return ccs;
  }

  void allowCC(int ccNum) {
    if (ccNum >= 0 && ccNum < 128)
      allowedCCs[ccNum].store(true);
  }
  void blockCC(int ccNum) {
    if (ccNum >= 0 && ccNum < 128)
      allowedCCs[ccNum].store(false);
  }
  bool isCCAllowed(int ccNum) const {
    if (ccNum >= 0 && ccNum < 128)
      return allowedCCs[ccNum].load();
    return false;
  }

  void allowAllCCs() {
    for (int i = 0; i < 128; ++i)
      allowedCCs[i].store(true);
  }
  void setPassAllCCsDirect(bool enabled) {
    passAllCCsDirect.store(enabled, std::memory_order_relaxed);
    if (enabled)
      allowAllCCs();
  }
  bool isPassAllCCsDirect() const noexcept {
    return passAllCCsDirect.load(std::memory_order_relaxed);
  }
  void blockAllCCs() {
    for (int i = 0; i < 128; ++i)
      allowedCCs[i].store(false);
  }
  void setDefaultCCs() {
    blockAllCCs();
    allowedCCs[1].store(true);  // Mod Wheel
    allowedCCs[64].store(true); // Sustain
  }

  // --- CC Passthrough (Remap) ---
  // For plugins with their own internal MIDI learn: remap incoming CC to a
  // different CC number and forward it in the MIDI buffer without binding to
  // any JUCE parameter. The outgoing CC is auto-allowed.
  void addCCPassthrough(int incomingCC, int outgoingCC) {
    if (incomingCC < 0 || incomingCC > 127 || outgoingCC < 0 || outgoingCC > 127)
      return;
    juce::SpinLock::ScopedLockType lock(ccPassthroughLock);
    ccPassthroughMap[incomingCC] = outgoingCC;
    allowedCCs[incomingCC].store(true);
  }

  void removeCCPassthrough(int incomingCC) {
    juce::SpinLock::ScopedLockType lock(ccPassthroughLock);
    ccPassthroughMap.erase(incomingCC);
  }

  void clearAllCCPassthroughs() {
    juce::SpinLock::ScopedLockType lock(ccPassthroughLock);
    ccPassthroughMap.clear();
  }

  std::map<int, int> getCCPassthroughMap() const {
    juce::SpinLock::ScopedLockType lock(ccPassthroughLock);
    return ccPassthroughMap;
  }

  // --- CC to Parameter Mapping ---
  struct CCMapping {
    int chainIndex;
    int parameterIndex = -1;
    juce::String paramId;
    float minValue = 0.0f; // Parameter range minimum (0-1)
    float maxValue = 1.0f; // Parameter range maximum (0-1)
    bool invert = false;   // Flip CC direction (drawbar behaviour)
    juce::AudioProcessorParameter* cachedParam = nullptr;
    bool toggle = false;      // Latch mode: each press flips between min and max
    bool toggleState = false; // Current latch (transient — not saved)
    bool toggleArmed = false; // Press-edge detector (transient)
  };

  void mapCCToParameter(int ccNum, int chainIndex, const juce::String& paramId, int paramIndex,
                        float minVal = 0.0f, float maxVal = 1.0f, bool inv = false,
                        bool tog = false) {
    juce::SpinLock::ScopedLockType lock(ccMappingLock);
    juce::AudioProcessorParameter* paramPtr = nullptr;
    if (auto *plugin = getPluginInstance(chainIndex)) {
      auto &params = plugin->getParameters();
      if (paramId.isNotEmpty()) {
        for (auto* param : params) {
          if (auto* withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param)) {
            if (withId->paramID == paramId) {
              paramPtr = param;
              break;
            }
          }
        }
      }
      if (paramPtr == nullptr && paramIndex >= 0 && paramIndex < (int)params.size()) {
        paramPtr = params[paramIndex];
      }
    }
    ccParameterMappings[ccNum] = {chainIndex, paramIndex, paramId, minVal, maxVal, inv, paramPtr, tog};
    if (ccNum >= 0 && ccNum < 128) {
      allowedCCs[ccNum].store(true);
    }
  }

  // Re-resolve cached parameter pointers against the CURRENTLY loaded plugin
  // instances. Mappings restored from a song/strip before the plugin chain
  // swaps in carry null pointers (and setPluginInChain invalidates any that
  // resolved), leaving the assignments listed but dead. Call after the
  // plugin chain finishes loading. Message-thread only.
  void revalidateCCMappings() {
    juce::SpinLock::ScopedLockType lock(ccMappingLock);
    for (auto &it : ccParameterMappings) {
      auto &map = it.second;
      juce::AudioProcessorParameter *paramPtr = nullptr;
      if (auto *plugin = getPluginInstance(map.chainIndex)) {
        auto &params = plugin->getParameters();
        if (map.paramId.isNotEmpty()) {
          for (auto *param : params) {
            if (auto *withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(param)) {
              if (withId->paramID == map.paramId) {
                paramPtr = param;
                break;
              }
            }
          }
        }
        if (paramPtr == nullptr && map.parameterIndex >= 0 &&
            map.parameterIndex < (int)params.size()) {
          paramPtr = params[map.parameterIndex];
        }
      }
      map.cachedParam = paramPtr;
    }
  }

  void mapCCToParameter(int ccNum, int chainIndex, int paramIndex,
                        float minVal = 0.0f, float maxVal = 1.0f, bool inv = false,
                        bool tog = false) {
    juce::String paramId;
    if (auto *plugin = getPluginInstance(chainIndex)) {
      auto &params = plugin->getParameters();
      if (paramIndex >= 0 && paramIndex < (int)params.size()) {
        if (auto *withId = dynamic_cast<juce::AudioProcessorParameterWithID*>(params[paramIndex]))
          paramId = withId->paramID;
      }
    }
    mapCCToParameter(ccNum, chainIndex, paramId, paramIndex, minVal, maxVal, inv, tog);
  }

  void unmapCC(int ccNum) {
    juce::SpinLock::ScopedLockType lock(ccMappingLock);
    ccParameterMappings.erase(ccNum);
  }

  void setCCInvert(int ccNum, bool inv) {
    juce::SpinLock::ScopedLockType lock(ccMappingLock);
    auto it = ccParameterMappings.find(ccNum);
    if (it != ccParameterMappings.end())
      it->second.invert = inv;
  }

  void setCCToggle(int ccNum, bool tog) {
    juce::SpinLock::ScopedLockType lock(ccMappingLock);
    auto it = ccParameterMappings.find(ccNum);
    if (it != ccParameterMappings.end()) {
      it->second.toggle = tog;
      it->second.toggleState = false; // latch restarts OFF when the mode changes
    }
  }

  void clearAllCCMappings() {
    juce::SpinLock::ScopedLockType lock(ccMappingLock);
    ccParameterMappings.clear();
  }

  std::map<int, CCMapping> getCCMappings() const {
    juce::SpinLock::ScopedLockType lock(ccMappingLock);
    return ccParameterMappings;
  }

  bool isChainSlotBuiltin(int chainIndex) const noexcept {
    if (chainIndex < 0 || chainIndex >= kMaxChainSlots)
      return false;
    return chainIsEp[chainIndex].load(std::memory_order_relaxed) ||
           chainIsB3[chainIndex].load(std::memory_order_relaxed) ||
           chainIsSynth[chainIndex].load(std::memory_order_relaxed) ||
           chainIsFm[chainIndex].load(std::memory_order_relaxed);
  }

  juce::StringArray getParameterNames(int chainIndex) const {
    juce::StringArray names;
    if (chainIndex >= 0 && chainIndex < kMaxChainSlots) {
      if (chainIsEp[chainIndex].load()) {
        return {"Volume", "Tone", "Bark", "Drive", "Decay", "Vel Curve",
                "Width", "Trem Rate", "Trem Depth", "Phaser", "Chorus",
                "Leslie", "Delay", "Room", "Model (Rhodes / Wurli)"};
      }
      if (chainIsB3[chainIndex].load()) {
        return {"Volume", "Swell (Expression)", "Leslie Speed (Slow/Brake/Fast)",
                "Leslie Fast/Slow Toggle", "Leslie Bypass", "Drive", "Tone",
                "Key Click", "Leakage",
                "Drawbar 16'", "Drawbar 5 1/3'", "Drawbar 8'", "Drawbar 4'",
                "Drawbar 2 2/3'", "Drawbar 2'", "Drawbar 1 3/5'",
                "Drawbar 1 1/3'", "Drawbar 1'",
                "Percussion On", "Percussion Soft", "Percussion Fast",
                "Percussion 3rd", "Scanner V/C Mode", "Scanner V/C Warble",
                "Leslie Warmth", "Leslie Chorus", "Leslie Spread", "Room Mix",
                "EQ Low", "EQ Mid", "EQ High", "Compressor", "Reverb Mix",
                "Delay Mix", "Octave +12"};
      }
      if (chainIsSynth[chainIndex].load()) {
        const auto &defs = FanfareSynth::paramDefs();
        names.add("Volume");
        for (int i = 0; i < (int)defs.size(); ++i) {
          if (i == (int)FanfareSynth::ParamId::volume)
            continue;
          names.add(defs[(size_t)i].label);
        }
        return names;
      }
      if (chainIsFm[chainIndex].load()) {
        return {"Volume", "Chorus Mix", "Chorus Rate", "Chorus Depth",
                "Chorus Mode", "Delay Mix", "Delay Time", "Delay Feedback",
                "Delay Damp", "Reverb Mix", "Reverb Size", "Reverb Damp",
                "Reverb Type"};
      }
    }
    if (chainIndex >= 0 && chainIndex < kMaxChainSlots && chainIsPedalboard[chainIndex].load()) {
      const auto &pb = chainPedalboards[chainIndex];
      const int cnt = pb.getActivePedalCount();
      return (pb.enabled.load() ? "PEDALBOARD (" : "PEDALBOARD OFF (") +
             juce::String(cnt) + " FX)";
    }
    juce::SpinLock::ScopedLockType pcl(pluginLock);
    if (chainIndex >= 0 && chainIndex < (int)pluginChain.size()) {
      if (auto *plugin = pluginChain[chainIndex].get()) {
        for (auto *param : plugin->getParameters())
          names.add(param->getName(64));
      }
    }
    return names;
  }

  // RT-safe lock-free CC -> built-in instrument parameter dispatch (0..1 normalized).
  void applyBuiltinParameter(int chainIndex, int paramIndex, float v) noexcept {
    if (chainIndex < 0 || chainIndex >= kMaxChainSlots || paramIndex < 0)
      return;
    v = juce::jlimit(0.0f, 1.0f, v);
    if (chainIsEp[chainIndex].load(std::memory_order_relaxed)) {
      auto &ep = chainEps[chainIndex];
      switch (paramIndex) {
      case 0:  ep.setVolume(v); break;
      case 1:  ep.setTone(v); break;
      case 2:  ep.setBark(v); break;
      case 3:  ep.setAmpDrive(v); break;
      case 4:  ep.setDecay(v); break;
      case 5:  ep.setVelCurve(v); break;
      case 6:  ep.setStereoWidth(v); break;
      case 7:  ep.setTremRate(v); break;
      case 8:  ep.setTremDepth(v); break;
      case 9:  ep.setPhaserMix(v); break;
      case 10: ep.setChorusMix(v); break;
      case 11: ep.setLeslieAmt(v); break;
      case 12: ep.setDelayMix(v); break;
      case 13: ep.setRoomMix(v); break;
      case 14: ep.setMode(v >= 0.5f ? 1 : 0); break;
      default: break;
      }
      return;
    }
    if (chainIsB3[chainIndex].load(std::memory_order_relaxed)) {
      auto &b3 = chainB3s[chainIndex];
      if (paramIndex >= 9 && paramIndex <= 17) {
        b3.setDrawbar(paramIndex - 9, v * 8.0f);
        return;
      }
      switch (paramIndex) {
      case 0:  b3.setVolume(v); break;
      case 1:  b3.setSwell(v); break;
      case 2:  b3.setLeslieMode(v < 0.33f ? 0 : (v < 0.67f ? 1 : 2)); break;
      case 3:  b3.setLeslieMode(v >= 0.5f ? 2 : 0); break;
      case 4:  b3.setLeslieBypass(v >= 0.5f); break;
      case 5:  b3.setDrive(v * 1.72f); break;
      case 6:  b3.setTone(v); break;
      case 7:  b3.setClickDepth(v); break;
      case 8:  b3.setLeakage(v * 0.066f); break;
      case 18: b3.setPercOn(v >= 0.5f); break;
      case 19: b3.setPercSoft(v >= 0.5f); break;
      case 20: b3.setPercFast(v >= 0.5f); break;
      case 21: b3.setPercThird(v >= 0.5f); break;
      case 22: b3.setScannerMode((int)std::lround(v * 6.0f)); break;
      case 23: b3.setScannerDepth(v); break;
      case 24: b3.setLeslieWarmth(v); break;
      case 25: b3.setLeslieChorus(v); break;
      case 26: b3.setMicSpread(v); break;
      case 27: b3.setRoomMix(v); break;
      case 28: b3.setEqLowDb(-9.0f + v * 18.0f); break;
      case 29: b3.setEqMidDb(-9.0f + v * 18.0f); break;
      case 30: b3.setEqHighDb(-9.0f + v * 18.0f); break;
      case 31: b3.setCompAmount(v); break;
      case 32: b3.setReverbMix(v); break;
      case 33: b3.setDelayMix(v); break;
      case 34: b3.setOctaveUp(v >= 0.5f); break;
      default: break;
      }
      return;
    }
    if (chainIsSynth[chainIndex].load(std::memory_order_relaxed)) {
      const auto &defs = FanfareSynth::paramDefs();
      int pid = -1;
      if (paramIndex == 0) {
        pid = (int)FanfareSynth::ParamId::volume;
      } else {
        int seen = 0;
        for (int i = 0; i < (int)defs.size(); ++i) {
          if (i == (int)FanfareSynth::ParamId::volume)
            continue;
          ++seen;
          if (seen == paramIndex) {
            pid = i;
            break;
          }
        }
      }
      if (pid >= 0 && pid < (int)defs.size()) {
        const auto &d = defs[(size_t)pid];
        const float shaped = (d.skew > 0.0f && std::abs(d.skew - 1.0f) > 1e-4f)
                                 ? std::pow(v, 1.0f / d.skew)
                                 : v;
        float val = d.min + shaped * (d.max - d.min);
        if (d.step > 0.0f)
          val = std::round(val / d.step) * d.step;
        chainSynths[chainIndex].setParam(pid, juce::jlimit(d.min, d.max, val), false);
      }
      return;
    }
    if (chainIsFm[chainIndex].load(std::memory_order_relaxed)) {
      auto &fm = chainFms[chainIndex];
      switch (paramIndex) {
      case 0:  fm.setVolume(v); break;
      case 1:  fm.setFx(FmSynthProcessor::fxChoMix, v); break;
      case 2:  fm.setFx(FmSynthProcessor::fxChoRate, 0.1f + v * 4.9f); break;
      case 3:  fm.setFx(FmSynthProcessor::fxChoDepth, v); break;
      case 4:  fm.setFx(FmSynthProcessor::fxChoMode, std::round(v * 4.0f)); break;
      case 5:  fm.setFx(FmSynthProcessor::fxDlyMix, v); break;
      case 6:  fm.setFx(FmSynthProcessor::fxDlyTime, 0.05f + v * 0.95f); break;
      case 7:  fm.setFx(FmSynthProcessor::fxDlyFb, v * 0.85f); break;
      case 8:  fm.setFx(FmSynthProcessor::fxDlyDamp, v); break;
      case 9:  fm.setFx(FmSynthProcessor::fxRevMix, v); break;
      case 10: fm.setFx(FmSynthProcessor::fxRevSize, v); break;
      case 11: fm.setFx(FmSynthProcessor::fxRevDamp, v); break;
      case 12: fm.setFx(FmSynthProcessor::fxRevType, std::round(v * 2.0f)); break;
      default: break;
      }
      return;
    }
  }

  // Apply CC passthrough remaps: rewrite CC numbers in the buffer so the
  // plugin receives the remapped CC. Must be called AFTER applyCCMappings
  // (parameter bindings use the original CC number) and BEFORE plugins consume
  // the buffer.
  void applyCCPassthrough(juce::MidiBuffer &midiMessages) {
    juce::SpinLock::ScopedTryLockType lock(ccPassthroughLock);
    if (!lock.isLocked() || ccPassthroughMap.empty())
      return;

    passthroughScratch.clear();
    for (const auto &meta : midiMessages) {
      auto msg = meta.getMessage();
      if (msg.isController()) {
        int ccNum = msg.getControllerNumber();
        auto it = ccPassthroughMap.find(ccNum);
        if (it != ccPassthroughMap.end()) {
          msg = juce::MidiMessage::controllerEvent(
              msg.getChannel(), it->second, msg.getControllerValue());
        }
      }
      passthroughScratch.addEvent(msg, meta.samplePosition);
    }
    midiMessages.swapWith(passthroughScratch);
  }

  // Remove mixer-assigned CCs (FOH/IEM/Mute/Swap) and CCs already consumed by
  // a live CC->Parameter mapping (unless explicitly in ccPassthroughMap) from
  // the MIDI stream before plugins see it. Call after applyCCMappings, before
  // applyCCPassthrough.
  void stripMixerCCs(juce::MidiBuffer &midiMessages,
                     const bool (&consumedParamCCs)[128]) {
    if (passAllCCsDirect.load(std::memory_order_relaxed))
      return;

    const int foh = fohCC.load();
    const int iem = iemCC.load();
    const int mute = muteCC.load();
    const int swap = swapCC.load();

    mixerCCScratch.clear();
    bool changed = false;
    for (const auto &meta : midiMessages) {
      auto msg = meta.getMessage();
      if (msg.isController()) {
        const int ccNum = msg.getControllerNumber();
        const bool isMixerCC =
            (foh >= 0 && ccNum == foh) || (iem >= 0 && ccNum == iem) ||
            (mute >= 0 && ccNum == mute) || (swap >= 0 && ccNum == swap);
        const bool isParamConsumed =
            (ccNum >= 0 && ccNum < 128 && consumedParamCCs[ccNum]);
        if (isMixerCC || isParamConsumed) {
          changed = true; // consumed by mixer/host — dropped from plugin stream
          continue;
        }
      }
      mixerCCScratch.addEvent(msg, meta.samplePosition);
    }
    if (changed)
      midiMessages.swapWith(mixerCCScratch);
  }

  // Apply CC values to mapped parameters (call in processBlock)
  void applyCCMappings(const juce::MidiBuffer &midiMessages,
                       bool (&consumedParamCCs)[128]) {
    // Faders, mute and swap only touch atomics, so process them before taking
    // the mapping lock so a CC arriving during a UI edit is never dropped.
    for (const auto &meta : midiMessages) {
      auto msg = meta.getMessage();
      if (!msg.isController())
        continue;
      int ccNum = msg.getControllerNumber();
      int ccVal = msg.getControllerValue();

      // FOH Level Control
      if (fohCC.load() >= 0 && ccNum == fohCC.load()) {
        fohLevel.store(ccVal / 127.0f);
      }

      // IEM Level Control: drives the IEM fader directly (the IEM trim
      // knob stays independent so learned CCs and trims don't fight)
      if (iemCC.load() >= 0 && ccNum == iemCC.load()) {
        iemLevel.store(ccVal / 127.0f);
      }

      // Mute toggle: press (value > 64, same convention as setup
      // triggers) flips bypass; release just re-arms the edge detector.
      if (muteCC.load() >= 0 && ccNum == muteCC.load()) {
        bool pressed = ccVal > 64;
        if (pressed && !muteCCArmed.load()) {
          muteCCArmed.store(true);
          setBypass(!bypassed.load());
        } else if (!pressed) {
          muteCCArmed.store(false);
        }
      }

      // Swap toggle: press flips which of the two bound chain slots is
      // enabled. The newly disabled side drains (fade + panic) so held
      // notes don't hang when swapped back.
      if (swapCC.load() >= 0 && ccNum == swapCC.load()) {
        int a = swapA.load(), b = swapB.load();
        if (a >= 0 && b >= 0) {
          bool pressed = ccVal > 64;
          if (pressed && !swapCCArmed.load()) {
            swapCCArmed.store(true);
            int victim = (swapLeader.load() == b) ? b : a;
            int active = (victim == a) ? b : a;
            swapLeader.store(active);
            beginSwap(active, victim);
          } else if (!pressed) {
            swapCCArmed.store(false);
          }
        }
      }
    }

    juce::SpinLock::ScopedTryLockType lock(ccMappingLock);
    if (!lock.isLocked())
      return;
    for (const auto &meta : midiMessages) {
      auto msg = meta.getMessage();
      if (msg.isController()) {
        int ccNum = msg.getControllerNumber();
        int ccVal = msg.getControllerValue();

        // Handle CC-to-Parameter mappings (VST3/AU plugins AND built-in synths/organs/EPs)
        auto it = ccParameterMappings.find(ccNum);
        if (it != ccParameterMappings.end()) {
          auto &map = it->second;
          juce::AudioProcessorParameter* targetParam = map.cachedParam;
          const bool isBuiltin = (targetParam == nullptr) && isChainSlotBuiltin(map.chainIndex);

          if (targetParam != nullptr || isBuiltin) {
            if (ccNum >= 0 && ccNum < 128 &&
                ccPassthroughMap.find(ccNum) == ccPassthroughMap.end()) {
              consumedParamCCs[ccNum] = true;
            }
            if (map.toggle) {
              // Latch mode: a press (value crossing above 64, the same
              // convention as setup triggers) flips between the range ends;
              // release just re-arms the edge detector.
              bool pressed = ccVal > 64;
              if (pressed && !map.toggleArmed) {
                map.toggleArmed = true;
                map.toggleState = !map.toggleState;
                bool on = (map.toggleState != map.invert);
                const float val = on ? map.maxValue : map.minValue;
                if (targetParam != nullptr)
                  targetParam->setValue(val);
                else
                  applyBuiltinParameter(map.chainIndex, map.parameterIndex, val);
              } else if (!pressed) {
                map.toggleArmed = false;
              }
            } else {
              float normalized = ccVal / 127.0f;
              if (map.invert) {
                normalized = 1.0f - normalized;
              }
              float scaled = map.minValue + normalized * (map.maxValue - map.minValue);
              if (targetParam != nullptr)
                targetParam->setValue(scaled);
              else
                applyBuiltinParameter(map.chainIndex, map.parameterIndex, scaled);
            }
          }
        }
      }
    }
  }

  // Flip a swap pair: enable `activeIdx` immediately (with a one-shot
  // all-notes-off panic so stale voices can't ring), fade `victimIdx` out
  // over ~80ms while panicking it, then it stays disabled. Audio thread.
  void beginSwap(int activeIdx, int victimIdx) {
    if (activeIdx < 0 || activeIdx >= kMaxChainSlots)
      return;
    if (drainSlot.load() == activeIdx)
      drainSlot.store(-1); // re-enabling a slot that was still fading out
    chainSettings[activeIdx].enabled.store(true);
    enablePanicSlot.store(activeIdx);
    if (victimIdx >= 0 && victimIdx < kMaxChainSlots) {
      drainSlot.store(victimIdx);
      drainGain.store(1.0f);
      drainPanicSent.store(false);
      chainSettings[victimIdx].enabled.store(false);
    }
  }

  // Sustain off + all-notes-off + all-sound-off on every channel, so the
  // target engine releases held voices regardless of its MIDI setup.
  static void appendPanic(juce::MidiBuffer &buffer, int samplePos) {
    for (int ch = 1; ch <= 16; ++ch) {
      buffer.addEvent(juce::MidiMessage::controllerEvent(ch, 64, 0), samplePos);
      buffer.addEvent(juce::MidiMessage::controllerEvent(ch, 123, 0), samplePos);
      buffer.addEvent(juce::MidiMessage::controllerEvent(ch, 120, 0), samplePos);
    }
  }

  // --- Midi Mapping ---
  void applyVelocityAndEventFilters(juce::MidiBuffer &midiMessages) {
    const float curve = velocityCurve.load(std::memory_order_relaxed);
    const int vMin = juce::jlimit(1, 127, velocityMin.load(std::memory_order_relaxed));
    const int vMax = juce::jlimit(vMin, 127, velocityMax.load(std::memory_order_relaxed));
    const bool aSus = allowSustain.load(std::memory_order_relaxed);
    const bool aMod = allowModWheel.load(std::memory_order_relaxed);
    const bool aBend = allowPitchBend.load(std::memory_order_relaxed);
    const bool aAt = allowAftertouch.load(std::memory_order_relaxed);
    const bool aPc = allowProgramChange.load(std::memory_order_relaxed);

    if (std::abs(curve) < 0.001f && vMin == 1 && vMax == 127 &&
        aSus && aMod && aBend && aAt && aPc)
      return;

    const float expVal = std::pow(2.5f, -juce::jlimit(-1.0f, 1.0f, curve));
    mixerCCScratch.clear();
    for (const auto &meta : midiMessages) {
      auto msg = meta.getMessage();
      if (msg.isController()) {
        int cc = msg.getControllerNumber();
        if ((cc == 64 && !aSus) || (cc == 1 && !aMod))
          continue;
      } else if (msg.isPitchWheel() && !aBend) {
        continue;
      } else if ((msg.isAftertouch() || msg.isChannelPressure()) && !aAt) {
        continue;
      } else if (msg.isProgramChange() && !aPc) {
        continue;
      } else if (msg.isNoteOn()) {
        float x = juce::jlimit(0.0f, 1.0f, (float)msg.getVelocity() / 127.0f);
        float y = std::pow(x, expVal);
        int outV = juce::jlimit(1, 127, juce::roundToInt((float)vMin + y * (float)(vMax - vMin)));
        msg.setVelocity((float)outV / 127.0f);
      }
      mixerCCScratch.addEvent(msg, meta.samplePosition);
    }
    midiMessages.swapWith(mixerCCScratch);
  }

  void setVelocityCurve(float c) { velocityCurve.store(juce::jlimit(-1.0f, 1.0f, c), std::memory_order_relaxed); }
  float getVelocityCurve() const { return velocityCurve.load(std::memory_order_relaxed); }
  void setVelocityMin(int v) { velocityMin.store(juce::jlimit(1, 127, v), std::memory_order_relaxed); }
  int getVelocityMin() const { return velocityMin.load(std::memory_order_relaxed); }
  void setVelocityMax(int v) { velocityMax.store(juce::jlimit(1, 127, v), std::memory_order_relaxed); }
  int getVelocityMax() const { return velocityMax.load(std::memory_order_relaxed); }

  void setAllowSustain(bool b) { allowSustain.store(b, std::memory_order_relaxed); }
  bool getAllowSustain() const { return allowSustain.load(std::memory_order_relaxed); }
  void setAllowModWheel(bool b) { allowModWheel.store(b, std::memory_order_relaxed); }
  bool getAllowModWheel() const { return allowModWheel.load(std::memory_order_relaxed); }
  void setAllowPitchBend(bool b) { allowPitchBend.store(b, std::memory_order_relaxed); }
  bool getAllowPitchBend() const { return allowPitchBend.load(std::memory_order_relaxed); }
  void setAllowAftertouch(bool b) { allowAftertouch.store(b, std::memory_order_relaxed); }
  bool getAllowAftertouch() const { return allowAftertouch.load(std::memory_order_relaxed); }
  void setAllowProgramChange(bool b) { allowProgramChange.store(b, std::memory_order_relaxed); }
  bool getAllowProgramChange() const { return allowProgramChange.load(std::memory_order_relaxed); }

  int getFohCC() const { return fohCC.load(); }
  void setFohCC(int cc) {
    fohCC.store(cc);
    if (cc >= 0 && cc < 128)
      allowedCCs[cc].store(true);
  }

  int getMuteCC() const { return muteCC.load(); }
  void setMuteCC(int cc) {
    muteCC.store(cc);
    muteCCArmed.store(false);
    if (cc >= 0 && cc < 128)
      allowedCCs[cc].store(true);
  }

  // Instrument swap: one CC alternates which of two chain slots is enabled
  // (both plugins stay loaded). The disabled side drains: a short fade plus
  // all-notes-off panic so held chords don't hang when swapped back.
  int getSwapCC() const { return swapCC.load(); }
  int getSwapA() const { return swapA.load(); }
  int getSwapB() const { return swapB.load(); }
  void setSwapPair(int cc, int chainA, int chainB) {
    if (chainA == chainB || chainA < 0 || chainA > 2 || chainB < 0 || chainB > 2) {
      cc = -1;
      chainA = chainB = -1;
    } else if (cc >= 0 && cc < 128) {
      allowedCCs[cc].store(true);
    }
    swapCC.store(cc);
    swapA.store(chainA);
    swapB.store(chainB);
    swapCCArmed.store(false);
    swapLeader.store(-1);
  }

  int getIemCC() const { return iemCC.load(); }
  void setIemCC(int cc) {
    iemCC.store(cc);
    if (cc >= 0 && cc < 128)
      allowedCCs[cc].store(true);
  }

  // Per-slot MIDI channel override. -1 means "use the engine's global
  // default channel". 0 means Omni (accepts every channel). 1..16 pins this
  // slot to a single channel.
  int getMidiChannelOverride() const { return midiChannelOverride.load(); }
  void setMidiChannelOverride(int channel) {
    midiChannelOverride.store(juce::jlimit(-2, 16, channel));
  }

  // Per-slot physical MIDI input device routing (multi-select).
  // Empty StringArray = "All MIDI Inputs" (mask == 0xFFFFFFFFu).
  // Non-empty = only those named devices; MainComponent resolves names ->
  // bitmask (bit d = device index d, 0 = all selected devices disconnected).
  static constexpr uint32_t kAllMidiDevicesMask = 0xFFFFFFFFu;
  juce::StringArray getMidiInputDevices() const {
    const juce::SpinLock::ScopedLockType lock(nameLock);
    return midiInputDevices;
  }
  void setMidiInputDevices(const juce::StringArray &devices) {
    {
      const juce::SpinLock::ScopedLockType lock(nameLock);
      midiInputDevices.clear();
      for (const auto &d : devices) {
        auto trimmed = d.trim();
        if (trimmed.isNotEmpty() && !midiInputDevices.contains(trimmed))
          midiInputDevices.add(trimmed);
      }
    }
    if (devices.isEmpty())
      midiInputDeviceMask.store(kAllMidiDevicesMask, std::memory_order_release);
  }
  uint32_t getMidiInputDeviceMask() const {
    return midiInputDeviceMask.load(std::memory_order_acquire);
  }
  void setMidiInputDeviceMask(uint32_t mask) {
    midiInputDeviceMask.store(mask, std::memory_order_release);
  }

private:
  mutable juce::SpinLock nameLock;
  juce::String slotName;
  std::atomic<bool> nameIsAuto{true};
  int iconIndex = 0; // ChannelIcon cast to int for persistence
  juce::Colour channelColor{0xff2a2a2a}; // Default zebra color (even slots)
  std::vector<std::unique_ptr<juce::AudioPluginInstance>> pluginChain;
  juce::AudioPlayHead *hostPlayHead = nullptr;
  ChainSlotSettings chainSettings[kMaxChainSlots];
  std::atomic<int> visibleChainSlots{kMaxChainSlots};
  ChainMidiOut chainMidiOut[kMaxChainSlots];
  juce::String chainMidiOutIdentifier[kMaxChainSlots]; // device identifier (message-thread only)
  juce::String chainMidiOutName[kMaxChainSlots];       // device display name (message-thread only)
  juce::MidiBuffer midiOutChain[kMaxChainSlots];       // per-chain-slot outgoing MIDI (audio thread)
  juce::AudioBuffer<float> scratchBuffer;
  std::atomic<int> inputChannelIndex{-1}; // -1 means no hardware input (MIDI only)
  std::atomic<bool> inputStereo{false}; // true = stereo pair (inputChannelIndex, inputChannelIndex+1)

  std::atomic<float> fohLevel{0.8f}; // FOH (house) level
  std::atomic<float> iemLevel{0.8f}; // IEM (monitor) level
  float lastFohLevel = 0.8f;
  float lastIemLevel = 0.8f;
  std::atomic<bool> fohEnabled{true};
  std::atomic<bool> iemEnabled{true};
  std::atomic<bool> bypassed{false};
  std::atomic<bool> soloed{false};   // solo latch (transient: never saved)
  std::atomic<bool> soloCut{false};  // silenced by another strip's solo (engine-owned)
  std::atomic<bool> unbypassPanicPending{false};
  std::atomic<bool> pendingBypassReset{false};
  // Notes/sustain this strip is holding, and whether a scene recall has put it
  // into a drain so those notes finish instead of being cut. Declared next to
  // `bypassed` because the two together decide whether the strip still renders.
  Fanfare::SlotPatchRemain patchRemain;
  std::atomic<bool> pendingChainSynthReset[kMaxChainSlots]{};
  std::atomic<bool> pendingChainFmReset[kMaxChainSlots]{};
  std::atomic<bool> pendingChainB3Reset[kMaxChainSlots]{};
  std::atomic<bool> pendingChainEpReset[kMaxChainSlots]{};
  std::atomic<bool> midiTraceLogged{false}; // one-shot MIDI flow trace
  std::atomic<bool> fadersLinked{true}; // Faders move together by default

  std::atomic<int> fohCC{-1};   // CC for FOH level
  std::atomic<int> iemCC{-1};   // CC for IEM level
  std::atomic<int> muteCC{-1};  // CC that toggles strip mute (press-edge)
  std::atomic<bool> muteCCArmed{false}; // mute press-edge detector (transient)

  std::atomic<float> velocityCurve{0.0f};
  std::atomic<int> velocityMin{1};
  std::atomic<int> velocityMax{127};
  std::atomic<bool> allowSustain{true};
  std::atomic<bool> allowModWheel{true};
  std::atomic<bool> allowPitchBend{true};
  std::atomic<bool> allowAftertouch{true};
  std::atomic<bool> allowProgramChange{true};
  std::atomic<int> swapCC{-1};  // CC that alternates swapA/swapB chain slots
  std::atomic<int> swapA{-1};   // first chain slot of the swap pair
  std::atomic<int> swapB{-1};   // second chain slot of the swap pair
  std::atomic<int> swapLeader{-1}; // which side is currently ON (transient)
  std::atomic<bool> swapCCArmed{false}; // swap press-edge detector (transient)
  std::atomic<int> drainSlot{-1}; // chain slot fading out during a swap
  std::atomic<float> drainGain{0.0f};
  std::atomic<bool> drainPanicSent{false};
  std::atomic<int> enablePanicSlot{-1}; // chain slot that just got enabled
  std::atomic<int> levelCC{-1}; // CC for general level control
  std::atomic<int> midiChannelOverride{-1}; // -1 = global default, 0 = Omni
  juce::StringArray midiInputDevices; // empty = All MIDI Inputs
  std::atomic<uint32_t> midiInputDeviceMask{0xFFFFFFFFu}; // bitmask of device indices

  std::atomic<bool> sharedSustain{false};
  std::atomic<int> lowNote{0};    // Note range low (inclusive)
  std::atomic<int> highNote{127}; // Note range high (inclusive)
  std::atomic<int> transposeOctaves{0};
  std::atomic<int> transposeSemitones{0};

  // CC filter: only these CC numbers pass through to this slot
  // Using atomic array for thread-safe access (no heap allocation/locks on
  // audio thread)
  std::atomic<bool> allowedCCs[128];
  std::atomic<bool> passAllCCsDirect{false};

  // CC to parameter mappings
  std::map<int, CCMapping> ccParameterMappings;
  mutable juce::SpinLock ccMappingLock; // Thread-safe access for audio thread

  // CC passthrough remap (incoming CC -> outgoing CC)
  std::map<int, int> ccPassthroughMap;
  mutable juce::SpinLock ccPassthroughLock;
  juce::MidiBuffer passthroughScratch; // pre-allocated to avoid per-block alloc
  juce::MidiBuffer mixerCCScratch;     // scratch for mixer-CC stripping (FOH/IEM)

  std::atomic<float> leftPeak{0.0f};
  std::atomic<float> rightPeak{0.0f};
  std::atomic<bool> midiActivity{false};
  std::atomic<int> lastMidiNote{-1};

  mutable uint64_t layerActiveNotesLo[kMaxChainSlots] = {};
  mutable uint64_t layerActiveNotesHi[kMaxChainSlots] = {};

  void filterMidiForLayer(int chainIdx, const juce::MidiBuffer &src,
                          juce::MidiBuffer &dst) const {
    dst.clear();
    const int low = (chainIdx >= 0 && chainIdx < kMaxChainSlots) ? chainSettings[chainIdx].lowNote.load() : 0;
    const int high = (chainIdx >= 0 && chainIdx < kMaxChainSlots) ? chainSettings[chainIdx].highNote.load() : 127;
    const int chOverride = (chainIdx >= 0 && chainIdx < kMaxChainSlots) ? chainSettings[chainIdx].midiChannel.load() : 0;

    for (const auto metadata : src) {
      const auto msg = metadata.getMessage();
      const bool isNoteOnMsg = msg.isNoteOn() && msg.getVelocity() > 0;
      const bool isNoteOffMsg = msg.isNoteOff() || (msg.isNoteOn() && msg.getVelocity() == 0);
      const int note = msg.getNoteNumber();

      if (isNoteOffMsg && chainIdx >= 0 && chainIdx < kMaxChainSlots && note >= 0 && note <= 127) {
        uint64_t &word = (note < 64) ? layerActiveNotesLo[chainIdx] : layerActiveNotesHi[chainIdx];
        const uint64_t bit = 1ULL << (note & 63);
        if ((word & bit) != 0) {
          word &= ~bit;
          dst.addEvent(msg, metadata.samplePosition);
          continue;
        }
      }

      if (chOverride > 0 && msg.getChannel() > 0 && msg.getChannel() != chOverride)
        continue;
      if (msg.isNoteOnOrOff()) {
        if (note >= low && note <= high) {
          if (isNoteOnMsg && chainIdx >= 0 && chainIdx < kMaxChainSlots && note >= 0 && note <= 127) {
            uint64_t &word = (note < 64) ? layerActiveNotesLo[chainIdx] : layerActiveNotesHi[chainIdx];
            word |= (1ULL << (note & 63));
          }
          dst.addEvent(msg, metadata.samplePosition);
        }
      } else {
        dst.addEvent(msg, metadata.samplePosition);
      }
    }
  }
  std::atomic<bool> inputActive{false};
  std::atomic<int> consecutivePluginErrors{0};

  SimpleArpeggiator arpeggiator;
  OctaveHarmonizer harmonizer;
  SamplerProcessor sampler;
  Mp3PlayerProcessor mp3Player;
  FanfareSynthProcessor chainSynths[kMaxChainSlots];
  std::atomic<bool> chainIsSynth[kMaxChainSlots]{};
  FmSynthProcessor chainFms[kMaxChainSlots];
  B3OrganProcessor chainB3s[kMaxChainSlots];
  EpPianoProcessor chainEps[kMaxChainSlots];
  std::atomic<bool> chainIsFm[kMaxChainSlots]{};
  std::atomic<bool> chainIsB3[kMaxChainSlots]{};
  std::atomic<bool> chainIsEp[kMaxChainSlots]{};
  Fanfare::PedalboardProcessor chainPedalboards[kMaxChainSlots];
  std::atomic<bool> chainIsPedalboard[kMaxChainSlots]{};
  juce::MidiBuffer synthMidiScratch; // note-range-filtered MIDI for the synth

  FanfareDSP::ChannelStripProcessor strip;

  mutable juce::SpinLock pluginLock;
  juce::SpinLock injectedMidiLock;
  juce::MidiBuffer injectedMidi;
  juce::MidiBuffer harmonyScratch;
  std::function<void(int, const juce::MidiBuffer &)> midiRouteCallback;
  std::atomic<bool> chainIsInstrument[kMaxChainSlots]{};
  juce::MidiBuffer filteredMidiScratch;
  std::atomic<float> cpuUsage{0.0f};
  std::atomic<float> chainCpuUsage[kMaxChainSlots]{};
  double lastSampleRate = 44100.0;

  std::atomic<float> aux1SendLevel{0.0f};
  std::atomic<float> aux2SendLevel{0.0f};
  std::atomic<float> iemOffset{1.0f}; // IEM trim: 1.0 = unity vs IEM fader, >1.0 = louder
  std::atomic<size_t> estimatedRamBytes{0};
  std::atomic<int> outputTarget{-1};

public:
  size_t getEstimatedRamBytes() const { return estimatedRamBytes.load(); }
  void setEstimatedRamBytes(size_t bytes) { estimatedRamBytes.store(bytes); }

private:

  struct Mp3AutoUnbypassListener : Mp3PlayerProcessor::Listener {
    RackSlot &owner;
    explicit Mp3AutoUnbypassListener(RackSlot &o) : owner(o) {}
    void mp3PlayStarted() override { owner.setBypass(false); }
  };
  Mp3AutoUnbypassListener mp3AutoUnbypassListener{*this};

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(RackSlot)
};
