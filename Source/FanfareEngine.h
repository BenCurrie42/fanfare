#pragma once

#include "Logger.h"
#include "PluginBuildGate.h"
#include "PluginQuarantine.h"
#include "RackSlot.h"
#include "Scene.h"
#include "OnLoadMidiAction.h"
#include "RigModel.h"
#include "Version.h"
#include "RigSerializer.h"
#include "SaveHistory.h"
#include "IemClickTrack.h"
#include "MasterOutputLimiter.h"
#include "MasterWavRecorder.h"
#include <JuceHeader.h>
#include "FanfareConstants.h"
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#define NOMINMAX // Prevent Windows.h from defining min/max macros
#include <objbase.h> // CoInitializeEx/CoUninitialize — off-thread plugin builds
#include <Windows.h>
#include <intrin.h> // For _mm_pause()
#endif

#ifndef OPENRIG_PINDLL_DEFINED
#define OPENRIG_PINDLL_DEFINED
inline void pinDllInMemory(const juce::String &path) {
#if JUCE_WINDOWS
  if (path.isEmpty())
    return;
  if (path.containsIgnoreCase("Steinberg") || path.containsIgnoreCase("HALion"))
    return;
  // "<path>#<id>" identifiers address a sub-plugin inside one binary; only the
  // file part can be pinned.
  ::LoadLibraryW(FanfareConstants::pluginFileFromIdentifier(path).toWideCharPointer());
#endif
}
#endif

class FanfarePlayHead : public juce::AudioPlayHead {
public:
  juce::Optional<PositionInfo> getPosition() const override {
    PositionInfo info;
    info.setBpm(bpm.load(std::memory_order_relaxed));
    info.setIsPlaying(playing.load(std::memory_order_relaxed));
    info.setPpqPosition(ppqPosition.load(std::memory_order_relaxed));
    info.setTimeSignature(TimeSignature{4, 4});
    return info;
  }

  std::atomic<double> bpm{120.0};
  std::atomic<bool> playing{true};
  std::atomic<double> ppqPosition{0.0};
};

