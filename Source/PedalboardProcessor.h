#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>
#include "FanfareConstants.h"
#include "ChannelStripProcessor.h"
#include "Logger.h"
#include "LushReverb.h"
#include "NamEngine.h"
#include "Synth/B3/B3Leslie122.h"
#include "Synth/SynthConstants.h"
#include "Synth/dsp/JunoChorus.h"
#include "Synth/dsp/PingPongDelay.h"
#include "Synth/dsp/SynthDspMath.h"

namespace Fanfare {

//==============================================================================
// PedalboardProcessor — Built-in 12-slot VST3/AU + Native DSP FX pedalboard.
// Lives inside any RackSlot chain position (1..4) so guitarists / keyboardists
// can chain up to 12 effects in Series or Parallel without changing strip height.
//==============================================================================
class PedalboardProcessor {
public:
  static constexpr int kMaxPedals = 12;

  enum class NativeFxType : int {
    None = 0,
    NamAmp,
    TubeDrive,
    AnalogPhaser,
    JunoChorus,
    Leslie122,
    OpticalTremolo,
    PingPongDelay,
    LushReverb,
    DynGate,
    DynEq,
    DynComp,
    DynCabIr,
    kNumTypes
  };

  static juce::String nativeFxDisplayName(NativeFxType t) {
    switch (t) {
    case NativeFxType::NamAmp:         return "NAM: Neural Amp Capture";
    case NativeFxType::TubeDrive:      return "Native: Tube Overdrive";
    case NativeFxType::AnalogPhaser:   return "Native: 6-Stage Phaser";
    case NativeFxType::JunoChorus:     return "Native: Juno BBD Chorus";
    case NativeFxType::Leslie122:     return "Native: Leslie 122 Rotary";
    case NativeFxType::OpticalTremolo: return "Native: Optical Tremolo";
    case NativeFxType::PingPongDelay:  return "Native: Tape Ping-Pong Delay";
    case NativeFxType::LushReverb:     return "Native: Lush Hall Reverb";
    case NativeFxType::DynGate:        return "DYN: Noise Gate";
    case NativeFxType::DynEq:          return "DYN: 10-Band Warm/Scoop EQ";
    case NativeFxType::DynComp:        return "DYN: Optical Compressor";
    case NativeFxType::DynCabIr:       return "DYN: Tube Cab / Space IR";
    default:                           return {};
    }
  }

  static juce::String nativeFxId(NativeFxType t) {
    switch (t) {
    case NativeFxType::NamAmp:         return "native:nam_amp";
    case NativeFxType::TubeDrive:      return "native:tube_drive";
    case NativeFxType::AnalogPhaser:   return "native:phaser";
    case NativeFxType::JunoChorus:     return "native:juno_chorus";
    case NativeFxType::Leslie122:     return "native:leslie122";
    case NativeFxType::OpticalTremolo: return "native:tremolo";
    case NativeFxType::PingPongDelay:  return "native:delay";
    case NativeFxType::LushReverb:     return "native:reverb";
    case NativeFxType::DynGate:        return "native:dyn_gate";
    case NativeFxType::DynEq:          return "native:dyn_eq";
    case NativeFxType::DynComp:        return "native:dyn_comp";
    case NativeFxType::DynCabIr:       return "native:dyn_cab_ir";
    default:                           return {};
    }
  }

  static NativeFxType nativeFxFromId(const juce::String &id) {
    for (int i = 1; i < (int)NativeFxType::kNumTypes; ++i) {
      auto t = (NativeFxType)i;
      if (nativeFxId(t) == id)
        return t;
    }
    return NativeFxType::None;
  }

  struct NativeFxState {
    std::unique_ptr<NamEngine> namEngine = std::make_unique<NamEngine>();
    B3::Leslie122 leslie;
    FanfareSynth::Dsp::JunoChorus chorus;
    FanfareSynth::Dsp::PingPongDelay delay;
    FanfareDSP::LushReverb reverb;
    FanfareSynth::Dsp::OnePoleSmoother chorusMix;
    FanfareSynth::Dsp::OnePoleSmoother delayMix;
    FanfareDSP::SimpleGate gateL, gateR;
    FanfareDSP::SimpleEQ eqL, eqR;
    FanfareDSP::SimpleComp compL, compR;
    std::unique_ptr<FanfareDSP::ConvolutionReverb> cabIr =
        std::make_unique<FanfareDSP::ConvolutionReverb>();
    float cachedEqAmt = -1.0f;
    std::array<float, 6> phaserApL{};
    std::array<float, 6> phaserApR{};
    float phaserPhase = 0.0f;
    float phaserFbL = 0.0f, phaserFbR = 0.0f;
    float tremPhase = 0.0f;
    float drivePrevL = 0.0f, drivePrevR = 0.0f;

    void prepare(double sr) {
      if (namEngine)
        namEngine->prepare(sr, 2048);
      chorus.prepare(sr);
      delay.prepare(sr, 0.36f);
      reverb.prepare(sr);
      leslie.prepare(sr);
      leslie.setDualMode(true);
      leslie.setCabinetType(0);
      leslie.setWarmth(0.55f);
      leslie.setChorusMix(0.45f);
      leslie.setMicSpread(0.75f);
      chorusMix.prepare(sr, 0.015f, 0.6f);
      delayMix.prepare(sr, 0.015f, 0.4f);
      gateL.prepare(sr);
      gateR.prepare(sr);
      gateL.setEnabled(true);
      gateR.setEnabled(true);
      eqL.prepare(sr);
      eqR.prepare(sr);
      eqL.setEnabled(true);
      eqR.setEnabled(true);
      cachedEqAmt = -1.0f;
      compL.prepare(sr);
      compR.prepare(sr);
      compL.setEnabled(true);
      compR.setEnabled(true);
      compL.setPreset(0, 0.0f);
      compR.setPreset(0, 0.0f);
      if (cabIr) {
        cabIr->prepare(sr, 2048);
        cabIr->loadPresetByIndex(5); // Warm Tube Cab / Acoustic Space IR
      }
      phaserApL.fill(0.0f);
      phaserApR.fill(0.0f);
      phaserPhase = 0.0f;
      phaserFbL = phaserFbR = 0.0f;
      tremPhase = 0.0f;
      drivePrevL = drivePrevR = 0.0f;
    }
  };

  struct PedalSlot {
    std::unique_ptr<juce::AudioPluginInstance> plugin;
    std::unique_ptr<NativeFxState> nativeState;
    NativeFxType nativeType = NativeFxType::None;
    juce::String name;
    juce::String path;
    juce::String namPath;
    juce::String irPath{"builtin://warm_cab_2x12"};
    int uid = 0;
    juce::String cachedStateBase64;
    std::atomic<bool> enabled{true};
    std::atomic<bool> parallel{false}; // false = Series, true = Parallel wet blend
    std::atomic<float> mix{0.65f};     // 0..1
    std::atomic<int> bypassCc{-1};
    std::atomic<int> mixCc{-1};
    std::atomic<bool> trails{false};
    float bypassGain = 1.0f;           // audio-thread-only smoothed gain (8ms)
    bool mixPickedUp = true;           // audio-thread-only soft-takeover latch
  };

  struct PedalScene {
    std::array<bool, kMaxPedals> enabled{};
    std::array<float, kMaxPedals> mix{};
    bool populated = false;
  };

  enum LearnKind : int {
    LearnNone = 0,
    LearnPedalBypass = 1,
    LearnPedalMix = 2,
    LearnScene = 3,
    LearnTuner = 4,
    LearnPrevPreset = 5,
    LearnNextPreset = 6
  };

  std::atomic<bool> enabled{false};

