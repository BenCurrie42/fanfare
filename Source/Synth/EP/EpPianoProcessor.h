#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <map>
#include <vector>

#include "../../FanfareConstants.h"
#include "../../LushReverb.h"
#include "../B3/B3Leslie122.h"
#include "../dsp/JunoChorus.h"
#include "../dsp/PingPongDelay.h"
#include "../dsp/SynthDspMath.h"

// ============================================================================
// EpPianoProcessor — "HotelBar" built-in electric piano (v5 Physical Model).
// Physics/DSP roadmap: docs/epianoplan.md
//
// Two distinct electromechanical engines:
//
//   * Rhodes (Room 73):
//       - Pure phase-aligned tine fundamental + coupled tonebar beating twin
//         fed into a deeply driven 3D magnetic dipole pickup (dPhi/dt at 2x
//         oversampling) -> zero-mud, velocity-driven chewy 2f/3f/4f/5f BARK
//         that cleans up smoothly into singing tonebar sustain.
//       - In-tune glassy bell harmonics (2f, 3f, 4f, 6f — zero sour pitch clash)
//         plus an ultra-short (18-30 ms) metallic cantilever tine-tip "tink"
//         and neoprene hammer "tock".
//       - Resonant pickup-coil RLC SVF + Suitcase/Twin preamp & stereo auto-pan.
//
//   * Wurlitzer 200A (Room 200A):
//       - High-excursion asymmetric electrostatic comb pickup (C(x) =
//         1 / (1 - a*tanh(x)), dC/dt at 2x oversampling) + persistent woody
//         2f/3f reed body -> unmistakably hollow, reedy, woody waveform even
//         at soft/medium velocity (never a sine wave!), exploding into snarling
//         midrange 200A bark at forte.
//       - Post-sum asymmetric 2-stage NPN transistor preamp + dual 4"x8"
//         speaker voicing (115 Hz HPF, 340 Hz body, 1.45 kHz honk, 5.2 kHz LPF)
//         + mono Twin-T lamp/LDR tremolo.
// ============================================================================

class EpPianoProcessor {
public:
  std::atomic<bool> enabled{false};

  enum Mode : int { Rhodes = 0, Wurli = 1 };
  static constexpr int kMaxVoices = 32;
  static constexpr int kMaxPartials = 8;

  struct PresetEntry {
    juce::String name;
    juce::String category;
    juce::String provenance;
    bool isUser = false;
    juce::File file;
  };

  // ---- Parameters (all atomics; safe to set from UI/message thread) ----
  std::atomic<int>   mode{0};           // Mode: 0 Rhodes, 1 Wurli
  std::atomic<float> volume{0.80f};     // 0..1 master
  std::atomic<float> tone{0.58f};       // 0..1 pickup/preamp brightness
  std::atomic<float> bark{0.58f};       // 0..1 pickup excursion / bite (THE BARK)
  std::atomic<float> ampDrive{0.18f};   // 0..1 velocity-responsive amp tube/transistor breakup
  std::atomic<float> decay{0.62f};      // 0..1 sustain length of tines/reeds
  std::atomic<float> tremRate{0.35f};   // 0..1 -> 0.5..9 Hz (Stereo optical tremolo)
  std::atomic<float> tremDepth{0.0f};   // 0..1 (scaled by mod wheel CC1)
  std::atomic<float> velCurve{0.50f};   // 0..1 velocity response exponent
  std::atomic<float> stereoWidth{0.55f};// 0..1 key-dependent pan spread
  std::atomic<float> phaserMix{0.0f};   // 0..1 6-stage analog stereo phaser
  std::atomic<float> chorusMix{0.0f};   // 0..1 smooth Juno BBD stereo chorus
  std::atomic<float> leslieAmt{0.0f};   // 0 = off, 0.01..0.49 = Slow, 0.50..1.0 = Fast Leslie 122
  std::atomic<float> delayMix{0.0f};    // 0..1 warm stereo ping-pong delay
  std::atomic<float> roomMix{0.20f};    // 0..1 LushReverb studio room

  EpPianoProcessor() {
    uiMidiQueue.ensureSize(2048);
    mergedMidi.ensureSize(4096);
    loadPresetByName("Mark II Ballad");
    presetDirty.store(false);
    refreshPresetCatalog();
  }

  void prepare(double sampleRate, int maxBlockSize = 8192) {
    sr = sampleRate > 8000.0 ? sampleRate : 44100.0;
    maxBlock = juce::jmax(1, maxBlockSize);
    const int scratchLen = juce::jmax(maxBlock, 8192);
    scratchL.assign((size_t)scratchLen, 0.0f);
    scratchR.assign((size_t)scratchLen, 0.0f);
    // 2x oversampled pickup anti-aliasing 1-pole (~15.5 kHz at 2*sr)
    aaLpCoef = 1.0f - std::exp(-kTwoPi * juce::jmin(15500.0f, 0.36f * (float)sr) / (2.0f * (float)sr));
    thunkLpCoef = 1.0f - std::exp(-kTwoPi * 520.0f / (float)sr);
    pedalLpCoef = 1.0f - std::exp(-kTwoPi * 280.0f / (float)sr);
    setupCabinetEq();
    setupSympatheticTank();
    chorus.prepare(sr);
    chorusMixSmoother.prepare(sr, 0.015, chorusMix.load());
    leslie.prepare(sr);
    leslie.setCabinetType(B3::Leslie122::Cab122Open);
    leslie.setRoomMix(0.18f);
    leslie.setWarmth(0.35f);
    leslie.setBypass(true);
    delay.prepare(sr, 0.36f);
    delayMixSmoother.prepare(sr, 0.015, delayMix.load());
    roomReverb.prepare(sr);
    phaserPhase = 0.0f;
    phaserFbL = phaserFbR = 0.0f;
    phaserApL.fill(0.0f);
    phaserApR.fill(0.0f);
    for (auto &v : voices)
      v = Voice{};
    bendSmoothed = 1.0f;
    volSmoothed = volume.load();
    tremPhase = 0.0f;
    tremSlew = 0.0f;
    dcX1L = dcY1L = dcX1R = dcY1R = 0.0f;
    pedalNoiseAmp = pedalNoiseLp = 0.0f;
    sympMixSmoothed = 0.0f;
    reset();
  }

  void reset() {
    for (auto &v : voices)
      v.active = false;
    pedalDown = false;
    tremPhase = 0.0f;
    tremSlew = 0.0f;
    tremIndicator.store(0.0f, std::memory_order_relaxed);
    dcX1L = dcY1L = dcX1R = dcY1R = 0.0f;
    pedalNoiseAmp = pedalNoiseLp = 0.0f;
    sympMixSmoothed = 0.0f;
    clearCabinetState();
    chorus.reset();
    leslie.reset();
    delay.reset();
    roomReverb.reset();
    phaserPhase = 0.0f;
    phaserFbL = phaserFbR = 0.0f;
    phaserApL.fill(0.0f);
    phaserApR.fill(0.0f);
    volSmoothed = volume.load();
    bendSmoothed = 1.0f;
    peakL.store(0.0f);
    peakR.store(0.0f);
    idleSilenceSamples = 0;
  }

  void panicNow() {
    for (auto &v : voices)
      v.active = false;
    pedalDown = false;
  }

  void allNotesOff() { requestPanic(); }
  void requestPanic() { panicPending.store(true, std::memory_order_release); }

  int getActiveVoices() const {
    int n = 0;
    for (const auto &v : voices)
      if (v.active)
        ++n;
    return n;
  }
  float getOutputPeakL() const { return peakL.load(std::memory_order_relaxed); }
  float getOutputPeakR() const { return peakR.load(std::memory_order_relaxed); }
  float getTremIndicator() const { return tremIndicator.load(std::memory_order_relaxed); }

  // ---- UI helpers ----
  void injectNote(int note, bool on, float vel = 0.85f) {
    const int n = juce::jlimit(0, 127, note);
    juce::MidiMessage m = on
        ? juce::MidiMessage::noteOn(1, n,
              (juce::uint8)juce::jlimit(1, 127, (int)(vel * 127.0f)))
        : juce::MidiMessage::noteOff(1, n);
    juce::SpinLock::ScopedLockType sl(uiMidiLock);
    uiMidiQueue.addEvent(m, 0);
  }
  void setUiModWheel(float norm) {
    uiModWheelPending.store(juce::jlimit(0, 127, (int)std::lround(norm * 127.0f)),
                            std::memory_order_release);
  }
  void setUiPitchBend(float bipolar) {
    uiPitchBendPending.store(8192 + (int)(bipolar * 8191.0f),
                             std::memory_order_release);
  }

  // ---- Presets ----
  juce::String getCurrentPresetName() const { return presetName; }
  juce::String getCurrentPresetProvenance() const { return "HotelBar"; }
  juce::String getCurrentPresetCategory() const { return "E-Piano"; }
  int getCurrentPresetIndex() const { return currentPresetIndex; }
  bool isPresetDirty() const { return presetDirty.load(); }
  const std::vector<PresetEntry> &getPresetCatalog() const { return catalog; }

  static juce::File userPresetDir() {
    return FanfareConstants::getAppDirectory().getChildFile("ep-presets");
  }

  void refreshPresetCatalog() {
    catalog.clear();
    auto dir = userPresetDir();
    if (dir.isDirectory()) {
      auto files = dir.findChildFiles(juce::File::findFiles, false, "*.json");
      files.sort();
      for (const auto &f : files) {
        PresetEntry e;
        e.name = f.getFileNameWithoutExtension();
        e.category = "User";
        e.provenance = "USER";
        e.isUser = true;
        e.file = f;
        catalog.push_back(e);
      }
    }
    for (const auto &fp : kFactoryPresets) {
      PresetEntry e;
      e.name = fp.name;
      e.category = "Factory";
      e.provenance = "HotelBar";
      catalog.push_back(e);
    }
    syncCatalogIndex();
  }

  void loadPresetAtIndex(int idx) {
    if (idx < 0 || idx >= (int)catalog.size())
      return;
    const auto &e = catalog[(size_t)idx];
    if (e.isUser && e.file.existsAsFile()) {
      auto v = juce::JSON::parse(e.file);
      if (v.isObject()) {
        auto state = v.getProperty("state", juce::var());
        if (state.isObject()) {
          applyState(state, true);
          presetName = v.getProperty("presetName", e.name).toString();
          presetDirty.store(false);
          syncCatalogIndex();
          return;
        }
      }
    }
    loadPresetByName(e.name);
  }