class FanfareEngine {
public:
  // ========== KNOWN PLUGINS REGISTRY ==========
  // These are the VST3 / AU plugins available for loading into slots.
  struct PluginInfo {
    juce::String name;
    juce::String path;
    juce::String manufacturer;
    bool enabled = true;
    bool quarantined = false;
    juce::String quarantineReason;
  };
FanfareEngine();
~FanfareEngine();
// Call this BEFORE the engine is destroyed to release all VST3 plugins
  void releaseAllPlugins();
std::shared_ptr<std::atomic<bool>> getAliveToken() const { return engineAlive; }
  
bool isRigTransitioning() const noexcept { return isApplyingRig.load(std::memory_order_relaxed); }
  
juce::int64 getLastRigApplyEndTicks() const noexcept { return lastRigApplyEndTicks.load(std::memory_order_acquire); }
  
bool isParallelProcessingEnabled() const noexcept { return parallelProcessingEnabled.load(std::memory_order_relaxed); }

float getFohLimiterGainReductionDb() const noexcept { return fohLimiter.getGainReductionDb(); }
float getIemLimiterGainReductionDb() const noexcept { return iemLimiter.getGainReductionDb(); }
void setMasterLimiterEnabled(bool enabled) noexcept {
  fohLimiter.setEnabled(enabled);
  iemLimiter.setEnabled(enabled);
}
bool isMasterLimiterEnabled() const noexcept { return fohLimiter.isEnabled(); }
  
void setParallelProcessingEnabled(bool enabled) noexcept { parallelProcessingEnabled.store(enabled, std::memory_order_release); }

  
uintptr_t getShelteredAffinityMask() const noexcept { return shelteredAffinityMask.load(std::memory_order_relaxed); }
  
void setShelteredAffinityMask(uintptr_t mask) noexcept {
    shelteredAffinityMask.store(mask, std::memory_order_release);
    dspTuningGen.fetch_add(1, std::memory_order_acq_rel);
  }

  
void setDspWorkerAffinityMask(int workerIdx, uintptr_t mask) noexcept;
uintptr_t getBackgroundAffinityMask() const noexcept { return backgroundAffinityMask.load(std::memory_order_relaxed); }
  
void setBackgroundAffinityMask(uintptr_t mask) noexcept { backgroundAffinityMask.store(mask, std::memory_order_release); }

  
void setActiveDspHelperLimit(int count) noexcept {
    activeDspHelperLimit.store(juce::jlimit(0, kMaxDspHelpers, count), std::memory_order_release);
  }
  
int getActiveDspHelperLimit() const noexcept { return activeDspHelperLimit.load(std::memory_order_relaxed); }
  
bool isPreventPowerThrottlingEnabled() const noexcept { return preventPowerThrottlingEnabled.load(std::memory_order_relaxed); }

  
void setPreventPowerThrottling(bool prevent) noexcept {
    preventPowerThrottlingEnabled.store(prevent, std::memory_order_release);
    dspTuningGen.fetch_add(1, std::memory_order_acq_rel);
  }

  
static void applyThreadHighQoS(bool disableEcoQoS) noexcept;
void applyBackgroundThreadTuning() const noexcept;
int getNumSlots() const { return (int)slots.size(); }
  
RackSlot *getSlot(int index) { return slots[index].get(); }

  
int getNumAuxReturns() const { return (int)auxReturns.size(); }
  
RackSlot *getAuxReturn(int index) { return auxReturns[index].get(); }

  
void loadScene(int index);
int getNumScenes() const {
    juce::ScopedLock sl(scenesLock);
    return (int)scenes.size();
  }
  
juce::String getSceneName(int index) const {
    juce::ScopedLock sl(scenesLock);
    if (index < 0 || index >= (int)scenes.size())
      return {};
    return scenes[index].name;
  }
  
int getCurrentSceneIndex() const {
    juce::ScopedLock sl(scenesLock);
    return currentSceneIndex;
  }
  
std::vector<juce::String> getSceneNamesSnapshot(int &outCurrentIndex) const;
// Per-scene MIDI trigger accessors
  int getSceneMidiPC(int index) const {
    juce::ScopedLock sl(scenesLock);
    if (index >= 0 && index < (int)scenes.size())
      return scenes[index].midiProgramChange;
    return -1;
  }
  
int getSceneMidiChannel(int index) const {
    juce::ScopedLock sl(scenesLock);
    if (index >= 0 && index < (int)scenes.size())
      return scenes[index].midiChannel;
    return 0;
  }
  
void setSceneMidiTrigger(int index, int pc, int channel);
void clearSceneMidiTrigger(int index);
// Returns the scene index that has been assigned the given PC + channel,
  // or -1 if none found. channel 0 = match any channel.
  int findSceneForProgram(int pc, int channel) const;
void saveCurrentStateToScene(int index);
void renameScene(int index, const juce::String &newName);
juce::uint32 getSceneColor(int index) const {
    juce::ScopedLock sl(scenesLock);
    if (index >= 0 && index < (int)scenes.size())
      return scenes[index].colorArgb;
    return 0;
  }
void setSceneColor(int index, juce::uint32 argb);
void createNewScene(const juce::String &name);

std::vector<Fanfare::OnLoadMidiAction> getSongOnLoadMidi() const {
  juce::ScopedLock sl(scenesLock);
  return songOnLoadMidi;
}
void setSongOnLoadMidi(std::vector<Fanfare::OnLoadMidiAction> actions) {
  juce::ScopedLock sl(scenesLock);
  songOnLoadMidi = std::move(actions);
}
std::vector<Fanfare::OnLoadMidiAction> getSceneOnLoadMidi(int index) const {
  juce::ScopedLock sl(scenesLock);
  if (index >= 0 && index < (int)scenes.size())
    return scenes[(size_t)index].onLoadMidi;
  return {};
}
void setSceneOnLoadMidi(int index, std::vector<Fanfare::OnLoadMidiAction> actions) {
  juce::ScopedLock sl(scenesLock);
  if (index >= 0 && index < (int)scenes.size())
    scenes[(size_t)index].onLoadMidi = std::move(actions);
}
void fireOnLoadMidiActions(const std::vector<Fanfare::OnLoadMidiAction> &actions);
void fireSongOnLoadMidi();
void deleteScene(int index);
// Lock-free, zero-allocation slot DSP execution used by both Sequential and
  // Parallel Work-Sharing paths (eliminates juce::ThreadPool job->pool reuse races).
  void executeSlotDsp(int slotIdx, const float *const *rawInput,
                      int numInputChannels, bool seedOnly,
                      int activeSamples = -1) noexcept;
void prepareToPlay(int samplesPerBlockExpected, double sampleRate);
struct ScanResults {
    std::vector<PluginInfo> newPlugins;
    std::vector<PluginInfo> missingPlugins;
  };
std::function<void(ScanResults)> onScanFinished;
void scanForPlugins();
void applyScanResults(const std::vector<PluginInfo> &toAdd,
                        const std::vector<PluginInfo> &toRemove);
void savePluginList();
bool hasEverScannedPlugins() const { return hasSavedPluginList; }
juce::Array<juce::File> getCustomPluginDirectories() const;
void setCustomPluginDirectories(const juce::Array<juce::File> &dirs);
void addCustomPluginDirectory(const juce::File &dir);
void removeCustomPluginDirectory(const juce::File &dir);
juce::Array<juce::File> getAllPluginSearchDirectories() const;
bool isPluginEnabled(int index) const;
void setPluginEnabled(int index, bool enabled);
void setAllPluginsEnabled(bool enabled);
bool isPluginQuarantined(int index) const;
juce::String getPluginQuarantineReason(int index) const;
bool isPluginPathQuarantined(const juce::String &rawPath) const;
void quarantinePluginByPath(const juce::String &rawPath,
                            const juce::String &displayName,
                            const juce::String &reason);
std::vector<Fanfare::PluginQuarantine::CrashedPluginRecord> consumeStartupQuarantinedPlugins();
juce::String getAvailablePluginManufacturer(int index) const;
int addOrFindPluginByFile(const juce::File &file);

  
void loadPluginList();
void processAudio(const float *const *inputData, int numInputs,
                    float *const *outputData, int numOutputs, int numSamples,
                    juce::MidiBuffer &midi,
                    const juce::MidiBuffer *perDeviceMidi = nullptr,
                    int numDeviceMidi = 0) {
    juce::ScopedNoDenormals noDenormals;
    FanfareLog::t_isRealtimeAudioThread = true;
    FanfareLog::g_audioThreadId.store(FanfareLog::getCurrentThreadId(), std::memory_order_relaxed);

    // CRITICAL: Clear hardware output buffers unconditionally first to prevent feedback
    for (int i = 0; i < numOutputs; ++i)
      if (outputData[i])
        juce::FloatVectorOperations::clear(outputData[i], numSamples);

    // Dekker quiet-window pair (part 1): bail out BEFORE setting isInProcessAudio
    // if a rig/slot transition is active so ScopedAudioQuietWindow never starves.
    if (isApplyingRig.load(std::memory_order_seq_cst))
      return;

    isInProcessAudio.store(true, std::memory_order_seq_cst);
    struct ProcessAudioScope {
      std::atomic<bool> &flag;
      ~ProcessAudioScope() { flag.store(false, std::memory_order_seq_cst); }
    } activeAudioScope{isInProcessAudio};

    // Dekker quiet-window pair (part 2): re-check after publishing isInProcessAudio.
    if (isApplyingRig.load(std::memory_order_seq_cst))
      return;

#if FANFARE_ENABLE_STRESS_TEST
    // Inject stress test MIDI if active (dev/test builds only)
    if (stressTestActive.load()) {
        double sr = currentSampleRate;
        if (sr > 0.0) {
            double samplesPerTrigger = 2048.0;
            stressTestPhase += numSamples;
            if (stressTestPhase >= samplesPerTrigger) {
                stressTestPhase = std::fmod(stressTestPhase, samplesPerTrigger);
                for (int c = 0; c < FanfareConstants::kNumSlots; ++c) {
                    if (stressTestLastNote[c] >= 0) {
                        midi.addEvent(juce::MidiMessage::noteOff(1, stressTestLastNote[c]), 0);
                        stressTestLastNote[c] = -1;
                    }
                }
                static std::mt19937 stressRng(1337);
                std::uniform_int_distribution<int> noteDist(48, 84);
                std::uniform_int_distribution<int> velDist(60, 127);
                for (int c = 0; c < 6; ++c) {
                    int note = noteDist(stressRng);
                    int vel = velDist(stressRng);
                    midi.addEvent(juce::MidiMessage::noteOn(1, note, (juce::uint8)vel), 0);
                    stressTestLastNote[c] = note;
                }
            }
        }
    }
#endif

    const bool isSwitching = false;

    fohBus.clear(0, numSamples);
    iemBus.clear(0, numSamples);

    if (slotMidiBuffers.size() != slots.size()) {
      // Pre-allocated in prepareToPlay(). A mismatch means prepareToPlay()
      // wasn't called for this rack — never allocate on the audio thread.
      audioUnderrunFlag.store(true);
      return; // hardware outputs + buses already cleared above
    }

    // Guard BOTH sequential and parallel paths BEFORE touching slotMidiBuffers
    // or scratchBuffers if an earlier block wedged a DSP helper: never write to
    // buffers an in-flight worker may still be reading/writing.
    if (engineWedged.load(std::memory_order_acquire)) {
      if (dspInFlightWorkers.load(std::memory_order_acquire) != 0) {
        const int numActiveSlots = juce::jmin((int)slots.size(), FanfareConstants::kNumSlots);
        savePendingIncomingNoteOffsForRecovery(midi, numActiveSlots);
        audioUnderrunFlag.store(true, std::memory_order_relaxed);
        aux1Bus.clear(0, numSamples);
        aux2Bus.clear(0, numSamples);
        return;
      }
      engineWedged.store(false, std::memory_order_release);
    }

    for (size_t i = 0; i < slotMidiBuffers.size(); ++i) {
      slotMidiBuffers[i].clear();
      if (i < (size_t)FanfareConstants::kNumSlots &&
          !pendingRecoveryMidi[i].isEmpty()) {
        slotMidiBuffers[i].addEvents(pendingRecoveryMidi[i], 0, -1, 0);
        pendingRecoveryMidi[i].clear();
      }
    }

    // Panic Button Trigger
    if (panicTriggered.exchange(false)) {
      for (int i = 0; i < FanfareConstants::kNumSlots; ++i) {
        slotActiveNotesLo[i] = 0;
        slotActiveNotesHi[i] = 0;
        pendingRecoveryMidi[i].clear();
      }
      for (auto &slot : slots) {
        if (slot) {
          // PANIC drops Patch Remain too: forget every held note and pedal, and
          // end any drain now rather than letting a tail ring on.
          slot->getPatchRemain().clearAll();
          slot->getPatchRemain().setReleaseRescue(false);
          slot->getPatchRemain().cancelDrain();
          if (slot->getArpeggiator().enabled.load(std::memory_order_relaxed))
            slot->getArpeggiator().reset();
          if (slot->getHarmonizer().enabled.load(std::memory_order_relaxed))
            slot->getHarmonizer().reset();
          if (slot->getSampler().enabled.load(std::memory_order_relaxed))
            slot->getSampler().reset();
          for (int c = 0; c < 3; ++c) {
            if (slot->isChainSlotSynth(c) ||
                (c == 0 && slot->getSynth(0).enabled.load(std::memory_order_relaxed))) {
              slot->getSynth(c).allNotesOff();
            }
            if (slot->isChainSlotFm(c) ||
                (c == 0 && slot->getFmSynth(0).enabled.load(std::memory_order_relaxed))) {
              slot->getFmSynth(c).panicNow();
            }
            if (slot->isChainSlotB3(c) ||
                (c == 0 && slot->getB3Organ(0).enabled.load(std::memory_order_relaxed))) {
              slot->getB3Organ(c).requestPanic();
            }
            if (slot->isChainSlotEp(c) ||
                (c == 0 && slot->getEpPiano(0).enabled.load(std::memory_order_relaxed))) {
              slot->getEpPiano(c).requestPanic();
            }
          }
        }
      }
      for (size_t i = 0; i < slots.size() && i < slotMidiBuffers.size(); ++i) {
        if (slots[i] && slots[i]->hasActivePlugins()) {
          auto &smb = slotMidiBuffers[i];
          for (int ch = 1; ch <= 16; ++ch) {
            smb.addEvent(juce::MidiMessage::allNotesOff(ch), 0);
            smb.addEvent(juce::MidiMessage::allSoundOff(ch), 0);
            smb.addEvent(juce::MidiMessage::controllerEvent(ch, 64, 0), 0); // Sustain Off
            smb.addEvent(juce::MidiMessage::allControllersOff(ch), 0);
          }
        }
      }
    }

    int globalChan = defaultMidiChannel.load();
    // Per-slot MIDI channel routing. Replaces the legacy hard "channel 1 only"
    // filter. effective channel = per-slot override (>=0) else global default.
    // 0 means Omni. A message routes to a slot when either side is Omni or the
    // channels match. Default (global=1) preserves the previous behaviour.
    auto slotAcceptsChannel = [this, globalChan](size_t i, int msgChannel) {
      int overrideCh = slots[i]->getMidiChannelOverride();
      if (overrideCh == -2)
        return false;
      int effective = (overrideCh >= 0) ? overrideCh : globalChan;
      if (effective == 0)
        return true; // slot is Omni
      if (msgChannel == 0)
        return true; // message is Omni
      return msgChannel == effective;
    };

    if (!isSwitching) {
      const int pcMode = programChangeMode.load(std::memory_order_relaxed);
      auto routeMsgToSlot = [&](size_t i, const juce::MidiMessage &msg, int pos,
                                int msgChannel, bool allowNoteOffRecovery,
                                uint32_t deviceBit, bool sustainOnly = false) {
        if (sustainOnly) {
          if (msg.isController() && msg.getControllerNumber() == 64 &&
              slots[i]->isCCAllowed(64)) {
            auto &patchRemain = slots[i]->getPatchRemain();
            if (msg.getControllerValue() >= 64) {
              if (!slots[i]->isBypassed()) {
                patchRemain.updateSustainForDevice(deviceBit, true);
                slotMidiBuffers[i].addEvent(msg, pos);
              }
            } else {
              const bool wasHeld = patchRemain.isSustainHeld();
              const bool allReleased = patchRemain.updateSustainForDevice(deviceBit, false);
              if (allReleased && (wasHeld || !slots[i]->isBypassed()))
                slotMidiBuffers[i].addEvent(msg, pos);
            }
          }
          return;
        }
        if (msg.isProgramChange()) {
          if (pcMode == PcForwardToPlugins && slotAcceptsChannel(i, msgChannel))
            slotMidiBuffers[i].addEvent(msg, pos);
          return;
        }
        if (msg.isNoteOn() || msg.isNoteOff()) {
          const int noteNum = msg.getNoteNumber();
          const bool isNoteOnMsg = msg.isNoteOn() && msg.getVelocity() > 0;
          if (!isNoteOnMsg) {
            // Patch Remain: a note this strip is already sounding is released at
            // the pitch it was opened at, even if the new scene changed the
            // transpose, key range, channel or devices, or muted the strip.
            int sentPitch = noteNum;
            if (slots[i]->getPatchRemain().consumeActiveNote(noteNum, sentPitch)) {
              setSlotNoteActive((int)i, noteNum, false);
              slotMidiBuffers[i].addEvent(
                  juce::MidiMessage::noteOff(msg.getChannel(), sentPitch,
                                             msg.getVelocity()),
                  pos);
              return;
            }
          }
          // New notes only reach strips that are actually playing, so a muted or
          // Patch-Remain draining strip is never opened any further.
          const bool slotMatches = !slots[i]->isBypassed() &&
                                   slotAcceptsChannel(i, msgChannel) &&
                                   slots[i]->isNoteInRange(noteNum);
          const bool wasActive =
              allowNoteOffRecovery && !isNoteOnMsg && isSlotNoteActive((int)i, noteNum);
          if (slotMatches || wasActive) {
            setSlotNoteActive((int)i, noteNum, isNoteOnMsg);
            const int transposeSemis = juce::jlimit(-48, 48, slots[i]->getTransposeSemis());
            const int transposed = juce::jlimit(0, 127, noteNum + transposeSemis);
            if (isNoteOnMsg) {
              const int displacedPitch =
                  slots[i]->getPatchRemain().recordActiveNote(noteNum, transposed);
              if (displacedPitch != Fanfare::SlotPatchRemain::kNoPitch) {
                slotMidiBuffers[i].addEvent(
                    juce::MidiMessage::noteOff(msg.getChannel(), displacedPitch), pos);
              }
            }
            if (transposed != noteNum) {
              auto transposedMsg = isNoteOnMsg
                  ? juce::MidiMessage::noteOn(msg.getChannel(), transposed,
                                              msg.getVelocity())
                  : juce::MidiMessage::noteOff(msg.getChannel(), transposed,
                                               msg.getVelocity());
              slotMidiBuffers[i].addEvent(transposedMsg, pos);
            } else {
              slotMidiBuffers[i].addEvent(msg, pos);
            }
          }
        } else if (msg.isAftertouch() || msg.isPitchWheel()) {
          if (slotAcceptsChannel(i, msgChannel))
            slotMidiBuffers[i].addEvent(msg, pos);
        } else if (msg.isController()) {
          const int ccNum = msg.getControllerNumber();
          const bool routed =
              slotAcceptsChannel(i, msgChannel) && slots[i]->isCCAllowed(ccNum);
          auto &patchRemain = slots[i]->getPatchRemain();
          if (ccNum == 64) {
            // Sustain is tracked per strip with multi-device OR-merging so lifting
            // one pedal never drops a chord held by another, and pedal-up always
            // reaches a draining strip whatever the new scene did to routing.
            // Pedal-down is gated on !isBypassed() so pedaling a new live strip
            // cannot re-latch sustain onto a muted/draining strip.
            if (msg.getControllerValue() >= 64) {
              if (!slots[i]->isBypassed() && routed) {
                patchRemain.updateSustainForDevice(deviceBit, true);
                slotMidiBuffers[i].addEvent(msg, pos);
              }
            } else {
              const bool wasHeld = patchRemain.isSustainHeld();
              const bool allReleased = patchRemain.updateSustainForDevice(deviceBit, false);
              if (allReleased && (wasHeld || routed))
                slotMidiBuffers[i].addEvent(msg, pos);
            }
          } else if (routed) {
            slotMidiBuffers[i].addEvent(msg, pos);
          }
        }
      };

      // Pass 1: merged "All MIDI Inputs" stream -> slots with kAllMidiDevicesMask.
      // Device-filtered slots are handled exclusively in Pass 2 so a NoteOff on
      // Keyboard B never cuts off a held note on Keyboard A (nor duplicates NoteOffs).
      // The one exception is a rescue: a strip whose input devices a scene just
      // changed still has to hear the releases for the notes it was holding, and
      // those now arrive on a stream it no longer listens to. Only releases are
      // rescued, so note-ons keep the per-device isolation.
      const bool hasPerDeviceStreams = (perDeviceMidi != nullptr && numDeviceMidi > 0);
      for (const auto metadata : midi) {
        const auto msg = metadata.getMessage();
        const int pos = metadata.samplePosition;
        const int msgChannel = msg.getChannel();
        const bool isSustainMsg =
            msg.isController() && msg.getControllerNumber() == 64;
        const bool isRelease =
            msg.isNoteOff() || (msg.isNoteOn() && msg.getVelocity() == 0) ||
            (isSustainMsg && msg.getControllerValue() < 64);
        for (size_t i = 0; i < slots.size(); ++i) {
          if (slots[i]->getMidiInputDeviceMask() == RackSlot::kAllMidiDevicesMask) {
            // When per-device streams exist, route CC64 in Pass 2 so each device
            // gets its own sustain OR-merge bit; still route everything else here.
            if (!(hasPerDeviceStreams && isSustainMsg)) {
              routeMsgToSlot(i, msg, pos, msgChannel, true,
                             Fanfare::SlotPatchRemain::kMergedDeviceBit, false);
            }
          } else if (isRelease && slots[i]->getPatchRemain().isReleaseRescue()) {
            routeMsgToSlot(i, msg, pos, msgChannel, true,
                           Fanfare::SlotPatchRemain::kMergedDeviceBit, false);
          } else if (!hasPerDeviceStreams && isSustainMsg &&
                     slots[i]->isSharedSustainEnabled()) {
            routeMsgToSlot(i, msg, pos, msgChannel, false,
                           Fanfare::SlotPatchRemain::kMergedDeviceBit, true);
          }
        }
      }

      // Pass 2: per-device streams -> slots with that device bit enabled, plus
      // CC64 sustain for "All MIDI Inputs" slots (per-device OR-merge) and any
      // device-filtered slot with "Accept sustain from any keyboard" enabled.
      if (hasPerDeviceStreams) {
        const int devCount = juce::jmin(numDeviceMidi, 31);
        for (int d = 0; d < devCount; ++d) {
          if (perDeviceMidi[d].isEmpty())
            continue;
          const uint32_t devBit = (1u << d);
          for (const auto metadata : perDeviceMidi[d]) {
            const auto msg = metadata.getMessage();
            const int pos = metadata.samplePosition;
            const int msgChannel = msg.getChannel();
            const bool isSustainMsg =
                msg.isController() && msg.getControllerNumber() == 64;
            for (size_t i = 0; i < slots.size(); ++i) {
              const uint32_t mask = slots[i]->getMidiInputDeviceMask();
              if (mask == RackSlot::kAllMidiDevicesMask) {
                if (isSustainMsg)
                  routeMsgToSlot(i, msg, pos, msgChannel, false, devBit, false);
              } else if ((mask & devBit) != 0u) {
                routeMsgToSlot(i, msg, pos, msgChannel, false, devBit, false);
              } else if (isSustainMsg && slots[i]->isSharedSustainEnabled()) {
                routeMsgToSlot(i, msg, pos, msgChannel, false, devBit, true);
              }
            }
          }
        }
      }

      // A rescue is only needed while the strip is still holding something.
      for (auto &slot : slots) {
        auto &patchRemain = slot->getPatchRemain();
        if (patchRemain.isReleaseRescue() && !patchRemain.hasActiveNotes() &&
            !patchRemain.isSustainHeld())
          patchRemain.setReleaseRescue(false);
      }
    }

    // Ensure scratch buffers are sized correctly. These are pre-allocated in
    // prepareToPlay(); on a shape/block-size mismatch we bail to silence rather
    // than allocate (priority inversion / dropout on the audio thread).
    size_t totalBuffers = slots.size() + auxReturns.size();
    if (scratchBuffers.size() < totalBuffers) {
      audioUnderrunFlag.store(true);
      return;
    }

    for (size_t i = 0; i < totalBuffers; ++i) {
      if (scratchBuffers[i].getNumChannels() < 2 ||
          scratchBuffers[i].getNumSamples() < numSamples) {
        audioUnderrunFlag.store(true);
        return; // block-size mismatch; never reallocate on the audio thread
      }
      const int chToClear = juce::jmin(2, scratchBuffers[i].getNumChannels());
      for (int ch = 0; ch < chToClear; ++ch)
        scratchBuffers[i].clear(ch, 0, numSamples);
    }

    // Precompute subgroup target flags in O(N) on stack
    const int numActiveSlots = juce::jmin((int)slots.size(), FanfareConstants::kNumSlots);
    bool isSubgroupTgt[FanfareConstants::kNumSlots] = {};
    for (int i = 0; i < numActiveSlots; ++i) {
      if (slots[i]->isSubgroupTarget()) {
        int tgt = slots[i]->getOutputTarget();
        if (tgt >= 0 && tgt < numActiveSlots && tgt > i)
          isSubgroupTgt[tgt] = true;
      }
    }

    // Solo (a listening tool, never saved). While any non-muted strip is
    // soloed, only soloed strips reach the buses, plus two group rules so
    // soloing behaves the way it does on a console:
    //  - a soloed group lets its members through ("listen to everything
    //    routed through this group"), and
    //  - a group that an audible member feeds stays audible, so soloing one
    //    channel of a group is not swallowed by its parent.
    // Every strip keeps processing; only the sums are gated, so un-soloing is
    // instant and nothing sticks. Direct hardware outs are deliberately
    // untouched: they are feeds to hardware, not part of the mix.
    bool anySolo = false;
    for (int i = 0; i < numActiveSlots; ++i)
      if (slots[i]->isSoloed() && !slots[i]->isBypassed())
        anySolo = true;

    // audible[i]: strip i's output may leave the strip toward the buses. A
    // muted strip is never audible, and nothing else is pre-set, so a muted
    // group cannot vouch for its members.
    bool audible[FanfareConstants::kNumSlots] = {};
    if (!anySolo) {
      for (int i = 0; i < numActiveSlots; ++i)
        // no solo anywhere: only mute applies, plus any strip still finishing
        // the notes it was holding when a scene muted it (Patch Remain)
        audible[i] = slots[i]->isAudioActive();
    } else {
      // A group sits above its members (target > i), so a top-down pass has
      // the group's answer ready before each member asks for it.
      for (int i = numActiveSlots - 1; i >= 0; --i) {
        if (slots[i]->isBypassed())
          continue;
        audible[i] = slots[i]->isSoloed();
        const int tgt = slots[i]->getOutputTarget();
        if (!audible[i] && slots[i]->isSubgroupTarget() && tgt > i && tgt < numActiveSlots)
          audible[i] = audible[tgt];
      }
      for (int i = 0; i < numActiveSlots; ++i) {
        const int tgt = slots[i]->getOutputTarget();
        if (audible[i] && slots[i]->isSubgroupTarget() && tgt > i && tgt < numActiveSlots &&
            !slots[tgt]->isBypassed())
          audible[tgt] = true;
      }
    }
    for (int i = 0; i < numActiveSlots; ++i) {
      const bool cut = !audible[i] && !slots[i]->isBypassed();
      if (slots[i]->isSoloCut() != cut) // written only on a change: the UI polls it
        slots[i]->setSoloCut(cut);
    }

    int numDspCandidates = 0;
    for (int i = 0; i < numActiveSlots; ++i) {
      if (!isSubgroupTgt[i] && slots[i]->hasActivePlugins() && slots[i]->isAudioActive())
        ++numDspCandidates;
    }

#ifdef _WIN32
    const int maxHelpers = activeDspHelperLimit.load(std::memory_order_relaxed);
#else
    const int maxHelpers = 0;
#endif

    // Process sequentially inline directly on the audio thread if parallel is disabled,
    // no helper cores are assigned, or <= 1 non-target slot has active plugins.
    if (!parallelProcessingEnabled.load(std::memory_order_relaxed) ||
        maxHelpers <= 0 || numDspCandidates <= 1) {
      aux1Bus.clear(0, numSamples);
      aux2Bus.clear(0, numSamples);
      for (int i = 0; i < numActiveSlots; ++i) {
        executeSlotDsp(i, inputData, numInputs, false, numSamples);
        if (!audible[i])
          continue;

        int target = slots[i]->getOutputTarget();
        if (slots[i]->isSubgroupTarget() && target < numActiveSlots && target > i) {
          slots[i]->sumToSubgroup(scratchBuffers[i], scratchBuffers[target], aux1Bus, aux2Bus, numSamples);
          slots[i]->sumToIemBus(scratchBuffers[i], iemBus, numSamples);
        } else if (isSubgroupTgt[i]) {
          slots[i]->sumToFohBusOnly(scratchBuffers[i], fohBus, aux1Bus, aux2Bus, numSamples);
        } else {
          slots[i]->sumToBuses(scratchBuffers[i], fohBus, iemBus, aux1Bus, aux2Bus, numSamples);
        }
      }
    } else {
      // Lock-Free Work-Sharing Parallel Engine:
      // Persistent Priority-15 DSP helpers + the Priority-24 ASIO Audio Thread
      // pull active plugin slots together via atomic fetch_add(1). Zero locks,
      // zero allocations, zero juce::ThreadPool job->pool reuse races, and if a
      // helper wake is ever delayed by Windows, the Priority-24 ASIO thread
      // renders the remaining slots itself without stalling!
      int numDspJobs = 0;
      for (int i = 0; i < numActiveSlots; ++i) {
        const bool isTgt = isSubgroupTgt[i];
        const bool hasDsp = slots[i]->hasActivePlugins() && slots[i]->isAudioActive();
        if (hasDsp && !isTgt) {
          dspSlotQueue[numDspJobs++] = i;
        } else {
          // Seed subgroup targets (hardware input only) and process idle/input-only slots inline
          executeSlotDsp(i, inputData, numInputs, isTgt, numSamples);
        }
      }

      // Publish work queue (`dspJobCount` transitions 0 -> numDspJobs as the seq_cst gate)
      dspRawInput = inputData;
      dspNumInputs = numInputs;
      dspActiveSamples.store(numSamples, std::memory_order_relaxed);
      dspNextJobIdx.store(0, std::memory_order_release);
      dspJobCount.store(numDspJobs, std::memory_order_seq_cst);

#ifdef _WIN32
      const int helpersToWake = juce::jmin(maxHelpers, juce::jmin(kMaxDspHelpers, numDspJobs - 1));
      for (int h = 0; h < helpersToWake; ++h) {
        if (dspWorkerWakeEvents[h] != nullptr)
          SetEvent(dspWorkerWakeEvents[h]);
      }
#endif

      // Audio Thread acts as Worker #0 at MMCSS Pro Audio Priority 24
      for (;;) {
        const int qIdx = dspNextJobIdx.fetch_add(1, std::memory_order_acq_rel);
        if (qIdx >= numDspJobs)
          break;
        executeSlotDsp(dspSlotQueue[qIdx], inputData, numInputs, false, numSamples);
      }

      // Close queue gate before checking in-flight helper count (Dekker seq_cst pair)
      dspJobCount.store(0, std::memory_order_seq_cst);

      bool timedOut = false;
      if (dspInFlightWorkers.load(std::memory_order_seq_cst) != 0) {
        const double sr = (currentSampleRate > 0.0) ? currentSampleRate : 48000.0;
        const double expectedBlockSec = (double)juce::jmax(32, numSamples) / sr;
        const double maxWaitSec = juce::jlimit(0.012, 0.030, expectedBlockSec * 4.5);
        const juce::int64 deadlineTicks =
            juce::Time::getHighResolutionTicks() +
            juce::Time::secondsToHighResolutionTicks(maxWaitSec);
        long long spinCount = 0;
        while (dspInFlightWorkers.load(std::memory_order_acquire) != 0) {
          ++spinCount;
          if ((spinCount & 0x3F) == 0 &&
              juce::Time::getHighResolutionTicks() >= deadlineTicks) {
            timedOut = true;
            break;
          }
#if defined(_MSC_VER) || defined(__INTEL_COMPILER)
          _mm_pause();
#elif defined(__x86_64__) || defined(__i386__)
          asm volatile("pause" ::: "memory");
#elif defined(__arm__) || defined(__aarch64__)
          asm volatile("yield" ::: "memory");
#endif
          if ((spinCount & 0x3FF) == 0) {
#ifdef _WIN32
            SwitchToThread();
#else
            std::this_thread::yield();
#endif
          }
        }
      }

      if (timedOut) {
        savePendingIncomingNoteOffsForRecovery(midi, numActiveSlots);
        engineWedged.store(true, std::memory_order_release);
        audioUnderrunFlag.store(true, std::memory_order_relaxed);
        int timeouts = consecutiveParallelTimeouts.fetch_add(1, std::memory_order_relaxed) + 1;
        if (timeouts >= 3) {
          parallelProcessingEnabled.store(false, std::memory_order_release);
          recordFlightEvent(-1, "WARN: 3 consecutive parallel DSP timeouts -> fallback to sequential mode");
        } else {
          recordFlightEvent(-1, "WARN: Parallel DSP worker timeout");
        }
        fohBus.clear(0, numSamples);
        iemBus.clear(0, numSamples);
        aux1Bus.clear(0, numSamples);
        aux2Bus.clear(0, numSamples);
        return;
      } else {
        consecutiveParallelTimeouts.store(0, std::memory_order_relaxed);
        // Step 1: Accumulate subgroup sends and IEM mixes
        aux1Bus.clear(0, numSamples);
        aux2Bus.clear(0, numSamples);
        for (int i = 0; i < numActiveSlots; ++i) {
          if (!audible[i])
            continue;
          int target = slots[i]->getOutputTarget();
          if (slots[i]->isSubgroupTarget() && target < numActiveSlots && target > i) {
            slots[i]->sumToSubgroup(scratchBuffers[i], scratchBuffers[target], aux1Bus, aux2Bus, numSamples);
            slots[i]->sumToIemBus(scratchBuffers[i], iemBus, numSamples);
          }
        }

        // Step 2: Process DSP chain for subgroup target slots on accumulated subgroup audio
        for (int i = 0; i < numActiveSlots; ++i) {
          if (isSubgroupTgt[i]) {
            juce::AudioBuffer<float> subView(
                scratchBuffers[i].getArrayOfWritePointers(),
                scratchBuffers[i].getNumChannels(), numSamples);
            slots[i]->processBlock(subView, slotMidiBuffers[i]);
          }
        }

        // Step 3: Sum to buses (subgroup targets sum to FOH only to avoid IEM double-feeding)
        for (int i = 0; i < numActiveSlots; ++i) {
          if (!audible[i])
            continue;
          int target = slots[i]->getOutputTarget();
          if (slots[i]->isSubgroupTarget() && target < numActiveSlots && target > i)
            continue;
          if (isSubgroupTgt[i]) {
            slots[i]->sumToFohBusOnly(scratchBuffers[i], fohBus, aux1Bus, aux2Bus, numSamples);
          } else {
            slots[i]->sumToBuses(scratchBuffers[i], fohBus, iemBus, aux1Bus, aux2Bus, numSamples);
          }
        }
      }
    }

    // Patch Remain: a strip a scene muted keeps rendering until the notes it is
    // holding are released and its tail has decayed. Both engine paths have
    // finished writing scratchBuffers at this point, so the block peak of each
    // draining strip is final. Audio thread only — fixed-size state, no locks.
    for (int i = 0; i < numActiveSlots; ++i) {
      if (!slots[i]->isDraining())
        continue;
      const float blockPeak = scratchBuffers[i].getMagnitude(0, numSamples);
      slots[i]->getPatchRemain().updateDrainAfterBlock(blockPeak, numSamples,
                                                       currentSampleRate);
    }

    // --- Process Aux Returns ---
    // Aux returns should NOT feed back into the aux buses (feedback loop)
    // Use pre-allocated dummy buffers (cleared, not re-constructed)
    dummyAux1.clear(0, numSamples);
    dummyAux2.clear(0, numSamples);

    for (int i = 0; i < (int)auxReturns.size(); ++i) {
      auto &scratch = scratchBuffers[slots.size() + i];
      auto &bus = (i == 0) ? aux1Bus : aux2Bus;

      // Copy aux bus to return slot input
      for (int ch = 0; ch < 2; ++ch)
        scratch.copyFrom(ch, 0, bus, ch, 0, numSamples);

      juce::AudioBuffer<float> auxView(scratch.getArrayOfWritePointers(),
                                       scratch.getNumChannels(), numSamples);
      auxReturns[i]->processBlock(auxView, emptyMidiBuf);

      // Sum to main output buses only - NOT back to aux buses
      auxReturns[i]->sumToBuses(scratch, fohBus, iemBus, dummyAux1, dummyAux2, numSamples);
    }

    // --- Forward per-slot MIDI OUT to hardware devices ---
    // Each chain slot flagged as MIDI OUT captured its filtered/routed MIDI in
    // processBlock. Send it now (after the fork-join completes). The try-lock
    // means a device being opened on the message thread can never block (or
    // corrupt) the audio thread; on the rare miss we simply skip this block.
    {
      juce::SpinLock::ScopedTryLockType mol(midiOutputLock);
      if (mol.isLocked() && !midiOutputs.empty()) {
        for (int i = 0; i < (int)slots.size(); ++i) {
          auto *s = slots[i].get();
          for (int c = 0; c < RackSlot::kMaxChainSlots; ++c) {
            if (!s->isChainSlotMidiOut(c))
              continue;
            const auto &buf = s->getMidiOutChainBuffer(c);
            if (buf.isEmpty())
              continue;
            int devIdx = s->getChainSlotMidiOutDeviceIndex(c);
            if (devIdx >= 0 && devIdx < (int)midiOutputs.size() && midiOutputs[devIdx])
              midiOutputs[devIdx]->sendBlockOfMessagesNow(buf);
          }
        }

        // Advance host AudioPlayHead PPQ and emit MIDI Clock Out (24 PPQN)
        const double curBpm = juce::jlimit(30.0, 260.0, playHead.bpm.load(std::memory_order_relaxed));
        const double sr = currentSampleRate > 8000.0 ? currentSampleRate : 44100.0;
        const double ppqDelta = ((double)numSamples / sr) * (curBpm / 60.0);
        const double prevPpq = playHead.ppqPosition.load(std::memory_order_relaxed);
        playHead.ppqPosition.store(prevPpq + ppqDelta, std::memory_order_relaxed);

        if (midiClockOutEnabled.load(std::memory_order_relaxed)) {
          const int clkDev = midiClockOutDeviceIdx.load(std::memory_order_relaxed);
          if (clkDev >= 0 && clkDev < (int)midiOutputs.size() && midiOutputs[clkDev]) {
            clockOutScratch.clear();
            const double ticksPerSample = (curBpm / 60.0) * 24.0 / sr;
            double acc = midiClockOutPhase;
            for (int sIdx = 0; sIdx < numSamples; ++sIdx) {
              acc += ticksPerSample;
              if (acc >= 1.0) {
                acc -= 1.0;
                clockOutScratch.addEvent(juce::MidiMessage::midiClock(), sIdx);
              }
            }
            midiClockOutPhase = acc;
            if (!clockOutScratch.isEmpty())
              midiOutputs[clkDev]->sendBlockOfMessagesNow(clockOutScratch);
          }
        }
      }
    }

    // IEM Click / Count-In: routes strictly to iemBus on 4+ output interfaces,
    // and falls back to fohBus when the interface has no dedicated IEM output pair
    // (without doubling instrument channels).
    {
      const int iemOffCheck = iemOutputOffset.load(std::memory_order_acquire);
      const bool hasDedicatedIemOut =
          iemOffCheck >= 0 && iemOffCheck < numOutputs &&
          outputData[iemOffCheck] != nullptr;
      iemClick.processIntoIem(iemBus, numSamples,
                              hasDedicatedIemOut ? nullptr : &fohBus);
    }

    // Backing Track Engine: route any split-stereo Click/Cue or Count-In
    // strictly into iemBus (never FOH).
    for (int i = 0; i < numActiveSlots; ++i) {
      if (slots[i] != nullptr)
        slots[i]->getMp3Player().copySplitIemTo(iemBus, numSamples);
    }

    // --- Master FX Processing ---
    // Apply Master Fader Levels BEFORE FX (or typically after sums, but before
    // output)
    fohBus.applyGain(0, numSamples, fohMasterLevel);
    iemBus.applyGain(0, numSamples, iemMasterLevel);

    {
      juce::SpinLock::ScopedTryLockType mfl(masterFxLock);
      if (mfl.isLocked()) {
        auto runMasterFx = [&](juce::AudioPluginInstance &plug, juce::AudioBuffer<float> &busView, const char *ctx) -> bool {
          const int busCh = busView.getNumChannels();
          const int reqCh = juce::jmax(busCh, juce::jmax(plug.getTotalNumInputChannels(),
                                                         plug.getTotalNumOutputChannels()));
          if (reqCh > busCh) {
            if (masterFxScratch.getNumChannels() < reqCh || masterFxScratch.getNumSamples() < numSamples)
              masterFxScratch.setSize(reqCh, numSamples, false, false, true);
            juce::AudioBuffer<float> wideView(masterFxScratch.getArrayOfWritePointers(), reqCh, numSamples);
            for (int ch = 0; ch < busCh; ++ch)
              wideView.copyFrom(ch, 0, busView, ch, 0, numSamples);
            for (int ch = busCh; ch < reqCh; ++ch)
              wideView.clear(ch, 0, numSamples);
            bool ok = FanfareLog::safeExecutePluginCall([&]() {
              plug.processBlock(wideView, emptyMidiBuf);
            }, ctx, -1);
            if (ok) {
              for (int ch = 0; ch < busCh; ++ch)
                busView.copyFrom(ch, 0, wideView, ch, 0, numSamples);
            }
            return ok;
          }
          return FanfareLog::safeExecutePluginCall([&]() {
            plug.processBlock(busView, emptyMidiBuf);
          }, ctx, -1);
        };

        juce::AudioBuffer<float> fohView(fohBus.getArrayOfWritePointers(),
                                         fohBus.getNumChannels(), numSamples);
        for (size_t idx = 0; idx < fohPluginChain.size(); ++idx) {
          auto &plugin = fohPluginChain[idx];
          if (plugin && (idx >= 3 || !fohFxBypassed[idx].load(std::memory_order_relaxed))) {
            bool ok = runMasterFx(*plugin, fohView, "fohBus processBlock");
            if (!ok) {
              fohView.clear();
              if (idx < 3) {
                int errs = fohFxFaultCount[idx].fetch_add(1, std::memory_order_relaxed) + 1;
                if (errs >= FanfareConstants::kMaxPluginExceptionsBeforeBypass) {
                  fohFxBypassed[idx].store(true, std::memory_order_relaxed);
                  recordFlightEvent(-1, "ERROR: FOH Master FX faulted max consecutive times -> AUTO-BYPASSED");
                }
              }
            } else if (idx < 3) {
              fohFxFaultCount[idx].store(0, std::memory_order_relaxed);
            }
          }
        }
        juce::AudioBuffer<float> iemView(iemBus.getArrayOfWritePointers(),
                                         iemBus.getNumChannels(), numSamples);
        for (size_t idx = 0; idx < iemPluginChain.size(); ++idx) {
          auto &plugin = iemPluginChain[idx];
          if (plugin && (idx >= 3 || !iemFxBypassed[idx].load(std::memory_order_relaxed))) {
            bool ok = runMasterFx(*plugin, iemView, "iemBus processBlock");
            if (!ok) {
              iemView.clear();
              if (idx < 3) {
                int errs = iemFxFaultCount[idx].fetch_add(1, std::memory_order_relaxed) + 1;
                if (errs >= FanfareConstants::kMaxPluginExceptionsBeforeBypass) {
                  iemFxBypassed[idx].store(true, std::memory_order_relaxed);
                  recordFlightEvent(-1, "ERROR: IEM Master FX faulted max consecutive times -> AUTO-BYPASSED");
                }
              }
            } else if (idx < 3) {
              iemFxFaultCount[idx].store(0, std::memory_order_relaxed);
            }
          }
        }
      }
    }

    // --- Post-load mute + fade-in ---
    // Blue 3 and similar plugins dump internal buffer content (Lesie tails,
    // tonewheel state) for several seconds after state restoration. We hard-
    // mute for 1.5s to let those flush, then fade in over 0.5s.
    {
      int fadeRem = postLoadFadeRemaining.load();
      if (fadeRem > 0) {
        int fadeTotal = juce::jmax(1, postLoadFadeTotal.load());
        int fadeStart = fadeTotal / 4; // last 25% = fade-in phase

        if (fadeRem > fadeStart) {
          // Hard mute phase
          for (int ch = 0; ch < 2; ++ch) {
            if (ch < fohBus.getNumChannels())
              fohBus.clear(ch, 0, numSamples);
            if (ch < iemBus.getNumChannels())
              iemBus.clear(ch, 0, numSamples);
          }
        } else {
          // Linear fade-in phase (0 -> 1 over fadeStart samples)
          float startGain = 1.0f - (float)fadeRem / (float)fadeStart;
          int samplesNow = juce::jmin(numSamples, fadeRem);
          float endGain =
              1.0f - (float)(fadeRem - samplesNow) / (float)fadeStart;
          for (int ch = 0; ch < 2; ++ch) {
            if (ch < fohBus.getNumChannels())
              fohBus.applyGainRamp(ch, 0, samplesNow, startGain, endGain);
            if (ch < iemBus.getNumChannels())
              iemBus.applyGainRamp(ch, 0, samplesNow, startGain, endGain);
            if (samplesNow < numSamples) {
              if (ch < fohBus.getNumChannels())
                fohBus.applyGain(ch, samplesNow, numSamples - samplesNow,
                                 endGain);
              if (ch < iemBus.getNumChannels())
                iemBus.applyGain(ch, samplesNow, numSamples - samplesNow,
                                 endGain);
            }
          }
        }
        postLoadFadeRemaining.store(juce::jmax(0, fadeRem - numSamples));
      }
    }

    // --- Pre-DAC Hearing & Hardware Protection (NaN/Inf guard + zero-latency stereo-linked brickwall limiter) ---
    const auto fohPeaks = fohLimiter.processStereo(
        fohBus.getWritePointer(0),
        (fohBus.getNumChannels() > 1) ? fohBus.getWritePointer(1) : nullptr,
        numSamples);
    const auto iemPeaks = iemLimiter.processStereo(
        iemBus.getWritePointer(0),
        (iemBus.getNumChannels() > 1) ? iemBus.getWritePointer(1) : nullptr,
        numSamples);
    const float fL = fohPeaks.peakL;
    const float fR = fohPeaks.peakR;
    const float iL = iemPeaks.peakL;
    const float iR = iemPeaks.peakR;

    // --- Main Output WAV Recorder tap (post-master FOH, pre-playback mix) ---
    if (!isSwitching) {
      masterWavRecorder.recordBlock(
          fohBus.getReadPointer(0),
          fohBus.getNumChannels() > 1 ? fohBus.getReadPointer(1) : nullptr,
          numSamples);
      masterWavRecorder.mixPlaybackBlock(
          fohBus.getWritePointer(0),
          fohBus.getNumChannels() > 1 ? fohBus.getWritePointer(1) : nullptr,
          numSamples,
          iemBus.getWritePointer(0),
          iemBus.getNumChannels() > 1 ? iemBus.getWritePointer(1) : nullptr);
    }

    // --- Copy Buses to Hardware Outputs ---
    // Snapshot the atomic offsets ONCE per block: the setters can write from the
    // message thread, so reading them several times (bounds-check then index)
    // would be a check-then-use race that could index outputData out of bounds.
    const int fohOff = fohOutputOffset.load(std::memory_order_acquire);
    const int iemOff = iemOutputOffset.load(std::memory_order_acquire);

    if (!isSwitching) {
      // Route FOH to configured outputs (default: 1+2)
      if (fohOff >= 0 && fohOff < numOutputs && outputData[fohOff] != nullptr) {
        juce::FloatVectorOperations::copy(outputData[fohOff],
                                          fohBus.getReadPointer(0), numSamples);
        if (fohOff + 1 < numOutputs && outputData[fohOff + 1] != nullptr)
          juce::FloatVectorOperations::copy(outputData[fohOff + 1],
                                            fohBus.getReadPointer(1), numSamples);
      }

      // Route IEM to configured outputs (default: 3+4)
      if (iemOff >= 0 && iemOff < numOutputs && outputData[iemOff] != nullptr) {
        juce::FloatVectorOperations::copy(outputData[iemOff],
                                          iemBus.getReadPointer(0), numSamples);
        if (iemOff + 1 < numOutputs && outputData[iemOff + 1] != nullptr)
          juce::FloatVectorOperations::copy(outputData[iemOff + 1],
                                            iemBus.getReadPointer(1), numSamples);
      }

      // Route Direct Hardware Outputs from individual slots
      for (size_t i = 0; i < slots.size(); ++i) {
        if (slots[i]->isAudioActive() && slots[i]->isDirectHardwareOut()) {
          int dirCh = slots[i]->getDirectHardwareOutChannel();
          if (dirCh >= 0 && dirCh < numOutputs && outputData[dirCh] != nullptr) {
            float fohBase = slots[i]->getFohLevel();
            if (slots[i]->isDirectHardwareOutStereo()) {
              if (scratchBuffers[i].getNumChannels() > 0)
                juce::FloatVectorOperations::addWithMultiply(
                    outputData[dirCh], scratchBuffers[i].getReadPointer(0),
                    fohBase, numSamples);
              if (dirCh + 1 < numOutputs && outputData[dirCh + 1] != nullptr &&
                  scratchBuffers[i].getNumChannels() > 1) {
                juce::FloatVectorOperations::addWithMultiply(
                    outputData[dirCh + 1], scratchBuffers[i].getReadPointer(1),
                    fohBase, numSamples);
                Fanfare::MasterOutputLimiter::sanitizeBuffer(outputData[dirCh + 1], numSamples, directOutNanHold);
              }
            } else {
              // Mono direct out: sum L + R * 0.5f if 2 channels, or L if 1 channel
              if (scratchBuffers[i].getNumChannels() >= 2) {
                const float *l = scratchBuffers[i].getReadPointer(0);
                const float *r = scratchBuffers[i].getReadPointer(1);
                float *dst = outputData[dirCh];
                float gain = fohBase * 0.5f;
                for (int s = 0; s < numSamples; ++s) {
                  dst[s] += (l[s] + r[s]) * gain;
                }
              } else if (scratchBuffers[i].getNumChannels() == 1) {
                juce::FloatVectorOperations::addWithMultiply(
                    outputData[dirCh], scratchBuffers[i].getReadPointer(0),
                    fohBase, numSamples);
              }
            }
            Fanfare::MasterOutputLimiter::sanitizeBuffer(outputData[dirCh], numSamples, directOutNanHold);
          }
        }
      }
    }

    fohPeakL.store(fL);
    fohPeakR.store(fR);
    iemPeakL.store(iL);
    iemPeakR.store(iR);
  }

  
// --- Master FX Management ---
  void
  addPluginToMasterChain(bool isFoh,
                         std::unique_ptr<juce::AudioPluginInstance> plugin);
// --- Persistence (JSON / var) ---
  juce::String exportRigToJson();
void importRigFromJson(const juce::String &json) {
    auto rig = juce::JSON::parse(json);
    applyRig(rig);
  }

  
// Apply a parsed rig object to the live rack under the callback lock. This
  // is the shared implementation used by both the synchronous import path and
  // the async RigTransitioner (which has already pre-built plugins into the
  // staging cache, so this call stays fast).
  // Dekker-synchronized quiet window: pauses processAudio cleanly (which outputs
  // hardware silence and returns before touching engine buses/plugins) and waits
  // up to timeoutMs for any in-flight real-time audio block + DSP helpers.
  // Callers must check acquired() before mutating live plugins/buses.
  struct ScopedAudioQuietWindow {
    FanfareEngine &eng;
    bool owned = false;
    bool acquiredFlag = false;
    juce::int64 startTicks = 0;
    explicit ScopedAudioQuietWindow(FanfareEngine &e, int timeoutMs = 2000) : eng(e) {
      auto *selfId = juce::Thread::getCurrentThreadId();
      if (!eng.isApplyingRig.exchange(true, std::memory_order_seq_cst)) {
        owned = true;
        eng.quietWindowOwner.store(selfId, std::memory_order_release);
        startTicks = juce::Time::getHighResolutionTicks();
        bool timedOut = false;
        while (eng.isInProcessAudio.load(std::memory_order_seq_cst) ||
               eng.dspInFlightWorkers.load(std::memory_order_seq_cst) != 0) {
          const double elapsedMs =
              juce::Time::highResolutionTicksToSeconds(
                  juce::Time::getHighResolutionTicks() - startTicks) * 1000.0;
          if (elapsedMs >= (double)timeoutMs) {
            timedOut = true;
            break;
          }
          juce::Thread::sleep(1);
        }
        if (timedOut) {
          LOG_ERROR("ScopedAudioQuietWindow timed out waiting for wedged DSP helper; aborting unsafe mutation.");
          eng.quietWindowOwner.store(nullptr, std::memory_order_release);
          eng.isApplyingRig.store(false, std::memory_order_seq_cst);
          owned = false;
          acquiredFlag = false;
        } else {
          acquiredFlag = true;
        }
      } else if (eng.quietWindowOwner.load(std::memory_order_acquire) == selfId) {
        // Re-entrant entry from the same thread inside an active outer quiet window.
        acquiredFlag = true;
      }
    }
    bool acquired() const noexcept { return acquiredFlag; }
    ~ScopedAudioQuietWindow() {
      if (owned) {
        const juce::int64 endTicks = juce::Time::getHighResolutionTicks();
        eng.lastRigApplyEndTicks.store(endTicks, std::memory_order_release);
        eng.quietWindowOwner.store(nullptr, std::memory_order_release);
        eng.isApplyingRig.store(false, std::memory_order_seq_cst);
        const double elapsedMs =
            juce::Time::highResolutionTicksToSeconds(endTicks - startTicks) * 1000.0;
        eng.lastQuietWindowMs.store((float)elapsedMs, std::memory_order_relaxed);
        recordFlightEvent(-1, "TRACE: ScopedAudioQuietWindow exited");
      }
    }
  };
  float getLastQuietWindowMs() const noexcept {
    return lastQuietWindowMs.load(std::memory_order_relaxed);
  }
  std::function<void(juce::AudioPluginInstance *)> onBeforePluginDestroyed;