  PedalboardProcessor() {
    scratchBuffer.setSize(4, 2048);
    for (auto &sc : sceneCc)
      sc.store(-1, std::memory_order_relaxed);
  }

  ~PedalboardProcessor() {
    clearAll();
  }

  void prepareToPlay(double sampleRate, int blockSize) {
    lastSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    lastBlockSize = blockSize > 0 ? blockSize : 512;
    scratchBuffer.setSize(juce::jmax(8, scratchBuffer.getNumChannels()),
                          juce::jmax(2048, lastBlockSize), false, false, true);
    tunerRing.fill(0.0f);
    tunerWritePos = 0;
    tunerSamplesSinceAnalyze = 0;
    juce::SpinLock::ScopedLockType sl(pluginLock);
    for (auto &p : pedals) {
      if (p.nativeState)
        p.nativeState->prepare(lastSampleRate);
      if (p.plugin) {
        FanfareLog::safeExecutePluginCall([&]() {
          p.plugin->prepareToPlay(lastSampleRate, lastBlockSize);
        }, "Pedalboard prepareToPlay (" + p.name + ")");
      }
    }
  }

  // Strictly RT-safe: zero allocations, zero strings, zero blocking locks.
  void processControlMidi(const juce::MidiBuffer &midiMessages) noexcept {
    if (midiMessages.isEmpty())
      return;

    const int lk = learnKind.load(std::memory_order_relaxed);
    const int li = learnIndex.load(std::memory_order_relaxed);
    const bool takeover = softTakeover.load(std::memory_order_relaxed);

    for (const auto meta : midiMessages) {
      const auto msg = meta.getMessage();
      if (msg.isController()) {
        const int cc = juce::jlimit(0, 127, msg.getControllerNumber());
        const int val = juce::jlimit(0, 127, msg.getControllerValue());
        const bool rising = (lastCcVal[(size_t)cc] < 64 && val >= 64);
        lastCcVal[(size_t)cc] = (uint8_t)val;

        if (lk != LearnNone && (rising || lk == LearnPedalMix)) {
          if (lk == LearnPedalBypass && li >= 0 && li < kMaxPedals)
            pedals[(size_t)li].bypassCc.store(cc, std::memory_order_relaxed);
          else if (lk == LearnPedalMix && li >= 0 && li < kMaxPedals)
            pedals[(size_t)li].mixCc.store(cc, std::memory_order_relaxed);
          else if (lk == LearnScene && li >= 0 && li < 4)
            sceneCc[(size_t)li].store(cc, std::memory_order_relaxed);
          else if (lk == LearnTuner)
            tunerCc.store(cc, std::memory_order_relaxed);
          else if (lk == LearnPrevPreset)
            prevPresetCc.store(cc, std::memory_order_relaxed);
          else if (lk == LearnNextPreset)
            nextPresetCc.store(cc, std::memory_order_relaxed);

          learnKind.store(LearnNone, std::memory_order_relaxed);
          learnIndex.store(-1, std::memory_order_relaxed);
          uiSyncCounter.fetch_add(1u, std::memory_order_relaxed);
          continue;
        }

        bool changed = false;
        const float normVal = (float)val / 127.0f;
        for (int i = 0; i < kMaxPedals; ++i) {
          auto &ps = pedals[(size_t)i];
          if (rising && ps.bypassCc.load(std::memory_order_relaxed) == cc) {
            ps.enabled.store(!ps.enabled.load(std::memory_order_relaxed),
                            std::memory_order_relaxed);
            changed = true;
          }
          if (ps.mixCc.load(std::memory_order_relaxed) == cc) {
            if (!takeover || ps.mixPickedUp ||
                std::abs(normVal - ps.mix.load(std::memory_order_relaxed)) <= 0.045f) {
              ps.mixPickedUp = true;
              ps.mix.store(normVal, std::memory_order_relaxed);
              changed = true;
            }
          }
        }

        if (rising) {
          for (int s = 0; s < 4; ++s) {
            if (sceneCc[(size_t)s].load(std::memory_order_relaxed) == cc) {
              recallSceneInternal(s);
              changed = true;
            }
          }
          if (tunerCc.load(std::memory_order_relaxed) == cc) {
            tunerActive.store(!tunerActive.load(std::memory_order_relaxed),
                              std::memory_order_relaxed);
            changed = true;
          }
          if (prevPresetCc.load(std::memory_order_relaxed) == cc)
            pendingPresetDelta.fetch_add(-1, std::memory_order_relaxed);
          if (nextPresetCc.load(std::memory_order_relaxed) == cc)
            pendingPresetDelta.fetch_add(1, std::memory_order_relaxed);
        }

        if (changed)
          uiSyncCounter.fetch_add(1u, std::memory_order_relaxed);
      } else if (msg.isProgramChange()) {
        const int pc = msg.getProgramChangeNumber();
        if (pc >= 0 && pc < 4 && scenes[(size_t)pc].populated) {
          recallSceneInternal(pc);
          uiSyncCounter.fetch_add(1u, std::memory_order_relaxed);
        }
      }
    }
  }

  void releaseResources() {
    juce::SpinLock::ScopedLockType sl(pluginLock);
    for (auto &p : pedals) {
      if (p.plugin) {
        FanfareLog::safeExecutePluginCall([&]() {
          p.plugin->releaseResources();
        }, "Pedalboard releaseResources (" + p.name + ")");
      }
    }
  }