  void loadPresetByName(const juce::String &name) {
    for (const auto &fp : kFactoryPresets) {
      if (name.equalsIgnoreCase(fp.name)) {
        applyFactoryPreset(fp);
        presetName = fp.name;
        presetDirty.store(false);
        syncCatalogIndex();
        return;
      }
    }
    auto file = userPresetDir().getChildFile(
        juce::File::createLegalFileName(name) + ".json");
    if (file.existsAsFile()) {
      auto v = juce::JSON::parse(file);
      if (v.isObject() && v.getProperty("state", juce::var()).isObject()) {
        applyState(v.getProperty("state", juce::var()), true);
        presetName = name;
        presetDirty.store(false);
        syncCatalogIndex();
        return;
      }
    }
  }

  bool saveUserPreset(const juce::String &name) {
    auto dir = userPresetDir();
    if (!dir.isDirectory() && !dir.createDirectory())
      return false;
    auto *obj = new juce::DynamicObject();
    obj->setProperty("presetName", name);
    obj->setProperty("state", getState());
    auto file = dir.getChildFile(juce::File::createLegalFileName(name) + ".json");
    presetName = name;
    presetDirty.store(false);
    syncCatalogIndex();
    return file.replaceWithText(juce::JSON::toString(juce::var(obj)));
  }

  // ---- State ----
  juce::var getState() const {
    auto *o = new juce::DynamicObject();
    o->setProperty("version", 1);
    o->setProperty("enabled", enabled.load());
    o->setProperty("presetName", presetName);
    o->setProperty("presetDirty", presetDirty.load());
    o->setProperty("mode", mode.load());
    o->setProperty("volume", (double)volume.load());
    o->setProperty("tone", (double)tone.load());
    o->setProperty("bark", (double)bark.load());
    o->setProperty("drive", (double)ampDrive.load());
    o->setProperty("decay", (double)decay.load());
    o->setProperty("tremRate", (double)tremRate.load());
    o->setProperty("tremDepth", (double)tremDepth.load());
    o->setProperty("velCurve", (double)velCurve.load());
    o->setProperty("width", (double)stereoWidth.load());
    o->setProperty("phaser", (double)phaserMix.load());
    o->setProperty("chorus", (double)chorusMix.load());
    o->setProperty("leslie", (double)leslieAmt.load());
    o->setProperty("delay", (double)delayMix.load());
    o->setProperty("room", (double)roomMix.load());
    auto *ccObj = new juce::DynamicObject();
    {
      juce::SpinLock::ScopedLockType sl(ccMapLock);
      for (const auto &kv : ccMap_)
        ccObj->setProperty(kv.first, kv.second);
    }
    o->setProperty("ccMap", juce::var(ccObj));
    return juce::var(o);
  }

