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
    B3::Leslie122 leslie;
    FanfareSynth::Dsp::JunoChorus chorus;
    FanfareSynth::Dsp::PingPongDelay delay;
    FanfareDSP::LushReverb reverb;
    FanfareSynth::Dsp::OnePoleSmoother chorusMix;
    FanfareSynth::Dsp::OnePoleSmoother delayMix;
    FanfareDSP::SimpleGate gateL, gateR;
    FanfareDSP::SimpleEQ eqL, eqR;
    FanfareDSP::SimpleComp compL, compR;
    FanfareDSP::ConvolutionReverb cabIr;
    float cachedEqAmt = -1.0f;
    std::array<float, 6> phaserApL{};
    std::array<float, 6> phaserApR{};
    float phaserPhase = 0.0f;
    float phaserFbL = 0.0f, phaserFbR = 0.0f;
    float tremPhase = 0.0f;
    float drivePrevL = 0.0f, drivePrevR = 0.0f;

    void prepare(double sr) {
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
      cabIr.prepare(sr, 2048);
      cabIr.loadPresetByIndex(5); // Warm Tube Cab / Acoustic Space IR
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
    int uid = 0;
    juce::String cachedStateBase64;
    std::atomic<bool> enabled{true};
    std::atomic<bool> parallel{false}; // false = Series, true = Parallel wet blend
    std::atomic<float> mix{0.65f};     // 0..1
  };

  std::atomic<bool> enabled{false};

  PedalboardProcessor() {
    scratchBuffer.setSize(4, 512);
  }

  ~PedalboardProcessor() {
    clearAll();
  }

  void prepareToPlay(double sampleRate, int blockSize) {
    lastSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    lastBlockSize = blockSize > 0 ? blockSize : 512;
    scratchBuffer.setSize(juce::jmax(4, scratchBuffer.getNumChannels()),
                          lastBlockSize, false, false, true);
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
    if (!enabled.load(std::memory_order_relaxed))
      return;

    juce::SpinLock::ScopedTryLockType lock(pluginLock);
    if (!lock.isLocked())
      return;

    const int numCh = buffer.getNumChannels();
    const int numSamp = buffer.getNumSamples();
    if (numCh <= 0 || numSamp <= 0)
      return;

    for (int i = 0; i < kMaxPedals; ++i) {
      auto &ps = pedals[(size_t)i];
      if (!ps.enabled.load(std::memory_order_relaxed))
        continue;

      const bool isPar = ps.parallel.load(std::memory_order_relaxed);
      const float wetMix = ps.mix.load(std::memory_order_relaxed);

      if (ps.nativeType != NativeFxType::None && ps.nativeState != nullptr) {
        if (numCh < 2)
          continue;
        if (isPar) {
          if (scratchBuffer.getNumChannels() < 2 || scratchBuffer.getNumSamples() < numSamp)
            scratchBuffer.setSize(2, numSamp, false, false, true);
          scratchBuffer.copyFrom(0, 0, buffer, 0, 0, numSamp);
          scratchBuffer.copyFrom(1, 0, buffer, 1, 0, numSamp);
          processNativeFx(ps.nativeType, *ps.nativeState,
                          scratchBuffer.getWritePointer(0),
                          scratchBuffer.getWritePointer(1),
                          numSamp, wetMix);
          buffer.addFrom(0, 0, scratchBuffer, 0, 0, numSamp, wetMix);
          buffer.addFrom(1, 0, scratchBuffer, 1, 0, numSamp, wetMix);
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

      if (reqCh > numCh || isPar || wetMix < 0.999f) {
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
          if (isPar) {
            for (int ch = 0; ch < numCh; ++ch)
              buffer.addFrom(ch, 0, fxView, ch, 0, numSamp, wetMix);
          } else {
            for (int ch = 0; ch < numCh; ++ch) {
              if (wetMix >= 0.999f)
                buffer.copyFrom(ch, 0, fxView, ch, 0, numSamp);
              else {
                buffer.applyGain(ch, 0, numSamp, 1.0f - wetMix);
                buffer.addFrom(ch, 0, fxView, ch, 0, numSamp, wetMix);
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
      ps.uid = uidVal;
      ps.cachedStateBase64.clear();
      ps.mix.store(1.0f);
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
      ps.uid = 0;
      ps.cachedStateBase64.clear();
      ps.enabled.store(true);
      ps.mix.store(type == NativeFxType::Leslie122 ? 0.65f : 0.50f);
    }
    presetDirty = true;
    return oldPlugin;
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
      ps.uid = 0;
      ps.cachedStateBase64.clear();
      ps.enabled.store(true);
      ps.parallel.store(false);
      ps.mix.store(1.0f);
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
    std::swap(pa.uid, pb.uid);
    std::swap(pa.cachedStateBase64, pb.cachedStateBase64);
    const bool ea = pa.enabled.load(), eb = pb.enabled.load();
    pa.enabled.store(eb); pb.enabled.store(ea);
    const bool pra = pa.parallel.load(), prb = pb.parallel.load();
    pa.parallel.store(prb); pb.parallel.store(pra);
    const float ma = pa.mix.load(), mb = pb.mix.load();
    pa.mix.store(mb); pb.mix.store(ma);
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
        ps.uid = 0;
        ps.cachedStateBase64.clear();
        ps.enabled.store(true);
        ps.parallel.store(false);
        ps.mix.store(1.0f);
      }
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
      po->setProperty("enabled", ps.enabled.load());
      po->setProperty("parallel", ps.parallel.load());
      po->setProperty("mix", (double)ps.mix.load());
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
    return juce::var(root);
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
      float *ptrs[2] = {l, r};
      juce::AudioBuffer<float> view(ptrs, 2, n);
      st.cabIr.processBlock(view, true, amt);
      break;
    }
    default:
      break;
    }
  }

  std::array<PedalSlot, kMaxPedals> pedals{};
  mutable juce::SpinLock pluginLock;
  juce::AudioBuffer<float> scratchBuffer;
  double lastSampleRate = 44100.0;
  int lastBlockSize = 512;
  juce::String presetName{"Default Board"};
  bool presetDirty = false;
};

} // namespace Fanfare