  void processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midiMessages) {
    const int numCh = buffer.getNumChannels();
    const int numSamp = buffer.getNumSamples();
    if (numCh <= 0 || numSamp <= 0)
      return;

    auto measurePeak = [](const float *data, int n) noexcept -> float {
      float pk = 0.0f;
      for (int s = 0; s < n; ++s) {
        const float a = std::abs(data[s]);
        if (a > pk) pk = a;
      }
      return pk;
    };

    const float inL = measurePeak(buffer.getReadPointer(0), numSamp);
    const float inR = numCh > 1 ? measurePeak(buffer.getReadPointer(1), numSamp) : inL;
    inputPeakL.store(std::max(inL, inputPeakL.load(std::memory_order_relaxed) * 0.85f),
                     std::memory_order_relaxed);
    inputPeakR.store(std::max(inR, inputPeakR.load(std::memory_order_relaxed) * 0.85f),
                     std::memory_order_relaxed);

    if (tunerActive.load(std::memory_order_relaxed)) {
      const float *srcL = buffer.getReadPointer(0);
      const float *srcR = numCh > 1 ? buffer.getReadPointer(1) : srcL;
      for (int s = 0; s < numSamp; ++s) {
        tunerRing[(size_t)tunerWritePos] = 0.5f * (srcL[s] + srcR[s]);
        tunerWritePos = (tunerWritePos + 1) & 2047;
      }
      tunerSamplesSinceAnalyze += numSamp;
      if (tunerSamplesSinceAnalyze >= 512) {
        tunerSamplesSinceAnalyze = 0;
        analyzeTunerPitch();
      }
      if (tunerMute.load(std::memory_order_relaxed)) {
        buffer.clear();
        outputPeakL.store(outputPeakL.load(std::memory_order_relaxed) * 0.7f,
                          std::memory_order_relaxed);
        outputPeakR.store(outputPeakR.load(std::memory_order_relaxed) * 0.7f,
                          std::memory_order_relaxed);
        return;
      }
    }

    if (!enabled.load(std::memory_order_relaxed)) {
      outputPeakL.store(inputPeakL.load(std::memory_order_relaxed), std::memory_order_relaxed);
      outputPeakR.store(inputPeakR.load(std::memory_order_relaxed), std::memory_order_relaxed);
      return;
    }

    juce::SpinLock::ScopedTryLockType lock(pluginLock);
    if (!lock.isLocked())
      return;

    const float gainStep = (float)numSamp / juce::jmax(1.0f, (float)lastSampleRate * 0.008f);

    for (int i = 0; i < kMaxPedals; ++i) {
      auto &ps = pedals[(size_t)i];
      const bool wantOn = ps.enabled.load(std::memory_order_relaxed);
      const bool isPar = ps.parallel.load(std::memory_order_relaxed);
      const float wetMix = ps.mix.load(std::memory_order_relaxed);
      const bool hasTrails =
          ps.trails.load(std::memory_order_relaxed) &&
          (ps.nativeType == NativeFxType::PingPongDelay ||
           ps.nativeType == NativeFxType::LushReverb);

      if (hasTrails && !wantOn && ps.nativeState != nullptr && numCh >= 2) {
        ps.bypassGain = 0.0f;
        if (scratchBuffer.getNumChannels() < 2 || scratchBuffer.getNumSamples() < numSamp)
          scratchBuffer.setSize(2, numSamp, false, false, true);
        scratchBuffer.clear(0, 0, numSamp);
        scratchBuffer.clear(1, 0, numSamp);
        processNativeFx(ps.nativeType, *ps.nativeState,
                        scratchBuffer.getWritePointer(0),
                        scratchBuffer.getWritePointer(1),
                        numSamp, wetMix);
        buffer.addFrom(0, 0, scratchBuffer, 0, 0, numSamp, isPar ? wetMix : 1.0f);
        buffer.addFrom(1, 0, scratchBuffer, 1, 0, numSamp, isPar ? wetMix : 1.0f);
        continue;
      }

      const float prevGain = ps.bypassGain;
      const float targetGain = wantOn ? 1.0f : 0.0f;
      if (prevGain < targetGain)
        ps.bypassGain = std::min(1.0f, prevGain + gainStep);
      else if (prevGain > targetGain)
        ps.bypassGain = std::max(0.0f, prevGain - gainStep);
      const float nextGain = ps.bypassGain;

      if (prevGain <= 1.0e-4f && nextGain <= 1.0e-4f)
        continue;

      const bool isRamping = (prevGain < 0.999f || nextGain < 0.999f);

      if (ps.nativeType != NativeFxType::None && ps.nativeState != nullptr) {
        if (numCh < 2)
          continue;
        if (isPar || isRamping) {
          if (scratchBuffer.getNumChannels() < 2 || scratchBuffer.getNumSamples() < numSamp)
            scratchBuffer.setSize(2, numSamp, false, false, true);
          scratchBuffer.copyFrom(0, 0, buffer, 0, 0, numSamp);
          scratchBuffer.copyFrom(1, 0, buffer, 1, 0, numSamp);
          processNativeFx(ps.nativeType, *ps.nativeState,
                          scratchBuffer.getWritePointer(0),
                          scratchBuffer.getWritePointer(1),
                          numSamp, wetMix);
          const float *wl = scratchBuffer.getReadPointer(0);
          const float *wr = scratchBuffer.getReadPointer(1);
          float *dl = buffer.getWritePointer(0);
          float *dr = buffer.getWritePointer(1);
          const float invN = 1.0f / (float)numSamp;
          for (int s = 0; s < numSamp; ++s) {
            const float g = prevGain + (nextGain - prevGain) * ((float)s * invN);
            if (isPar) {
              dl[s] += wl[s] * wetMix * g;
              dr[s] += wr[s] * wetMix * g;
            } else {
              dl[s] = dl[s] * (1.0f - g) + wl[s] * g;
              dr[s] = dr[s] * (1.0f - g) + wr[s] * g;
            }
          }
        } else {
          processNativeFx(ps.nativeType, *ps.nativeState,
                          buffer.getWritePointer(0),
                          buffer.getWritePointer(1),
                          numSamp, wetMix);
        }
        continue;
      }

      if (!ps.plugin)
        continue;

      const int reqCh = juce::jmax(numCh,
                                   juce::jmax(ps.plugin->getTotalNumInputChannels(),
                                              ps.plugin->getTotalNumOutputChannels()));

      if (reqCh > numCh || isPar || wetMix < 0.999f || isRamping) {
        if (scratchBuffer.getNumChannels() < reqCh || scratchBuffer.getNumSamples() < numSamp)
          scratchBuffer.setSize(reqCh, numSamp, false, false, true);
        juce::AudioBuffer<float> fxView(scratchBuffer.getArrayOfWritePointers(), reqCh, numSamp);
        for (int ch = 0; ch < numCh; ++ch)
          fxView.copyFrom(ch, 0, buffer, ch, 0, numSamp);
        for (int ch = numCh; ch < reqCh; ++ch)
          fxView.clear(ch, 0, numSamp);

        const bool ok = FanfareLog::safeExecutePluginCall([&]() {
          ps.plugin->processBlock(fxView, midiMessages);
        }, "Pedalboard processBlock", i);

        if (ok) {
          const float invN = 1.0f / (float)numSamp;
          for (int ch = 0; ch < numCh; ++ch) {
            const float *w = fxView.getReadPointer(ch);
            float *d = buffer.getWritePointer(ch);
            for (int s = 0; s < numSamp; ++s) {
              const float g = prevGain + (nextGain - prevGain) * ((float)s * invN);
              if (isPar)
                d[s] += w[s] * wetMix * g;
              else {
                const float blend = wetMix * g;
                d[s] = d[s] * (1.0f - blend) + w[s] * blend;
              }
            }
          }
        }
      } else {
        FanfareLog::safeExecutePluginCall([&]() {
          ps.plugin->processBlock(buffer, midiMessages);
        }, "Pedalboard processBlock", i);
      }
    }

    const float outL = measurePeak(buffer.getReadPointer(0), numSamp);
    const float outR = numCh > 1 ? measurePeak(buffer.getReadPointer(1), numSamp) : outL;
    outputPeakL.store(std::max(outL, outputPeakL.load(std::memory_order_relaxed) * 0.85f),
                      std::memory_order_relaxed);
    outputPeakR.store(std::max(outR, outputPeakR.load(std::memory_order_relaxed) * 0.85f),
                      std::memory_order_relaxed);
  }

  // ---- Message-thread pedal management ----
  std::unique_ptr<juce::AudioPluginInstance> setPedalPlugin(
      int index,
      std::unique_ptr<juce::AudioPluginInstance> newPlugin,
      const juce::String &displayName,
      const juce::String &fileOrId,
      int uidVal) {
    if (index < 0 || index >= kMaxPedals)
      return newPlugin;
    if (newPlugin)
      newPlugin->prepareToPlay(lastSampleRate, lastBlockSize);
    std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
    {
      juce::SpinLock::ScopedLockType sl(pluginLock);
      auto &ps = pedals[(size_t)index];
      oldPlugin = std::move(ps.plugin);
      ps.nativeState.reset();
      ps.nativeType = NativeFxType::None;
      ps.plugin = std::move(newPlugin);
      ps.name = displayName;
      ps.path = fileOrId;
      ps.namPath.clear();
      ps.irPath.clear();
      ps.uid = uidVal;
      ps.cachedStateBase64.clear();
      ps.mix.store(1.0f);
      ps.trails.store(false);
      ps.bypassGain = 1.0f;
      ps.mixPickedUp = true;
      if (ps.plugin != nullptr)
        ps.enabled.store(true);
    }
    presetDirty = true;
    return oldPlugin;
  }