  bool applyState(const juce::var &v, bool preserveEnabledIfMissing = true) {
    auto *obj = v.getDynamicObject();
    if (obj == nullptr)
      return false;
    if (obj->hasProperty("enabled"))
      enabled.store((bool)obj->getProperty("enabled"));
    else if (!preserveEnabledIfMissing)
      enabled.store(false);
    if (obj->hasProperty("presetName"))
      presetName = obj->getProperty("presetName").toString();
    presetDirty.store(obj->hasProperty("presetDirty")
                          ? (bool)obj->getProperty("presetDirty") : false);
    if (obj->hasProperty("mode"))
      mode.store(juce::jlimit(0, 1, (int)obj->getProperty("mode")));
    if (obj->hasProperty("volume"))   volume.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("volume")));
    if (obj->hasProperty("tone"))     tone.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("tone")));
    if (obj->hasProperty("bark"))     bark.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("bark")));
    if (obj->hasProperty("drive"))    ampDrive.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("drive")));
    if (obj->hasProperty("decay"))    decay.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("decay")));
    if (obj->hasProperty("tremRate")) tremRate.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("tremRate")));
    if (obj->hasProperty("tremDepth"))tremDepth.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("tremDepth")));
    if (obj->hasProperty("velCurve")) velCurve.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("velCurve")));
    if (obj->hasProperty("width"))    stereoWidth.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("width")));
    if (obj->hasProperty("phaser"))   phaserMix.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("phaser")));
    if (obj->hasProperty("chorus"))   chorusMix.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("chorus")));
    if (obj->hasProperty("leslie"))   leslieAmt.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("leslie")));
    if (obj->hasProperty("delay"))    delayMix.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("delay")));
    if (obj->hasProperty("room"))     roomMix.store(juce::jlimit(0.0f, 1.0f, (float)(double)obj->getProperty("room")));
    {
      juce::SpinLock::ScopedLockType sl(ccMapLock);
      ccMap_.clear();
      if (auto *cc = obj->getProperty("ccMap").getDynamicObject()) {
        for (const auto &kv : cc->getProperties())
          ccMap_[kv.name.toString()] = (int)kv.value;
      }
      if (ccMap_.empty())
        ccMap_ = defaultCcMap();
    }
    syncCatalogIndex();
    return true;
  }
  juce::var toVar() const { return getState(); }
  void fromVar(const juce::var &v) { applyState(v); }

  // ---- Learnable CC map ----
  juce::StringArray ccMappableParams() const {
    return {"mode", "volume", "tone", "bark", "drive", "decay",
            "tremRate", "tremDepth", "velCurve", "width",
            "phaser", "chorus", "leslie", "delay", "room"};
  }
  int getCCForParam(const juce::String &id) const {
    juce::SpinLock::ScopedLockType sl(ccMapLock);
    auto it = ccMap_.find(id);
    return it != ccMap_.end() ? it->second : -1;
  }
  void setCCForParam(const juce::String &id, int cc) {
    juce::SpinLock::ScopedLockType sl(ccMapLock);
    if (cc < 0)
      ccMap_.erase(id);
    else
      ccMap_[id] = juce::jlimit(0, 127, cc);
  }

  // ---- Parameter setters (UI) ----
  void setMode(int v)         { mode.store(juce::jlimit(0, 1, v)); markDirty(); }
  void setVolume(float v)     { volume.store(juce::jlimit(0.0f, 1.0f, v)); }
  void setTone(float v)       { tone.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  void setBark(float v)       { bark.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  void setAmpDrive(float v)   { ampDrive.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  void setDecay(float v)      { decay.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  void setTremRate(float v)   { tremRate.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  void setTremDepth(float v)  { tremDepth.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  void setVelCurve(float v)   { velCurve.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  void setStereoWidth(float v){ stereoWidth.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  void setPhaserMix(float v)  { phaserMix.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  void setChorusMix(float v)  { chorusMix.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  void setLeslieAmt(float v)  { leslieAmt.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  void setDelayMix(float v)   { delayMix.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  void setRoomMix(float v)    { roomMix.store(juce::jlimit(0.0f, 1.0f, v)); markDirty(); }
  float getVolume() const     { return volume.load(); }
  float getTone() const       { return tone.load(); }
  float getBark() const       { return bark.load(); }
  float getAmpDrive() const   { return ampDrive.load(); }
  float getDecay() const      { return decay.load(); }
  float getTremRate() const   { return tremRate.load(); }
  float getTremDepth() const  { return tremDepth.load(); }
  float getVelCurve() const   { return velCurve.load(); }
  float getStereoWidth() const{ return stereoWidth.load(); }
  float getPhaserMix() const  { return phaserMix.load(); }
  float getChorusMix() const  { return chorusMix.load(); }
  float getLeslieAmt() const  { return leslieAmt.load(); }
  float getDelayMix() const   { return delayMix.load(); }
  float getRoomMix() const    { return roomMix.load(); }
  int getMode() const         { return mode.load(); }

  // ---- Audio ----
  void processBlock(juce::AudioBuffer<float> &buffer,
                    const juce::MidiBuffer &midiMessages);

private:
  static constexpr float kPi = 3.14159265359f;
  static constexpr float kTwoPi = 6.28318530718f;
  static constexpr int kLutSize = 2048;

  struct Voice {
    bool active = false;
    bool released = false;
    bool sustained = false;
    bool isWurli = false;
    int note = 60;
    float velNorm = 0.8f;
    float outGain = 0.22f;
    float overtoneGain = 0.22f; // direct post-pickup scaling for tuned harmonic/transient partials
    // Pickup geometry & Faraday d/dt normalization
    float z0 = 0.44f;           // Rhodes magnetic pole static offset
    float wurliAsym = 0.72f;    // Wurli electrostatic comb asymmetry
    float wurliEdge = 0.0f;     // High-velocity aggressive reed pinch/brightness morph
    float dPhiNorm = 1.0f;      // normalizes (Phi(x) - Phi(xPrev)) at 2x rate to unity fundamental
    float prevS = 0.0f;         // previous fundamental displacement x[n-1]
    float prevPhi = 0.0f;       // previous flux/capacitance Phi(x[n-1])
    float aaLp = 0.0f;          // 2x oversampled pickup anti-aliasing state
    float baseFreq = 440.0f;
    float panL = 0.707f, panR = 0.707f;
    // Resonant pickup-coil RLC filter (TPT SVF, 2-pole)
    float svfIc1 = 0.0f, svfIc2 = 0.0f;
    float svfGSus = 0.25f, svfGAtk = 0.55f;
    float svfK = 1.05f;
    float filterEnv = 0.0f;
    float filterEnvDec = 0.999f;
    // Smooth hammer-contact bloom (0 -> 1 in ~1.0..2.4 ms)
    float attackEnv = 1.0f;
    float attackCoef = 0.02f;
    // Release damper envelope
    float releaseEnv = 1.0f;
    float releaseDec = 1.0f;
    // Bass strike pitch overshoot
    float blatEnv = 0.0f;
    float blatDec = 1.0f;
    // Resonant wooden hammer/keybed knock (2-pole damped modal resonator)
    float bodyY1 = 0.0f, bodyY2 = 0.0f;
    float bodyA1 = 0.0f, bodyA2 = 0.0f;
    float bodyGain = 0.0f;
    // Crisp bandpass hammer-tip "tock"
    float tockLp = 0.0f, tockHp = 0.0f;
    float tockAmp = 0.0f, tockDec = 1.0f;
    float tockLpCoef = 0.3f, tockHpCoef = 0.15f;
    // Damper release felt thunk
    float thunkLp = 0.0f;
    float thunkAmp = 0.0f, thunkDec = 1.0f;
    float dampY1 = 0.0f, dampY2 = 0.0f;
    float dampA1 = 0.0f, dampA2 = 0.0f;
    float dampGain = 0.0f;
    uint32_t rng = 0x9E3779B9u;
    uint32_t age = 0;
    // Partials 0..1: Fundamental + coupled tonebar/prompt twin -> fed into nonlinear pickup!
    // Partials 2..numPartials-1: Tuned glassy/woody harmonics & ultra-short metallic attack
    // transients -> summed cleanly AFTER the pickup (zero intermodulation mud, zero sour bell!).
    int numPartials = 0;
    std::array<float, kMaxPartials> ratio{};
    std::array<float, kMaxPartials> phase{};
    std::array<float, kMaxPartials> amp{};
    std::array<float, kMaxPartials> dec{};
    std::array<float, kMaxPartials> inc{};
  };

  struct FactoryPreset {
    const char *name;
    int mode;
    float volume, tone, bark, drive, decay, tremRate, tremDepth, velCurve, width, phaser, chorus, leslie, delay, room;
  };
  static constexpr FactoryPreset kFactoryPresets[] = {
    { "Mark II Ballad",  Rhodes, 0.80f, 0.58f, 0.50f, 0.12f, 0.68f, 0.30f, 0.00f, 0.48f, 0.55f, 0.00f, 0.25f, 0.00f, 0.00f, 0.26f },
    { "Mark I Stage",    Rhodes, 0.82f, 0.55f, 0.72f, 0.28f, 0.62f, 0.32f, 0.00f, 0.55f, 0.50f, 0.00f, 0.00f, 0.00f, 0.00f, 0.18f },
    { "Suitcase Trem",   Rhodes, 0.80f, 0.62f, 0.62f, 0.20f, 0.65f, 0.58f, 0.55f, 0.50f, 0.65f, 0.00f, 0.20f, 0.00f, 0.00f, 0.24f },
    { "70s Phaser EP",   Rhodes, 0.80f, 0.62f, 0.60f, 0.24f, 0.64f, 0.30f, 0.00f, 0.50f, 0.65f, 0.92f, 0.00f, 0.00f, 0.22f, 0.28f },
    { "Leslie Lounge",   Rhodes, 0.80f, 0.62f, 0.65f, 0.44f, 0.62f, 0.30f, 0.00f, 0.55f, 0.68f, 0.00f, 0.00f, 0.78f, 0.00f, 0.22f },
    { "Bark City",       Rhodes, 0.82f, 0.72f, 0.98f, 0.58f, 0.50f, 0.35f, 0.08f, 0.72f, 0.58f, 0.00f, 0.00f, 0.00f, 0.00f, 0.16f },
    { "Cranked Twin",    Rhodes, 0.80f, 0.68f, 0.85f, 0.86f, 0.55f, 0.34f, 0.00f, 0.65f, 0.52f, 0.00f, 0.00f, 0.00f, 0.00f, 0.22f },
    { "Dyno EP",         Rhodes, 0.80f, 0.86f, 0.62f, 0.14f, 0.52f, 0.30f, 0.00f, 0.65f, 0.62f, 0.00f, 0.48f, 0.00f, 0.16f, 0.28f },
    { "Wurli Clean",     Wurli,  0.80f, 0.52f, 0.26f, 0.12f, 0.62f, 0.62f, 0.15f, 0.50f, 0.48f, 0.00f, 0.00f, 0.00f, 0.00f, 0.18f },
    { "Wurli Bark",      Wurli,  0.82f, 0.64f, 0.90f, 0.62f, 0.52f, 0.64f, 0.32f, 0.65f, 0.52f, 0.00f, 0.12f, 0.00f, 0.00f, 0.20f },
    { "Wurli Leslie",    Wurli,  0.80f, 0.60f, 0.62f, 0.48f, 0.58f, 0.60f, 0.00f, 0.58f, 0.65f, 0.00f, 0.00f, 0.35f, 0.00f, 0.20f },
    { "Wurli Tremolo",   Wurli,  0.80f, 0.60f, 0.55f, 0.26f, 0.58f, 0.65f, 0.58f, 0.55f, 0.52f, 0.00f, 0.20f, 0.00f, 0.12f, 0.24f },
  };

  static std::map<juce::String, int> defaultCcMap() {
    return {{"volume", 7}, {"tone", 74}, {"tremDepth", 1},
            {"decay", 75}, {"bark", 16}};
  }

  static float sinLut(float phase) {
    static const std::array<float, kLutSize + 1> lut = [] {
      std::array<float, kLutSize + 1> t{};
      for (int i = 0; i <= kLutSize; ++i)
        t[(size_t)i] = std::sin(kTwoPi * (float)i / (float)kLutSize);
      return t;
    }();
    float x = phase * (float)kLutSize / kTwoPi;
    int i = (int)x;
    if (i < 0)
      i = 0;
    else if (i >= kLutSize)
      i = kLutSize - 1;
    const float frac = x - (float)i;
    return lut[(size_t)i] + frac * (lut[(size_t)i + 1] - lut[(size_t)i]);
  }

  static float hash01(uint32_t h) {
    h ^= h >> 16; h *= 0x7feb352dU; h ^= h >> 15; h *= 0x846ca68bU; h ^= h >> 16;
    return (float)(h & 0xFFFFFF) / 16777216.0f;
  }

  void markDirty() { presetDirty.store(true); }

  void syncCatalogIndex() {
    currentPresetIndex = -1;
    for (int i = 0; i < (int)catalog.size(); ++i)
      if (catalog[(size_t)i].name == presetName) {
        currentPresetIndex = i;
        return;
      }
  }

  void applyFactoryPreset(const FactoryPreset &fp) {
    mode.store(fp.mode);
    volume.store(fp.volume);
    tone.store(fp.tone);
    bark.store(fp.bark);
    ampDrive.store(fp.drive);
    decay.store(fp.decay);
    tremRate.store(fp.tremRate);
    tremDepth.store(fp.tremDepth);
    velCurve.store(fp.velCurve);
    stereoWidth.store(fp.width);
    phaserMix.store(fp.phaser);
    chorusMix.store(fp.chorus);
    leslieAmt.store(fp.leslie);
    delayMix.store(fp.delay);
    roomMix.store(fp.room);
  }

  // Raw pickup flux Phi(x) (Rhodes 3D magnetic dipole) or capacitance C(x) (Wurli comb).
  // Driven purely by the fundamental displacement (partials 0..1) and differentiated at 2x
  // sample rate -> pure, phase-coherent harmonic bark with zero intermodulation mud!
  static inline float pickupPotential(const Voice &v, float x) {
    if (v.isWurli) {
      // Odd-dominant electrostatic comb saturation + sharp high-velocity reed edge:
      // Soft/med (wurliEdge ~ 0): warm, woody hollow reed.
      // Highest velocities (wurliEdge > 0): razor-sharp comb pinch -> electric 200A snarl!
      const float t = FanfareSynth::Dsp::fastTanhf(x);
      const float edge = v.wurliEdge > 0.001f
          ? v.wurliEdge * FanfareSynth::Dsp::fastTanhf(x * 3.8f) * (1.0f - 0.45f * t * t)
          : 0.0f;
      return t + edge + v.wurliAsym * (1.0f - 1.0f / (1.0f + x * x));
    }
    // 3D magnetic dipole flux: Phi(x) = 1 / (1 + (z0 + x)^2)^(3/2)
    const float u = x + v.z0;
    const float q = 1.0f + u * u;
    return 1.0f / (q * std::sqrt(q));
  }

  void startVoice(int note, float vel) {
    Voice *restrike = nullptr;
    for (auto &c : voices)
      if (c.active && c.note == note && !c.released) { restrike = &c; break; }

    Voice *v = restrike;
    if (v == nullptr)
      for (auto &c : voices)
        if (!c.active) { v = &c; break; }
    if (v == nullptr) {
      float best = 1e30f;
      for (auto &c : voices) {
        if (c.released) {
          float a = 0.0f;
          for (int i = 0; i < c.numPartials; ++i)
            a += c.amp[(size_t)i];
          if (a < best) { best = a; v = &c; }
        }
      }
    }
    if (v == nullptr) {
      uint32_t oldest = ~0u;
      for (auto &c : voices)
        if (c.age < oldest) { oldest = c.age; v = &c; }
    }
    if (v == nullptr)
      return;

    const bool isRestrike = (restrike != nullptr);
    if (isRestrike) {
      for (int i = 0; i < v->numPartials; ++i)
        v->amp[(size_t)i] *= 0.40f;
    }

    const int m = mode.load(std::memory_order_relaxed);
    const float velCurveParam = velCurve.load(std::memory_order_relaxed);
    const float barkParam = bark.load(std::memory_order_relaxed);
    const float decayParam = decay.load(std::memory_order_relaxed);
    const float toneParam = tone.load(std::memory_order_relaxed);
    const float widthParam = stereoWidth.load(std::memory_order_relaxed);

    const float exp = 1.85f - 1.35f * velCurveParam;
    const float velNorm = std::pow(juce::jlimit(0.01f, 1.0f, vel), exp);
    const float v2 = velNorm * velNorm;

    const uint32_t h = (uint32_t)note * 2654435761u;
    const float d60 = (float)note - 60.0f;
    const float stretchCents = 0.0080f * d60 * d60 * (d60 >= 0.0f ? 1.0f : -0.52f);
    const float detuneCents = (hash01(h) - 0.5f) * 2.2f + stretchCents;
    const float decayVar = 0.92f + 0.16f * hash01(h ^ 0xABCDEFu);
    const float panJit = (hash01(h ^ 0x1234u) - 0.5f) * 0.06f;
    const float voiceVar = hash01(h ^ 0x55AA55u);

    const bool wurli = (m == Wurli);
    const float noteNorm = juce::jlimit(0.0f, 1.0f, ((float)note - 21.0f) / 87.0f);

    v->active = true;
    v->released = false;
    v->sustained = false;
    v->isWurli = wurli;
    v->note = note;
    v->velNorm = velNorm;
    v->baseFreq = 440.0f * std::pow(2.0f, ((float)note - 69.0f + detuneCents / 100.0f) / 12.0f);
    v->releaseEnv = 1.0f;
    v->age = ++ageCounter;

    const float pan = juce::jlimit(-1.0f, 1.0f, ((float)note - 60.0f) / 30.0f) * widthParam + panJit * widthParam;
    v->panL = std::cos((pan * 0.5f + 0.5f) * 1.5707963f);
    v->panR = std::sin((pan * 0.5f + 0.5f) * 1.5707963f);

    // ---- Pickup geometry & Faraday/electrostatic d/dt normalization ----
    const float w0 = kTwoPi * v->baseFreq / (float)sr;
    const float excursion = (wurli ? 0.16f : 0.14f) + (wurli ? 0.84f : 0.86f) * velNorm;
    // Both real Rhodes tines and Wurlitzer reeds get stiffer in the upper octaves:
    // keep full expressive bite through G4 (MIDI 67), rolling off cleanly above G4 so B4..A5 stay sweet!
    const float hiOct = juce::jlimit(0.0f, 1.0f, ((float)note - 63.0f) / 22.0f);
    const float wurliReg = 1.12f * std::pow(1.0f - 0.78f * hiOct, 1.35f);
    const float rhHiOct = juce::jlimit(0.0f, 1.0f, ((float)note - 60.0f) / 24.0f);
    const float rhodesReg = 1.15f * std::pow(1.0f - 0.82f * rhHiOct, 1.45f);
    const float bassBoost = juce::jlimit(0.0f, 1.0f, (52.0f - (float)note) / 20.0f);

    float fundAmp = 1.0f;
    if (wurli) {
      // Expressive velocity-driven Wurli bite + high-velocity aggressive waveform morph:
      // Soft (pp-mp): clean, warm, woody hollow reed (wurliEdge = 0).
      // Hard (f-ff): explosive electrostatic comb pinch + bright upper-harmonic snarl!
      const float biteVel = std::pow(velNorm, 1.55f);
      const float highVelRamp = juce::jlimit(0.0f, 1.0f, (velNorm - 0.48f) / 0.52f);
      v->wurliEdge = 0.78f * highVelRamp * highVelRamp * (0.45f + 0.55f * barkParam) * juce::jlimit(0.40f, 1.0f, wurliReg);
      v->wurliAsym = juce::jlimit(0.02f, 0.48f,
          0.025f + 0.44f * biteVel * (0.45f + 0.55f * barkParam) * wurliReg);
      const float drive = (1.10f + 3.45f * barkParam) * wurliReg * (0.95f + 0.10f * voiceVar);
      const float pickupSwing = 0.12f + 0.88f * biteVel;
      fundAmp = pickupSwing * drive;
      // C'(0) = 1.0 + 3.8 * wurliEdge
      const float slope0 = 1.0f + 3.8f * v->wurliEdge;
      const float fundOut = fundAmp / std::sqrt(1.0f + 0.52f * fundAmp * fundAmp);
      v->dPhiNorm = 1.0f / juce::jmax(1.0e-5f, slope0 * 0.5f * w0);
      v->outGain = 0.22f * excursion / juce::jmax(0.05f, fundOut);
      v->overtoneGain = 0.22f * excursion;
    } else {
      v->wurliEdge = 0.0f;
      // Calibrated directly to Rhodes reference (13-56-21.wav):
      // Closer-to-center dipole offset z0 (~0.24..0.34) in mid/bass -> soft hits stay pure glassy 1f,
      // while hard C4 swings across the dipole peak so 2f surges +6..+8 dB over 1f!
      // Above C5 (rhodesReg drops steeply), tines stay crystal-clear & pure (-16..-38 dB 2f).
      v->z0 = juce::jlimit(0.20f, 0.55f,
          0.25f + 0.08f * voiceVar + 0.18f * rhHiOct - 0.05f * barkParam);
      const float drive = (0.72f + 2.35f * barkParam) * (rhodesReg + 0.45f * bassBoost);
      const float rhSwing = 0.12f + 0.88f * std::pow(velNorm, 1.30f);
      fundAmp = rhSwing * drive;
      const float q0 = 1.0f + v->z0 * v->z0;
      const float slope0 = (3.0f * v->z0) / (q0 * q0 * std::sqrt(q0));
      v->dPhiNorm = -1.0f / juce::jmax(1.0e-5f, slope0 * 0.5f * w0);
      // Compensate dipole saturation so fundamental loudness stays solid as bark blooms
      const float fundOut = fundAmp / std::sqrt(1.0f + 0.35f * fundAmp * fundAmp);
      v->outGain = 0.23f * excursion / juce::jmax(0.04f, fundOut);
      v->overtoneGain = 0.23f * excursion;
    }

    // ---- Resonant Pickup Coil RLC Filter (TPT SVF) ----
    // Wurli opens dramatically brighter at high velocity (aggressive reed bite!).
    // Rhodes stays open & glassy in the upper octaves even at soft velocities.
    const float wuHiVelBright = juce::jlimit(0.0f, 1.0f, (velNorm - 0.50f) / 0.50f);
    float fcSus = wurli
        ? (1550.0f + toneParam * 3300.0f) * (0.82f + 0.48f * velNorm + 0.45f * wuHiVelBright * wuHiVelBright)
        : (2050.0f + toneParam * 4500.0f) * (0.84f + 0.30f * velNorm) * (0.90f + 0.42f * rhHiOct);
    float fcAtk = wurli
        ? fcSus * (1.45f + (1.35f + 1.40f * wuHiVelBright) * velNorm * (0.4f + 0.6f * barkParam))
        : fcSus * (1.40f + 0.95f * velNorm * (0.35f + 0.65f * barkParam) + 0.55f * rhHiOct);
    const float maxFc = juce::jmin(13000.0f, 0.40f * (float)sr);
    fcSus = juce::jlimit(850.0f, maxFc, fcSus);
    fcAtk = juce::jlimit(fcSus, maxFc, fcAtk);
    v->svfGSus = std::tan(kPi * fcSus / (float)sr);
    v->svfGAtk = std::tan(kPi * fcAtk / (float)sr);
    v->svfK = wurli ? (1.0f / (1.15f + 0.42f * wuHiVelBright)) : (1.0f / 0.98f);
    v->filterEnv = 1.0f;
    // Upper Rhodes notes settle quickly from bell attack into a pure, clean sine-wave sustain!
    const float filtDecSec = wurli
        ? (0.11f + 0.07f * wuHiVelBright)
        : (0.18f - 0.125f * rhHiOct);
    v->filterEnvDec = std::exp(-1.0f / (juce::jmax(0.035f, filtDecSec) * (float)sr));

    // Smooth hammer-contact bloom (softer 2.8-4.2 ms neoprene rise on Rhodes eliminates click!)
    const float atkSec = (wurli ? 0.0018f : 0.0036f) * (1.15f - 0.50f * velNorm) * (1.08f - 0.25f * noteNorm);
    v->attackCoef = 1.0f - std::exp(-1.0f / (juce::jmax(0.00035f, atkSec) * (float)sr));
    if (!isRestrike) {
      v->attackEnv = 0.0f;
      v->svfIc1 = v->svfIc2 = 0.0f;
      v->aaLp = 0.0f;
      v->prevS = 0.0f;
      v->prevPhi = pickupPotential(*v, 0.0f);
    } else {
      v->prevPhi = pickupPotential(*v, v->prevS);
    }

    // ---- Register-Dependent Sustain & Snappy Damper Release ----
    // Natural piano/tine decay (Rhodes ~4.5s bass -> ~2.0s C4 -> ~0.6s treble; never organ-like!).
    float tau0 = wurli
        ? juce::jmax(0.36f, 3.2f * std::pow(1.0f - 0.82f * noteNorm, 1.35f))
        : juce::jmax(0.55f, 4.8f * std::pow(1.0f - 0.78f * noteNorm, 1.35f));
    tau0 *= (0.45f + 0.90f * decayParam) * decayVar;
    const float tauPrompt = juce::jmax(0.065f, tau0 * (wurli ? 0.12f : 0.22f));
    const float tauRel = (wurli ? 0.011f : 0.016f) * (1.22f - 0.40f * noteNorm);
    v->releaseDec = std::exp(-1.0f / (tauRel * (float)sr));

    // Graduated hammer contact-dwell filter (only for high transient/bell partials)
    const float dwellSec = (wurli ? 0.00046f : 0.00055f)
                         * (1.60f - 1.10f * velNorm)
                         * (1.30f - 0.70f * noteNorm);

    const float nyqGuard = 0.42f * (float)sr;
    auto setPartial = [&](int idx, float ratio, float a, float tau, bool applyDwell) {
      const float f = ratio * v->baseFreq;
      float ampScaled = (f < nyqGuard) ? a : 0.0f;
      if (applyDwell && ampScaled > 0.0f) {
        const float ft = f * dwellSec;
        ampScaled /= (1.0f + ft * ft);
      }
      v->ratio[(size_t)idx] = ratio;
      v->inc[(size_t)idx] = kTwoPi * f / (float)sr;
      v->amp[(size_t)idx] = isRestrike ? juce::jmin(2.4f, v->amp[(size_t)idx] + ampScaled) : ampScaled;
      v->dec[(size_t)idx] = std::exp(-1.0f / (juce::jmax(0.004f, tau) * (float)sr));
      if (!isRestrike)
        v->phase[(size_t)idx] = 0.0f; // physical strike from rest: phase-aligned!
    };

    // ---- Resonant Wooden Keybed / Harp Frame Knock ----
    // Measured in 14-55-48.wav: on Rhodes C5/C6/C7, the wooden keybed/hammer thump sits
    // right around a fixed low ~175-215 Hz (-20 dB relative to soft high notes!) — giving
    // high notes tactile woody weight instead of thin synth beeps!
    {
      const float fBody = wurli
          ? (310.0f + 250.0f * noteNorm + 45.0f * (voiceVar - 0.5f))
          : (172.0f + 42.0f * noteNorm + 18.0f * (voiceVar - 0.5f));
      const float bw = wurli ? 95.0f : 58.0f;
      const float r = std::exp(-kPi * bw / (float)sr);
      const float wb = kTwoPi * fBody / (float)sr;
      v->bodyA1 = 2.0f * r * std::cos(wb);
      v->bodyA2 = -r * r;
      v->bodyGain = wurli
          ? (0.055f * (0.25f + 0.75f * velNorm))
          : ((0.036f + 0.032f * rhHiOct) * (0.45f + 0.55f * velNorm));
      v->bodyY2 = 0.0f;
      v->bodyY1 = r * std::sin(wb);
    }

    if (!wurli) {
      // ---- RHODES (Room 73 — calibrated directly to isolated notes in 14-55-48.wav!) ----
      // Bass (C2..C3): thick harmonic ladder (2f..6f).
      // Midrange (C4): soft = warm 1f + 2f (-8.5 dB) + subtle 3f (-25 dB); hard = 2f (+9 dB) + 3f (0 dB) + 4f (-2 dB)!
      // Upper (C5..C7): ZERO synthetic 3f/4f/6f buzz! Pure, liquid, celesta-like sine + fixed ~185 Hz
      // wooden keybed thump + delicate high-frequency ~7.1x glassy tine-tip bell ping (~45 ms)!
      v->numPartials = 8;
      setPartial(0, 1.0f, fundAmp * 0.64f, tau0, false);
      const float beatHz = (0.24f + 0.36f * hash01(h ^ 0x7711u)) * ((note & 1) ? 1.0f : -1.0f);
      const float rBeat = juce::jmax(20.0f, v->baseFreq + beatHz) / v->baseFreq;
      setPartial(1, rBeat, fundAmp * 0.36f, tauPrompt, false);

      // Register-scaled midrange harmonic richness: full up to C4, drops smoothly to ~0 by C6!
      const float rhMidRich = juce::jlimit(0.0f, 1.0f, rhodesReg);
      // C5 (MIDI 72) still gets warm 2f/3f on HARD hits, but soft C5/C6/C7 stay crystal pure!
      const float c5HardOnly = juce::jlimit(0.0f, 1.0f, (80.0f - (float)note) / 20.0f);
      // 2: Iconic Rhodes octave body (2.0004f) — -8.5 dB on soft C4, +9 dB on hard C4, -40 dB on soft C5/C6!
      const float softC4Warmth = 0.24f * rhMidRich * rhMidRich; // keeps soft C3..C4 warm & rich!
      setPartial(2, 2.0004f, (softC4Warmth + 0.72f * v2 * (0.55f + 0.45f * barkParam) * c5HardOnly) * (0.82f + 0.22f * toneParam),
                 tau0 * (0.48f - 0.16f * rhHiOct), false);
      // 3: Singing 12th harmonic (3.0011f) — -25 dB on soft C4, 0 dB on hard C4, pure up high!
      setPartial(3, 3.0011f, (0.05f * rhMidRich * rhMidRich + 0.44f * v2 * (0.50f + 0.50f * barkParam) * c5HardOnly) * (0.78f + 0.30f * toneParam),
                 tau0 * (0.32f - 0.14f * rhHiOct), false);
      // 4: 4th harmonic (4.0020f) — strong in bass ladder & hard C4 bark (-2 dB), gone on soft high notes
      setPartial(4, 4.0020f, (0.015f + 0.32f * v2 * (0.45f + 0.55f * barkParam)) * (rhMidRich + 0.45f * bassBoost) * (0.68f + 0.40f * toneParam),
                 juce::jmax(0.06f, tau0 * 0.22f), true);
      // 5: 5th harmonic body (bass ladder + hard C4 bark)
      setPartial(5, 5.0028f, (0.008f + 0.18f * v2 * barkParam) * (rhMidRich * 0.80f + 0.55f * bassBoost),
                 juce::jmax(0.045f, tau0 * 0.15f), true);
      // 6: Authentic Rhodes 2nd cantilever glassy tine bell (~7.35x at C4/C5 -> ~6.80x at C6,
      //    measured directly at 1938 Hz on C4, 3876 Hz on C5, 7106 Hz on C6 in 14-55-48.wav!).
      //    Delicate & glassy (-28..-38 dB), decays cleanly in ~45-65 ms -> pure liquid sine!
      const float realBellRatio = 7.40f - 0.60f * rhHiOct;
      setPartial(6, realBellRatio, (0.018f + 0.048f * velNorm) * (0.55f + 0.65f * toneParam) * (0.65f + 0.55f * rhHiOct),
                 0.055f - 0.012f * rhHiOct, true);
      // 7: Crisp glassy upper-tine strike ping (~19.1x on C4/C5, measured at 5039 Hz & 9991 Hz, 14 ms!)
      setPartial(7, 19.1f, (0.008f + 0.028f * velNorm) * (0.55f + 0.60f * toneParam),
                 0.014f, true);

      // Subtle warm neoprene hammer tap (quiet & rounded — zero harsh white-noise click!)
      v->tockAmp = (0.004f + 0.011f * v2) * (0.65f + 0.35f * toneParam);
      v->tockLpCoef = 1.0f - std::exp(-kTwoPi * (1400.0f + 700.0f * noteNorm) / (float)sr);
      v->tockHpCoef = 1.0f - std::exp(-kTwoPi * (450.0f + 250.0f * noteNorm) / (float)sr);
      v->tockDec = std::exp(-1.0f / (0.0065f * (float)sr));

      // Subtle bass hard-strike pitch overshoot
      const float bassFactor = juce::jlimit(0.0f, 1.0f, (54.0f - (float)note) / 24.0f);
      v->blatEnv = 0.0040f * (0.4f + 0.6f * barkParam) * v2 * bassFactor;
      v->blatDec = std::exp(-1.0f / (0.040f * (float)sr));
    } else {
      // ---- WURLITZER 200A (Room 200A — calibrated to wurli-1.wav & wurli-2.wav) ----
      // Low/mid: strong soft-sweet -> hard-bite contrast; Upper octaves (B4..A5): clean,
      // sweet, woody (2f around -12..-18 dB, 3f around -10..-30 dB, never overdriven!).
      v->numPartials = 8;
      setPartial(0, 1.0f, fundAmp * 0.64f, tau0, false);
      setPartial(1, 1.0005f, fundAmp * 0.36f, tauPrompt, false);

      // Register-scaled overtone multiplier: explosive bite in bass/mid, sweet & clean above G4
      const float hiSweet = juce::jlimit(0.16f, 1.0f, wurliReg);
      const float biteV = v2 * velNorm; // steep soft->hard bite contrast!
      // 2: Forte 2nd harmonic bite (clean at pp, roaring +4 dB on hard hits!)
      setPartial(2, 2.0005f, (0.05f + 0.62f * biteV * (0.45f + 0.55f * barkParam)) * hiSweet,
                 0.120f, false);
      // 3: Hollow/reedy 3rd harmonic (warm at mp, fierce snarling bite on hard hits!)
      setPartial(3, 3.0010f, (0.06f + 0.44f * biteV * (0.45f + 0.55f * barkParam) + 0.10f * velNorm) * hiSweet * (0.75f + 0.30f * toneParam),
                 tau0 * 0.38f, false);
      // 4: 5th harmonic snarl (kicks in hard on forte strikes!)
      setPartial(4, 5.0020f, (0.015f + 0.30f * biteV * (0.40f + 0.60f * barkParam)) * hiSweet * hiSweet * (0.70f + 0.35f * toneParam),
                 juce::jmax(0.06f, tau0 * 0.18f), true);
      // 5: 7th harmonic reed breakup (hard hits only)
      setPartial(5, 7.0035f, (0.01f + 0.18f * biteV * barkParam) * hiSweet * hiSweet,
                 0.045f, true);
      // 6: Short felt-on-steel-reed chiff (~6.28f, 14 ms — crisp percussive attack)
      setPartial(6, 6.28f, (0.025f + 0.08f * velNorm) * (0.65f + 0.35f * toneParam),
                 0.014f, true);
      // 7: Crisp upper wood/reed transient on hard hits (16 ms)
      setPartial(7, 9.005f, (0.01f + 0.06f * v2 * barkParam) * hiSweet,
                 0.016f, true);

      // Woody felt hammer on steel reed knock
      v->tockAmp = 0.046f * std::pow(velNorm, 1.18f) * (0.65f + 0.35f * barkParam);
      v->tockLpCoef = 1.0f - std::exp(-kTwoPi * (1650.0f + 650.0f * noteNorm) / (float)sr);
      v->tockHpCoef = 1.0f - std::exp(-kTwoPi * 380.0f / (float)sr);
      v->tockDec = std::exp(-1.0f / (0.0065f * (float)sr));

      v->blatEnv = 0.0032f * (0.4f + 0.6f * barkParam) * v2;
      v->blatDec = std::exp(-1.0f / (0.026f * (float)sr));
    }

    v->tockLp = v->tockHp = 0.0f;
    v->thunkAmp = v->thunkLp = 0.0f;
    v->dampY1 = v->dampY2 = v->dampGain = 0.0f;
  }

  void triggerDamperThunk(Voice &v, float scale) {
    const float live = juce::jlimit(0.0f, 1.0f, v.amp[0] * 3.5f);
    v.thunkAmp = (0.005f + 0.034f * live) * scale;
    v.thunkDec = std::exp(-1.0f / (0.015f * (float)sr));
    const float fDamp = (v.isWurli ? 210.0f : 155.0f) + 55.0f * juce::jlimit(0.0f, 1.0f, ((float)v.note - 21.0f) / 87.0f);
    const float r = std::exp(-kPi * 65.0f / (float)sr);
    const float wd = kTwoPi * fDamp / (float)sr;
    v.dampA1 = 2.0f * r * std::cos(wd);
    v.dampA2 = -r * r;
    v.dampGain = (0.006f + 0.026f * live) * scale;
    v.dampY2 = 0.0f;
    v.dampY1 = r * std::sin(wd);
  }

  void releaseVoice(int note) {
    for (auto &v : voices) {
      if (v.active && !v.released && v.note == note) {
        if (pedalDown) {
          v.sustained = true;
        } else {
          v.released = true;
          triggerDamperThunk(v, 1.0f);
        }
      }
    }
  }

  void releaseSustained() {
    for (auto &v : voices) {
      if (v.active && v.sustained) {
        v.sustained = false;
        v.released = true;
        triggerDamperThunk(v, 0.78f);
      }
    }
  }

  void handleMidiMessage(const juce::MidiMessage &msg) {
    if (msg.isNoteOn() && msg.getVelocity() > 0) {
      startVoice(msg.getNoteNumber(), msg.getVelocity() / 127.0f);
    } else if (msg.isNoteOff() || (msg.isNoteOn() && msg.getVelocity() == 0)) {
      releaseVoice(msg.getNoteNumber());
    } else if (msg.isController()) {
      const int cc = msg.getControllerNumber();
      const int val = msg.getControllerValue();
      if (cc == 64) {
        const bool down = val >= 64;
        if (!pedalDown && down) {
          pedalNoiseAmp = 0.015f;
          pedalNoiseDec = std::exp(-1.0f / (0.038f * (float)sr));
        } else if (pedalDown && !down) {
          releaseSustained();
          pedalNoiseAmp = 0.012f;
          pedalNoiseDec = std::exp(-1.0f / (0.024f * (float)sr));
        }
        pedalDown = down;
      } else if (cc == 120 || cc == 123 || cc == 121) {
        panicNow();
      } else {
        juce::String id;
        {
          juce::SpinLock::ScopedLockType sl(ccMapLock);
          for (const auto &kv : ccMap_)
            if (kv.second == cc) { id = kv.first; break; }
        }
        if (id.isNotEmpty())
          applyCcParam(id, val / 127.0f);
      }
    } else if (msg.isPitchWheel()) {
      const float semis = ((float)msg.getPitchWheelValue() - 8192.0f) / 8192.0f * 2.0f;
      bendTarget = std::pow(2.0f, semis / 12.0f);
    }
  }

  void applyCcParam(const juce::String &id, float norm) {
    if (id == "volume")         setVolume(norm);
    else if (id == "tone")      setTone(norm);
    else if (id == "bark")      setBark(norm);
    else if (id == "drive")     setAmpDrive(norm);
    else if (id == "decay")     setDecay(norm);
    else if (id == "tremRate")  setTremRate(norm);
    else if (id == "tremDepth") setTremDepth(norm);
    else if (id == "velCurve")  setVelCurve(norm);
    else if (id == "width")     setStereoWidth(norm);
    else if (id == "phaser")    setPhaserMix(norm);
    else if (id == "chorus")    setChorusMix(norm);
    else if (id == "leslie")    setLeslieAmt(norm);
    else if (id == "delay")     setDelayMix(norm);
    else if (id == "room")      setRoomMix(norm);
    else if (id == "mode")      setMode(norm >= 0.5f ? 1 : 0);
  }

  // Per-sample voice render.
  inline float renderVoice(Voice &v, float bendMult) {
    const float fm = bendMult * (1.0f + v.blatEnv);
    v.blatEnv *= v.blatDec;

    // 1. Fundamental + tonebar/prompt twin (partials 0..1) -> fed into nonlinear pickup!
    float sFund = 0.0f;
    for (int i = 0; i < 2; ++i) {
      float ph = v.phase[(size_t)i] + v.inc[(size_t)i] * fm;
      if (ph >= kTwoPi)
        ph -= kTwoPi;
      v.phase[(size_t)i] = ph;
      sFund += v.amp[(size_t)i] * sinLut(ph);
      v.amp[(size_t)i] *= v.dec[(size_t)i];
    }

    // 2. Tuned glassy/woody overtones & brief metallic strike transients (partials 2..numPartials-1)
    float sOver = 0.0f;
    for (int i = 2; i < v.numPartials; ++i) {
      float ph = v.phase[(size_t)i] + v.inc[(size_t)i] * fm;
      if (ph >= kTwoPi)
        ph -= kTwoPi;
      v.phase[(size_t)i] = ph;
      sOver += v.amp[(size_t)i] * sinLut(ph);
      v.amp[(size_t)i] *= v.dec[(size_t)i];
    }

    // Smooth hammer-contact bloom
    v.attackEnv += v.attackCoef * (1.0f - v.attackEnv);
    sFund *= v.attackEnv;
    sOver *= v.attackEnv;

    // 3. 2x-oversampled Faraday / Electrostatic differentiation on the fundamental
    const float sMid = 0.5f * (v.prevS + sFund);
    v.prevS = sFund;
    const float phiMid = pickupPotential(v, sMid);
    const float phiCur = pickupPotential(v, sFund);
    const float y1 = (phiMid - v.prevPhi) * v.dPhiNorm;
    const float y2 = (phiCur - phiMid) * v.dPhiNorm;
    v.prevPhi = phiCur;
    v.aaLp += aaLpCoef * (y1 - v.aaLp);
    v.aaLp += aaLpCoef * (y2 - v.aaLp);

    // Combine pickup output + clean tuned overtone/transient layer
    float o = v.aaLp * v.outGain + sOver * v.overtoneGain;

    // 4. Mechanical layer: wooden keybed knock, hammer-tip tock, damper felt thunk
    if (std::abs(v.bodyY1) > 1.0e-5f || std::abs(v.bodyY2) > 1.0e-5f) {
      const float by = v.bodyA1 * v.bodyY1 + v.bodyA2 * v.bodyY2;
      v.bodyY2 = v.bodyY1;
      v.bodyY1 = by;
      o += v.bodyGain * by;
    }

    if (v.tockAmp > 1.0e-6f) {
      v.rng ^= v.rng << 13; v.rng ^= v.rng >> 17; v.rng ^= v.rng << 5;
      const float white = (float)(int)(v.rng >> 9) / 8388608.0f - 1.0f;
      v.tockLp += v.tockLpCoef * (white - v.tockLp);
      v.tockHp += v.tockHpCoef * (v.tockLp - v.tockHp);
      o += v.tockAmp * (v.tockLp - v.tockHp);
      v.tockAmp *= v.tockDec;
    }

    if (v.thunkAmp > 1.0e-6f) {
      v.rng ^= v.rng << 13; v.rng ^= v.rng >> 17; v.rng ^= v.rng << 5;
      const float white2 = (float)(int)(v.rng >> 9) / 8388608.0f - 1.0f;
      v.thunkLp += thunkLpCoef * (white2 - v.thunkLp);
      o += v.thunkAmp * v.thunkLp;
      v.thunkAmp *= v.thunkDec;
    }
    if (std::abs(v.dampY1) > 1.0e-5f || std::abs(v.dampY2) > 1.0e-5f) {
      const float dy = v.dampA1 * v.dampY1 + v.dampA2 * v.dampY2;
      v.dampY2 = v.dampY1;
      v.dampY1 = dy;
      o += v.dampGain * dy;
    }

    // 5. Resonant 2-pole pickup-coil RLC filter (TPT SVF)
    const float g = v.svfGSus + (v.svfGAtk - v.svfGSus) * v.filterEnv;
    v.filterEnv *= v.filterEnvDec;
    const float a1 = 1.0f / (1.0f + g * (g + v.svfK));
    const float a2 = g * a1;
    const float a3 = g * a2;
    const float v3 = o - v.svfIc2;
    const float v1 = a1 * v.svfIc1 + a2 * v3;
    const float v2 = v.svfIc2 + a2 * v.svfIc1 + a3 * v3;
    v.svfIc1 = 2.0f * v1 - v.svfIc1;
    v.svfIc2 = 2.0f * v2 - v.svfIc2;

    const float out = v.releaseEnv * v2;

    float peakAmp = 0.0f;
    for (int i = 0; i < v.numPartials; ++i)
      peakAmp = juce::jmax(peakAmp, v.amp[(size_t)i]);
    if (v.released) {
      v.releaseEnv *= v.releaseDec;
      if (v.releaseEnv < 1.0e-4f && v.thunkAmp < 1.0e-5f &&
          std::abs(v.dampY1) < 1.0e-5f)
        v.active = false;
    } else if (peakAmp < 1.0e-5f && v.tockAmp < 1.0e-5f) {
      v.active = false;
    }
    return out;
  }

  // ---- Members ----
  double sr = 44100.0;
  int maxBlock = 8192;
  float aaLpCoef = 0.65f;
  float thunkLpCoef = 0.07f;
  float pedalLpCoef = 0.04f;

  struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float z1 = 0, z2 = 0;
    inline float process(float x) {
      const float y = b0 * x + z1;
      z1 = b1 * x - a1 * y + z2;
      z2 = b2 * x - a2 * y;
      return y;
    }
    void clear() { z1 = z2 = 0.0f; }
    void setPeak(float sampleRate, float f0, float Q, float gainDb) {
      const float A = std::pow(10.0f, gainDb / 40.0f);
      const float w0 = kTwoPi * juce::jlimit(20.0f, 0.45f * sampleRate, f0) / sampleRate;
      const float alpha = std::sin(w0) / (2.0f * Q);
      const float cw = std::cos(w0);
      const float a0 = 1.0f + alpha / A;
      b0 = (1.0f + alpha * A) / a0;
      b1 = (-2.0f * cw) / a0;
      b2 = (1.0f - alpha * A) / a0;
      a1 = (-2.0f * cw) / a0;
      a2 = (1.0f - alpha / A) / a0;
    }
    void setLowpass(float sampleRate, float f0, float Q = 0.7071f) {
      const float w0 = kTwoPi * juce::jlimit(20.0f, 0.45f * sampleRate, f0) / sampleRate;
      const float alpha = std::sin(w0) / (2.0f * Q);
      const float cw = std::cos(w0);
      const float a0 = 1.0f + alpha;
      b0 = (0.5f * (1.0f - cw)) / a0;
      b1 = (1.0f - cw) / a0;
      b2 = (0.5f * (1.0f - cw)) / a0;
      a1 = (-2.0f * cw) / a0;
      a2 = (1.0f - alpha) / a0;
    }
    void setHighpass(float sampleRate, float f0, float Q = 0.7071f) {
      const float w0 = kTwoPi * juce::jlimit(20.0f, 0.45f * sampleRate, f0) / sampleRate;
      const float alpha = std::sin(w0) / (2.0f * Q);
      const float cw = std::cos(w0);
      const float a0 = 1.0f + alpha;
      b0 = (0.5f * (1.0f + cw)) / a0;
      b1 = -(1.0f + cw) / a0;
      b2 = (0.5f * (1.0f + cw)) / a0;
      a1 = (-2.0f * cw) / a0;
      a2 = (1.0f - alpha) / a0;
    }
  };

  Biquad rhChestL, rhChestR, rhScoopL, rhScoopR, rhCoilL, rhCoilR, rhLpfL, rhLpfR;
  Biquad wuHpfL, wuHpfR, wuChestL, wuChestR, wuHonkL, wuHonkR, wuLpfL, wuLpfR;

  void setupCabinetEq() {
    const float fs = (float)sr;
    rhChestL.setPeak(fs, 155.0f, 0.80f,  2.4f); rhChestR = rhChestL;
    rhScoopL.setPeak(fs, 520.0f, 0.85f, -2.0f); rhScoopR = rhScoopL;
    rhCoilL.setPeak (fs, 3600.0f, 0.90f, 2.2f); rhCoilR  = rhCoilL;
    rhLpfL.setLowpass(fs, 9500.0f, 0.72f);      rhLpfR   = rhLpfL;

    wuHpfL.setHighpass(fs, 110.0f, 0.72f);      wuHpfR   = wuHpfL;
    wuChestL.setPeak(fs, 330.0f, 0.95f,  2.2f); wuChestR = wuChestL;
    wuHonkL.setPeak (fs, 1380.0f, 0.90f, 3.2f); wuHonkR  = wuHonkL;
    wuLpfL.setLowpass(fs, 7400.0f, 0.72f);      wuLpfR   = wuLpfL;
  }

  static constexpr int kSympMask = 4095;
  std::array<float, 4096> sympBuf0{}, sympBuf1{}, sympBuf2{}, sympBuf3{};
  int sympWrite = 0;
  int sympLen[4] = {1123, 1487, 1933, 2417};
  float sympLp[4] = {0.0f, 0.0f, 0.0f, 0.0f};
  float sympLpCoef = 0.18f;
  float sympMixSmoothed = 0.0f;

  void setupSympatheticTank() {
    const float scale = (float)(sr / 44100.0);
    const int base[4] = {1123, 1487, 1933, 2417};
    for (int i = 0; i < 4; ++i)
      sympLen[i] = juce::jlimit(64, kSympMask - 1, (int)(base[i] * scale));
    sympLpCoef = 1.0f - std::exp(-kTwoPi * 1700.0f / (float)sr);
  }

  void clearCabinetState() {
    for (auto *bq : {&rhChestL, &rhChestR, &rhScoopL, &rhScoopR, &rhCoilL, &rhCoilR, &rhLpfL, &rhLpfR,
                     &wuHpfL, &wuHpfR, &wuChestL, &wuChestR, &wuHonkL, &wuHonkR, &wuLpfL, &wuLpfR})
      bq->clear();
    sympBuf0.fill(0.0f); sympBuf1.fill(0.0f); sympBuf2.fill(0.0f); sympBuf3.fill(0.0f);
    sympWrite = 0;
    for (float &lp : sympLp) lp = 0.0f;
  }

  std::array<Voice, kMaxVoices> voices{};
  uint32_t ageCounter = 0;
  uint32_t pedalRng = 0x13579BDFu;
  bool pedalDown = false;
  float pedalNoiseAmp = 0.0f;
  float pedalNoiseDec = 0.999f;
  float pedalNoiseLp = 0.0f;
  float bendSmoothed = 1.0f;
  float bendTarget = 1.0f;
  float volSmoothed = 0.8f;
  float tremPhase = 0.0f;
  float tremSlew = 0.0f;
  float dcX1L = 0.0f, dcY1L = 0.0f;
  float dcX1R = 0.0f, dcY1R = 0.0f;
  float ampPrevL = 0.0f, ampPrevR = 0.0f;
  float modWheelNorm = 1.0f;
  int idleSilenceSamples = 0;
  std::atomic<float> peakL{0.0f}, peakR{0.0f};
  std::atomic<float> tremIndicator{0.0f};
  std::atomic<bool> panicPending{false};
  std::atomic<int> uiModWheelPending{-1};
  std::atomic<int> uiPitchBendPending{-1};
  juce::MidiBuffer uiMidiQueue, mergedMidi;
  mutable juce::SpinLock uiMidiLock;
  std::vector<float> scratchL, scratchR;
  // 6-stage analog stereo phaser state (Small Stone / Bi-Phase 70s washy smear!)
  float phaserPhase = 0.0f;
  float phaserFbL = 0.0f, phaserFbR = 0.0f;
  std::array<float, 6> phaserApL{}, phaserApR{};
  FanfareSynth::Dsp::JunoChorus chorus;
  FanfareSynth::Dsp::OnePoleSmoother chorusMixSmoother;
  B3::Leslie122 leslie;
  FanfareSynth::Dsp::PingPongDelay delay;
  FanfareSynth::Dsp::OnePoleSmoother delayMixSmoother;
  FanfareDSP::LushReverb roomReverb;
  juce::String presetName{"Mark II Ballad"};
  std::atomic<bool> presetDirty{false};
  int currentPresetIndex = -1;
  std::vector<PresetEntry> catalog;
  mutable juce::SpinLock ccMapLock;
  std::map<juce::String, int> ccMap_ = defaultCcMap();
};

// ----------------------------------------------------------------------------
inline void EpPianoProcessor::processBlock(juce::AudioBuffer<float> &buffer,
                                            const juce::MidiBuffer &midiMessages) {
  juce::ScopedNoDenormals noDenormals;
  const int numSamples = buffer.getNumSamples();
  if (numSamples <= 0)
    return;

  if (panicPending.exchange(false, std::memory_order_acq_rel))
    panicNow();

  mergedMidi.clear();
  {
    juce::SpinLock::ScopedTryLockType sl(uiMidiLock);
    if (sl.isLocked() && !uiMidiQueue.isEmpty()) {
      mergedMidi.addEvents(uiMidiQueue, 0, -1, 0);
      uiMidiQueue.clear();
    }
  }
  if (!midiMessages.isEmpty())
    mergedMidi.addEvents(midiMessages, 0, -1, 0);

  const int pmw = uiModWheelPending.exchange(-1, std::memory_order_acq_rel);
  if (pmw >= 0)
    modWheelNorm = pmw / 127.0f;
  const int pb = uiPitchBendPending.exchange(-1, std::memory_order_acq_rel);
  if (pb >= 0)
    bendTarget = std::pow(2.0f, ((float)pb - 8192.0f) / 8192.0f * 2.0f / 12.0f);

  if (!mergedMidi.isEmpty() || getActiveVoices() > 0 || pedalDown) {
    idleSilenceSamples = 0;
  } else if (idleSilenceSamples >= (int)(sr * 2.5)) {
    peakL.store(peakL.load(std::memory_order_relaxed) * 0.86f, std::memory_order_relaxed);
    peakR.store(peakR.load(std::memory_order_relaxed) * 0.86f, std::memory_order_relaxed);
    return;
  }

  const int m = mode.load(std::memory_order_relaxed);
  const bool isRhodes = (m == Rhodes);
  const float tremRateParam = tremRate.load(std::memory_order_relaxed);
  const float tremDepthParam = tremDepth.load(std::memory_order_relaxed);
  const float barkParam = bark.load(std::memory_order_relaxed);
  const float lfoHz = 0.5f + tremRateParam * 8.5f;
  const float lfoInc = kTwoPi * lfoHz / (float)sr;
  const float effTremDepth = tremDepthParam * (0.3f + 0.7f * modWheelNorm);

  // Post-sum preamp + user-dialed AMP DRIVE tube/transistor breakup:
  // Soft playing stays clean and sweet; higher velocities & slammed chords push deep
  // into warm asymmetric tube saturation (2x oversampled before the speaker cabinet!).
  const float driveParam = ampDrive.load(std::memory_order_relaxed);
  const float driveCurve = driveParam * driveParam;
  const float preampDrive = (isRhodes
      ? (0.14f + 0.42f * barkParam)
      : (0.55f + 1.35f * barkParam)) + 6.5f * driveCurve;
  const float ampAsym = (isRhodes ? 0.14f : 0.28f) + 0.36f * driveParam;

  const int need = numSamples;
  if ((int)scratchL.size() < need) {
    scratchL.assign((size_t)need, 0.0f);
    scratchR.assign((size_t)need, 0.0f);
  }
  std::fill(scratchL.begin(), scratchL.begin() + need, 0.0f);
  std::fill(scratchR.begin(), scratchR.begin() + need, 0.0f);

  const float bendCoef = 1.0f - std::exp(-1.0f / (0.005f * (float)sr));

  for (auto &v : voices) {
    if (!v.active)
      continue;
    for (int i = 0; i < v.numPartials; ++i)
      v.inc[(size_t)i] = kTwoPi * v.ratio[(size_t)i] * v.baseFreq / (float)sr;
  }

  int curSample = 0;
  auto renderRange = [&](int from, int to) {
    for (int s = from; s < to; ++s) {
      bendSmoothed += bendCoef * (bendTarget - bendSmoothed);
      float l = 0.0f, r = 0.0f;
      for (auto &v : voices) {
        if (!v.active)
          continue;
        const float out = renderVoice(v, bendSmoothed);
        l += v.panL * out;
        r += v.panR * out;
      }
      scratchL[(size_t)s] = l;
      scratchR[(size_t)s] = r;
    }
  };

  for (const auto meta : mergedMidi) {
    const int eventSample = juce::jlimit(0, need - 1, meta.samplePosition);
    if (eventSample > curSample)
      renderRange(curSample, eventSample);
    handleMidiMessage(meta.getMessage());
    curSample = eventSample;
  }
  if (curSample < need)
    renderRange(curSample, need);

  const float volTarget = volume.load(std::memory_order_relaxed);
  const float volCoef = 1.0f - std::exp(-1.0f / (0.010f * (float)sr));
  const float sympCoef = 1.0f - std::exp(-1.0f / (0.060f * (float)sr));
  const float sympTarget = pedalDown ? (isRhodes ? 0.036f : 0.020f) : 0.0f;
  float blockPeakL = 0.0f, blockPeakR = 0.0f;

  const float lfoAtk = 1.0f - std::exp(-1.0f / (0.013f * (float)sr));
  const float lfoRel = 1.0f - std::exp(-1.0f / (0.088f * (float)sr));
  const float dcR = 0.997f;

  for (int s = 0; s < need; ++s) {
    tremPhase += lfoInc;
    if (tremPhase >= kTwoPi)
      tremPhase -= kTwoPi;
    const float raw = sinLut(tremPhase);
    tremSlew += (raw > tremSlew ? lfoAtk : lfoRel) * (raw - tremSlew);

    // Stereo optical auto-pan tremolo (180 deg L/R) on BOTH Rhodes & Wurli!
    const float gL = 1.0f + effTremDepth * 0.85f * tremSlew;
    const float gR = 1.0f - effTremDepth * 0.85f * tremSlew;

    float ped = 0.0f;
    if (pedalNoiseAmp > 1.0e-5f) {
      pedalRng ^= pedalRng << 13; pedalRng ^= pedalRng >> 17; pedalRng ^= pedalRng << 5;
      const float pw = (float)(int)(pedalRng >> 9) / 8388608.0f - 1.0f;
      pedalNoiseLp += pedalLpCoef * (pw - pedalNoiseLp);
      ped = pedalNoiseAmp * pedalNoiseLp;
      pedalNoiseAmp *= pedalNoiseDec;
    }

    float inL = scratchL[(size_t)s] + ped;
    float inR = scratchR[(size_t)s] + ped;

    sympMixSmoothed += sympCoef * (sympTarget - sympMixSmoothed);
    if (sympMixSmoothed > 1.0e-4f) {
      const float d0 = sympBuf0[(size_t)((sympWrite - sympLen[0]) & kSympMask)];
      const float d1 = sympBuf1[(size_t)((sympWrite - sympLen[1]) & kSympMask)];
      const float d2 = sympBuf2[(size_t)((sympWrite - sympLen[2]) & kSympMask)];
      const float d3 = sympBuf3[(size_t)((sympWrite - sympLen[3]) & kSympMask)];
      sympLp[0] += sympLpCoef * (d0 - sympLp[0]);
      sympLp[1] += sympLpCoef * (d1 - sympLp[1]);
      sympLp[2] += sympLpCoef * (d2 - sympLp[2]);
      sympLp[3] += sympLpCoef * (d3 - sympLp[3]);
      const float fb = pedalDown ? 0.36f : 0.18f;
      const float f0 = fb * ( sympLp[0] + sympLp[1] + sympLp[2] + sympLp[3]);
      const float f1 = fb * ( sympLp[0] - sympLp[1] + sympLp[2] - sympLp[3]);
      const float f2 = fb * ( sympLp[0] + sympLp[1] - sympLp[2] - sympLp[3]);
      const float f3 = fb * ( sympLp[0] - sympLp[1] - sympLp[2] + sympLp[3]);
      const float monoIn = 0.5f * (inL + inR);
      sympBuf0[(size_t)sympWrite] = monoIn + f0;
      sympBuf1[(size_t)sympWrite] = monoIn + f1;
      sympBuf2[(size_t)sympWrite] = monoIn + f2;
      sympBuf3[(size_t)sympWrite] = monoIn + f3;
      sympWrite = (sympWrite + 1) & kSympMask;
      inL += sympMixSmoothed * (sympLp[0] + sympLp[2]);
      inR += sympMixSmoothed * (sympLp[1] + sympLp[3]);
    }

    // 2x-oversampled asymmetric tube/amp breakup (clean at low velocity, roars when you dig in!)
    const float gPre = 1.0f + preampDrive;
    const float compGain = 1.0f / (1.0f + 0.48f * preampDrive);
    auto shapeAmp = [&](float x) noexcept -> float {
      const float u = x * gPre;
      // Asymmetric triode soft-to-hard saturation: clean around 0, warm 2nd+3rd crunch on peaks!
      const float biased = u + ampAsym * u * std::abs(u) * 0.35f;
      return FanfareSynth::Dsp::fastTanhf(biased) * compGain;
    };
    const float midL = 0.5f * (ampPrevL + inL);
    const float midR = 0.5f * (ampPrevR + inR);
    ampPrevL = inL;
    ampPrevR = inR;
    const float preL = 0.5f * (shapeAmp(midL) + shapeAmp(inL));
    const float preR = 0.5f * (shapeAmp(midR) + shapeAmp(inR));

    const float yL = preL - dcX1L + dcR * dcY1L;
    dcX1L = preL; dcY1L = yL;
    const float yR = preR - dcX1R + dcR * dcY1R;
    dcX1R = preR; dcY1R = yR;

    float cabL, cabR;
    if (isRhodes) {
      cabL = rhLpfL.process(rhCoilL.process(rhScoopL.process(rhChestL.process(yL))));
      cabR = rhLpfR.process(rhCoilR.process(rhScoopR.process(rhChestR.process(yR))));
    } else {
      cabL = wuLpfL.process(wuHonkL.process(wuChestL.process(wuHpfL.process(yL))));
      cabR = wuLpfR.process(wuHonkR.process(wuChestR.process(wuHpfR.process(yR))));
    }

    volSmoothed += volCoef * (volTarget - volSmoothed);
    float l = cabL * gL * volSmoothed * 1.15f;
    float r = cabR * gR * volSmoothed * 1.15f;
    if (!std::isfinite(l)) l = 0.0f;
    if (!std::isfinite(r)) r = 0.0f;
    scratchL[(size_t)s] = juce::jlimit(-1.2f, 1.2f, l);
    scratchR[(size_t)s] = juce::jlimit(-1.2f, 1.2f, r);
  }

  // 1. Onboard 6-Stage Vintage 70s Analog Stereo Phaser (Small Stone / Bi-Phase washy smear!)
  const float phAmt = phaserMix.load(std::memory_order_relaxed);
  if (phAmt > 0.002f) {
    const float phRateHz = 0.18f + 0.44f * phAmt;
    const float phInc = kTwoPi * phRateHz / (float)sr;
    const float fb = 0.35f + 0.47f * phAmt; // up to 0.82 lush resonant smear!
    const float wet = 0.50f * phAmt;        // 50/50 dry+wet at 100% -> deep total notch cancellation!
    for (int s = 0; s < need; ++s) {
      phaserPhase += phInc;
      if (phaserPhase >= kTwoPi)
        phaserPhase -= kTwoPi;
      const float lfoL = 0.5f + 0.5f * sinLut(phaserPhase);
      float phR = phaserPhase + 1.5707963f; // 90 deg stereo quadrature swirl
      if (phR >= kTwoPi)
        phR -= kTwoPi;
      const float lfoR = 0.5f + 0.5f * sinLut(phR);
      const float fL = 160.0f * std::pow(20.0f, lfoL); // wide 160 Hz -> 3.2 kHz sweep
      const float fR = 160.0f * std::pow(20.0f, lfoR);
      const float tL = std::tan(kPi * juce::jmin(fL, 0.42f * (float)sr) / (float)sr);
      const float tR = std::tan(kPi * juce::jmin(fR, 0.42f * (float)sr) / (float)sr);
      const float aL = (tL - 1.0f) / (tL + 1.0f);
      const float aR = (tR - 1.0f) / (tR + 1.0f);

      const float dryL = scratchL[(size_t)s];
      const float dryR = scratchR[(size_t)s];
      float xL = dryL + fb * phaserFbL;
      float xR = dryR + fb * phaserFbR;
      for (int st = 0; st < 6; ++st) {
        const float yL = aL * xL + phaserApL[(size_t)st];
        phaserApL[(size_t)st] = xL - aL * yL;
        xL = yL;
        const float yR = aR * xR + phaserApR[(size_t)st];
        phaserApR[(size_t)st] = xR - aR * yR;
        xR = yR;
      }
      phaserFbL = FanfareSynth::Dsp::fastTanhf(xL);
      phaserFbR = FanfareSynth::Dsp::fastTanhf(xR);
      // Equal dry/wet blend at max -> classic deep syrupy 70s phaser jet/smear!
      scratchL[(size_t)s] = dryL * (1.0f - wet) + phaserFbL * (wet * 1.15f);
      scratchR[(size_t)s] = dryR * (1.0f - wet) + phaserFbR * (wet * 1.15f);
    }
  }

  // 2. Onboard Smooth Continuous Juno BBD Stereo Chorus (zero two-section jump,
  //    gentle detune curve across the full 0..1 knob sweep!)
  const float choAmt = chorusMix.load(std::memory_order_relaxed);
  if (choAmt > 0.002f || chorusMixSmoother.current > 1.0e-4f) {
    chorusMixSmoother.setTarget(choAmt * 0.62f);
    const float smoothRateHz = 0.42f + 0.40f * choAmt;
    const float smoothDepth = 0.14f + 0.44f * choAmt;
    chorus.process(scratchL.data(), scratchR.data(), need,
                   FanfareSynth::Dsp::JunoChorus::Custom,
                   smoothRateHz, smoothDepth, chorusMixSmoother);
  }

  // 2b. Onboard B3 Leslie 122 Rotary Speaker (0 = off, < 0.5 = Slow Chorale, >= 0.5 = Fast!)
  const float lesVal = leslieAmt.load(std::memory_order_relaxed);
  if (lesVal > 0.01f) {
    leslie.setBypass(false);
    leslie.setMode(lesVal >= 0.50f ? B3::Leslie122::Fast : B3::Leslie122::Slow);
    leslie.setMicSpread(juce::jlimit(0.25f, 1.0f, stereoWidth.load(std::memory_order_relaxed)));
    leslie.process(scratchL.data(), scratchR.data(), need);
  } else {
    leslie.setBypass(true);
  }

  // 3. Onboard Warm Stereo Ping-Pong Delay (reused from Synth/dsp/PingPongDelay.h)
  const float dlyAmt = delayMix.load(std::memory_order_relaxed);
  delayMixSmoother.setTarget(dlyAmt > 0.002f ? dlyAmt * 0.48f : 0.0f);
  if (dlyAmt > 0.002f || delayMixSmoother.current > 1.0e-4f) {
    delay.process(scratchL.data(), scratchR.data(), need,
                  0.36f,                  // warm 360 ms musical stereo repeat
                  0.24f + 0.34f * dlyAmt, // gentle slap -> lush ambient repeats
                  0.58f,                  // warm analog tape damping
                  delayMixSmoother);
  }

  // 4. Onboard Studio Room Reverb (reused from ChannelStrip / LushReverb.h)
  const float rmAmt = roomMix.load(std::memory_order_relaxed);
  roomReverb.processStereo(scratchL.data(), scratchR.data(), need,
                           FanfareDSP::LushReverb::Room,
                           0.38f + 0.32f * rmAmt,
                           0.42f,
                           rmAmt * 0.42f,
                           1.0f);

  // Live Mid/Side stereo width stage: 0 = tight vintage mono, 0.55 = natural stereo, 1.0 = wide stage!
  const float widthGain = stereoWidth.load(std::memory_order_relaxed) * 1.65f;
  for (int s = 0; s < need; ++s) {
    const float rawL = scratchL[(size_t)s];
    const float rawR = scratchR[(size_t)s];
    const float mid  = 0.5f * (rawL + rawR);
    const float side = 0.5f * (rawL - rawR) * widthGain;
    const float l = juce::jlimit(-1.2f, 1.2f, mid + side);
    const float r = juce::jlimit(-1.2f, 1.2f, mid - side);
    blockPeakL = juce::jmax(blockPeakL, std::abs(l));
    blockPeakR = juce::jmax(blockPeakR, std::abs(r));
    if (buffer.getNumChannels() > 0)
      buffer.addSample(0, s, l);
    if (buffer.getNumChannels() > 1)
      buffer.addSample(1, s, r);
  }

  tremIndicator.store(effTremDepth > 0.005f ? (0.5f + 0.5f * tremSlew) * effTremDepth : 0.0f,
                      std::memory_order_relaxed);
  peakL.store(juce::jmax(blockPeakL, peakL.load(std::memory_order_relaxed) * 0.86f),
              std::memory_order_relaxed);
  peakR.store(juce::jmax(blockPeakR, peakR.load(std::memory_order_relaxed) * 0.86f),
              std::memory_order_relaxed);

  if (getActiveVoices() == 0 && !pedalDown &&
      blockPeakL < 1.0e-5f && blockPeakR < 1.0e-5f)
    idleSilenceSamples += numSamples;
  else
    idleSilenceSamples = 0;
}