  void enqueueReapPlugin(std::unique_ptr<juce::AudioPluginInstance> p) {
    if (p) {
      if (onBeforePluginDestroyed)
        onBeforePluginDestroyed(p.get());
      pendingReapPlugins.push_back(std::move(p));
    }
  }
  void flushReapQueue() {
    std::vector<std::unique_ptr<juce::AudioPluginInstance>> toReap;
    toReap.swap(pendingReapPlugins);
    for (auto &p : toReap) {
      if (p) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(p.get());
        FanfareLog::safeExecutePluginCall([&]() {
          p->releaseResources();
          p.reset();
        }, "flushReapQueue releaseResources/reset");
      }
    }
  }
void applyRig(const juce::var &rig);
void performLegacyMigration();
Fanfare::Song getSongRepresentation(const juce::String& songName = "Current Rig");
void importRigFromSong(const Fanfare::Song& song) {
    juce::String json = Fanfare::RigSerializer::serializeSong(song);
    importRigFromJson(json);
  }

  
Fanfare::SongSlot exportSlot(int slotIdx);
void importSlot(int slotIdx, const Fanfare::SongSlot& songSlot);
// Apply a SongSlot preset directly (e.g. from drag-and-drop). Thread-safe:
  // takes the engine lock.
  void loadSlotPreset(int slotIdx, const Fanfare::SongSlot &songSlot) {
    importSlot(slotIdx, songSlot);
  }

  