  std::unique_ptr<juce::AudioPluginInstance> setPedalNativeFx(int index, NativeFxType type) {
    if (index < 0 || index >= kMaxPedals || type == NativeFxType::None)
      return {};
    auto st = std::make_unique<NativeFxState>();
    st->prepare(lastSampleRate);
    std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
    {
      juce::SpinLock::ScopedLockType sl(pluginLock);
      auto &ps = pedals[(size_t)index];
      oldPlugin = std::move(ps.plugin);
      ps.nativeType = type;
      ps.nativeState = std::move(st);
      ps.name = nativeFxDisplayName(type);
      ps.path = nativeFxId(type);
      ps.namPath.clear();
      ps.irPath = (type == NativeFxType::DynCabIr) ? "builtin://warm_cab_2x12" : juce::String();
      ps.uid = 0;
      ps.cachedStateBase64.clear();
      ps.enabled.store(true);
      ps.bypassGain = 1.0f;
      ps.mixPickedUp = true;
      ps.trails.store(type == NativeFxType::PingPongDelay ||
                      type == NativeFxType::LushReverb);
      ps.mix.store(type == NativeFxType::Leslie122 ? 0.65f : 0.50f);
    }
    presetDirty = true;
    return oldPlugin;
  }

  bool setPedalNamPath(int index, const juce::String &path, juce::String *errOut = nullptr) {
    if (index < 0 || index >= kMaxPedals)
      return false;
    juce::File f(path);
    juce::String err;
    double sr = 44100.0;
    int bs = 2048;
    {
      juce::SpinLock::ScopedLockType sl(pluginLock);
      auto &ps = pedals[(size_t)index];
      if (ps.nativeType != NativeFxType::NamAmp || ps.nativeState == nullptr) {
        if (errOut) *errOut = "Slot is not a NAM Amp pedal.";
        return false;
      }
      sr = lastSampleRate;
      bs = lastBlockSize;
    }

    // Parse & prewarm NAM model completely off-lock so the audio callback never stalls.
    auto nextEngine = std::make_unique<NamEngine>();
    nextEngine->prepare(sr, juce::jmax(2048, bs));
    if (!nextEngine->loadModel(f, err)) {
      if (errOut) *errOut = err;
      return false;
    }

    std::unique_ptr<NamEngine> oldEngine;
    {
      juce::SpinLock::ScopedLockType sl(pluginLock);
      auto &ps = pedals[(size_t)index];
      if (ps.nativeType != NativeFxType::NamAmp || ps.nativeState == nullptr) {
        if (errOut) *errOut = "Slot is not a NAM Amp pedal.";
        return false;
      }
      oldEngine = std::move(ps.nativeState->namEngine);
      ps.nativeState->namEngine = std::move(nextEngine);
      ps.namPath = f.getFullPathName();
      ps.name = "NAM: " + f.getFileNameWithoutExtension();
    }
    presetDirty = true;
    return true;
  }

  juce::String getPedalNamPath(int index) const {
    if (index < 0 || index >= kMaxPedals) return {};
    juce::SpinLock::ScopedLockType sl(pluginLock);
    return pedals[(size_t)index].namPath;
  }

  bool setPedalIrPath(int index, const juce::String &pathOrBuiltin) {
    if (index < 0 || index >= kMaxPedals || pathOrBuiltin.isEmpty())
      return false;
    double sr = 44100.0;
    int bs = 2048;
    {
      juce::SpinLock::ScopedLockType sl(pluginLock);
      auto &ps = pedals[(size_t)index];
      if (ps.nativeType != NativeFxType::DynCabIr || ps.nativeState == nullptr)
        return false;
      sr = lastSampleRate;
      bs = lastBlockSize;
    }

    // Load / synthesize IR off-lock so the audio thread never blocks on disk or FFT setup.
    auto nextIr = std::make_unique<FanfareDSP::ConvolutionReverb>();
    nextIr->prepare(sr, juce::jmax(2048, bs));
    if (!nextIr->loadPathOrPreset(pathOrBuiltin))
      return false;

    std::unique_ptr<FanfareDSP::ConvolutionReverb> oldIr;
    {
      juce::SpinLock::ScopedLockType sl(pluginLock);
      auto &ps = pedals[(size_t)index];
      if (ps.nativeType != NativeFxType::DynCabIr || ps.nativeState == nullptr)
        return false;
      oldIr = std::move(ps.nativeState->cabIr);
      ps.nativeState->cabIr = std::move(nextIr);
      ps.irPath = pathOrBuiltin;
      if (FanfareDSP::ConvolutionReverb::isBuiltinPath(pathOrBuiltin)) {
        const int idx = FanfareDSP::ConvolutionReverb::findBuiltinPresetIndex(pathOrBuiltin);
        if (idx >= 0)
          ps.name = FanfareDSP::ConvolutionReverb::getBuiltinPresets()[idx].displayName;
      } else {
        ps.name = "IR: " + juce::File(pathOrBuiltin).getFileNameWithoutExtension();
      }
    }
    presetDirty = true;
    return true;
  }

  juce::String getPedalIrPath(int index) const {
    if (index < 0 || index >= kMaxPedals) return {};
    juce::SpinLock::ScopedLockType sl(pluginLock);
    return pedals[(size_t)index].irPath;
  }

  std::unique_ptr<juce::AudioPluginInstance> clearPedal(int index) {
    if (index < 0 || index >= kMaxPedals)
      return {};
    std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
    {
      juce::SpinLock::ScopedLockType sl(pluginLock);
      auto &ps = pedals[(size_t)index];
      oldPlugin = std::move(ps.plugin);
      ps.nativeState.reset();
      ps.nativeType = NativeFxType::None;
      ps.name.clear();
      ps.path.clear();
      ps.namPath.clear();
      ps.irPath.clear();
      ps.uid = 0;
      ps.cachedStateBase64.clear();
      ps.enabled.store(true);
      ps.parallel.store(false);
      ps.mix.store(1.0f);
      ps.bypassCc.store(-1);
      ps.mixCc.store(-1);
      ps.trails.store(false);
      ps.bypassGain = 1.0f;
      ps.mixPickedUp = true;
    }
    presetDirty = true;
    return oldPlugin;
  }

  void swapPedals(int a, int b) {
    if (a < 0 || a >= kMaxPedals || b < 0 || b >= kMaxPedals || a == b)
      return;
    juce::SpinLock::ScopedLockType sl(pluginLock);
    auto &pa = pedals[(size_t)a];
    auto &pb = pedals[(size_t)b];
    std::swap(pa.plugin, pb.plugin);
    std::swap(pa.nativeState, pb.nativeState);
    std::swap(pa.nativeType, pb.nativeType);
    std::swap(pa.name, pb.name);
    std::swap(pa.path, pb.path);
    std::swap(pa.namPath, pb.namPath);
    std::swap(pa.irPath, pb.irPath);
    std::swap(pa.uid, pb.uid);
    std::swap(pa.cachedStateBase64, pb.cachedStateBase64);
    std::swap(pa.bypassGain, pb.bypassGain);
    std::swap(pa.mixPickedUp, pb.mixPickedUp);
    const bool ea = pa.enabled.load(), eb = pb.enabled.load();
    pa.enabled.store(eb); pb.enabled.store(ea);
    const bool pra = pa.parallel.load(), prb = pb.parallel.load();
    pa.parallel.store(prb); pb.parallel.store(pra);
    const float ma = pa.mix.load(), mb = pb.mix.load();
    pa.mix.store(mb); pb.mix.store(ma);
    const int bca = pa.bypassCc.load(), bcb = pb.bypassCc.load();
    pa.bypassCc.store(bcb); pb.bypassCc.store(bca);
    const int mca = pa.mixCc.load(), mcb = pb.mixCc.load();
    pa.mixCc.store(mcb); pb.mixCc.store(mca);
    const bool ta = pa.trails.load(), tb = pb.trails.load();
    pa.trails.store(tb); pb.trails.store(ta);
    presetDirty = true;
  }

