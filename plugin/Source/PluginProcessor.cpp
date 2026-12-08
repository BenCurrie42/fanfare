#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace {

juce::AudioProcessorValueTreeState::ParameterLayout buildLayout() {
  juce::AudioProcessorValueTreeState::ParameterLayout layout;
  for (const auto &spec : epb3::paramSpecs()) {
    const juce::ParameterID pid{spec.id, 1};
    switch (spec.kind) {
      case epb3::Kind::Float:
        layout.add(std::make_unique<juce::AudioParameterFloat>(
            pid, spec.name, juce::NormalisableRange<float>(spec.min, spec.max),
            spec.def));
        break;
      case epb3::Kind::Choice:
        layout.add(std::make_unique<juce::AudioParameterChoice>(
            pid, spec.name, spec.choices, (int) spec.def));
        break;
      case epb3::Kind::Bool:
        layout.add(std::make_unique<juce::AudioParameterBool>(
            pid, spec.name, spec.def > 0.5f));
        break;
    }
  }
  return layout;
}

const epb3::ParamSpec *findSpec(const juce::String &id) {
  for (const auto &spec : epb3::paramSpecs())
    if (id == spec.id)
      return &spec;
  return nullptr;
}

}  // namespace

FanfareEPB3AudioProcessor::FanfareEPB3AudioProcessor()
    : juce::AudioProcessor(BusesProperties().withOutput(
          "Output", juce::AudioChannelSet::stereo(), true)),
      apvts(*this, nullptr, "PARAMS", buildLayout()) {
  // Both engines read their factory presets from the app's data directory in
  // their own constructors. The plugin keeps a private default instead, so its
  // sound never depends on what happens to be in the user's Fanfare folder.
  ep.refreshPresetCatalog();
  ep.loadPresetByName("Mark II Ballad");
  organ.loadPresetByName("vibe coda");

  bindParameters();
  invalidateParameterCache();
  syncParameters();
  switchInstrument(getActiveInstrument());
}

FanfareEPB3AudioProcessor::~FanfareEPB3AudioProcessor() = default;