void saveStripToFile(int slotIdx, const juce::File& file);
void saveMultiStripToFile(const std::vector<int>& slotIndices, const juce::File& file);
bool loadStripFromFile(int slotIdx, const juce::File& file, int* outLoadedCount = nullptr);
void saveRigToFile() {
    juce::File f = FanfareConstants::getAppDirectory().getChildFile("FanfareFullRig.json");
    Fanfare::RigSerializer::save(f, exportRigToJson());
  }

  
void loadRigFromFile();
juce::var getPluginVar(juce::AudioPluginInstance *plugin);
juce::String normalizePath(const juce::String &path) const;
juce::var songSlotToPluginVar(const Fanfare::PluginState& ps);
juce::String getMasterPluginPath(bool isFoh, int chainIndex) const;
void loadPluginFromVarSmart(int slotIdx, int chainIdx, const juce::var &vt,
                              bool isFohOrChannel);
bool loadPluginFromVar(int slotIdx, int chainIdx, const juce::var &vt,
                         bool isFohOrChannel);
juce::AudioPluginFormat *findVst3Format();
juce::AudioPluginFormat *findFormatForPath(const juce::String &path);
juce::String resolvePluginPathForCurrentPlatform(const juce::String &rawPath) const;
static juce::String resolveWindowsVst3PathFromList(
    const juce::String &rawPath,
    const std::vector<PluginInfo> &knownPlugins,
    const juce::Array<juce::File> &vst3SearchDirs = {});