  void clearAll() {
    std::vector<std::unique_ptr<juce::AudioPluginInstance>> toDestroy;
    {
      juce::SpinLock::ScopedLockType sl(pluginLock);
      for (auto &ps : pedals) {
        if (ps.plugin)
          toDestroy.push_back(std::move(ps.plugin));
        ps.nativeState.reset();
        ps.nativeType = NativeFxType::None;
        ps.name.clear();
        ps.path.clear();
        ps.namPath.clear();
        ps.irPath.clear();
        ps.uid = 0;
        ps.cachedStateBase64.clear();
        ps.enabled.store(true);
        ps.parallel.store(false);
        ps.mix.store(1.0f);
        ps.bypassCc.store(-1);
        ps.mixCc.store(-1);
        ps.trails.store(false);
        ps.bypassGain = 1.0f;
        ps.mixPickedUp = true;
      }
      for (auto &sc : scenes)
        sc = PedalScene{};
      activeScene.store(0);
    }
    for (auto &p : toDestroy) {
      if (p) {
        FanfareLog::safeExecutePluginCall([&]() {
          p->releaseResources();
          p.reset();
        }, "Pedalboard clearAll");
      }
    }
    presetName = "Default Board";
    presetDirty = false;
  }

  int getActivePedalCount() const {
    juce::SpinLock::ScopedLockType sl(pluginLock);
    int n = 0;
    for (const auto &ps : pedals)
      if (ps.plugin || ps.nativeType != NativeFxType::None || ps.path.isNotEmpty()) ++n;
    return n;
  }

  juce::AudioPluginInstance *getPedalPlugin(int idx) const {
    if (idx < 0 || idx >= kMaxPedals) return nullptr;
    juce::SpinLock::ScopedLockType sl(pluginLock);
    return pedals[(size_t)idx].plugin.get();
  }

  bool isPedalNative(int idx) const {
    if (idx < 0 || idx >= kMaxPedals) return false;
    juce::SpinLock::ScopedLockType sl(pluginLock);
    return pedals[(size_t)idx].nativeType != NativeFxType::None;
  }

  NativeFxType getPedalNativeType(int idx) const {
    if (idx < 0 || idx >= kMaxPedals) return NativeFxType::None;
    juce::SpinLock::ScopedLockType sl(pluginLock);
    return pedals[(size_t)idx].nativeType;
  }

  int getPedalBypassCc(int idx) const {
    return (idx >= 0 && idx < kMaxPedals) ? pedals[(size_t)idx].bypassCc.load(std::memory_order_relaxed) : -1;
  }
  void setPedalBypassCc(int idx, int cc) {
    if (idx >= 0 && idx < kMaxPedals) {
      pedals[(size_t)idx].bypassCc.store((cc >= 0 && cc <= 127) ? cc : -1, std::memory_order_relaxed);
      presetDirty = true;
    }
  }

  int getPedalMixCc(int idx) const {
    return (idx >= 0 && idx < kMaxPedals) ? pedals[(size_t)idx].mixCc.load(std::memory_order_relaxed) : -1;
  }
  void setPedalMixCc(int idx, int cc) {
    if (idx >= 0 && idx < kMaxPedals) {
      pedals[(size_t)idx].mixCc.store((cc >= 0 && cc <= 127) ? cc : -1, std::memory_order_relaxed);
      presetDirty = true;
    }
  }

  bool getPedalTrails(int idx) const {
    return (idx >= 0 && idx < kMaxPedals) ? pedals[(size_t)idx].trails.load(std::memory_order_relaxed) : false;
  }
  void setPedalTrails(int idx, bool t) {
    if (idx >= 0 && idx < kMaxPedals) {
      pedals[(size_t)idx].trails.store(t, std::memory_order_relaxed);
      presetDirty = true;
    }
  }

  // ---- 4 Gapless Scenes (A/B/C/D) ----
  void saveScene(int s) {
    if (s < 0 || s >= 4) return;
    auto &sc = scenes[(size_t)s];
    for (int i = 0; i < kMaxPedals; ++i) {
      sc.enabled[(size_t)i] = pedals[(size_t)i].enabled.load(std::memory_order_relaxed);
      sc.mix[(size_t)i] = pedals[(size_t)i].mix.load(std::memory_order_relaxed);
    }
    sc.populated = true;
    activeScene.store(s, std::memory_order_relaxed);
    presetDirty = true;
  }

  bool recallScene(int s) {
    if (s < 0 || s >= 4 || !scenes[(size_t)s].populated)
      return false;
    recallSceneInternal(s);
    return true;
  }

  bool isScenePopulated(int s) const {
    return (s >= 0 && s < 4) ? scenes[(size_t)s].populated : false;
  }
  int getActiveScene() const { return activeScene.load(std::memory_order_relaxed); }

  int getSceneCc(int s) const {
    return (s >= 0 && s < 4) ? sceneCc[(size_t)s].load(std::memory_order_relaxed) : -1;
  }
  void setSceneCc(int s, int cc) {
    if (s >= 0 && s < 4) {
      sceneCc[(size_t)s].store((cc >= 0 && cc <= 127) ? cc : -1, std::memory_order_relaxed);
      presetDirty = true;
    }
  }

  // ---- MIDI Learn & Control Accessors ----
  void startMidiLearn(int kind, int index = -1) {
    learnIndex.store(index, std::memory_order_relaxed);
    learnKind.store(kind, std::memory_order_relaxed);
  }
  void cancelMidiLearn() {
    learnKind.store(LearnNone, std::memory_order_relaxed);
    learnIndex.store(-1, std::memory_order_relaxed);
  }
  int getLearnKind() const { return learnKind.load(std::memory_order_relaxed); }
  int getLearnIndex() const { return learnIndex.load(std::memory_order_relaxed); }

  int getTunerCc() const { return tunerCc.load(std::memory_order_relaxed); }
  void setTunerCc(int cc) { tunerCc.store((cc >= 0 && cc <= 127) ? cc : -1, std::memory_order_relaxed); presetDirty = true; }
  int getPrevPresetCc() const { return prevPresetCc.load(std::memory_order_relaxed); }
  void setPrevPresetCc(int cc) { prevPresetCc.store((cc >= 0 && cc <= 127) ? cc : -1, std::memory_order_relaxed); presetDirty = true; }
  int getNextPresetCc() const { return nextPresetCc.load(std::memory_order_relaxed); }
  void setNextPresetCc(int cc) { nextPresetCc.store((cc >= 0 && cc <= 127) ? cc : -1, std::memory_order_relaxed); presetDirty = true; }

  bool isSoftTakeover() const { return softTakeover.load(std::memory_order_relaxed); }
  void setSoftTakeover(bool st) { softTakeover.store(st, std::memory_order_relaxed); presetDirty = true; }

  void clearAllMidiMappings() {
    for (auto &ps : pedals) {
      ps.bypassCc.store(-1, std::memory_order_relaxed);
      ps.mixCc.store(-1, std::memory_order_relaxed);
    }
    for (auto &sc : sceneCc)
      sc.store(-1, std::memory_order_relaxed);
    tunerCc.store(-1, std::memory_order_relaxed);
    prevPresetCc.store(-1, std::memory_order_relaxed);
    nextPresetCc.store(-1, std::memory_order_relaxed);
    cancelMidiLearn();
    presetDirty = true;
  }