void FanfareEPB3AudioProcessor::bindParameters() {
  auto bind = [this](const char *id, std::function<void(float)> apply) {
    auto *param = apvts.getParameter(id);
    auto *raw = apvts.getRawParameterValue(id);
    jassert(param != nullptr && raw != nullptr);
    if (param == nullptr || raw == nullptr)
      return;
    Binding b;
    b.param = param;
    b.raw = raw;
    b.spec = findSpec(id);
    b.apply = std::move(apply);
    bindings.push_back(std::move(b));
  };

  // -- E-Piano --
  bind("ep_mode", [this](float v) { ep.setMode((int) v); });
  bind("ep_volume", [this](float v) { ep.setVolume(v); });
  bind("ep_tone", [this](float v) { ep.setTone(v); });
  bind("ep_bark", [this](float v) { ep.setBark(v); });
  bind("ep_drive", [this](float v) { ep.setAmpDrive(v); });
  bind("ep_decay", [this](float v) { ep.setDecay(v); });
  bind("ep_tremRate", [this](float v) { ep.setTremRate(v); });
  bind("ep_tremDepth", [this](float v) { ep.setTremDepth(v); });
  bind("ep_velCurve", [this](float v) { ep.setVelCurve(v); });
  bind("ep_width", [this](float v) { ep.setStereoWidth(v); });
  bind("ep_phaser", [this](float v) { ep.setPhaserMix(v); });
  bind("ep_chorus", [this](float v) { ep.setChorusMix(v); });
  bind("ep_leslie", [this](float v) { ep.setLeslieAmt(v); });
  bind("ep_delay", [this](float v) { ep.setDelayMix(v); });
  bind("ep_room", [this](float v) { ep.setRoomMix(v); });

  // -- Organ drawbars --
  for (int i = 0; i < 9; ++i) {
    const juce::String id = "b3_drawbar" + juce::String(i + 1);
    bind(id.toRawUTF8(), [this, i](float v) { organ.setDrawbar(i, v); });
  }

  // -- Organ percussion / scanner --
  bind("b3_percOn", [this](float v) { organ.setPercOn(v > 0.5f); });
  bind("b3_percSoft", [this](float v) { organ.setPercSoft(v > 0.5f); });
  bind("b3_percFast", [this](float v) { organ.setPercFast(v > 0.5f); });
  bind("b3_percThird", [this](float v) { organ.setPercThird(v > 0.5f); });
  bind("b3_scannerMode", [this](float v) { organ.setScannerMode((int) v); });
  bind("b3_scannerDepth",
       [this](float v) { organ.setScannerDepth(v); });

  // -- Organ preamp --
  bind("b3_drive", [this](float v) { organ.setDrive(v); });
  bind("b3_tone", [this](float v) { organ.setTone(v); });
  bind("b3_swell", [this](float v) { organ.setSwell(v); });
  bind("b3_volume", [this](float v) { organ.setVolume(v); });
  bind("b3_click", [this](float v) { organ.setClickDepth(v); });
  bind("b3_leakage", [this](float v) { organ.setLeakage(v); });

  // -- Organ Leslie --
  bind("b3_leslieMode", [this](float v) { organ.setLeslieMode((int) v); });
  bind("b3_leslieCab", [this](float v) { organ.setLeslieCab((int) v); });
  bind("b3_leslieBypass",
       [this](float v) { organ.setLeslieBypass(v > 0.5f); });
  bind("b3_leslieWarmth", [this](float v) { organ.setLeslieWarmth(v); });
  bind("b3_leslieChorus", [this](float v) { organ.setLeslieChorus(v); });
  bind("b3_micSpread", [this](float v) { organ.setMicSpread(v); });

  // -- Organ master FX --
  bind("b3_eqLow", [this](float v) { organ.setEqLowDb(v); });
  bind("b3_eqMid", [this](float v) { organ.setEqMidDb(v); });
  bind("b3_eqHigh", [this](float v) { organ.setEqHighDb(v); });
  bind("b3_comp", [this](float v) { organ.setCompAmount(v); });
  bind("b3_roomMix", [this](float v) { organ.setRoomMix(v); });
  bind("b3_reverbMix", [this](float v) { organ.setReverbMix(v); });
  bind("b3_delayMix", [this](float v) { organ.setDelayMix(v); });

  bind("b3_invertDrawbars",
       [this](float v) { organ.setInvertDrawbars(v > 0.5f); });
  bind("b3_octaveUp", [this](float v) { organ.setOctaveUp(v > 0.5f); });
}

void FanfareEPB3AudioProcessor::invalidateParameterCache() {
  for (auto &b : bindings)
    b.last = std::numeric_limits<float>::quiet_NaN();
}

void FanfareEPB3AudioProcessor::syncParameters() {
  // Only forward values that actually moved: several engine setters (Leslie
  // mode in particular) have side effects on MIDI state and would fight the
  // player if they ran every block.
  for (auto &b : bindings) {
    const float v = b.raw->load(std::memory_order_relaxed);
    if (std::isnan(b.last) || std::abs(v - b.last) > 1.0e-6f) {
      b.last = v;
      b.apply(v);
    }
  }
}

void FanfareEPB3AudioProcessor::switchInstrument(int instrument) {
  if (instrument == activeInstrument)
    return;

  // Kill held notes on the engine we are leaving; its pending panic is picked
  // up the next time it renders.
  if (activeInstrument == 0)
    ep.requestPanic();
  else if (activeInstrument == 1)
    organ.requestPanic();

  activeInstrument = instrument;
  ep.enabled.store(instrument == 0);
  organ.enabled.store(instrument == 1);
}

void FanfareEPB3AudioProcessor::prepareToPlay(double sampleRate,
                                              int samplesPerBlock) {
  currentSampleRate = sampleRate;
  currentBlockSize = samplesPerBlock;
  ep.prepare(sampleRate, samplesPerBlock);
  organ.prepare(sampleRate, samplesPerBlock);
  syncParameters();
}

void FanfareEPB3AudioProcessor::releaseResources() {}

void FanfareEPB3AudioProcessor::reset() {
  // Host "clear" must silence voices AND the reverb/delay tails, otherwise a
  // stale tail keeps ringing after the transport stops.
  ep.reset();
  organ.reset();
}