void configureStereoLayout(juce::AudioProcessor *processor);
public:
  std::vector<std::unique_ptr<RackSlot>>& getSlots() { return slots; }
  
const std::vector<std::unique_ptr<RackSlot>>& getSlots() const { return slots; }
  
std::vector<std::unique_ptr<RackSlot>>& getAuxReturns() { return auxReturns; }
  
const std::vector<std::unique_ptr<RackSlot>>& getAuxReturns() const { return auxReturns; }
  
std::vector<std::unique_ptr<juce::AudioPluginInstance>>& getFohPluginChain() { return fohPluginChain; }
  
std::vector<std::unique_ptr<juce::AudioPluginInstance>>& getIemPluginChain() { return iemPluginChain; }
  
juce::AudioPluginFormatManager& getFormatManager() { return formatManager; }
  
double getCurrentSampleRate() const { return currentSampleRate; }
  
int getCurrentBlockSize() const { return currentBlockSize; }
  
std::vector<::Scene>& getScenes() { return scenes; }
  
void setCurrentSceneIndex(int index) { currentSceneIndex = index; }

  
juce::String getMasterPluginName(bool isFoh, int chainIndex) const;
juce::AudioPluginInstance *getMasterPluginInstance(bool isFoh,
                                                     int chainIndex) const;