  uint32_t getUiSyncCounter() const { return uiSyncCounter.load(std::memory_order_relaxed); }
  int consumePendingPresetDelta() { return pendingPresetDelta.exchange(0, std::memory_order_relaxed); }

  // ---- Tuner & Meters ----
  void setTunerActive(bool on) { tunerActive.store(on, std::memory_order_relaxed); }
  bool isTunerActive() const { return tunerActive.load(std::memory_order_relaxed); }
  void setTunerMute(bool m) { tunerMute.store(m, std::memory_order_relaxed); }
  bool isTunerMute() const { return tunerMute.load(std::memory_order_relaxed); }
  float getTunerFreqHz() const { return tunerFreqHz.load(std::memory_order_relaxed); }
  float getTunerConfidence() const { return tunerConfidence.load(std::memory_order_relaxed); }
  float getInputPeakL() const { return inputPeakL.load(std::memory_order_relaxed); }
  float getInputPeakR() const { return inputPeakR.load(std::memory_order_relaxed); }
  float getOutputPeakL() const { return outputPeakL.load(std::memory_order_relaxed); }
  float getOutputPeakR() const { return outputPeakR.load(std::memory_order_relaxed); }

  juce::String getPedalName(int idx) const {
    if (idx < 0 || idx >= kMaxPedals) return {};
    juce::SpinLock::ScopedLockType sl(pluginLock);
    return pedals[(size_t)idx].name;
  }

  bool isPedalEnabled(int idx) const {
    return (idx >= 0 && idx < kMaxPedals) ? pedals[(size_t)idx].enabled.load() : false;
  }
  void setPedalEnabled(int idx, bool e) {
    if (idx >= 0 && idx < kMaxPedals) {
      pedals[(size_t)idx].enabled.store(e);
      presetDirty = true;
    }
  }

  bool isPedalParallel(int idx) const {
    return (idx >= 0 && idx < kMaxPedals) ? pedals[(size_t)idx].parallel.load() : false;
  }
  void setPedalParallel(int idx, bool p) {
    if (idx >= 0 && idx < kMaxPedals) {
      pedals[(size_t)idx].parallel.store(p);
      presetDirty = true;
    }
  }

  float getPedalMix(int idx) const {
    return (idx >= 0 && idx < kMaxPedals) ? pedals[(size_t)idx].mix.load() : 1.0f;
  }
  void setPedalMix(int idx, float m) {
    if (idx >= 0 && idx < kMaxPedals) {
      pedals[(size_t)idx].mix.store(juce::jlimit(0.0f, 1.0f, m));
      presetDirty = true;
    }
  }

  juce::String getCurrentPresetName() const { return presetName; }
  void setCurrentPresetName(const juce::String &n, bool dirty = false) {
    presetName = n;
    presetDirty = dirty;
  }
  bool isPresetDirty() const { return presetDirty; }

  // ---- Serialization (Song JSON + Pedalboard Presets) ----
  juce::var getState() const {
    auto *root = new juce::DynamicObject();
    root->setProperty("presetName", presetName);
    root->setProperty("enabled", enabled.load());
    juce::Array<juce::var> arr;
    juce::SpinLock::ScopedLockType sl(pluginLock);
    for (int i = 0; i < kMaxPedals; ++i) {
      const auto &ps = pedals[(size_t)i];
      if (!ps.plugin && ps.nativeType == NativeFxType::None && ps.path.isEmpty()) {
        arr.add(juce::var());
        continue;
      }
      auto *po = new juce::DynamicObject();
      po->setProperty("name", ps.name);
      po->setProperty("path", ps.path);
      po->setProperty("uid", ps.uid);
      if (ps.nativeType != NativeFxType::None)
        po->setProperty("nativeId", nativeFxId(ps.nativeType));
      if (ps.namPath.isNotEmpty())
        po->setProperty("namPath", ps.namPath);
      if (ps.irPath.isNotEmpty())
        po->setProperty("irPath", ps.irPath);
      po->setProperty("enabled", ps.enabled.load());
      po->setProperty("parallel", ps.parallel.load());
      po->setProperty("mix", (double)ps.mix.load());
      po->setProperty("bypassCc", ps.bypassCc.load());
      po->setProperty("mixCc", ps.mixCc.load());
      po->setProperty("trails", ps.trails.load());
      if (ps.plugin) {
        juce::MemoryBlock blob;
        FanfareLog::safeExecutePluginCall([&]() {
          ps.plugin->getStateInformation(blob);
        }, "Pedalboard getStateInformation (" + ps.name + ")");
        po->setProperty("state", blob.toBase64Encoding());
      } else if (ps.cachedStateBase64.isNotEmpty()) {
        po->setProperty("state", ps.cachedStateBase64);
      }
      arr.add(juce::var(po));
    }
    root->setProperty("pedals", arr);
    root->setProperty("activeScene", activeScene.load());
    root->setProperty("tunerCc", tunerCc.load());
    root->setProperty("prevPresetCc", prevPresetCc.load());
    root->setProperty("nextPresetCc", nextPresetCc.load());
    root->setProperty("softTakeover", softTakeover.load());

    juce::Array<juce::var> scCcArr;
    for (int s = 0; s < 4; ++s)
      scCcArr.add(sceneCc[(size_t)s].load());
    root->setProperty("sceneCc", scCcArr);

    juce::Array<juce::var> scArr;
    for (int s = 0; s < 4; ++s) {
      const auto &sc = scenes[(size_t)s];
      auto *so = new juce::DynamicObject();
      so->setProperty("populated", sc.populated);
      juce::Array<juce::var> enA, mxA;
      for (int i = 0; i < kMaxPedals; ++i) {
        enA.add(sc.enabled[(size_t)i]);
        mxA.add((double)sc.mix[(size_t)i]);
      }
      so->setProperty("enabled", enA);
      so->setProperty("mix", mxA);
      scArr.add(juce::var(so));
    }
    root->setProperty("scenes", scArr);
    return juce::var(root);
  }

  void applyBoardMetaState(const juce::var &state) {
    if (!state.isObject())
      return;
    tunerCc.store((int)state.getProperty("tunerCc", -1), std::memory_order_relaxed);
    prevPresetCc.store((int)state.getProperty("prevPresetCc", -1), std::memory_order_relaxed);
    nextPresetCc.store((int)state.getProperty("nextPresetCc", -1), std::memory_order_relaxed);
    softTakeover.store((bool)state.getProperty("softTakeover", true), std::memory_order_relaxed);
    if (auto *scCcArr = state.getProperty("sceneCc", juce::var()).getArray()) {
      for (int s = 0; s < 4 && s < scCcArr->size(); ++s)
        sceneCc[(size_t)s].store((int)scCcArr->getReference(s), std::memory_order_relaxed);
    }
    if (auto *scArr = state.getProperty("scenes", juce::var()).getArray()) {
      for (int s = 0; s < 4 && s < scArr->size(); ++s) {
        const auto &sv = scArr->getReference(s);
        if (!sv.isObject()) continue;
        auto &sc = scenes[(size_t)s];
        sc.populated = (bool)sv.getProperty("populated", false);
        if (auto *enA = sv.getProperty("enabled", juce::var()).getArray()) {
          for (int i = 0; i < kMaxPedals && i < enA->size(); ++i)
            sc.enabled[(size_t)i] = (bool)enA->getReference(i);
        }
        if (auto *mxA = sv.getProperty("mix", juce::var()).getArray()) {
          for (int i = 0; i < kMaxPedals && i < mxA->size(); ++i)
            sc.mix[(size_t)i] = (float)(double)mxA->getReference(i);
        }
      }
    }
    activeScene.store(juce::jlimit(0, 3, (int)state.getProperty("activeScene", 0)),
                      std::memory_order_relaxed);
  }