void FanfareEPB3AudioProcessor::processBlock(juce::AudioBuffer<float> &buffer,
                                             juce::MidiBuffer &midiMessages) {
  juce::ScopedNoDenormals noDenormals;

  // Both engines ADD into the buffer (the app clears its scratch first), so the
  // clear is ours to do.
  buffer.clear();

  const int instrument = getActiveInstrument();
  switchInstrument(instrument);
  syncParameters();

  if (instrument == 0)
    ep.processBlock(buffer, midiMessages);
  else
    organ.processBlock(buffer, midiMessages);
}

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
void FanfareEPB3AudioProcessor::getStateInformation(juce::MemoryBlock &destData) {
  if (auto xml = apvts.copyState().createXml())
    copyXmlToBinary(*xml, destData);
}

void FanfareEPB3AudioProcessor::setStateInformation(const void *data,
                                                    int sizeInBytes) {
  auto xml = getXmlFromBinary(data, sizeInBytes);
  if (xml == nullptr)
    return;
  if (!xml->hasTagName(apvts.state.getType()))
    return;

  apvts.replaceState(juce::ValueTree::fromXml(*xml));
  invalidateParameterCache();
  syncParameters();
  activeInstrument = -1;
  switchInstrument(getActiveInstrument());
}

// ---------------------------------------------------------------------------
// Factory presets
// ---------------------------------------------------------------------------
juce::StringArray
FanfareEPB3AudioProcessor::getFactoryPresetNames(int instrument) const {
  juce::StringArray names;
  auto collect = [&names](const auto &catalog) {
    for (const auto &entry : catalog)
      if (!entry.isUser)
        names.add(entry.name);
  };

  if (instrument == 0)
    collect(ep.getPresetCatalog());
  else
    collect(organ.getPresetCatalog());

  return names;
}

void FanfareEPB3AudioProcessor::loadFactoryPreset(int instrument,
                                                  int factoryIndex) {
  if (instrument == 0) {
    int seen = 0;
    const auto &catalog = ep.getPresetCatalog();
    for (int i = 0; i < (int) catalog.size(); ++i) {
      if (catalog[(size_t) i].isUser)
        continue;
      if (seen++ != factoryIndex)
        continue;
      ep.loadPresetAtIndex(i);
      break;
    }
  } else {
    int seen = 0;
    const auto &catalog = organ.getPresetCatalog();
    for (int i = 0; i < (int) catalog.size(); ++i) {
      if (catalog[(size_t) i].isUser)
        continue;
      if (seen++ != factoryIndex)
        continue;
      organ.loadPresetAtIndex(i);
      break;
    }
  }
  pushEngineStateToParameters(instrument);
}

juce::String
FanfareEPB3AudioProcessor::getLoadedPresetName(int instrument) const {
  return (instrument == 0) ? ep.getCurrentPresetName()
                           : organ.getCurrentPresetName();
}

void FanfareEPB3AudioProcessor::pushEngineStateToParameters(int instrument) {
  const juce::var state =
      (instrument == 0) ? ep.getState() : organ.getState();
  auto *obj = state.getDynamicObject();
  if (obj == nullptr)
    return;

  const juce::String prefix = (instrument == 0) ? "ep_" : "b3_";

  for (auto &b : bindings) {
    if (b.spec == nullptr || b.spec->stateKey == nullptr ||
        *b.spec->stateKey == 0)
      continue;
    if (!juce::String(b.spec->id).startsWith(prefix))
      continue;

    juce::var value;
    if (b.spec->stateIndex >= 0) {
      const juce::var drawbars = obj->getProperty(b.spec->stateKey);
      if (auto *db = drawbars.getDynamicObject())
        value = db->getProperty("d" + juce::String(b.spec->stateIndex));
    } else {
      value = obj->getProperty(b.spec->stateKey);
    }

    if (!value.isDouble() && !value.isInt() && !value.isBool())
      continue;

    float real = 0.0f;
    if (value.isBool())
      real = ((bool) value) ? 1.0f : 0.0f;
    else if (value.isInt())
      real = (float) (int) value;
    else
      real = (float) (double) value;

    const auto range = b.param->getNormalisableRange();
    b.param->setValueNotifyingHost(
        range.convertTo0to1(juce::jlimit(range.start, range.end, real)));
  }

  invalidateParameterCache();
  syncParameters();
}

juce::AudioProcessorEditor *FanfareEPB3AudioProcessor::createEditor() {
  return new FanfareEPB3AudioProcessorEditor(*this);
}

juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter() {
  return new FanfareEPB3AudioProcessor();
}