void clearMasterChain(bool isFoh);
void clearMasterChains();
bool findPrimaryPluginDescription(const juce::String &path,
                                  juce::PluginDescription &outDesc,
                                  juce::String &outError);
void clearAllRacks();
void clearSlotChain(int slotIdx);
bool isCurrentRigFreshBuild() const { return currentRigFreshBuild.load(); }
  
void setCurrentRigFreshBuild(bool fresh) { currentRigFreshBuild.store(fresh); }

  
float getFohPeakL() const { return fohPeakL; }
  
float getFohPeakR() const { return fohPeakR; }
  
float getIemPeakL() const { return iemPeakL; }
  
float getIemPeakR() const { return iemPeakR; }

  
// Returns true if the last audio block bailed to silence (e.g. a wedged
  // worker or an unprepared rack) and resets the flag. Poll from a UI timer.
  bool consumeAudioUnderrun() { return audioUnderrunFlag.exchange(false); }

  
void setFohMasterLevel(float level) { fohMasterLevel = level; }
  
void setIemMasterLevel(float level) { iemMasterLevel = level; }
  
float getFohMasterLevel() const { return fohMasterLevel.load(); }
  
float getIemMasterLevel() const { return iemMasterLevel.load(); }

  
// Global default MIDI channel for routing (1..16, or 0 = Omni).
  void setDefaultMidiChannel(int channel) {
    defaultMidiChannel.store(juce::jlimit(0, 16, channel));
  }
  enum ProgramChangeMode : int { PcIgnoreAll = 0, PcSwitchRig = 1, PcForwardToPlugins = 2 };
  void setProgramChangeMode(int mode) noexcept {
    programChangeMode.store(juce::jlimit(0, 2, mode), std::memory_order_relaxed);
  }
  int getProgramChangeMode() const noexcept {
    return programChangeMode.load(std::memory_order_relaxed);
  }
  Fanfare::IemClickTrack &getClickTrack() noexcept { return iemClick; }
  MasterWavRecorder &getMasterWavRecorder() noexcept { return masterWavRecorder; }
  
int getDefaultMidiChannel() const { return defaultMidiChannel.load(); }

  
// --- MIDI OUT device management ---
  // Returns (name, identifier) pairs for every available MIDI output device.
  juce::Array<std::pair<juce::String, juce::String>> getAvailableMidiOutputs() const;
// Open (or reuse) a MIDI output device by identifier. Returns a stable index
  // into midiOutputs, or -1 on failure. Message-thread only.
  int getOrCreateMidiOutput(const juce::String &identifier);
  juce::String midiOutputNameForIdentifier(const juce::String &id) const;

  // --- MIDI Clock Sync & Host PlayHead ---
  juce::AudioPlayHead *getPlayHead() { return &playHead; }
  double getSongClickBpm() const { return songClickBpm.load(std::memory_order_relaxed); }
  void setSongClickBpm(double newBpm) {
    const double clamped = juce::jlimit(30.0, 260.0, newBpm);
    songClickBpm.store(clamped, std::memory_order_relaxed);
    setMasterBpm(clamped);
  }

  void setMasterBpm(double newBpm) {
    double clamped = juce::jlimit(30.0, 260.0, newBpm);
    playHead.bpm.store(clamped, std::memory_order_relaxed);
    iemClick.setBpm((float)clamped);
    for (auto &s : slots) {
      if (s) s->getArpeggiator().bpm.store((float)clamped, std::memory_order_relaxed);
    }
  }
  double getMasterBpm() const { return playHead.bpm.load(std::memory_order_relaxed); }
  void setPlayHeadPlaying(bool on) { playHead.playing.store(on, std::memory_order_relaxed); }
  void setMidiClockInEnabled(bool on) { midiClockInEnabled.store(on, std::memory_order_relaxed); }
  bool isMidiClockInEnabled() const { return midiClockInEnabled.load(std::memory_order_relaxed); }
  void setMidiClockOutEnabled(bool on) {
    midiClockOutEnabled.store(on, std::memory_order_relaxed);
    if (on) midiClockOutPhase = 0.0;
  }
  bool isMidiClockOutEnabled() const { return midiClockOutEnabled.load(std::memory_order_relaxed); }
  void setMidiClockOutDevice(const juce::String &id) {
    midiClockOutDeviceId = id;
    int idx = id.isNotEmpty() ? getOrCreateMidiOutput(id) : -1;
    midiClockOutDeviceIdx.store(idx, std::memory_order_relaxed);
  }
  juce::String getMidiClockOutDeviceId() const { return midiClockOutDeviceId; }

  // --- Bidirectional MIDI Controller Feedback (LED / Motorized Fader Sync) ---
  void setMidiFeedbackEnabled(bool on) {
    midiFeedbackEnabled.store(on, std::memory_order_relaxed);
    if (on) {
      std::fill(lastFeedbackCC.begin(), lastFeedbackCC.end(), -1);
      syncMidiFeedback(true);
    }
  }
  bool isMidiFeedbackEnabled() const { return midiFeedbackEnabled.load(std::memory_order_relaxed); }
  void setMidiFeedbackDevice(const juce::String &id) {
    midiFeedbackDeviceId = id;
    int idx = id.isNotEmpty() ? getOrCreateMidiOutput(id) : -1;
    midiFeedbackDeviceIdx.store(idx, std::memory_order_relaxed);
    if (idx >= 0) {
      std::fill(lastFeedbackCC.begin(), lastFeedbackCC.end(), -1);
      syncMidiFeedback(true);
    }
  }
  juce::String getMidiFeedbackDeviceId() const { return midiFeedbackDeviceId; }
  void setMidiFeedbackChannel(int ch) { midiFeedbackChannel.store(juce::jlimit(1, 16, ch), std::memory_order_relaxed); }
  int getMidiFeedbackChannel() const { return midiFeedbackChannel.load(std::memory_order_relaxed); }

  void syncMidiFeedback(bool forceAll = false) {
    if (!midiFeedbackEnabled.load(std::memory_order_relaxed))
      return;
    const int devIdx = midiFeedbackDeviceIdx.load(std::memory_order_relaxed);
    if (devIdx < 0)
      return;

    const int ch = juce::jlimit(1, 16, midiFeedbackChannel.load(std::memory_order_relaxed));
    auto emitCC = [&](int cc, int val) {
      if (cc < 0 || cc > 127) return;
      int clamped = juce::jlimit(0, 127, val);
      if (!forceAll && lastFeedbackCC[(size_t)cc] == clamped)
        return;
      lastFeedbackCC[(size_t)cc] = clamped;
      juce::SpinLock::ScopedTryLockType mol(midiOutputLock);
      if (mol.isLocked() && devIdx >= 0 && devIdx < (int)midiOutputs.size() && midiOutputs[devIdx]) {
        midiOutputs[devIdx]->sendMessageNow(juce::MidiMessage::controllerEvent(ch, cc, clamped));
      }
    };

    for (auto &s : slots) {
      if (!s) continue;
      if (s->getFohCC() >= 0)
        emitCC(s->getFohCC(), juce::roundToInt(s->getFohLevel() * 127.0f));
      if (s->getIemCC() >= 0)
        emitCC(s->getIemCC(), juce::roundToInt(s->getIemLevel() * 127.0f));
      if (s->getMuteCC() >= 0)
        emitCC(s->getMuteCC(), s->isBypassed() ? 127 : 0);
      if (s->getSwapCC() >= 0)
        emitCC(s->getSwapCC(), s->isSoloed() ? 127 : 0);
    }
  }
// Configure a chain slot to send MIDI OUT to a device (by identifier).
  // Message-thread only. Mutually exclusive with hosting a plugin.
  void setSlotChainMidiOut(int slotIdx, int chainIdx,
                           const juce::String &deviceIdentifier, int channel);
void clearSlotChainMidiOut(int slotIdx, int chainIdx);
void setFohOutputOffset(int offset) { fohOutputOffset = offset; }
  
void setIemOutputOffset(int offset) { iemOutputOffset = offset; }
  
int getFohOutputOffset() const { return fohOutputOffset; }
  
int getIemOutputOffset() const { return iemOutputOffset; }

  
void triggerPanic() { panicTriggered.store(true); }

  
void setSelectedSlot(int index) {
    selectedSlotIndex = juce::jlimit(0, (int)slots.size() - 1, index);
  }

  
void resetScenesToDefault() {
    initializeDefaultScenes();
  }