  static juce::File getPresetsDirectory() {
    auto dir = FanfareConstants::getAppDirectory().getChildFile("pedalboards");
    dir.createDirectory();
    return dir;
  }

  bool savePresetToFile(const juce::String &name,
                        const juce::String &folder = {}) {
    const auto clean = juce::File::createLegalFileName(name).trim();
    if (clean.isEmpty())
      return false;
    presetName = clean;
    presetDirty = false;
    auto targetDir = getPresetsDirectory();
    const auto cleanFolder = juce::File::createLegalFileName(folder).trim();
    if (cleanFolder.isNotEmpty()) {
      targetDir = targetDir.getChildFile(cleanFolder);
      targetDir.createDirectory();
    }
    auto file = targetDir.getChildFile(clean + ".json");
    juce::TemporaryFile tmp(file);
    if (tmp.getFile().replaceWithText(juce::JSON::toString(getState())))
      return tmp.overwriteTargetFileWithTemporary();
    return false;
  }

  static juce::StringArray listFolders() {
    juce::StringArray out;
    auto dir = getPresetsDirectory();
    if (dir.isDirectory()) {
      juce::Array<juce::File> subs;
      dir.findChildFiles(subs, juce::File::findDirectories, false);
      subs.sort();
      for (const auto &d : subs)
        out.add(d.getFileName());
    }
    return out;
  }

  static bool createFolder(const juce::String &folderName) {
    const auto clean = juce::File::createLegalFileName(folderName).trim();
    if (clean.isEmpty())
      return false;
    return getPresetsDirectory().getChildFile(clean).createDirectory().wasOk();
  }

  static bool deleteFolder(const juce::String &folderName) {
    const auto clean = juce::File::createLegalFileName(folderName).trim();
    if (clean.isEmpty())
      return false;
    auto dir = getPresetsDirectory().getChildFile(clean);
    return dir.isDirectory() ? dir.deleteRecursively() : false;
  }

  static std::vector<juce::File> listPresetFiles(const juce::String &folder = {}) {
    std::vector<juce::File> out;
    auto dir = getPresetsDirectory();
    const bool recursive = (folder == "__ALL__");
    if (!recursive && folder.isNotEmpty())
      dir = dir.getChildFile(juce::File::createLegalFileName(folder).trim());
    if (dir.isDirectory()) {
      juce::Array<juce::File> files;
      dir.findChildFiles(files, juce::File::findFiles, recursive, "*.json");
      files.sort();
      for (const auto &f : files)
        out.push_back(f);
    }
    return out;
  }

  static juce::String describePresetFile(const juce::File &file) {
    const auto parsed = juce::JSON::parse(file);
    auto *obj = parsed.getDynamicObject();
    if (obj == nullptr)
      return "Invalid preset";
    auto *arr = obj->getProperty("pedals").getArray();
    if (arr == nullptr)
      return "0 FX";
    juce::StringArray names;
    for (const auto &item : *arr) {
      if (auto *po = item.getDynamicObject()) {
        const auto nm = po->getProperty("name").toString();
        const auto nat = po->getProperty("nativeId").toString();
        const auto path = po->getProperty("path").toString();
        if (nat.isNotEmpty() || path.isNotEmpty())
          names.add(nm.isNotEmpty() ? nm : nat);
      }
    }
    if (names.isEmpty())
      return "Empty board";
    juce::String summary = juce::String(names.size()) + " FX: ";
    const int show = juce::jmin(3, names.size());
    for (int i = 0; i < show; ++i) {
      if (i > 0) summary += ", ";
      summary += names[i];
    }
    if (names.size() > show)
      summary += " +" + juce::String(names.size() - show);
    return summary;
  }

private:
  void processNativeFx(NativeFxType type, NativeFxState &st,
                       float *l, float *r, int n, float amt) noexcept {
    const float sr = (float)lastSampleRate;
    switch (type) {
    case NativeFxType::NamAmp: {
      if (st.namEngine)
        st.namEngine->process(l, r, n, amt);
      break;
    }
    case NativeFxType::TubeDrive: {
      const float pre = 1.0f + amt * 9.0f;
      const float comp = 1.0f / (1.0f + amt * 1.4f);
      for (int s = 0; s < n; ++s) {
        const float midL = 0.5f * (st.drivePrevL + l[s]);
        const float midR = 0.5f * (st.drivePrevR + r[s]);
        st.drivePrevL = l[s];
        st.drivePrevR = r[s];
        auto shape = [&](float x) {
          const float u = x * pre;
          return (FanfareSynth::Dsp::fastTanhf(u + 0.14f * u * u) - 0.11f) * comp;
        };
        l[s] = 0.5f * (shape(midL) + shape(l[s]));
        r[s] = 0.5f * (shape(midR) + shape(r[s]));
      }
      break;
    }
    case NativeFxType::AnalogPhaser: {
      const float rateHz = 0.28f + 1.2f * amt;
      const float inc = 6.2831853f * rateHz / sr;
      const float fb = 0.45f + 0.35f * amt;
      for (int s = 0; s < n; ++s) {
        st.phaserPhase += inc;
        if (st.phaserPhase >= 6.2831853f) st.phaserPhase -= 6.2831853f;
        const float sL = 0.5f + 0.5f * std::sin(st.phaserPhase);
        const float sR = 0.5f + 0.5f * std::cos(st.phaserPhase);
        const float fL = 180.0f * std::pow(16.0f, sL);
        const float fR = 180.0f * std::pow(16.0f, sR);
        const float kL = std::tan(3.1415926f * juce::jmin(fL, 0.40f * sr) / sr);
        const float kR = std::tan(3.1415926f * juce::jmin(fR, 0.40f * sr) / sr);
        const float aL = (1.0f - kL) / (1.0f + kL);
        const float aR = (1.0f - kR) / (1.0f + kR);
        float yL = l[s] + fb * st.phaserFbL;
        float yR = r[s] + fb * st.phaserFbR;
        for (int stg = 0; stg < 6; ++stg) {
          const float oL = aL * yL + st.phaserApL[(size_t)stg];
          st.phaserApL[(size_t)stg] = yL - aL * oL;
          yL = oL;
          const float oR = aR * yR + st.phaserApR[(size_t)stg];
          st.phaserApR[(size_t)stg] = yR - aR * oR;
          yR = oR;
        }
        st.phaserFbL = FanfareSynth::Dsp::fastTanhf(yL);
        st.phaserFbR = FanfareSynth::Dsp::fastTanhf(yR);
        const float wet = 0.55f * amt;
        l[s] = l[s] * (1.0f - 0.5f * wet) + yL * (0.5f * wet);
        r[s] = r[s] * (1.0f - 0.5f * wet) + yR * (0.5f * wet);
      }
      break;
    }
    case NativeFxType::JunoChorus: {
      st.chorusMix.setTarget(amt);
      st.chorus.process(l, r, n, FanfareSynth::Dsp::JunoChorus::Custom,
                        0.45f + 0.35f * amt, 0.45f + 0.35f * amt, st.chorusMix);
      break;
    }
    case NativeFxType::Leslie122: {
      st.leslie.setBypass(false);
      st.leslie.setMode(amt >= 0.5f ? 2 : 0);
      st.leslie.process(l, r, n);
      break;
    }
    case NativeFxType::OpticalTremolo: {
      const float rateHz = 2.0f + 5.5f * amt;
      const float inc = 6.2831853f * rateHz / sr;
      const float depth = 0.25f + 0.65f * amt;
      for (int s = 0; s < n; ++s) {
        st.tremPhase += inc;
        if (st.tremPhase >= 6.2831853f) st.tremPhase -= 6.2831853f;
        const float lfo = std::sin(st.tremPhase);
        l[s] *= 1.0f - depth * 0.5f * (1.0f + lfo);
        r[s] *= 1.0f - depth * 0.5f * (1.0f - lfo);
      }
      break;
    }
    case NativeFxType::PingPongDelay: {
      st.delayMix.setTarget(amt * 0.65f);
      st.delay.process(l, r, n, 0.36f, 0.22f + 0.45f * amt, 0.58f, st.delayMix);
      break;
    }
    case NativeFxType::LushReverb: {
      st.reverb.processStereo(l, r, n, FanfareDSP::LushReverb::Hall,
                              0.42f + 0.48f * amt, 0.45f, amt * 0.55f, 1.0f);
      break;
    }
    case NativeFxType::DynGate: {
      const float threshDb = -70.0f + amt * 52.0f;
      st.gateL.setThreshold(threshDb);
      st.gateR.setThreshold(threshDb);
      for (int s = 0; s < n; ++s) {
        l[s] = st.gateL.process(l[s]);
        r[s] = st.gateR.process(r[s]);
      }
      break;
    }
    case NativeFxType::DynEq: {
      if (std::abs(amt - st.cachedEqAmt) > 0.01f) {
        st.cachedEqAmt = amt;
        const float d = (amt - 0.5f) * 10.0f; // <50%: warm mid-scoop; >50%: presence/bite
        st.eqL.setBandGain(1, 2.0f);
        st.eqL.setBandGain(4, -0.5f * std::abs(d));
        st.eqL.setBandGain(6, d * 0.7f);
        st.eqL.setBandGain(7, d * 0.8f);
        st.eqR.setBandGain(1, 2.0f);
        st.eqR.setBandGain(4, -0.5f * std::abs(d));
        st.eqR.setBandGain(6, d * 0.7f);
        st.eqR.setBandGain(7, d * 0.8f);
      }
      for (int s = 0; s < n; ++s) {
        l[s] = st.eqL.process(l[s]);
        r[s] = st.eqR.process(r[s]);
      }
      break;
    }
    case NativeFxType::DynComp: {
      st.compL.setAmount(amt);
      st.compR.setAmount(amt);
      for (int s = 0; s < n; ++s) {
        l[s] = st.compL.process(l[s]);
        r[s] = st.compR.process(r[s]);
      }
      break;
    }
    case NativeFxType::DynCabIr: {
      if (st.cabIr) {
        float *ptrs[2] = {l, r};
        juce::AudioBuffer<float> view(ptrs, 2, n);
        st.cabIr->processBlock(view, true, amt);
      }
      break;
    }
    default:
      break;
    }
  }

  void recallSceneInternal(int s) noexcept {
    if (s < 0 || s >= 4 || !scenes[(size_t)s].populated)
      return;
    const auto &sc = scenes[(size_t)s];
    for (int i = 0; i < kMaxPedals; ++i) {
      auto &ps = pedals[(size_t)i];
      ps.enabled.store(sc.enabled[(size_t)i], std::memory_order_relaxed);
      ps.mix.store(juce::jlimit(0.0f, 1.0f, sc.mix[(size_t)i]), std::memory_order_relaxed);
      ps.mixPickedUp = false;
    }
    activeScene.store(s, std::memory_order_relaxed);
  }

  void analyzeTunerPitch() noexcept {
    constexpr int N = 2048;
    constexpr int W = 1024;
    const float sr = (float)lastSampleRate;
    if (sr < 8000.0f) {
      tunerFreqHz.store(0.0f, std::memory_order_relaxed);
      tunerConfidence.store(0.0f, std::memory_order_relaxed);
      return;
    }
    float energy = 0.0f;
    for (int i = 0; i < W; ++i) {
      const float x = tunerRing[(size_t)((tunerWritePos - W + i) & (N - 1))];
      energy += x * x;
    }
    const float rms = std::sqrt(energy / (float)W);
    if (rms < 0.004f) {
      tunerConfidence.store(0.0f, std::memory_order_relaxed);
      return;
    }

    const int minLag = juce::jmax(16, (int)(sr / 1100.0f));
    const int maxLag = juce::jmin(900, (int)(sr / 55.0f));
    float minCmnd = 10.0f;
    int bestTau = -1;
    float runningSum = 0.0f;
    std::array<float, 902> cmnd{};
    cmnd[0] = 1.0f;

    for (int tau = 1; tau <= maxLag; ++tau) {
      float diffSum = 0.0f;
      for (int i = 0; i < W; ++i) {
        const float a = tunerRing[(size_t)((tunerWritePos - W - tau + i) & (N - 1))];
        const float b = tunerRing[(size_t)((tunerWritePos - W + i) & (N - 1))];
        const float d = a - b;
        diffSum += d * d;
      }
      runningSum += diffSum;
      const float val = (runningSum > 1.0e-12f) ? (diffSum * (float)tau / runningSum) : 1.0f;
      cmnd[(size_t)tau] = val;
      if (tau >= minLag && val < 0.20f) {
        if (bestTau < 0 || val < minCmnd) {
          minCmnd = val;
          bestTau = tau;
        } else if (val > minCmnd + 0.05f) {
          break; // found first deep valley
        }
      }
    }

    if (bestTau <= minLag || bestTau >= maxLag) {
      tunerConfidence.store(0.0f, std::memory_order_relaxed);
      return;
    }

    const float s0 = cmnd[(size_t)(bestTau - 1)];
    const float s1 = cmnd[(size_t)bestTau];
    const float s2 = cmnd[(size_t)(bestTau + 1)];
    const float denom = 2.0f * (2.0f * s1 - s2 - s0);
    float betterTau = (float)bestTau;
    if (std::abs(denom) > 1.0e-6f)
      betterTau += (s0 - s2) / denom;

    if (betterTau > 10.0f) {
      tunerFreqHz.store(sr / betterTau, std::memory_order_relaxed);
      tunerConfidence.store(juce::jlimit(0.0f, 1.0f, 1.0f - minCmnd * 2.5f),
                            std::memory_order_relaxed);
    }
  }

  std::array<PedalSlot, kMaxPedals> pedals{};
  std::array<PedalScene, 4> scenes{};
  std::atomic<int> activeScene{0};
  std::array<std::atomic<int>, 4> sceneCc{};
  std::atomic<int> tunerCc{-1};
  std::atomic<int> prevPresetCc{-1};
  std::atomic<int> nextPresetCc{-1};
  std::atomic<bool> softTakeover{true};
  std::atomic<int> learnKind{LearnNone};
  std::atomic<int> learnIndex{-1};
  std::atomic<uint32_t> uiSyncCounter{0};
  std::atomic<int> pendingPresetDelta{0};
  std::array<uint8_t, 128> lastCcVal{};

  std::atomic<bool> tunerActive{false};
  std::atomic<bool> tunerMute{true};
  std::atomic<float> tunerFreqHz{0.0f};
  std::atomic<float> tunerConfidence{0.0f};
  std::atomic<float> inputPeakL{0.0f};
  std::atomic<float> inputPeakR{0.0f};
  std::atomic<float> outputPeakL{0.0f};
  std::atomic<float> outputPeakR{0.0f};
  std::array<float, 2048> tunerRing{};
  int tunerWritePos = 0;
  int tunerSamplesSinceAnalyze = 0;

  mutable juce::SpinLock pluginLock;
  juce::AudioBuffer<float> scratchBuffer;
  double lastSampleRate = 44100.0;
  int lastBlockSize = 512;
  juce::String presetName{"Default Board"};
  bool presetDirty = false;
};

} // namespace Fanfare