private:
  void initializeDefaultScenes() {
    juce::ScopedLock sl(scenesLock);
    scenes.clear();
    Scene s1("WARM PIANO");
    // Initialize 10 slots
    for (int i = 0; i < (int)slots.size(); ++i) {
      SlotState st;
      // Hardware inputs are active by default, synths are bypassed until
      // selected
      bool isHardwareInput = (slots[i]->getInputChannelIndex() >= 0);
      st.bypassed = !isHardwareInput && (i != 1);
      st.fohLevel = 0.8f;
      st.iemLevel = 0.8f;
      st.fohEnabled = (slots[i]->getName() != "Monitor In");
      st.iemEnabled = true;
      s1.slotStates.push_back(st);
    }
    scenes.push_back(s1);

    Scene s2("BIG B3");
    for (int i = 0; i < (int)slots.size(); ++i) {
      SlotState st;
      st.bypassed = (i != 1 && i != 2);
      st.fohLevel = (i == 2) ? 0.9f : 0.4f;
      st.iemLevel = (i == 2) ? 0.9f : 0.4f;
      st.fohEnabled = true;
      st.iemEnabled = true;
      s2.slotStates.push_back(st);
    }
    scenes.push_back(s2);

    Scene s3("SOLO PAD");
    for (int i = 0; i < (int)slots.size(); ++i) {
      SlotState st;
      st.bypassed = (i != 3);
      st.fohLevel = 0.8f;
      st.iemLevel = 0.8f;
      st.fohEnabled = true;
      st.iemEnabled = true;
      s3.slotStates.push_back(st);
    }
    scenes.push_back(s3);
    currentSceneIndex = 0;
  }

  
std::vector<std::unique_ptr<RackSlot>> slots;
std::vector<juce::MidiBuffer> slotMidiBuffers;
juce::MidiBuffer pendingRecoveryMidi[FanfareConstants::kNumSlots];
uint64_t slotActiveNotesLo[FanfareConstants::kNumSlots] = {};
uint64_t slotActiveNotesHi[FanfareConstants::kNumSlots] = {};

bool isSlotNoteActive(int slotIdx, int note) const noexcept {
  if (slotIdx < 0 || slotIdx >= FanfareConstants::kNumSlots || note < 0 || note > 127)
    return false;
  return (note < 64) ? ((slotActiveNotesLo[slotIdx] & (1ULL << note)) != 0)
                     : ((slotActiveNotesHi[slotIdx] & (1ULL << (note - 64))) != 0);
}

void setSlotNoteActive(int slotIdx, int note, bool active) noexcept {
  if (slotIdx < 0 || slotIdx >= FanfareConstants::kNumSlots || note < 0 || note > 127)
    return;
  uint64_t &word = (note < 64) ? slotActiveNotesLo[slotIdx] : slotActiveNotesHi[slotIdx];
  const uint64_t bit = 1ULL << (note & 63);
  if (active) word |= bit;
  else        word &= ~bit;
}

void savePendingIncomingNoteOffsForRecovery(const juce::MidiBuffer &incomingMidi,
                                            int numSlots) {
  const int globalChan = defaultMidiChannel.load(std::memory_order_relaxed);
  const int n = juce::jmin(numSlots, (int)slots.size());
  for (const auto meta : incomingMidi) {
    const auto m = meta.getMessage();
    const bool isNoteOffMsg = m.isNoteOff() || (m.isNoteOn() && m.getVelocity() == 0);
    const bool isGlobalRelease =
        m.isAllNotesOff() || m.isAllSoundOff() ||
        (m.isController() && m.getControllerNumber() == 64 && m.getControllerValue() < 64);
    if (!isNoteOffMsg && !isGlobalRelease)
      continue;

    const int msgChannel = m.getChannel();
    for (int i = 0; i < n && i < FanfareConstants::kNumSlots; ++i) {
      if (!slots[(size_t)i])
        continue;
      if (isNoteOffMsg) {
        const int noteNum = m.getNoteNumber();
        if (!isSlotNoteActive(i, noteNum))
          continue;
        setSlotNoteActive(i, noteNum, false);
        const int transposeSemis = juce::jlimit(-48, 48, slots[(size_t)i]->getTransposeSemis());
        const int outNote = (transposeSemis != 0) ? juce::jlimit(0, 127, noteNum + transposeSemis)
                                                  : noteNum;
        pendingRecoveryMidi[i].addEvent(
            juce::MidiMessage::noteOff(m.getChannel(), outNote, m.getVelocity()), 0);
      } else {
        const int overrideCh = slots[(size_t)i]->getMidiChannelOverride();
        if (overrideCh == -2)
          continue;
        const int effective = (overrideCh >= 0) ? overrideCh : globalChan;
        if (effective == 0 || msgChannel == 0 || msgChannel == effective)
          pendingRecoveryMidi[i].addEvent(m, 0);
      }
    }
  }
}
mutable juce::CriticalSection scenesLock;
std::vector<Scene> scenes;
std::vector<Fanfare::OnLoadMidiAction> songOnLoadMidi;
int currentSceneIndex = 0;
juce::AudioPluginFormatManager formatManager;
juce::KnownPluginList knownPluginList;
std::atomic<bool> panicTriggered{false};
std::vector<Fanfare::PluginQuarantine::CrashedPluginRecord> startupQuarantinedPlugins;
bool hasSavedPluginList = false;
double currentSampleRate = 44100.0;
int currentBlockSize = 512;
int selectedSlotIndex = 1;
juce::AudioBuffer<float> fohBus;
juce::AudioBuffer<float> iemBus;
  Fanfare::IemClickTrack iemClick;
  std::atomic<double> songClickBpm{120.0};
  MasterWavRecorder masterWavRecorder;
juce::AudioBuffer<float> aux1Bus;
juce::AudioBuffer<float> aux2Bus;
// Pre-allocated per-block reusable buffers (avoid heap allocs on audio thread)
  juce::AudioBuffer<float> dummyAux1;
  juce::AudioBuffer<float> dummyAux2;
  juce::AudioBuffer<float> masterFxScratch;
juce::MidiBuffer emptyMidiBuf;
std::vector<std::unique_ptr<RackSlot>> auxReturns;
std::atomic<bool> isLoading{false};
std::atomic<bool> audioUnderrunFlag{false};
// set when a block bailed to silence
  std::atomic<bool> engineWedged{false};
// set when worker timeout occurs
  std::shared_ptr<std::atomic<bool>> engineAlive = std::make_shared<std::atomic<bool>>(true);
// Lock-Free Parallel DSP Work-Sharing Pool
  static constexpr int kMaxDspHelpers = 4;
std::vector<juce::AudioBuffer<float>> scratchBuffers;
std::atomic<bool> parallelProcessingEnabled{true};
std::atomic<uintptr_t> shelteredAffinityMask{0};
std::atomic<uintptr_t> dspWorkerAffinityMasks[kMaxDspHelpers] = {};
std::atomic<uintptr_t> backgroundAffinityMask{0};
std::atomic<int> activeDspHelperLimit{1};
std::atomic<bool> preventPowerThrottlingEnabled{true};
std::atomic<uint32_t> dspTuningGen{1};
int dspSlotQueue[FanfareConstants::kNumSlots] = {};
const float *const *dspRawInput = nullptr;
int dspNumInputs = 0;
std::atomic<int> dspActiveSamples{512};
std::atomic<int> consecutiveParallelTimeouts{0};
std::atomic<int> dspNextJobIdx{FanfareConstants::kNumSlots};
std::atomic<int> dspJobCount{0};
std::atomic<int> dspInFlightWorkers{0};
std::atomic<bool> dspShutdown{false};
std::atomic<bool> isInProcessAudio{false};
#ifdef _WIN32
HANDLE dspWorkerWakeEvents[kMaxDspHelpers] = {};
std::thread dspWorkers[kMaxDspHelpers];
#endif
void startDspWorkers();
void stopDspWorkers();
void runDspWorkerLoop(int workerIdx);
// Post-load fade-in to prevent transient bursts when a rig is applied
  std::atomic<int> postLoadFadeRemaining{0};
std::atomic<int> postLoadFadeTotal{0};
// Rig transition atomic guard + completion timestamp + telemetry
  std::atomic<bool> isApplyingRig{false};
  std::atomic<void*> quietWindowOwner{nullptr};
std::atomic<juce::int64> lastRigApplyEndTicks{0};
std::atomic<float> lastQuietWindowMs{0.0f};
std::vector<std::unique_ptr<juce::AudioPluginInstance>> pendingReapPlugins;
// Master FX chains
  mutable juce::SpinLock masterFxLock;
std::vector<std::unique_ptr<juce::AudioPluginInstance>> fohPluginChain;
std::vector<std::unique_ptr<juce::AudioPluginInstance>> iemPluginChain;
std::atomic<int> fohFxFaultCount[3]{};
std::atomic<int> iemFxFaultCount[3]{};
std::atomic<bool> fohFxBypassed[3]{};
std::atomic<bool> iemFxBypassed[3]{};
Fanfare::MasterOutputLimiter fohLimiter;
Fanfare::MasterOutputLimiter iemLimiter;
int directOutNanHold = 0;
std::atomic<float> fohPeakL{0.0f}
, fohPeakR{0.0f};
std::atomic<float> iemPeakL{0.0f}
, iemPeakR{0.0f};
std::atomic<float> fohMasterLevel{1.0f};
std::atomic<float> iemMasterLevel{1.0f};
std::atomic<int> defaultMidiChannel{FanfareConstants::kDefaultMidiChannel};
std::atomic<int> programChangeMode{PcIgnoreAll};
// 1 = legacy behaviour

  std::atomic<int> fohOutputOffset{0};
// Hardware channels 1+2
  std::atomic<int> iemOutputOffset{2};
// Hardware channels 3+4
  std::atomic<bool> currentRigFreshBuild{false};
mutable juce::CriticalSection lock;
  mutable std::timed_mutex formatManagerMutex;
  mutable juce::CriticalSection pluginDescCacheLock;
  std::unordered_map<juce::String, juce::PluginDescription> pluginDescCache;
  bool pluginDescCacheLoaded = false;
  void loadPluginDescCacheFromDiskLocked();
  void savePluginDescCacheToDiskLocked();
// Opened MIDI output devices for chain-slot MIDI OUT routing. Devices are
  // created on the message thread and appended (never destroyed while running);
  // the audio thread reads midiOutputs[idx] under a try-lock so an opening
  // device can never corrupt/block playback.
  juce::SpinLock midiOutputLock;
  std::vector<std::unique_ptr<juce::MidiOutput>> midiOutputs;
  std::map<juce::String, int> midiOutputIndexById;

  FanfarePlayHead playHead;
  std::atomic<bool> midiClockInEnabled{false};
  std::atomic<bool> midiClockOutEnabled{false};
  std::atomic<int> midiClockOutDeviceIdx{-1};
  juce::String midiClockOutDeviceId;
  double midiClockOutPhase = 0.0;
  juce::MidiBuffer clockOutScratch;

  std::atomic<bool> midiFeedbackEnabled{false};
  std::atomic<int> midiFeedbackDeviceIdx{-1};
  juce::String midiFeedbackDeviceId;
  std::atomic<int> midiFeedbackChannel{1};
  std::array<int, 128> lastFeedbackCC{};
#ifdef _WIN32
HMODULE avrtModule = nullptr;
typedef HANDLE(WINAPI * PAvSetMmThreadCharacteristicsW)(LPCWSTR, LPDWORD);
PAvSetMmThreadCharacteristicsW avSetMmThread = nullptr;
#endif
double stressTestPhase = 0.0;
int stressTestLastNote[FanfareConstants::kNumSlots];
public:
  std::atomic<bool> stressTestActive{false};
// Staging cache for async rig transitions: plugin instances built off-thread
  // by RigBuilder, keyed by rack location (see stagingKeyFor()).
  juce::CriticalSection stagingLock;
std::map<juce::String, std::unique_ptr<juce::AudioPluginInstance>> stagedPlugins;
std::map<juce::String, std::unique_ptr<juce::AudioPluginInstance>> preloadedPlugins;
std::set<juce::String> stagedFailedKeys;
std::map<juce::String, juce::String> lastAppliedPluginStates;
public:
  std::vector<PluginInfo> availablePlugins = {
#if JUCE_WINDOWS
      // --- Original Plugins ---
      {"bx_meter (VU)", "C:\\Program Files\\Common Files\\VST3\\bx_meter.vst3"},
      {"EZkeys 2", "C:\\Program Files\\Common Files\\VST3\\EZkeys 2.vst3"},
      {"TR5 Metering",
       "C:\\Program Files\\Common Files\\VST3\\TR5 Metering.vst3"},
      {"Kontakt 8", "C:\\Program Files\\Common Files\\VST3\\Kontakt 8.vst3"},
      {"Supercharger GT",
       "C:\\Program Files\\Common Files\\VST3\\Supercharger GT.vst3"},
      {"Super 8", "C:\\Program Files\\Common Files\\VST3\\Super 8.vst3"},
      {"JUNO-106", "C:\\Program Files\\Common "
                   "Files\\VST3\\Roland\\JUNO-106\\JUNO-106(VST3 64bit).vst3"},
      {"ZENOLOGY", "C:\\Program Files\\Common "
                   "Files\\VST3\\Roland\\ZENOLOGY\\ZENOLOGY.vst3"},
      {"XV-5080", "C:\\Program Files\\Common "
                  "Files\\VST3\\Roland\\XV-5080\\XV-5080(VST3 64bit).vst3"},
      {"UVI Workstation", "C:\\Program Files\\Common "
                          "Files\\VST3\\UVIWorkstation.vst3\\Contents\\x86_64-"
                          "win\\UVIWorkstation.vst3"},

      // --- New Additions ---
      {"bx_console Focusrite SC",
       "C:\\Program Files\\Common Files\\VST3\\bx_console Focusrite SC.vst3"},
      {"Jun-6 V", "C:\\Program Files\\Common Files\\VST3\\Jun-6 V.vst3"},
      {"Replika XT", "C:\\Program Files\\Common Files\\VST3\\Replika XT.vst3"},
      {"Blue3 Organ", "C:\\Program Files\\Common Files\\VST3\\Cherry "
                      "Audio\\Blue3 Organ.vst3"},
      {"MixBox", "C:\\Program Files\\Common Files\\VST3\\MixBox.vst3"},
      {"Hammond B-3X",
       "C:\\Program Files\\Common Files\\VST3\\Hammond B-3X.vst3"},

      // --- Dave's Latest Additions ---
      {"Syntronik 2",
       "C:\\Program Files\\Common Files\\VST3\\Syntronik 2.vst3"},
      {"Omnisphere", "C:\\Program Files\\Common Files\\VST3\\Omnisphere.vst3"},
      {"PolyMax (UA)",
       "C:\\Program Files\\Common Files\\VST3\\uaudio_polymax.vst3"},
      {"Pre 1973", "C:\\Program Files\\Common Files\\VST3\\Pre 1973.vst3"},
      {"Pre TridA", "C:\\Program Files\\Common Files\\VST3\\Pre TridA.vst3"},
      {"Chorus JUN-6",
       "C:\\Program Files\\Common Files\\VST3\\Chorus JUN-6.vst3"},
      {"Bus EXCITER-104",
       "C:\\Program Files\\Common Files\\VST3\\Bus EXCITER-104.vst3"},
      {"Bus FORCE", "C:\\Program Files\\Common Files\\VST3\\Bus FORCE.vst3"},
      {"Bus PEAK", "C:\\Program Files\\Common Files\\VST3\\Bus PEAK.vst3"},
      {"TR5 British Channel",
       "C:\\Program Files\\Common Files\\VST3\\TR5 British Channel.vst3"},
      {"TR5 White Channel",
       "C:\\Program Files\\Common Files\\VST3\\TR5 White Channel.vst3"},
#endif
  };
int getNumAvailablePlugins() const { return (int)availablePlugins.size(); }
  
juce::String getAvailablePluginName(int index) const {
    return availablePlugins[index].name;
  }
  
juce::String getAvailablePluginPath(int index) const {
    return availablePlugins[index].path;
  }

  
// Build a plugin instance (create + layout configuration + prepare) on an
  // MTA background thread with a bounded wait, then hand back the prepared
  // instance. Message-thread plugin instantiation hangs for engines whose
  // init needs a pumping thread (UVI Workstation: setPlayConfigDetails
  // deadlock, Sep 7) or faults outright (HALion 7, Sep 6) — background MTA
  // builds are the environment every working host uses (RigBuilder's staging
  // path has been proving this all along). On timeout the build is abandoned:
  // the half-built instance lives on the detached worker thread and the
  // caller gets null — the rig survives.
  std::unique_ptr<juce::AudioPluginInstance> buildInstanceOffThread(
      const juce::PluginDescription &desc, juce::String &error,
      int timeoutMs = 300000, const juce::String &gatePath = {});
  std::unique_ptr<juce::AudioPluginInstance> createPreparedInteractiveInstance(
      const juce::String &pluginPath, juce::PluginDescription &outDesc,
      juce::String &outError);
// Load a plugin from the registry into a specific slot
  // NOTE: instantiation+configuration happen on an MTA background thread with
  // a bounded wait — see buildInstanceOffThread. The message thread waits
  // (UI frozen for the build duration) but can no longer deadlock inside a
  // plugin whose init needs a pumping thread.
  void
  loadPluginIntoSlot(int slotIndex, int chainIndex, int pluginIndex,
                     std::function<void(bool, const juce::String &)> callback);
  void loadPluginIntoB3ExtSlot(
      int slotIndex, int chainIndex, int b3ExtSlot, int pluginIndex,
      std::function<void(bool, const juce::String &)> callback);
  void restoreB3ExtPluginsForSlot(RackSlot *slot);
  void loadPluginIntoPedalboardSlot(
      int slotIndex, int chainIndex, int pedalIndex, int availablePluginIndex,
      std::function<void(bool, const juce::String &)> callback);
  void applyPedalboardState(int slotIndex, int chainIndex, const juce::var &state,
                            std::function<void()> onDone = {});
// Same logic for Master chains
  void loadPluginIntoMasterBus(
      bool isFoh, int chainIndex, int pluginIndex,
      std::function<void(bool, const juce::String &)> callback);
// ========== ASYNC RIG TRANSITION SUPPORT ==========
  // The RigBuilder builds plugin instances off the audio/message threads into
  // a staging cache; applyRig() then consumes the cache under the callback
  // lock, keeping the locked window short (heavy instantiation already done).

  struct PluginPathSnapshot {
    std::vector<juce::StringArray> slotChains; // [slotIdx] -> normalized paths (padded)
    std::vector<juce::StringArray> auxChains;  // [auxIdx] -> normalized paths (padded)
    juce::StringArray fohChain;                // normalized master paths (padded)
    juce::StringArray iemChain;
  };
// Snapshot normalized plugin paths of the live rack (briefly holds lock).
  PluginPathSnapshot snapshotPluginPaths();
// Build (create + configure + prepare + restore state) a plugin instance from
  // its serialized var, WITHOUT touching the rack. Thread-safe vs. the audio
  // thread. Used off-thread by RigBuilder and on-thread as a fallback.
  bool buildPluginFromVar(const juce::var &vt,
                          std::unique_ptr<juce::AudioPluginInstance> &out,
                          juce::String &error);
// Silent processBlock validation. Returns false if processing throws.
  bool validatePluginInstance(juce::AudioPluginInstance &inst);
// Staging cache: pre-built plugin instances keyed by rack location.
  static juce::String stagingKeyFor(int slotIdx, int chainIdx, bool isFoh);
void pushStagedPlugin(const juce::String &key,
                        std::unique_ptr<juce::AudioPluginInstance> inst) {
    juce::ScopedLock sl(stagingLock);
    stagedPlugins[key] = std::move(inst);
  }
  
bool popStagedPlugin(const juce::String &key,
                       std::unique_ptr<juce::AudioPluginInstance> &out);
void clearStagingCache() {
    juce::ScopedLock sl(stagingLock);
    stagedPlugins.clear();
    stagedFailedKeys.clear();
  }
  
void markStagedBuildFailed(const juce::String &key) {
    juce::ScopedLock sl(stagingLock);
    stagedFailedKeys.insert(key);
  }
  
bool isStagedBuildFailed(const juce::String &key) {
    juce::ScopedLock sl(stagingLock);
    return stagedFailedKeys.count(key) > 0;
  }
  
bool stagingHasKey(const juce::String &key) {
    juce::ScopedLock sl(stagingLock);
    return stagedPlugins.find(key) != stagedPlugins.end();
  }
  
bool hasStagedPlugins() {
    juce::ScopedLock sl(stagingLock);
    return !stagedPlugins.empty();
  }

  
bool isPluginStateIdentical(const juce::String &key, const juce::String &stateBase64) const;
void pushPreloadedPlugin(const juce::String &key,
                           std::unique_ptr<juce::AudioPluginInstance> inst) {
    juce::ScopedLock sl(stagingLock);
    preloadedPlugins[key] = std::move(inst);
  }
  
void clearPreloadedCache() {
    juce::ScopedLock sl(stagingLock);
    preloadedPlugins.clear();
  }
  
bool hasPreloadedPlugin(const juce::String &key) {
    juce::ScopedLock sl(stagingLock);
    return preloadedPlugins.find(key) != preloadedPlugins.end();
  }
  
void promotePreloadedToStaged();
bool hasPreloadedPlugins() {
    juce::ScopedLock sl(stagingLock);
    return !preloadedPlugins.empty();
  }

  
juce::CriticalSection &getCallbackLock() { return lock; }

  
Mp3PlayerProcessor* getMp3Player() {
    auto* s = getSlot(10);
    return s ? &s->getMp3Player() : nullptr;
  }

  
// Gig Notepad State (thread-safe across Message Thread & WebSocket Companion)
  std::vector<Fanfare::NoteTab> getNotes() const {
    juce::ScopedLock nl(notesLock);
    return currentNotes;
  }
  
void setNotes(const std::vector<Fanfare::NoteTab>& n) {
    juce::ScopedLock nl(notesLock);
    currentNotes = n;
  }
  
int getActiveNoteTabIndex() const {
    juce::ScopedLock nl(notesLock);
    return activeNoteTabIndex;
  }
  
void setActiveNoteTabIndex(int idx) {
    juce::ScopedLock nl(notesLock);
    activeNoteTabIndex = idx;
  }
  
float getNoteFontSize() const {
    juce::ScopedLock nl(notesLock);
    return noteFontSize;
  }
  
void setNoteFontSize(float sz) {
    juce::ScopedLock nl(notesLock);
    noteFontSize = sz;
  }
  
bool getNoteIsMonospace() const {
    juce::ScopedLock nl(notesLock);
    return noteIsMonospace;
  }
  
void setNoteIsMonospace(bool mono) {
    juce::ScopedLock nl(notesLock);
    noteIsMonospace = mono;
  }

  
void broadcastNotesChanged();
void addNotesListener(void* key, std::function<void()> callback) {
    noteListeners[key] = callback;
  }

  
void removeNotesListener(void* key) {
    noteListeners.erase(key);
  }

  
std::function<void()> onNotesChanged;
private:
  mutable juce::CriticalSection notesLock;
std::vector<Fanfare::NoteTab> currentNotes{ { "Chords", "" }, { "Lyrics", "" }, { "Notes", "" } };
std::map<void*, std::function<void()>> noteListeners;
int activeNoteTabIndex = 0;
float noteFontSize = 20.0f;
bool noteIsMonospace = true;
public:
  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FanfareEngine)

};
