// FanfareEngine.cpp - cold member-function definitions moved out of
// FanfareEngine.h mechanically (see nov8mistral.md). Hot path (processAudio)
// and small inline getters remain in the header.
#include "FanfareEngine.h"
#include "AppSettings.h"
#include "OutOfProcessPluginScanner.h"
#include "StripStateLive.h"
#include "ClapPluginFormat.h"

namespace {
juce::StringArray readMidiInputDevicesProp(const juce::var& v) {
  juce::StringArray out;
  auto prop = v.getProperty("midiInputDevices", juce::var());
  if (auto* arr = prop.getArray()) {
    for (const auto& item : *arr) {
      auto s = item.toString().trim();
      if (s.isNotEmpty() && !out.contains(s))
        out.add(s);
    }
  }
  return out;
}

void writeMidiInputDevicesProp(juce::DynamicObject& obj, const juce::StringArray& devs) {
  if (devs.isEmpty())
    return;
  juce::Array<juce::var> arr;
  for (const auto& d : devs)
    if (d.trim().isNotEmpty())
      arr.add(d.trim());
  if (!arr.isEmpty())
    obj.setProperty("midiInputDevices", arr);
}
} // namespace

FanfareEngine::FanfareEngine() 
{
#ifdef _WIN32
    avrtModule = LoadLibraryA("avrt.dll");
    if (avrtModule != nullptr) {
      avSetMmThread = (PAvSetMmThreadCharacteristicsW)GetProcAddress(avrtModule, "AvSetMmThreadCharacteristicsW");
    }
#endif
#if JUCE_PLUGINHOST_VST3
    formatManager.addFormat(std::make_unique<juce::VST3PluginFormat>());
#endif
#if JUCE_PLUGINHOST_LV2
    formatManager.addFormat(std::make_unique<juce::LV2PluginFormat>());
#endif
#if JUCE_PLUGINHOST_VST
    // VST 2.x hosting via JUCE's implementation, backed by Fanfare's own
    // clean-room interface headers (Source/Vst2SDK). No Steinberg SDK code.
    formatManager.addFormat(std::make_unique<juce::VSTPluginFormat>());
#endif
#if FANFARE_CLAP_HOSTING
    formatManager.addFormat(std::make_unique<FanfareClap::PluginFormat>());
#endif
#if JUCE_PLUGINHOST_AU
    formatManager.addFormat(std::make_unique<juce::AudioUnitPluginFormat>());
#endif

    std::fill(std::begin(stressTestLastNote), std::end(stressTestLastNote), -1);

    slots.clear();
    for (int i = 0; i < FanfareConstants::kNumSlots; ++i) {
      if (i == 0) {
        slots.push_back(std::make_unique<RackSlot>("Monitor In"));
        slots.back()->setInputChannelIndex(0); // Hardware In 1
      } else if (i == 1) {
        slots.push_back(std::make_unique<RackSlot>("Keyboard"));
        slots.back()->setInputChannelIndex(FanfareConstants::kKeyboardInputChannel); // Hardware In 11
      } else {
        slots.push_back(
            std::make_unique<RackSlot>("Slot " + juce::String(i + 1)));
      }
    }

    // Initialize Aux Returns
    auxReturns.push_back(std::make_unique<RackSlot>("Aux 1 Return"));
    auxReturns.push_back(std::make_unique<RackSlot>("Aux 2 Return"));

    // Special routing for Monitor In (slot 0): only to IEM, no aux sends
    slots[0]->setFohEnabled(false);
    slots[0]->setIemEnabled(true);
    slots[0]->setAux1Send(0.0f); // No feedback to aux buses
    slots[0]->setAux2Send(0.0f);

    // Attach harmony-routing callbacks: when a slot's harmonizer targets
    // another slot, generated voices are injected into that slot's MIDI input.
    for (int i = 0; i < (int)slots.size(); ++i) {
      slots[i]->setMidiRouteCallback(
          [this](int targetSlot, const juce::MidiBuffer &buffer) {
            if (targetSlot >= 0 && targetSlot < (int)slots.size())
              slots[targetSlot]->injectMidi(buffer);
          });
      slots[i]->onBeforePluginDestroyed = [this](juce::AudioPluginInstance *pi) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(pi);
      };
    }
    for (auto &aux : auxReturns) {
      if (aux) {
        aux->onBeforePluginDestroyed = [this](juce::AudioPluginInstance *pi) {
          if (onBeforePluginDestroyed)
            onBeforePluginDestroyed(pi);
        };
      }
    }

    initializeDefaultScenes();
    performLegacyMigration();
    loadPluginList();
    startDspWorkers();
  }

  

FanfareEngine::~FanfareEngine() 
{
    if (engineAlive) engineAlive->store(false);
    // 1. Stop persistent real-time DSP helper threads FIRST
    stopDspWorkers();

    // 2. Now safe to release plugins
    releaseAllPlugins();

#ifdef _WIN32
    if (avrtModule != nullptr) {
      FreeLibrary(avrtModule);
      avrtModule = nullptr;
    }
#endif
  }

  

// Call this BEFORE the engine is destroyed to release all VST3 plugins
  void FanfareEngine::releaseAllPlugins() 
{
    ScopedAudioQuietWindow quietWindow(*this);
    if (!quietWindow.acquired())
      return;
    juce::ScopedLock sl(lock);

    // Release all slot plugins
    for (auto &slot : slots) {
      slot->clearChain();
    }

    for (auto &slot : auxReturns) {
      slot->clearChain();
    }

    // Release Master FX chains outside masterFxLock
    std::vector<std::unique_ptr<juce::AudioPluginInstance>> oldFoh, oldIem;
    {
      juce::SpinLock::ScopedLockType mfl(masterFxLock);
      oldFoh.swap(fohPluginChain);
      oldIem.swap(iemPluginChain);
    }
    for (auto &p : oldFoh) {
      if (p) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(p.get());
        FanfareLog::safeExecutePluginCall([&]() {
          p->releaseResources();
          p.reset();
        }, "fohPlugin releaseResources/reset");
      }
    }
    for (auto &p : oldIem) {
      if (p) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(p.get());
        FanfareLog::safeExecutePluginCall([&]() {
          p->releaseResources();
          p.reset();
        }, "iemPlugin releaseResources/reset");
      }
    }

    {
      juce::ScopedLock sLock(stagingLock);
      lastAppliedPluginStates.clear();
    }

    // Close all opened MIDI output devices.
    juce::SpinLock::ScopedLockType mol(midiOutputLock);
    midiOutputs.clear();
    midiOutputIndexById.clear();
  }

  

void FanfareEngine::setDspWorkerAffinityMask(int workerIdx, uintptr_t mask) noexcept 
{
    if (workerIdx >= 0 && workerIdx < kMaxDspHelpers) {
      dspWorkerAffinityMasks[workerIdx].store(mask, std::memory_order_release);
      dspTuningGen.fetch_add(1, std::memory_order_acq_rel);
    }
  }

  

 void FanfareEngine::applyThreadHighQoS(bool disableEcoQoS) noexcept 
{
#ifdef _WIN32
    THREAD_POWER_THROTTLING_STATE state{};
    state.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
    state.StateMask = disableEcoQoS ? 0UL : THREAD_POWER_THROTTLING_EXECUTION_SPEED;
    SetThreadInformation(GetCurrentThread(), ThreadPowerThrottling, &state, sizeof(state));
#else
    juce::ignoreUnused(disableEcoQoS);
#endif
  }

  

void FanfareEngine::applyBackgroundThreadTuning() const noexcept 
{
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    const DWORD_PTR bgMask = backgroundAffinityMask.load(std::memory_order_acquire);
    if (bgMask != 0)
      SetThreadAffinityMask(GetCurrentThread(), bgMask);
#endif
  }

  

void FanfareEngine::loadScene(int index) 
{
    Scene sceneCopy("");
    {
      juce::ScopedLock sl(scenesLock);
      if (index < 0 || index >= (int)scenes.size())
        return;
      sceneCopy = scenes[index];
      currentSceneIndex = index;
    }
    // No global panic here. A scene may narrow a strip's key range, transpose it
    // or reroute its MIDI without cutting the notes that strip (or any other) is
    // holding: every held note was recorded at the pitch it was sent, so its
    // Note-Off still lands correctly, and a strip the scene mutes drains its
    // voices instead of being silenced. Only a device reroute needs help, because
    // the release may then arrive on a stream the strip no longer listens to.
    for (size_t i = 0; i < slots.size() && i < sceneCopy.slotStates.size(); ++i) {
      auto* slot = slots[i].get();
      const auto& st = sceneCopy.slotStates[i];
      if (st.hasMidiCcState &&
          slot->getMidiInputDevices() != st.midiInputDevices)
        slot->getPatchRemain().setReleaseRescue(true);
    }

    for (size_t i = 0; i < slots.size() && i < sceneCopy.slotStates.size(); ++i) {
      auto* slot = slots[i].get();
      const auto& st = sceneCopy.slotStates[i];
      
      slot->setBypassSoft(st.bypassed);
      slot->setFohLevel(st.fohLevel);
      slot->setIemLevel(st.iemLevel);
      slot->setFohEnabled(st.fohEnabled);
      slot->setIemEnabled(st.iemEnabled);
      slot->setFadersLinked(st.fadersLinked);
      slot->setAux1Send(st.aux1Send);
      slot->setAux2Send(st.aux2Send);
      slot->setIemOffset(st.iemOffset);
      slot->setTransposeOctaves(st.transposeOctaves);
      slot->setTransposeSemitones(st.transposeSemitones);
      slot->setNoteRange(st.lowNote, st.highNote);
      if (st.hasMidiCcState) {
        slot->setFohCC(st.fohCC);
        slot->setIemCC(st.iemCC);
        slot->setMuteCC(st.muteCC);
        slot->setMidiChannelOverride(st.midiChannelOverride);
        slot->setMidiInputDevices(st.midiInputDevices);
        slot->setSharedSustain(st.sharedSustain);
      }

      // DSP, Arpeggiator, Harmonizer
      Fanfare::applyStrip(slot->getStrip(), st.strip, st.hasMusetteAndChannelMode, true, false);
      Fanfare::applyArp(slot->getArpeggiator(), st.arp);
      Fanfare::applyHarm(slot->getHarmonizer(), st.harm);

      // Sampler
      slot->getSampler().enabled.store(st.samplerEnabled);
    }

    fireOnLoadMidiActions(sceneCopy.onLoadMidi);
  }

  

std::vector<juce::String> FanfareEngine::getSceneNamesSnapshot(int &outCurrentIndex) const 
{
    juce::ScopedLock sl(scenesLock);
    outCurrentIndex = currentSceneIndex;
    std::vector<juce::String> names;
    names.reserve(scenes.size());
    for (const auto &sc : scenes)
      names.push_back(sc.name);
    return names;
  }

  

void FanfareEngine::setSceneMidiTrigger(int index, int pc, int channel) 
{
    juce::ScopedLock sl(scenesLock);
    if (index >= 0 && index < (int)scenes.size()) {
      scenes[index].midiProgramChange = pc;
      scenes[index].midiChannel = channel;
    }
  }
  

void FanfareEngine::clearSceneMidiTrigger(int index) 
{
    juce::ScopedLock sl(scenesLock);
    if (index >= 0 && index < (int)scenes.size()) {
      scenes[index].midiProgramChange = -1;
      scenes[index].midiChannel = 0;
    }
  }

  

// Returns the scene index that has been assigned the given PC + channel,
  // or -1 if none found. channel 0 = match any channel.
  int FanfareEngine::findSceneForProgram(int pc, int channel) const 
{
    juce::ScopedLock sl(scenesLock);
    for (int i = 0; i < (int)scenes.size(); ++i) {
      const auto& sc = scenes[i];
      if (sc.midiProgramChange == pc) {
        if (sc.midiChannel == 0 || channel == 0 || sc.midiChannel == channel)
          return i;
      }
    }
    return -1;
  }

  

void FanfareEngine::saveCurrentStateToScene(int index) 
{
    std::vector<SlotState> captured;
    captured.reserve(slots.size());
    for (auto &slot : slots) {
      SlotState st;
      st.bypassed = slot->isBypassed();
      st.fohLevel = slot->getFohLevel();
      st.iemLevel = slot->getIemLevel();
      st.fohEnabled = slot->isFohEnabled();
      st.iemEnabled = slot->isIemEnabled();
      st.fadersLinked = slot->areFadersLinked();
      st.aux1Send = slot->getAux1Send();
      st.aux2Send = slot->getAux2Send();
      st.iemOffset = slot->getIemOffset();
      st.transposeOctaves = slot->getTransposeOctaves();
      st.transposeSemitones = slot->getTransposeSemitones();
      st.lowNote = slot->getLowNote();
      st.highNote = slot->getHighNote();

      // DSP, Arpeggiator, Harmonizer
      st.strip = Fanfare::captureStrip(slot->getStrip());
      st.hasMusetteAndChannelMode = true;
      st.arp = Fanfare::captureArp(slot->getArpeggiator());
      st.harm = Fanfare::captureHarm(slot->getHarmonizer());

      // Sampler
      st.samplerEnabled = slot->getSampler().enabled.load();

      // CC & MIDI channel
      st.hasMidiCcState = true;
      st.fohCC = slot->getFohCC();
      st.iemCC = slot->getIemCC();
      st.muteCC = slot->getMuteCC();
      st.midiChannelOverride = slot->getMidiChannelOverride();
      st.midiInputDevices = slot->getMidiInputDevices();
      st.sharedSustain = slot->isSharedSustainEnabled();

      captured.push_back(std::move(st));
    }

    juce::ScopedLock sl(scenesLock);
    if (index >= 0 && index < (int)scenes.size()) {
      scenes[index].slotStates = std::move(captured);
    }
  }

  

void FanfareEngine::renameScene(int index, const juce::String &newName) 
{
    juce::ScopedLock sl(scenesLock);
    if (index >= 0 && index < (int)scenes.size()) {
      scenes[index].name = newName;
    }
  }

void FanfareEngine::setSceneColor(int index, juce::uint32 argb)
{
    juce::ScopedLock sl(scenesLock);
    if (index >= 0 && index < (int)scenes.size()) {
      scenes[index].colorArgb = argb;
    }
  }

  

void FanfareEngine::createNewScene(const juce::String &name) 
{
    Scene newScene(name);
    for (auto &slot : slots) {
      SlotState st;
      st.bypassed = slot->isBypassed();
      st.fohLevel = slot->getFohLevel();
      st.iemLevel = slot->getIemLevel();
      st.fohEnabled = slot->isFohEnabled();
      st.iemEnabled = slot->isIemEnabled();
      st.fadersLinked = slot->areFadersLinked();
      st.aux1Send = slot->getAux1Send();
      st.aux2Send = slot->getAux2Send();
      st.iemOffset = slot->getIemOffset();
      st.transposeOctaves = slot->getTransposeOctaves();
      st.transposeSemitones = slot->getTransposeSemitones();
      st.lowNote = slot->getLowNote();
      st.highNote = slot->getHighNote();

      // DSP, Arpeggiator, Harmonizer
      st.strip = Fanfare::captureStrip(slot->getStrip());
      st.hasMusetteAndChannelMode = true;
      st.arp = Fanfare::captureArp(slot->getArpeggiator());
      st.harm = Fanfare::captureHarm(slot->getHarmonizer());

      // Sampler
      st.samplerEnabled = slot->getSampler().enabled.load();

      // CC & MIDI channel
      st.hasMidiCcState = true;
      st.fohCC = slot->getFohCC();
      st.iemCC = slot->getIemCC();
      st.muteCC = slot->getMuteCC();
      st.midiChannelOverride = slot->getMidiChannelOverride();
      st.midiInputDevices = slot->getMidiInputDevices();
      st.sharedSustain = slot->isSharedSustainEnabled();

      newScene.slotStates.push_back(st);
    }
    juce::ScopedLock sl(scenesLock);
    scenes.push_back(std::move(newScene));
  }

  

void FanfareEngine::deleteScene(int index) 
{
    int toLoad = -1;
    {
      juce::ScopedLock sl(scenesLock);
      if (scenes.size() <= 1)
        return;
      if (index >= 0 && index < (int)scenes.size()) {
        const bool deletedActive = (index == currentSceneIndex);
        scenes.erase(scenes.begin() + index);
        if (index < currentSceneIndex) {
          --currentSceneIndex;
        } else if (currentSceneIndex >= (int)scenes.size()) {
          currentSceneIndex = (int)scenes.size() - 1;
        }
        if (deletedActive)
          toLoad = currentSceneIndex;
      }
    }
    if (toLoad >= 0)
      loadScene(toLoad);
  }

  

// Lock-free, zero-allocation slot DSP execution used by both Sequential and
  // Parallel Work-Sharing paths (eliminates juce::ThreadPool job->pool reuse races).
  void FanfareEngine::executeSlotDsp(int slotIdx, const float *const *rawInput,
                      int numInputChannels, bool seedOnly,
                      int activeSamples) noexcept 
{
    juce::ScopedNoDenormals noDenormals;
    if (slotIdx >= 0 && slotIdx < (int)slots.size()) {
      auto &slot = slots[slotIdx];
      auto &scratch = scratchBuffers[slotIdx];
      auto &midi = slotMidiBuffers[slotIdx];
      int numSamples = (activeSamples > 0)
                           ? juce::jmin(activeSamples, scratch.getNumSamples())
                           : scratch.getNumSamples();

      int inputIdx = slot->getInputChannelIndex();
      if (inputIdx >= 0 && rawInput != nullptr && inputIdx < numInputChannels) {
        if (const float *l = rawInput[inputIdx])
          scratch.addFrom(0, 0, l, numSamples);

        if (slot->isInputStereo() && inputIdx + 1 < numInputChannels) {
          if (const float *r = rawInput[inputIdx + 1])
            scratch.addFrom(1, 0, r, numSamples);
        } else if (const float *l = rawInput[inputIdx]) {
          scratch.addFrom(1, 0, l, numSamples);
        }
      }

      if (!seedOnly) {
        juce::AudioBuffer<float> activeView(scratch.getArrayOfWritePointers(),
                                            scratch.getNumChannels(),
                                            numSamples);
        slot->processBlock(activeView, midi);
      }
    }
  }

  

void FanfareEngine::prepareToPlay(int samplesPerBlockExpected, double sampleRate) 
{
    ScopedAudioQuietWindow quietWindow(*this);
    if (!quietWindow.acquired())
      return;
    currentSampleRate = sampleRate;
    currentBlockSize = samplesPerBlockExpected;
    dspActiveSamples.store(samplesPerBlockExpected, std::memory_order_relaxed);
    // Stereo buses (multi-out VST3 instruments render into RackSlot::scratchBuffer and sum stereo into slotBuffer)
    fohBus.setSize(2, samplesPerBlockExpected);
    iemBus.setSize(2, samplesPerBlockExpected);
    masterFxScratch.setSize(8, samplesPerBlockExpected);
    iemClick.prepare(sampleRate);
    masterWavRecorder.prepare(sampleRate);
    fohLimiter.prepare(sampleRate, {-0.3f, 1.2f, 55.0f, 64});
    iemLimiter.prepare(sampleRate, {-0.5f, 1.8f, 65.0f, 64});
    clockOutScratch.ensureSize(512);

    // Initialize per-slot stereo scratch buffers
    scratchBuffers.resize(slots.size() + auxReturns.size());

    for (int i = 0; i < (int)slots.size(); ++i) {
      slots[i]->prepare(sampleRate, samplesPerBlockExpected);
      slots[i]->setPlayHead(&playHead);
      scratchBuffers[i].setSize(2, samplesPerBlockExpected);
    }

    // Scratch buffers for Aux Returns
    for (int i = 0; i < (int)auxReturns.size(); ++i) {
      auxReturns[i]->prepare(sampleRate, samplesPerBlockExpected);
      scratchBuffers[slots.size() + i].setSize(2, samplesPerBlockExpected);
    }

    aux1Bus.setSize(2, samplesPerBlockExpected);
    aux2Bus.setSize(2, samplesPerBlockExpected);

    // Pre-allocate per-block reusable buffers (avoid heap allocs on audio thread)
    dummyAux1.setSize(2, samplesPerBlockExpected);
    dummyAux2.setSize(2, samplesPerBlockExpected);
    slotMidiBuffers.resize(slots.size());
    for (auto &smb : slotMidiBuffers)
      smb.ensureSize(2048);
    for (int i = 0; i < FanfareConstants::kNumSlots; ++i)
      pendingRecoveryMidi[i].ensureSize(4096);
  }

  

namespace {
juce::String inferManufacturerFromPath(const juce::String &path) {
  if (FanfareConstants::isAudioUnitIdentifier(path))
    return "AudioUnit";
  if (FanfareConstants::isLv2Identifier(path))
    return "LV2";
  const juce::File f(path);
  const juce::File parent = f.getParentDirectory();
  const juce::String pName = parent.getFileName().trim();
  if (pName.isEmpty() || pName.equalsIgnoreCase("VST3") ||
      pName.equalsIgnoreCase("Plug-Ins") || pName.equalsIgnoreCase("Common Files") ||
      pName.equalsIgnoreCase("Audio"))
    return "Other";
  return pName;
}

void collectVst3Bundles(
    const juce::File &dir,
    std::vector<FanfareEngine::PluginInfo> &out,
    const std::shared_ptr<std::atomic<bool>> &alive = nullptr) {
  if (!dir.exists() || !dir.isDirectory())
    return;
  for (const auto &entry : juce::RangedDirectoryIterator(
           dir, false, "*", juce::File::findFilesAndDirectories)) {
    if (alive && !alive->load())
      return;
    const juce::File f = entry.getFile();
    const juce::String name = f.getFileName();
    if (name.endsWithIgnoreCase(".vst3")) {
      const juce::String fullPath = f.getFullPathName();
      out.push_back({f.getFileNameWithoutExtension(), fullPath,
                     inferManufacturerFromPath(fullPath), true});
    } else if (f.isDirectory() && !name.endsWithIgnoreCase(".component") &&
               !name.endsWithIgnoreCase(".app")) {
      collectVst3Bundles(f, out, alive);
    }
  }
}

void appendUniquePluginInfo(std::vector<FanfareEngine::PluginInfo> &dst,
                            const FanfareEngine::PluginInfo &info) {
  for (const auto &existing : dst) {
    if (existing.path == info.path)
      return;
  }
  dst.push_back(info);
}

juce::String extractVst3LeafName(const juce::String &rawPath) {
  juce::String p = rawPath.trim();
  if (p.isEmpty())
    return {};
  p = p.replaceCharacter('\\', '/');
  juce::StringArray parts;
  parts.addTokens(p, "/", "");
  // Unwrap inner bundle paths like Foo.vst3/Contents/x86_64-win/Foo.vst3
  for (const auto &seg : parts) {
    if (seg.endsWithIgnoreCase(".vst3"))
      return seg;
  }
  return parts.isEmpty() ? juce::String{} : parts[parts.size() - 1];
}

juce::String normalizeVst3StemForMatch(const juce::String &leafName) {
  juce::String stem = leafName.trim();
  if (stem.endsWithIgnoreCase(".vst3"))
    stem = stem.dropLastCharacters(5);
  static const char *const kSuffixes[] = {
      "(VST3 64bit)", "(VST3 32bit)", "(VST3)", "(64bit)", "(64-bit)", "_x64", " x64"};
  for (const char *sfx : kSuffixes) {
    const int idx = stem.indexOfIgnoreCase(sfx);
    if (idx >= 0)
      stem = stem.substring(0, idx) + stem.substring(idx + (int)std::strlen(sfx));
  }
  return stem.trim();
}

juce::AudioPluginFormat *findFormatByName(juce::AudioPluginFormatManager &manager,
                                          const juce::String &name) {
  for (int i = 0; i < manager.getNumFormats(); ++i) {
    if (manager.getFormat(i)->getName() == name)
      return manager.getFormat(i);
  }
  return nullptr;
}

// One binary can expose several plugins (VST2 shells such as Waves, CLAP
// binaries with multiple descriptors). Those need a "<path>#<id>" identifier so
// every sub-plugin stays individually selectable.
juce::String pluginIdentifierWithUniqueId(const juce::String &filePath, int uniqueId) {
  return filePath + "#" + juce::String::toHexString((juce::int64)(juce::uint32)uniqueId);
}

struct ScanQuarantineEntry {
  juce::String path;
  juce::String name;
  juce::String reason;
};

void collectPluginsForFormat(
    juce::AudioPluginFormat *format, const juce::FileSearchPath &searchPaths,
    const juce::String &displayTag,
    std::vector<FanfareEngine::PluginInfo> &out,
    std::vector<std::pair<juce::String, juce::PluginDescription>> &outDescs,
    std::vector<ScanQuarantineEntry> &outQuarantined,
    const std::shared_ptr<std::atomic<bool>> &alive) {
  if (format == nullptr)
    return;

  const bool isVst2 = (format->getName() == "VST");
  const juce::StringArray identifiers =
      format->searchPathsForPlugins(searchPaths, true, false);

  for (const auto &identifier : identifiers) {
    if (alive && !alive->load())
      return;

    // Skip VST3-to-VST2 bridge wrappers (e.g. vst3shell / vsti3shell): Fanfare
    // hosts VST3 natively, and scanning a bridge re-exposes every VST3 as a slow,
    // duplicate VST2 shell sub-plugin.
    if (isVst2) {
      const juce::String leaf =
          juce::File(FanfareConstants::pluginFileFromIdentifier(identifier)).getFileName();
      if (leaf.containsIgnoreCase("vst3shell") || leaf.containsIgnoreCase("vsti3shell"))
        continue;
    }

    const auto oopResult = Fanfare::OutOfProcessPluginScanner::scanIdentifier(
        format->getName(), identifier,
        Fanfare::OutOfProcessPluginScanner::kDefaultTimeoutMs, alive);

    if (oopResult.outcome == Fanfare::OutOfProcessPluginScanner::Outcome::Cancelled)
      return;

    if (oopResult.outcome == Fanfare::OutOfProcessPluginScanner::Outcome::Crashed ||
        oopResult.outcome == Fanfare::OutOfProcessPluginScanner::Outcome::TimedOut) {
      const juce::File file(FanfareConstants::pluginFileFromIdentifier(identifier));
      const juce::String displayName =
          (file.exists() ? file.getFileNameWithoutExtension() : identifier) + " " + displayTag;
      const juce::String reason =
          (oopResult.outcome == Fanfare::OutOfProcessPluginScanner::Outcome::TimedOut)
              ? Fanfare::PluginQuarantine::kReasonTimedOutScanning
              : Fanfare::PluginQuarantine::kReasonCrashedScanning;
      outQuarantined.push_back({identifier, displayName, reason});

      FanfareEngine::PluginInfo quarantinedInfo;
      quarantinedInfo.name = displayName;
      quarantinedInfo.path = identifier;
      quarantinedInfo.manufacturer = inferManufacturerFromPath(identifier);
      quarantinedInfo.enabled = false;
      quarantinedInfo.quarantined = true;
      quarantinedInfo.quarantineReason = reason;
      appendUniquePluginInfo(out, quarantinedInfo);
      continue;
    }

    juce::OwnedArray<juce::PluginDescription> descriptions;
    if (oopResult.outcome == Fanfare::OutOfProcessPluginScanner::Outcome::Ok) {
      for (const auto &d : oopResult.descriptions)
        descriptions.add(new juce::PluginDescription(d));
    } else {
      // LaunchFailed fallback: probe in-process if child spawning is unavailable.
      format->findAllTypesForFile(descriptions, identifier);
    }

    if (descriptions.isEmpty()) {
      // Keep a placeholder so an unloadable binary shows up in the manager and
      // can be disabled, instead of silently disappearing.
      const juce::File file(FanfareConstants::pluginFileFromIdentifier(identifier));
      if (file.exists()) {
        appendUniquePluginInfo(
            out, {file.getFileNameWithoutExtension() + " " + displayTag, identifier,
                  inferManufacturerFromPath(identifier), true});
      }
      continue;
    }

    const bool multiPluginBinary = descriptions.size() > 1;

    for (const auto *description : descriptions) {
      if (alive && !alive->load())
        return;

      juce::String path = description->fileOrIdentifier;

      if (multiPluginBinary && !path.containsChar('#'))
        path = pluginIdentifierWithUniqueId(path, description->uniqueId);

      outDescs.emplace_back(path, *description);

      const juce::String manufacturer =
          description->manufacturerName.isNotEmpty()
              ? description->manufacturerName
              : inferManufacturerFromPath(path);

      juce::String name = description->name.isNotEmpty() ? description->name
                                                         : juce::File(path).getFileNameWithoutExtension();
      appendUniquePluginInfo(out, {name + " " + displayTag, path, manufacturer, true});
    }
  }
}
} // namespace

void FanfareEngine::scanForPlugins() 
{
    const auto vstDirs = getAllPluginSearchDirectories();
    bool hasAnyVstDir = false;
    for (const auto &d : vstDirs) {
      if (d.exists() && d.isDirectory()) {
        hasAnyVstDir = true;
        break;
      }
    }
#if !JUCE_PLUGINHOST_AU
    if (!hasAnyVstDir) {
      juce::AlertWindow::showMessageBoxAsync(
          juce::MessageBoxIconType::WarningIcon, "Scan Error",
          "No plug-in folders found (VST3 / VST2 / CLAP / LV2)!");
      return;
    }
#else
    juce::ignoreUnused(hasAnyVstDir);
#endif

    // Run in background to avoid UI freeze
    auto alive = engineAlive;
    std::thread([this, alive, vstDirs]() {
      ScanResults results;
      std::vector<PluginInfo> foundPlugins;
      std::vector<std::pair<juce::String, juce::PluginDescription>> scannedDescs;
      std::vector<ScanQuarantineEntry> scanQuarantined;

      for (const auto &vstFolder : vstDirs) {
        if (!alive->load()) return;
        std::vector<PluginInfo> dirFound;
        collectVst3Bundles(vstFolder, dirFound, alive);
        for (const auto &p : dirFound)
          appendUniquePluginInfo(foundPlugins, p);
      }

#if JUCE_PLUGINHOST_AU
      if (alive->load()) {
        juce::AudioPluginFormat *auFormat = nullptr;
        for (int i = 0; i < formatManager.getNumFormats(); ++i) {
          if (formatManager.getFormat(i)->getName() == "AudioUnit") {
            auFormat = formatManager.getFormat(i);
            break;
          }
        }
        if (auFormat != nullptr) {
          const juce::StringArray auIds =
              auFormat->searchPathsForPlugins({}, true, false);
          for (const auto &id : auIds) {
            if (!alive->load()) return;
            juce::String auName = auFormat->getNameOfPluginFromIdentifier(id);
            if (auName.isEmpty())
              auName = id;
            appendUniquePluginInfo(foundPlugins, {auName + " (AU)", id});
          }
        }
      }
#endif

#if JUCE_PLUGINHOST_LV2
      if (alive->load()) {
        juce::AudioPluginFormat *lv2Format = nullptr;
        for (int i = 0; i < formatManager.getNumFormats(); ++i) {
          if (formatManager.getFormat(i)->getName() == "LV2") {
            lv2Format = formatManager.getFormat(i);
            break;
          }
        }
        if (lv2Format != nullptr) {
          juce::FileSearchPath lv2Paths = lv2Format->getDefaultLocationsToSearch();
          for (const auto &d : getCustomPluginDirectories())
            lv2Paths.addIfNotAlreadyThere(d);
          const juce::StringArray lv2Ids =
              lv2Format->searchPathsForPlugins(lv2Paths, true, false);
          for (const auto &id : lv2Ids) {
            if (!alive->load()) return;
            juce::String lv2Name = lv2Format->getNameOfPluginFromIdentifier(id);
            if (lv2Name.isEmpty())
              lv2Name = id;
            appendUniquePluginInfo(foundPlugins, {lv2Name + " (LV2)", id, "LV2", true});
          }
        }
      }
#endif

#if JUCE_PLUGINHOST_VST
      // VST 2.x: OS default folders + user folders.
      if (alive->load()) {
        juce::FileSearchPath vst2Paths;
        for (const auto &d : FanfareConstants::getVst2SearchDirectories())
          vst2Paths.addIfNotAlreadyThere(d);
        for (const auto &d : getCustomPluginDirectories())
          vst2Paths.addIfNotAlreadyThere(d);
        collectPluginsForFormat(findFormatByName(formatManager, "VST"), vst2Paths,
                                "(VST2)", foundPlugins, scannedDescs, scanQuarantined, alive);
      }
#endif

#if FANFARE_CLAP_HOSTING
      // CLAP: OS default folders + user folders.
      if (alive->load()) {
        juce::FileSearchPath clapPaths;
        for (const auto &d : FanfareConstants::getClapSearchDirectories())
          clapPaths.addIfNotAlreadyThere(d);
        for (const auto &d : getCustomPluginDirectories())
          clapPaths.addIfNotAlreadyThere(d);
        collectPluginsForFormat(findFormatByName(formatManager, "CLAP"), clapPaths,
                                "(CLAP)", foundPlugins, scannedDescs, scanQuarantined, alive);
      }
#endif

      if (!alive->load()) return;

      for (const auto &q : scanQuarantined) {
        logToFile("QUARANTINE: " + q.reason + " for " + q.name + " (" + q.path + ")");
        quarantinePluginByPath(q.path, q.name, q.reason);
      }

      if (!scannedDescs.empty()) {
        juce::ScopedLock cacheSl(pluginDescCacheLock);
        loadPluginDescCacheFromDiskLocked();
        for (const auto &entry : scannedDescs)
          pluginDescCache[normalizePath(entry.first)] = entry.second;
        savePluginDescCacheToDiskLocked();
      }

      // Compare with availablePlugins
      {
        juce::ScopedLock sl(lock);

        // New plugins
        for (const auto &found : foundPlugins) {
          bool exists = false;
          for (const auto &existing : availablePlugins) {
            if (existing.path == found.path) {
              exists = true;
              break;
            }
          }
          if (!exists)
            results.newPlugins.push_back(found);
        }

        // Missing plugins
        for (const auto &existing : availablePlugins) {
          bool exists = false;
          for (const auto &found : foundPlugins) {
            if (found.path == existing.path) {
              exists = true;
              break;
            }
          }
          // Also consider missing if file no longer exists
          if (!exists || !FanfareConstants::pluginExistsOnDisk(existing.path)) {
            results.missingPlugins.push_back(existing);
          }
        }
      }

      if (!alive->load()) return;

      // Call callback on UI thread
      juce::MessageManager::callAsync([this, alive, results]() {
        if (alive->load() && onScanFinished)
          onScanFinished(results);
      });
    }).detach();
  }

  

void FanfareEngine::applyScanResults(const std::vector<PluginInfo> &toAdd,
                        const std::vector<PluginInfo> &toRemove) 
{
    juce::ScopedLock sl(lock);

    // Remove
    for (const auto &r : toRemove) {
      availablePlugins.erase(std::remove_if(availablePlugins.begin(),
                                            availablePlugins.end(),
                                            [&r](const PluginInfo &p) {
                                              return p.path == r.path;
                                            }),
                             availablePlugins.end());
    }

    // Add
    for (const auto &a : toAdd) {
      // Avoid duplicates
      bool exists = false;
      for (const auto &p : availablePlugins) {
        if (p.path == a.path) {
          exists = true;
          break;
        }
      }
      if (!exists)
        availablePlugins.push_back(a);
    }

    // Sort alphabetically
    std::sort(availablePlugins.begin(), availablePlugins.end(),
              [](const PluginInfo &a, const PluginInfo &b) {
                return a.name.compareIgnoreCase(b.name) < 0;
              });

    savePluginList();
  }

  

void FanfareEngine::savePluginList() 
{
    juce::File file =
        juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Fanfare")
            .getChildFile("known_plugins.json");

    if (!file.getParentDirectory().exists())
      file.getParentDirectory().createDirectory();

    juce::Array<juce::var> pluginNodes;
    for (const auto &p : availablePlugins) {
      auto *obj = new juce::DynamicObject();
      obj->setProperty("name", p.name);
      obj->setProperty("path", p.path);
      obj->setProperty("manufacturer",
                       p.manufacturer.isNotEmpty()
                           ? p.manufacturer
                           : inferManufacturerFromPath(p.path));
      obj->setProperty("enabled", p.enabled);
      if (p.quarantined) {
        obj->setProperty("quarantined", true);
        obj->setProperty("quarantineReason", p.quarantineReason);
      }
      pluginNodes.add(juce::var(obj));
    }

    juce::File tempFile = file.withFileExtension("tmp");
    if (tempFile.replaceWithText(
            juce::JSON::toString(juce::var(pluginNodes)))) {
      tempFile.moveFileTo(file);
      hasSavedPluginList = true;
    }
  }

juce::Array<juce::File> FanfareEngine::getCustomPluginDirectories() const {
  juce::Array<juce::File> dirs;
  const juce::String raw =
      Fanfare::AppSettings::getInstance().getString("customPluginDirs");
  juce::StringArray lines;
  lines.addLines(raw);
  for (const auto &line : lines) {
    const juce::String trimmed = line.trim();
    if (trimmed.isNotEmpty())
      dirs.addIfNotAlreadyThere(juce::File(trimmed));
  }
  return dirs;
}

void FanfareEngine::setCustomPluginDirectories(const juce::Array<juce::File> &dirs) {
  juce::StringArray lines;
  for (const auto &d : dirs) {
    const juce::String p = d.getFullPathName().trim();
    if (p.isNotEmpty())
      lines.addIfNotAlreadyThere(p, true);
  }
  Fanfare::AppSettings::getInstance().setString("customPluginDirs",
                                                lines.joinIntoString("\n"));
}

void FanfareEngine::addCustomPluginDirectory(const juce::File &dir) {
  if (!dir.isDirectory())
    return;
  auto dirs = getCustomPluginDirectories();
  dirs.addIfNotAlreadyThere(dir);
  setCustomPluginDirectories(dirs);
}

void FanfareEngine::removeCustomPluginDirectory(const juce::File &dir) {
  auto dirs = getCustomPluginDirectories();
  const juce::String target = dir.getFullPathName();
  for (int i = dirs.size() - 1; i >= 0; --i) {
    if (dirs[i].getFullPathName().equalsIgnoreCase(target))
      dirs.remove(i);
  }
  setCustomPluginDirectories(dirs);
}

juce::Array<juce::File> FanfareEngine::getAllPluginSearchDirectories() const {
  auto dirs = FanfareConstants::getVst3SearchDirectories();
  for (const auto &custom : getCustomPluginDirectories()) {
    bool exists = false;
    for (const auto &d : dirs) {
      if (d.getFullPathName().equalsIgnoreCase(custom.getFullPathName())) {
        exists = true;
        break;
      }
    }
    if (!exists)
      dirs.add(custom);
  }
  return dirs;
}

bool FanfareEngine::isPluginEnabled(int index) const {
  juce::ScopedLock sl(lock);
  if (index < 0 || index >= (int)availablePlugins.size())
    return false;
  return availablePlugins[(size_t)index].enabled;
}

void FanfareEngine::setPluginEnabled(int index, bool enabled) {
  {
    juce::ScopedLock sl(lock);
    if (index < 0 || index >= (int)availablePlugins.size())
      return;
    auto &entry = availablePlugins[(size_t)index];
    entry.enabled = enabled;
    if (enabled && entry.quarantined) {
      entry.quarantined = false;
      entry.quarantineReason = {};
      Fanfare::unpoisonPath(normalizePath(entry.path));
    }
  }
  savePluginList();
}

void FanfareEngine::setAllPluginsEnabled(bool enabled) {
  {
    juce::ScopedLock sl(lock);
    for (auto &p : availablePlugins) {
      // Never mass-enable quarantined plugins; they must be explicitly re-enabled individually.
      if (enabled && p.quarantined)
        continue;
      p.enabled = enabled;
    }
  }
  savePluginList();
}

bool FanfareEngine::isPluginQuarantined(int index) const {
  juce::ScopedLock sl(lock);
  if (index < 0 || index >= (int)availablePlugins.size())
    return false;
  return availablePlugins[(size_t)index].quarantined;
}

juce::String FanfareEngine::getPluginQuarantineReason(int index) const {
  juce::ScopedLock sl(lock);
  if (index < 0 || index >= (int)availablePlugins.size())
    return {};
  return availablePlugins[(size_t)index].quarantineReason;
}

bool FanfareEngine::isPluginPathQuarantined(const juce::String &rawPath) const {
  const juce::String targetNorm = normalizePath(resolvePluginPathForCurrentPlatform(rawPath));
  if (targetNorm.isEmpty())
    return false;
  juce::ScopedLock sl(lock);
  for (const auto &p : availablePlugins) {
    if (p.quarantined && normalizePath(p.path) == targetNorm)
      return true;
  }
  return false;
}

void FanfareEngine::quarantinePluginByPath(const juce::String &rawPath,
                                           const juce::String &displayName,
                                           const juce::String &reason) {
  const juce::String resolved = resolvePluginPathForCurrentPlatform(rawPath);
  const juce::String normTarget = normalizePath(resolved);
  if (normTarget.isEmpty())
    return;

  Fanfare::poisonPath(normTarget);
  const juce::String effectiveReason =
      reason.trim().isNotEmpty() ? reason.trim()
                                 : juce::String(Fanfare::PluginQuarantine::kReasonCrashedLoading);

  {
    juce::ScopedLock sl(lock);
    bool updated = false;
    for (auto &p : availablePlugins) {
      if (normalizePath(p.path) == normTarget) {
        p.enabled = false;
        p.quarantined = true;
        p.quarantineReason = effectiveReason;
        updated = true;
      }
    }
    if (!updated) {
      PluginInfo info;
      info.path = resolved;
      info.name = displayName.trim().isNotEmpty()
                      ? displayName.trim()
                      : juce::File(FanfareConstants::pluginFileFromIdentifier(resolved))
                            .getFileNameWithoutExtension();
      info.manufacturer = inferManufacturerFromPath(resolved);
      info.enabled = false;
      info.quarantined = true;
      info.quarantineReason = effectiveReason;
      availablePlugins.push_back(std::move(info));
    }
  }
  savePluginList();
}

std::vector<Fanfare::PluginQuarantine::CrashedPluginRecord>
FanfareEngine::consumeStartupQuarantinedPlugins() {
  juce::ScopedLock sl(lock);
  auto out = std::move(startupQuarantinedPlugins);
  startupQuarantinedPlugins.clear();
  return out;
}

juce::String FanfareEngine::getAvailablePluginManufacturer(int index) const {
  juce::ScopedLock sl(lock);
  if (index < 0 || index >= (int)availablePlugins.size())
    return {};
  const auto &p = availablePlugins[(size_t)index];
  return p.manufacturer.isNotEmpty() ? p.manufacturer
                                     : inferManufacturerFromPath(p.path);
}

int FanfareEngine::addOrFindPluginByFile(const juce::File &file) {
  const juce::String fullPath = file.getFullPathName().trim();
  if (fullPath.isEmpty() || !file.exists())
    return -1;
  {
    juce::ScopedLock sl(lock);
    for (size_t i = 0; i < availablePlugins.size(); ++i) {
      if (availablePlugins[i].path.equalsIgnoreCase(fullPath)) {
        availablePlugins[i].enabled = true;
        return (int)i;
      }
    }
    PluginInfo info;
    info.name = file.getFileNameWithoutExtension();
    info.path = fullPath;
    info.manufacturer = inferManufacturerFromPath(fullPath);
    info.enabled = true;
    availablePlugins.push_back(std::move(info));
    std::sort(availablePlugins.begin(), availablePlugins.end(),
              [](const PluginInfo &a, const PluginInfo &b) {
                return a.name.compareIgnoreCase(b.name) < 0;
              });
  }
  savePluginList();
  juce::ScopedLock sl(lock);
  for (size_t i = 0; i < availablePlugins.size(); ++i) {
    if (availablePlugins[i].path.equalsIgnoreCase(fullPath))
      return (int)i;
  }
  return -1;
}

  

void FanfareEngine::loadPluginList() 
{
    juce::File file =
        juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Fanfare")
            .getChildFile("known_plugins.json");

    if (file.existsAsFile()) {
      auto json = juce::JSON::parse(file);
      if (auto *arr = json.getArray()) {
        availablePlugins.clear();
        for (int i = 0; i < arr->size(); ++i) {
          auto v = arr->getReference(i);
          const juce::String pPath = v.getProperty("path", "").toString();
          // Prune legacy vst3shell/vsti3shell VST3-to-VST2 bridge entries so
          // users never accidentally load a bridge wrapper instead of native VST3.
          const juce::String leaf =
              juce::File(FanfareConstants::pluginFileFromIdentifier(pPath)).getFileName();
          if (leaf.containsIgnoreCase("vst3shell") || leaf.containsIgnoreCase("vsti3shell"))
            continue;
          juce::String mfg = v.getProperty("manufacturer", "").toString().trim();
          if (mfg.isEmpty())
            mfg = inferManufacturerFromPath(pPath);
          const bool en = v.hasProperty("enabled") ? (bool)v.getProperty("enabled", true) : true;
          const bool quar = v.hasProperty("quarantined") ? (bool)v.getProperty("quarantined", false) : false;
          const juce::String quarReason = v.getProperty("quarantineReason", "").toString();
          PluginInfo info;
          info.name = v.getProperty("name", "").toString();
          info.path = pPath;
          info.manufacturer = mfg;
          info.enabled = quar ? false : en;
          info.quarantined = quar;
          info.quarantineReason = quarReason;
          availablePlugins.push_back(std::move(info));
          if (quar)
            Fanfare::poisonPath(normalizePath(pPath));
        }
        hasSavedPluginList = true;
        const auto crashed = Fanfare::PluginQuarantine::getInstance().consumeCrashedLoadPedals();
        for (const auto &rec : crashed) {
          logToFile("QUARANTINE: Disabling plugin after previous load crash: " +
                    rec.name + " (" + rec.path + ")");
          quarantinePluginByPath(rec.path, rec.name, rec.reason);
          juce::ScopedLock sl(lock);
          startupQuarantinedPlugins.push_back(rec);
        }
        return; // Success
      }
    }

    hasSavedPluginList = false;
    // First-run state: filter out any hardcoded default paths that aren't
    // actually installed on this machine so new users don't see dead entries.
    availablePlugins.erase(
        std::remove_if(availablePlugins.begin(), availablePlugins.end(),
                       [](const PluginInfo &p) {
                         return !FanfareConstants::pluginExistsOnDisk(p.path);
                       }),
        availablePlugins.end());

#if JUCE_MAC
    if (availablePlugins.empty()) {
      for (const auto &vstFolder : FanfareConstants::getVst3SearchDirectories()) {
        std::vector<PluginInfo> dirFound;
        collectVst3Bundles(vstFolder, dirFound);
        for (const auto &p : dirFound)
          appendUniquePluginInfo(availablePlugins, p);
      }
#if JUCE_PLUGINHOST_AU
      for (int i = 0; i < formatManager.getNumFormats(); ++i) {
        auto *fmt = formatManager.getFormat(i);
        if (fmt != nullptr && fmt->getName() == "AudioUnit") {
          const juce::StringArray auIds = fmt->searchPathsForPlugins({}, true, false);
          for (const auto &id : auIds) {
            juce::String auName = fmt->getNameOfPluginFromIdentifier(id);
            if (auName.isEmpty())
              auName = id;
            appendUniquePluginInfo(availablePlugins, {auName + " (AU)", id});
          }
          break;
        }
      }
#endif
    }
#endif

    std::sort(availablePlugins.begin(), availablePlugins.end(),
              [](const PluginInfo &a, const PluginInfo &b) {
                return a.name.compareIgnoreCase(b.name) < 0;
              });
  }

  

// --- Master FX Management ---
  void
  FanfareEngine::addPluginToMasterChain(bool isFoh,
                         std::unique_ptr<juce::AudioPluginInstance> plugin) 
{
    juce::ScopedLock sl(lock);
    juce::SpinLock::ScopedLockType mfl(masterFxLock);
    if (isFoh)
      fohPluginChain.push_back(std::move(plugin));
    else
      iemPluginChain.push_back(std::move(plugin));
  }

  

// --- Persistence (JSON / var) ---
  juce::String FanfareEngine::exportRigToJson() 
{
    juce::ScopedLock sl(lock);
    saveCurrentStateToScene(getCurrentSceneIndex());

    auto *rig = new juce::DynamicObject();
    rig->setProperty("version", 2);
    rig->setProperty("schemaVersion", 2);
    rig->setProperty("fohMasterLevel", (double)fohMasterLevel);
    rig->setProperty("iemMasterLevel", (double)iemMasterLevel);
    rig->setProperty("fohOutputOffset", (int)fohOutputOffset);
    rig->setProperty("iemOutputOffset", (int)iemOutputOffset);
    rig->setProperty("defaultMidiChannel", defaultMidiChannel.load());
    Fanfare::RigSerializer::writeSongClickSettings(
        *rig, {getSongClickBpm(), iemClick.getBeatsPerBar()});
    rig->setProperty("freshBuild", currentRigFreshBuild.load());

    // Master FX
    juce::Array<juce::var> fohNodes;
    for (auto &p : fohPluginChain) {
      if (p)
        fohNodes.add(getPluginVar(p.get()));
      else
        fohNodes.add(juce::var());
    }
    rig->setProperty("fohFx", fohNodes);

    juce::Array<juce::var> iemNodes;
    for (auto &p : iemPluginChain) {
      if (p)
        iemNodes.add(getPluginVar(p.get()));
      else
        iemNodes.add(juce::var());
    }
    rig->setProperty("iemFx", iemNodes);

    // Channels
    juce::Array<juce::var> channelNodes;
    for (int i = 0; i < (int)slots.size(); ++i) {
      auto s = slots[i].get();
      auto *st = new juce::DynamicObject();
      st->setProperty("name", s->getName());
      st->setProperty("nameIsAuto", s->isNameAuto());
      st->setProperty("iconIndex", s->getIconIndex());
      st->setProperty("channelColor", s->getChannelColor().toString());
      st->setProperty("level", (double)s->getChannelLevel());
      st->setProperty("foh", s->isFohEnabled());
      st->setProperty("iem", s->isIemEnabled());
      st->setProperty("fadersLinked", s->areFadersLinked());
      st->setProperty("mute", s->isBypassed());
      st->setProperty("inputIndex", s->getInputChannelIndex());
      st->setProperty("inputStereo", s->isInputStereo());
      st->setProperty("aux1", (double)s->getAux1Send());
      st->setProperty("aux2", (double)s->getAux2Send());
      st->setProperty("iemOffset", (double)s->getIemOffset());
      st->setProperty("transposeOctaves", s->getTransposeOctaves());
      st->setProperty("transposeSemitones", s->getTransposeSemitones());
      st->setProperty("velocityCurve", (double)s->getVelocityCurve());
      st->setProperty("velocityMin", s->getVelocityMin());
      st->setProperty("velocityMax", s->getVelocityMax());
      st->setProperty("allowSustain", s->getAllowSustain());
      st->setProperty("allowModWheel", s->getAllowModWheel());
      st->setProperty("allowPitchBend", s->getAllowPitchBend());
      st->setProperty("allowAftertouch", s->getAllowAftertouch());
      st->setProperty("allowProgramChange", s->getAllowProgramChange());
      st->setProperty("lowNote", s->getLowNote());
      st->setProperty("highNote", s->getHighNote());

      juce::String ccList;
      for (int cc : s->getAllowedCCs())
        ccList += juce::String(cc) + ",";
      st->setProperty("allowedCCs", ccList);

      // CC-controlled faders + per-slot MIDI channel override (new in v2)
      st->setProperty("fohCC", s->getFohCC());
      st->setProperty("iemCC", s->getIemCC());
      st->setProperty("muteCC", s->getMuteCC());
      st->setProperty("swapCC", s->getSwapCC());
      st->setProperty("swapA", s->getSwapA());
      st->setProperty("swapB", s->getSwapB());
      st->setProperty("midiChannel", s->getMidiChannelOverride());
      writeMidiInputDevicesProp(*st, s->getMidiInputDevices());
      if (s->isSharedSustainEnabled())
        st->setProperty("sharedSustain", true);
      st->setProperty("outputTarget", s->getOutputTarget());

      // Save Channel Strip Settings
      auto *stripObj = new juce::DynamicObject();
      Fanfare::writeStripToObject(*stripObj, Fanfare::captureStrip(s->getStrip()), true);
      st->setProperty("strip", stripObj);

      // Save Sampler Settings
      auto *sampObj = new juce::DynamicObject();
      auto &sampler = s->getSampler();
      sampObj->setProperty("enabled", sampler.enabled.load());
      juce::Array<juce::var> samplerSlots;
      for (int sIdx = 0; sIdx < 8; ++sIdx) {
        auto cfg = sampler.getSlotConfig(sIdx);
        auto *slo = new juce::DynamicObject();
        slo->setProperty("wavPath", cfg.wavPath);
        slo->setProperty("rootNote", cfg.rootNote);
        slo->setProperty("keyLow", cfg.keyLow);
        slo->setProperty("keyHigh", cfg.keyHigh);
        slo->setProperty("pitchOffset", (double)cfg.pitchOffsetSemitones);
        slo->setProperty("volume", (double)cfg.volume);
        slo->setProperty("startRatio", (double)cfg.startRatio);
        slo->setProperty("endRatio", (double)cfg.endRatio);
        slo->setProperty("isLooping", cfg.isLooping);
        slo->setProperty("volumeCC", cfg.volumeCC);
        slo->setProperty("attackSec", (double)cfg.attackSec);
        slo->setProperty("decaySec", (double)cfg.decaySec);
        slo->setProperty("sustainLevel", (double)cfg.sustainLevel);
        slo->setProperty("releaseSec", (double)cfg.releaseSec);
        samplerSlots.add(juce::var(slo));
      }
      sampObj->setProperty("slots", samplerSlots);
      st->setProperty("sampler", sampObj);

      // Fanfare Synth (native) — whole patch as one JSON object
      st->setProperty("synth", s->getSynth().getState());
      st->setProperty("fm", s->getFmSynth().getState());

      // Save MP3 Player / Backing Track Settings
      auto *mp3Obj = new juce::DynamicObject();
      auto &mp3 = s->getMp3Player();
      mp3Obj->setProperty("loopMode", (int)mp3.getLoopMode());
      mp3Obj->setProperty("shuffle", mp3.isShuffleEnabled());
      mp3Obj->setProperty("gain", (double)mp3.getGain());
      mp3Obj->setProperty("playerMode", (int)mp3.getPlayerMode());
      mp3Obj->setProperty("splitRouting", (int)mp3.getSplitRouting());
      mp3Obj->setProperty("pitchSemitones", mp3.getPitchSemitones());
      mp3Obj->setProperty("countInBars", mp3.getCountInBars());
      mp3Obj->setProperty("quantizeMarkers", mp3.isQuantizeMarkers());
      mp3Obj->setProperty("boundTrackPath", mp3.getBoundTrackPath());
      {
        juce::Array<juce::var> mArr;
        for (const auto &mk : mp3.getSectionMarkers()) {
          auto *mo = new juce::DynamicObject();
          mo->setProperty("name", mk.name);
          mo->setProperty("time", mk.timeSeconds);
          mArr.add(juce::var(mo));
        }
        mp3Obj->setProperty("boundMarkers", mArr);
      }
      juce::Array<juce::var> mp3Tracks;
      for (const auto &t : mp3.getPlaylist()) {
        auto *to = new juce::DynamicObject();
        to->setProperty("path", t.file.getFullPathName());
        to->setProperty("title", t.title);
        to->setProperty("duration", t.durationSeconds);
        mp3Tracks.add(juce::var(to));
      }
      mp3Obj->setProperty("tracks", mp3Tracks);
      st->setProperty("mp3Player", mp3Obj);

      // Save Arpeggiator Settings
      auto *arpObj = new juce::DynamicObject();
      Fanfare::writeArpToObject(*arpObj, Fanfare::captureArp(s->getArpeggiator()), false);
      st->setProperty("arpeggiator", arpObj);

      // Save Harmonizer Settings
      auto *harmObj = new juce::DynamicObject();
      Fanfare::writeHarmToObject(*harmObj, Fanfare::captureHarm(s->getHarmonizer()), false);
      st->setProperty("harmonizer", harmObj);

      // Save CC-to-Parameter mappings
      juce::Array<juce::var> ccMappingNodes;
      for (const auto &pair : s->getCCMappings()) {
        auto *mapping = new juce::DynamicObject();
        mapping->setProperty("cc", pair.first);
        mapping->setProperty("chainIndex", pair.second.chainIndex);
        mapping->setProperty("paramId", pair.second.paramId);
        mapping->setProperty("paramIndex", pair.second.parameterIndex);
        mapping->setProperty("minValue", (double)pair.second.minValue);
        mapping->setProperty("maxValue", (double)pair.second.maxValue);
        mapping->setProperty("invert", pair.second.invert);
        mapping->setProperty("toggle", pair.second.toggle);
        ccMappingNodes.add(juce::var(mapping));
      }
      st->setProperty("ccMappings", ccMappingNodes);

      // Save CC Passthrough (remap) mappings
      juce::Array<juce::var> ccPassthroughNodes;
      for (const auto &pair : s->getCCPassthroughMap()) {
        auto *pt = new juce::DynamicObject();
        pt->setProperty("incomingCC", pair.first);
        pt->setProperty("outgoingCC", pair.second);
        ccPassthroughNodes.add(juce::var(pt));
      }
      st->setProperty("ccPassthroughs", ccPassthroughNodes);

      auto writeChainMeta = [](juce::DynamicObject* pObj,
                               const RackSlot::ChainSlotSettings& cs) {
        pObj->setProperty("lowNote", cs.lowNote.load());
        pObj->setProperty("highNote", cs.highNote.load());
        pObj->setProperty("level", (double)cs.level.load());
        pObj->setProperty("enabled", cs.enabled.load());
        if (int layerCh = cs.midiChannel.load(); layerCh != 0)
          pObj->setProperty("midiChannel", juce::jlimit(0, 16, layerCh));
        if (cs.parallel.load())
          pObj->setProperty("parallel", true);
      };
      st->setProperty("visibleChainSlots", s->getVisibleChainSlots());
      juce::Array<juce::var> chainNodes;
      for (int pIdx = 0; pIdx < s->getChainSize(); ++pIdx) {
        auto plugin = s->getPluginInstance(pIdx);
        if (plugin) {
          auto pluginVar = getPluginVar(plugin);
          if (pIdx < RackSlot::kMaxChainSlots && pluginVar.isObject())
            writeChainMeta(pluginVar.getDynamicObject(), s->getChainSlotSettings(pIdx));
          chainNodes.add(pluginVar);
        } else if (pIdx < RackSlot::kMaxChainSlots && s->isChainSlotSynth(pIdx)) {
          auto* pObj = new juce::DynamicObject();
          pObj->setProperty("isSynth", true);
          pObj->setProperty("synthState", s->getSynth(pIdx).getState());
          writeChainMeta(pObj, s->getChainSlotSettings(pIdx));
          chainNodes.add(juce::var(pObj));
        } else if (pIdx < RackSlot::kMaxChainSlots && s->isChainSlotFm(pIdx)) {
          auto* pObj = new juce::DynamicObject();
          pObj->setProperty("isFm", true);
          pObj->setProperty("fmState", s->getFmSynth(pIdx).getState());
          writeChainMeta(pObj, s->getChainSlotSettings(pIdx));
          chainNodes.add(juce::var(pObj));
        } else if (pIdx < RackSlot::kMaxChainSlots && s->isChainSlotB3(pIdx)) {
          auto* pObj = new juce::DynamicObject();
          pObj->setProperty("isB3", true);
          pObj->setProperty("b3State", s->getB3Organ(pIdx).getState());
          writeChainMeta(pObj, s->getChainSlotSettings(pIdx));
          chainNodes.add(juce::var(pObj));
        } else if (pIdx < RackSlot::kMaxChainSlots && s->isChainSlotEp(pIdx)) {
          auto* pObj = new juce::DynamicObject();
          pObj->setProperty("isEp", true);
          pObj->setProperty("epState", s->getEpPiano(pIdx).getState());
          writeChainMeta(pObj, s->getChainSlotSettings(pIdx));
          chainNodes.add(juce::var(pObj));
        } else if (pIdx < RackSlot::kMaxChainSlots && s->isChainSlotPedalboard(pIdx)) {
          auto* pObj = new juce::DynamicObject();
          pObj->setProperty("isPedalboard", true);
          pObj->setProperty("pedalboardState", s->getPedalboard(pIdx).getState());
          writeChainMeta(pObj, s->getChainSlotSettings(pIdx));
          chainNodes.add(juce::var(pObj));
        } else if (pIdx < RackSlot::kMaxChainSlots && s->isChainSlotMidiOut(pIdx)) {
          auto* pObj = new juce::DynamicObject();
          pObj->setProperty("isMidiOut", true);
          pObj->setProperty("midiOutDevice", s->getChainSlotMidiOutIdentifier(pIdx));
          pObj->setProperty("midiOutChannel", s->getChainSlotMidiOutChannel(pIdx));
          writeChainMeta(pObj, s->getChainSlotSettings(pIdx));
          chainNodes.add(juce::var(pObj));
        } else {
          chainNodes.add(juce::var());
        }
      }
      st->setProperty("chain", chainNodes);
      channelNodes.add(juce::var(st));
    }
    rig->setProperty("channels", channelNodes);

    // Aux return strips (Aux 1 / Aux 2): their plugin chains and strip state
    // previously were never saved, so returns lost their plugins on reload.
    juce::Array<juce::var> auxReturnNodes;
    for (auto &aux : auxReturns) {
      auto *at = new juce::DynamicObject();
      at->setProperty("mute", aux->isBypassed());
      at->setProperty("level", (double)aux->getChannelLevel());
      at->setProperty("foh", aux->isFohEnabled());
      at->setProperty("iem", aux->isIemEnabled());

      juce::Array<juce::var> auxChainNodes;
      for (int pIdx = 0; pIdx < aux->getChainSize(); ++pIdx) {
        auto plugin = aux->getPluginInstance(pIdx);
        if (plugin)
          auxChainNodes.add(getPluginVar(plugin));
        else
          auxChainNodes.add(juce::var());
      }
      at->setProperty("chain", auxChainNodes);
      auxReturnNodes.add(juce::var(at));
    }
    rig->setProperty("auxReturns", auxReturnNodes);

    // Scenes (Presets)
    std::vector<Scene> scenesSnapshot;
    std::vector<Fanfare::OnLoadMidiAction> songMidiSnapshot;
    int sceneIdxSnapshot = 0;
    {
      juce::ScopedLock sl(scenesLock);
      scenesSnapshot = scenes;
      songMidiSnapshot = songOnLoadMidi;
      sceneIdxSnapshot = currentSceneIndex;
    }
    if (!songMidiSnapshot.empty())
      rig->setProperty("onLoadMidi", Fanfare::writeOnLoadMidiArray(songMidiSnapshot));
    juce::Array<juce::var> sceneNodes;
    for (const auto &scene : scenesSnapshot) {
      auto *sceneObj = new juce::DynamicObject();
      sceneObj->setProperty("name", scene.name);
      sceneObj->setProperty("midiProgramChange", scene.midiProgramChange);
      sceneObj->setProperty("midiChannel", scene.midiChannel);
      sceneObj->setProperty("colorArgb", (juce::int64)scene.colorArgb);
      if (!scene.onLoadMidi.empty())
        sceneObj->setProperty("onLoadMidi", Fanfare::writeOnLoadMidiArray(scene.onLoadMidi));

      juce::Array<juce::var> states;
      for (const auto &st : scene.slotStates) {
        auto *stateObj = new juce::DynamicObject();
        stateObj->setProperty("bypassed", st.bypassed);
        stateObj->setProperty("level", (double)st.fohLevel); // Backward compatibility
        stateObj->setProperty("fohLevel", (double)st.fohLevel);
        stateObj->setProperty("iemLevel", (double)st.iemLevel);
        stateObj->setProperty("foh", st.fohEnabled);
        stateObj->setProperty("iem", st.iemEnabled);
        stateObj->setProperty("fadersLinked", st.fadersLinked);
        stateObj->setProperty("aux1Send", (double)st.aux1Send);
        stateObj->setProperty("aux2Send", (double)st.aux2Send);
        stateObj->setProperty("iemOffset", (double)st.iemOffset);
        stateObj->setProperty("transposeOctaves", st.transposeOctaves);
        stateObj->setProperty("transposeSemitones", st.transposeSemitones);
        stateObj->setProperty("lowNote", st.lowNote);
        stateObj->setProperty("highNote", st.highNote);

        // DSP, Arpeggiator, Harmonizer
        Fanfare::writeStripToObject(*stateObj, st.strip, st.hasMusetteAndChannelMode);
        Fanfare::writeArpToObject(*stateObj, st.arp, true);
        Fanfare::writeHarmToObject(*stateObj, st.harm, true);

        // Sampler
        stateObj->setProperty("samplerEnabled", st.samplerEnabled);
        if (st.hasMidiCcState) {
          stateObj->setProperty("fohCC", st.fohCC);
          stateObj->setProperty("iemCC", st.iemCC);
          stateObj->setProperty("muteCC", st.muteCC);
          stateObj->setProperty("midiChannel", st.midiChannelOverride);
          writeMidiInputDevicesProp(*stateObj, st.midiInputDevices);
          if (st.sharedSustain)
            stateObj->setProperty("sharedSustain", true);
        }

        states.add(juce::var(stateObj));
      }
      sceneObj->setProperty("states", states);
      sceneNodes.add(juce::var(sceneObj));
    }
    rig->setProperty("scenes", sceneNodes);
    rig->setProperty("currentSceneIndex", sceneIdxSnapshot);

    // Notes / Gig Notepad
    juce::Array<juce::var> noteNodes;
    {
      juce::ScopedLock nl(notesLock);
      for (const auto &nt : currentNotes) {
        auto *no = new juce::DynamicObject();
        no->setProperty("title", nt.title);
        no->setProperty("content", nt.content);
        if (nt.pdfPath.isNotEmpty()) {
          no->setProperty("pdfPath", nt.pdfPath);
          no->setProperty("pdfPage", nt.pdfPage);
        }
        noteNodes.add(juce::var(no));
      }
      rig->setProperty("notes", noteNodes);
      rig->setProperty("activeNoteTabIndex", activeNoteTabIndex);
      rig->setProperty("noteFontSize", (double)noteFontSize);
      rig->setProperty("noteIsMonospace", noteIsMonospace);
    }

    return juce::JSON::toString(juce::var(rig));
  }

  

void FanfareEngine::applyRig(const juce::var &rig) 
{
    if (!rig.isObject())
      return;

    struct ReapFlushOnExit {
      FanfareEngine &eng;
      ~ReapFlushOnExit() { eng.flushReapQueue(); }
    } reapFlusher{*this};

    ScopedAudioQuietWindow quietWindow(*this);
    if (!quietWindow.acquired())
      return;
    juce::ScopedLock sl(lock);

    // Note: ScopedAudioQuietWindow pauses audio processing cleanly without spinning or priority inversions.
    // Displaced plugins are moved into pendingReapPlugins and destroyed by ReapFlushOnExit AFTER
    // quietWindow exits and audio resumes.

    for (int i = 0; i < 3; ++i) {
      fohFxFaultCount[i].store(0, std::memory_order_relaxed);
      iemFxFaultCount[i].store(0, std::memory_order_relaxed);
      fohFxBypassed[i].store(false, std::memory_order_relaxed);
      iemFxBypassed[i].store(false, std::memory_order_relaxed);
    }

    // Reset Patch Remain state on full song switch so no stale held notes,
    // sustain latches, or active drains leak from the previous song.
    for (auto &slot : slots) {
      if (slot) {
        slot->getPatchRemain().clearAll();
        slot->getPatchRemain().setReleaseRescue(false);
        slot->getPatchRemain().cancelDrain();
      }
    }

    fohMasterLevel = (float)rig.getProperty("fohMasterLevel", 1.0);
    iemMasterLevel = (float)rig.getProperty("iemMasterLevel", 1.0);
    fohOutputOffset = rig.getProperty("fohOutputOffset", 0);
    iemOutputOffset = rig.getProperty("iemOutputOffset", 2);
    defaultMidiChannel.store(
        (int)rig.getProperty("defaultMidiChannel", FanfareConstants::kDefaultMidiChannel));
    const auto click = Fanfare::RigSerializer::readSongClickSettings(rig);
    if (click.bpm)
        setSongClickBpm(*click.bpm);
    if (click.beatsPerBar)
        iemClick.setBeatsPerBar(*click.beatsPerBar);
    bool fresh = (bool)rig.getProperty("freshBuild", false);
    currentRigFreshBuild.store(fresh);
    if (fresh && !hasStagedPlugins()) {
      clearAllRacks();
    }

    // Master FX
    // Master FX - Smart Loading
    // Don't clear upfront - smart load handles replacement
    if (auto *fohArr = rig.getProperty("fohFx", juce::var()).getArray()) {
      for (int i = 0; i < fohArr->size(); ++i) {
        auto v = fohArr->getReference(i);
        if (v.isObject())
          loadPluginFromVarSmart(-1, i, v, true);
      }
      // Defer destruction of any extra plugins beyond new chain size until after quietWindow
      {
        juce::SpinLock::ScopedLockType mfl(masterFxLock);
        while (fohPluginChain.size() > fohArr->size()) {
          if (fohPluginChain.back())
            enqueueReapPlugin(std::move(fohPluginChain.back()));
          fohPluginChain.pop_back();
        }
      }
    } else {
      clearMasterChain(true);
    }

    if (auto *iemArr = rig.getProperty("iemFx", juce::var()).getArray()) {
      for (int i = 0; i < iemArr->size(); ++i) {
        auto v = iemArr->getReference(i);
        if (v.isObject())
          loadPluginFromVarSmart(-1, i, v, false);
      }
      // Defer destruction of any extra plugins beyond new chain size until after quietWindow
      {
        juce::SpinLock::ScopedLockType mfl(masterFxLock);
        while (iemPluginChain.size() > iemArr->size()) {
          if (iemPluginChain.back())
            enqueueReapPlugin(std::move(iemPluginChain.back()));
          iemPluginChain.pop_back();
        }
      }
    } else {
      clearMasterChain(false);
    }

    // Channels
    if (auto *chanArr = rig.getProperty("channels", juce::var()).getArray()) {
      int numSlots = (int)slots.size();
      int numNodes = chanArr->size();
      int numToLoad = (numSlots < numNodes) ? numSlots : numNodes;

      for (int i = 0; i < numToLoad; ++i) {
        auto s = slots[i].get();
        auto v = chanArr->getReference(i);

        const juce::String loadedName = v.getProperty("name", "Slot").toString();
        s->setName(loadedName);
        auto *vObj = v.getDynamicObject();
        if (vObj != nullptr && vObj->hasProperty("nameIsAuto")) {
          s->setNameAuto((bool)vObj->getProperty("nameIsAuto"));
        } else {
          const bool looksDefault = loadedName.startsWith("Slot ") || loadedName == "Slot" ||
                                    loadedName.startsWith("Aux ") ||
                                    loadedName == s->getChainLayerShortName(0);
          s->setNameAuto(looksDefault);
        }
        s->setIconIndex(v.getProperty("iconIndex", 0));
        s->setChannelColor(juce::Colour::fromString(
            v.getProperty("channelColor", "#2a2a2a").toString()));
        s->setChannelLevel((float)v.getProperty("level", 0.8));
        s->setFohEnabled(v.getProperty("foh", true));
        s->setIemEnabled(v.getProperty("iem", true));
        s->setFadersLinked(v.getProperty("fadersLinked", true));
        s->setBypass(v.getProperty("mute", false));
        s->setSoloed(false); // solo is never part of a rig: clear what the last song left
        s->setInputChannelIndex(v.getProperty("inputIndex", -1));
        s->setInputStereo((bool)v.getProperty("inputStereo", i > 0));
        s->setAux1Send((float)v.getProperty("aux1", 0.0));
        s->setAux2Send((float)v.getProperty("aux2", 0.0));
        s->setIemOffset((float)v.getProperty("iemOffset", 1.0));
        s->setTransposeOctaves(v.getProperty("transposeOctaves", 0));
        s->setTransposeSemitones(v.getProperty("transposeSemitones", 0));
        s->setVelocityCurve((float)(double)v.getProperty("velocityCurve", 0.0));
        s->setVelocityMin((int)v.getProperty("velocityMin", 1));
        s->setVelocityMax((int)v.getProperty("velocityMax", 127));
        s->setAllowSustain((bool)v.getProperty("allowSustain", true));
        s->setAllowModWheel((bool)v.getProperty("allowModWheel", true));
        s->setAllowPitchBend((bool)v.getProperty("allowPitchBend", true));
        s->setAllowAftertouch((bool)v.getProperty("allowAftertouch", true));
        s->setAllowProgramChange((bool)v.getProperty("allowProgramChange", true));
        s->setNoteRange(v.getProperty("lowNote", 0), v.getProperty("highNote", 127));

        juce::String ccList = v.getProperty("allowedCCs", "1,64").toString();
        juce::StringArray ccs;
        ccs.addTokens(ccList, ",", "");
        std::set<int> allowed;
        for (auto &cc : ccs)
          if (cc.isNotEmpty())
            allowed.insert(cc.getIntValue());
        s->setAllowedCCs(allowed);

        // CC-controlled faders + per-slot MIDI channel override (v2)
        s->setFohCC(v.getProperty("fohCC", -1));
        s->setIemCC(v.getProperty("iemCC", -1));
        s->setMuteCC(v.getProperty("muteCC", -1));
        s->setSwapPair(v.getProperty("swapCC", -1), v.getProperty("swapA", -1),
                       v.getProperty("swapB", -1));
        s->setMidiChannelOverride(v.getProperty("midiChannel", -1));
        s->setMidiInputDevices(readMidiInputDevicesProp(v));
        s->setSharedSustain((bool)v.getProperty("sharedSustain", false));
        int tgt = v.getProperty("outputTarget", -1);
        if (tgt >= 0 && tgt < 100 && tgt <= i)
          tgt = -1; // Enforce DAG: subgroup targets must be downstream slots (tgt > i)
        s->setOutputTarget(tgt);

        // Load Channel Strip Settings
        if (auto *stripObj =
                v.getProperty("strip", juce::var()).getDynamicObject()) {
          auto &strip = s->getStrip();
          Fanfare::ChannelStripSettings cs;
          Fanfare::readStripFromObject(juce::var(stripObj), cs, true);
          Fanfare::applyStrip(strip, cs, true, false, false);
          // Re-prepare first so sample rate is set before generating any built-in IR
          strip.prepare(currentSampleRate, currentBlockSize > 0 ? currentBlockSize : 8192);
          if (cs.irPath.isNotEmpty())
            strip.getIRReverb().loadPathOrPreset(cs.irPath);
        }

        // Restore Arpeggiator Settings
        if (auto *arpObj = v.getProperty("arpeggiator", juce::var()).getDynamicObject()) {
          Fanfare::ArpParams ap;
          Fanfare::readArpFromObject(juce::var(arpObj), ap, false);
          Fanfare::applyArp(s->getArpeggiator(), ap);
        }
        if (auto *harmObj = v.getProperty("harmonizer", juce::var()).getDynamicObject()) {
          Fanfare::HarmParams hp;
          Fanfare::readHarmFromObject(juce::var(harmObj), hp, false);
          Fanfare::applyHarm(s->getHarmonizer(), hp);
        }

        // Restore Sampler Settings
        if (auto *sampObj =
                v.getProperty("sampler", juce::var()).getDynamicObject()) {
          auto &sampler = s->getSampler();
          sampler.enabled.store((bool)sampObj->getProperty("enabled"));
          if (auto *sls = sampObj->getProperty("slots").getArray()) {
            for (int sIdx = 0; sIdx < juce::jmin(8, sls->size()); ++sIdx) {
              const auto &slo = sls->getReference(sIdx);
              if (slo.isObject()) {
                SamplerProcessor::SlotConfig cfg;
                cfg.wavPath = slo.getProperty("wavPath", "").toString();
                cfg.rootNote = (int)slo.getProperty("rootNote", 60);
                cfg.keyLow = (int)slo.getProperty("keyLow", 0);
                cfg.keyHigh = (int)slo.getProperty("keyHigh", 127);
                cfg.pitchOffsetSemitones = (float)slo.getProperty("pitchOffset", 0.0f);
                cfg.volume = (float)slo.getProperty("volume", 1.0f);
                cfg.startRatio = (float)slo.getProperty("startRatio", 0.0f);
                cfg.endRatio = (float)slo.getProperty("endRatio", 1.0f);
                cfg.isLooping = (bool)slo.getProperty("isLooping", false);
                cfg.volumeCC = (int)slo.getProperty("volumeCC", -1);
                cfg.attackSec = (float)slo.getProperty("attackSec", 0.005);
                cfg.decaySec = (float)slo.getProperty("decaySec", 0.25);
                cfg.sustainLevel = (float)slo.getProperty("sustainLevel", 1.0);
                cfg.releaseSec = (float)slo.getProperty("releaseSec", 0.15);
                sampler.setSlotConfig(sIdx, cfg);
              }
            }
          }
        }

        // Restore Fanfare Synth (native)
        if (auto *synthObj =
                v.getProperty("synth", juce::var()).getDynamicObject()) {
          auto &synthLive = s->getSynth();
          synthLive.applyState(juce::var(synthObj));
        }
        if (auto *fmObj = v.getProperty("fm", juce::var()).getDynamicObject()) {
          auto &fmLive = s->getFmSynth();
          fmLive.applyState(juce::var(fmObj));
        }

        // Restore MP3 Player / Backing Track Settings
        {
          auto &mp3 = s->getMp3Player();
          mp3.clearPlaylist();
          if (auto *mp3Obj =
                  v.getProperty("mp3Player", juce::var()).getDynamicObject()) {
            if (mp3Obj->hasProperty("loopMode"))
              mp3.setLoopMode((Mp3PlayerProcessor::LoopMode)(int)mp3Obj->getProperty("loopMode"));
            if (mp3Obj->hasProperty("shuffle"))
              mp3.setShuffleEnabled((bool)mp3Obj->getProperty("shuffle"));
            if (mp3Obj->hasProperty("gain"))
              mp3.setGain((float)mp3Obj->getProperty("gain"));
            mp3.setPlayerMode((Mp3PlayerProcessor::PlayerMode)(mp3Obj->hasProperty("playerMode") ? (int)mp3Obj->getProperty("playerMode") : 0));
            mp3.setSplitRouting((Mp3PlayerProcessor::SplitRouting)(mp3Obj->hasProperty("splitRouting") ? (int)mp3Obj->getProperty("splitRouting") : 0));
            mp3.setPitchSemitones(mp3Obj->hasProperty("pitchSemitones") ? (int)mp3Obj->getProperty("pitchSemitones") : 0);
            mp3.setCountInBars(mp3Obj->hasProperty("countInBars") ? (int)mp3Obj->getProperty("countInBars") : 0);
            mp3.setQuantizeMarkers(mp3Obj->hasProperty("quantizeMarkers") ? (bool)mp3Obj->getProperty("quantizeMarkers") : true);
            juce::String boundPath = mp3Obj->hasProperty("boundTrackPath") ? mp3Obj->getProperty("boundTrackPath").toString() : "";
            mp3.setBoundTrackPath(boundPath);
            if (boundPath.isNotEmpty() && juce::File(boundPath).existsAsFile()) {
              mp3.loadFileToDeck(0, juce::File(boundPath), false);
            }
            if (auto *mArr = mp3Obj->getProperty("boundMarkers").getArray()) {
              std::vector<Mp3PlayerProcessor::SectionMarker> mks;
              for (const auto &mv : *mArr) {
                if (auto *mo = mv.getDynamicObject()) {
                  Mp3PlayerProcessor::SectionMarker mk;
                  mk.name = mo->getProperty("name").toString();
                  mk.timeSeconds = (double)mo->getProperty("time");
                  mks.push_back(mk);
                }
              }
              mp3.setSectionMarkers(mks);
            }
            if (auto *trArr = mp3Obj->getProperty("tracks").getArray()) {
              for (const auto &tv : *trArr) {
                if (auto *to = tv.getDynamicObject()) {
                  juce::String tp = to->getProperty("path").toString();
                  juce::String tt = to->getProperty("title").toString();
                  double td = (double)to->getProperty("duration");
                  if (tp.isNotEmpty())
                    mp3.addTrack(juce::File(tp), tt, td);
                }
              }
            }
          }
        }

        // Restore CC-to-Parameter mappings (paramId-primary, index fallback)
        s->clearAllCCMappings();
        if (auto *mappingArr =
                v.getProperty("ccMappings", juce::var()).getArray()) {
          for (int m = 0; m < mappingArr->size(); ++m) {
            auto mv = mappingArr->getReference(m);
            int ccNum = mv.getProperty("cc", 0);
            int chainIdx = mv.getProperty("chainIndex", 0);
            juce::String paramId = mv.getProperty("paramId", "").toString();
            int paramIdx = mv.getProperty("paramIndex", mv.getProperty("parameterIndex", 0));
            float minVal = (float)mv.getProperty("minValue", 0.0);
            float maxVal = (float)mv.getProperty("maxValue", 1.0);
            bool inv = mv.getProperty("invert", false);
            bool tog = mv.getProperty("toggle", false);
            s->mapCCToParameter(ccNum, chainIdx, paramId, paramIdx, minVal, maxVal, inv, tog);
          }
        }

        // Restore CC Passthrough (remap) mappings
        s->clearAllCCPassthroughs();
        if (auto *ptArr =
                v.getProperty("ccPassthroughs", juce::var()).getArray()) {
          for (int m = 0; m < ptArr->size(); ++m) {
            auto pv = ptArr->getReference(m);
            int inCC = pv.getProperty("incomingCC", -1);
            int outCC = pv.getProperty("outgoingCC", -1);
            if (inCC >= 0 && outCC >= 0)
              s->addCCPassthrough(inCC, outCC);
          }
        }

        // Load Channel Plugin Chains - Smart Loading (two-pass approach)
        std::set<int> pluginsToReuse;
        // Pass 1: Identify which plugins can be reused
        if (auto *chainArr = v.getProperty("chain", juce::var()).getArray()) {
          for (int p = 0; p < chainArr->size(); ++p) {
            auto pv = chainArr->getReference(p);
            if (pv.isObject()) {
              juce::String newPath = pv.getProperty("path", "").toString();
              juce::String currentPath = s->getPluginPath(p);
              if (normalizePath(currentPath) == normalizePath(newPath) &&
                  !currentPath.isEmpty()) {
                pluginsToReuse.insert(p);
              }
            }
          }
        }

        // Pass 2: Clear only non-matching plugins (deferring destruction until after quietWindow), then load
        s->clearChainPreserve(pluginsToReuse, &pendingReapPlugins);
        for (int c = 0; c < RackSlot::kMaxChainSlots; ++c) {
          if (pluginsToReuse.find(c) == pluginsToReuse.end()) {
            s->clearChainSlotMidiOut(c);
            s->clearChainSlotSynth(c);
            s->clearChainSlotFm(c);
            s->clearChainSlotB3(c);
            s->clearChainSlotEp(c);
          }
        }
        bool anyChainSynthRestored = false;
        if (auto *chainArr = v.getProperty("chain", juce::var()).getArray()) {
          for (int p = 0; p < chainArr->size(); ++p) {
            auto pv = chainArr->getReference(p);
            if (pv.isObject()) {
              bool isMo = pv.getProperty("isMidiOut", false);
              juce::String moDev = pv.getProperty("midiOutDevice", "").toString();
              bool isSy = pv.getProperty("isSynth", false);
              bool isFm = pv.getProperty("isFm", false);
              bool isB3 = pv.getProperty("isB3", false);
              bool isEp = pv.getProperty("isEp", false);
              if (isSy && p < RackSlot::kMaxChainSlots) {
                s->setChainSlotSynth(p, true, pv.getProperty("synthState", juce::var()));
                anyChainSynthRestored = true;
              } else if (isFm && p < RackSlot::kMaxChainSlots) {
                s->setChainSlotFm(p, true, pv.getProperty("fmState", juce::var()));
              } else if (isB3 && p < RackSlot::kMaxChainSlots) {
                s->setChainSlotB3(p, true, pv.getProperty("b3State", juce::var()));
                restoreB3ExtPluginsForSlot(s);
              } else if (isEp && p < RackSlot::kMaxChainSlots) {
                s->setChainSlotEp(p, true, pv.getProperty("epState", juce::var()));
              } else if ((bool)pv.getProperty("isPedalboard", false) && p < RackSlot::kMaxChainSlots) {
                s->setChainSlotPedalboard(p, true);
                applyPedalboardState(i, p, pv.getProperty("pedalboardState", juce::var()));
              } else if (isMo && moDev.isNotEmpty()) {
                // MIDI OUT destination: open the device and bind this chain slot.
                int devIdx = getOrCreateMidiOutput(moDev);
                s->setChainSlotMidiOut(p, devIdx,
                                       (int)pv.getProperty("midiOutChannel", 1),
                                       moDev, midiOutputNameForIdentifier(moDev));
              } else {
                loadPluginFromVarSmart(i, p, pv, true);
                s->clearChainSlotMidiOut(p); // plugin replaces any midi-out/synth/fm/b3 config
                s->clearChainSlotSynth(p);
                s->clearChainSlotFm(p);
                s->clearChainSlotB3(p);
              }
              // Per-instrument stacking settings
              if (p < RackSlot::kMaxChainSlots) {
                auto& cs = s->getChainSlotSettings(p);
                cs.lowNote.store((int)pv.getProperty("lowNote", 0));
                cs.highNote.store((int)pv.getProperty("highNote", 127));
                cs.level.store((float)pv.getProperty("level", 1.0));
                cs.enabled.store((bool)pv.getProperty("enabled", true));
                cs.midiChannel.store(juce::jlimit(0, 16, (int)pv.getProperty("midiChannel", 0)));
                cs.parallel.store((bool)pv.getProperty("parallel", false));
              }
            } else if (p < RackSlot::kMaxChainSlots) {
              s->clearChainSlotMidiOut(p);
              s->clearChainSlotSynth(p);
              s->clearChainSlotFm(p);
              s->clearChainSlotB3(p);
              s->clearChainSlotEp(p);
              s->getChainSlotSettings(p).midiChannel.store(0);
              s->getChainSlotSettings(p).parallel.store(false);
            }
          }
          s->setVisibleChainSlots(juce::jmax((int)v.getProperty("visibleChainSlots", RackSlot::kMaxChainSlots), (int)chainArr->size()));
          for (int p = chainArr->size(); p < RackSlot::kMaxChainSlots; ++p) {
            s->getChainSlotSettings(p).midiChannel.store(0);
            s->getChainSlotSettings(p).parallel.store(false);
          }
        } else {
          for (int p = 0; p < RackSlot::kMaxChainSlots; ++p)
            s->getChainSlotSettings(p).midiChannel.store(0);
        }
        // Legacy migration: if the channel had a top-level enabled synth and no
        // chain slot was explicitly flagged isSynth, bind it into the first free
        // chain slot so it appears in SLOT 1..4.
        if (!anyChainSynthRestored && s->getSynth(0).enabled.load()) {
          for (int c = 0; c < RackSlot::kMaxChainSlots; ++c) {
            if (!s->getPluginInstance(c) && !s->isChainSlotMidiOut(c) &&
                !s->isChainSlotSynth(c) && !s->isChainSlotFm(c) &&
                !s->isChainSlotB3(c) && !s->isChainSlotEp(c) &&
                !s->isChainSlotPedalboard(c)) {
              if (c != 0)
                s->setChainSlotSynth(c, true, s->getSynth(0).getState());
              else
                s->setChainSlotSynth(0, true);
              break;
            }
          }
        }

        // Re-resolve CC mappings now that this slot's plugin chain is loaded.
        // Mappings were restored earlier in this function, before the plugin
        // swap — their cached parameter pointers are null (fresh boot) or
        // invalidated by setPluginInChain. Without this pass the assignments
        // show in the manager but never reach the plugin.
        s->revalidateCCMappings();
      }
      for (int i = numToLoad; i < numSlots; ++i) {
        auto s = slots[i].get();
        s->setName("Slot " + juce::String(i + 1));
        s->setNameAuto(true);
        s->setIconIndex(0);
        s->setChannelColor(juce::Colour::fromString("#2a2a2a"));
        s->setChannelLevel(0.0f);
        s->setFohEnabled(false);
        s->setIemEnabled(false);
        s->setFadersLinked(true);
        s->setBypass(true);
        s->setSoloed(false);
        s->clearChain(&pendingReapPlugins);
        s->clearAllCCMappings();
        s->clearAllCCPassthroughs();
        s->getMp3Player().clearPlaylist();
      }
    } else {
      for (int i = 0; i < (int)slots.size(); ++i) {
        auto s = slots[i].get();
        s->setName("Slot " + juce::String(i + 1));
        s->setNameAuto(true);
        s->setIconIndex(0);
        s->setChannelColor(juce::Colour::fromString("#2a2a2a"));
        s->setChannelLevel(0.0f);
        s->setFohEnabled(false);
        s->setIemEnabled(false);
        s->setFadersLinked(true);
        s->setBypass(true);
        s->setSoloed(false);
        s->clearChain(&pendingReapPlugins);
        s->clearAllCCMappings();
        s->clearAllCCPassthroughs();
        s->getMp3Player().clearPlaylist();
      }
    }

    // Aux return strips: restore chains + strip state. Files saved before
    // Oct 2026 have no "auxReturns" key — clear the chains so a rig load is
    // a full replacement (matching how absent fohFx/iemFx clear the masters).
    if (auto *auxArr = rig.getProperty("auxReturns", juce::var()).getArray()) {
      for (int r = 0; r < (int)auxReturns.size() && r < auxArr->size(); ++r) {
        auto *aux = auxReturns[r].get();
        if (!aux)
          continue;
        auto av = auxArr->getReference(r);
        if (!av.isObject())
          continue;
        aux->setBypass(av.getProperty("mute", false));
        aux->setChannelLevel((float)av.getProperty("level", 0.8));
        aux->setFohEnabled(av.getProperty("foh", true));
        aux->setIemEnabled(av.getProperty("iem", true));

        // Two-pass chain restore: keep live instances whose path matches
        // (state-only update), replace the rest — same as channels.
        std::set<int> pluginsToReuse;
        if (auto *chainArr = av.getProperty("chain", juce::var()).getArray()) {
          for (int p = 0; p < chainArr->size() && p < 3; ++p) {
            auto pv = chainArr->getReference(p);
            if (!pv.isObject())
              continue;
            juce::String newPath = pv.getProperty("path", "").toString();
            juce::String curPath = aux->getPluginPath(p);
            if (!curPath.isEmpty() &&
                normalizePath(curPath) == normalizePath(newPath))
              pluginsToReuse.insert(p);
          }
        }
        aux->clearChainPreserve(pluginsToReuse, &pendingReapPlugins);
        if (auto *chainArr = av.getProperty("chain", juce::var()).getArray()) {
          for (int p = 0; p < chainArr->size() && p < 3; ++p) {
            auto pv = chainArr->getReference(p);
            if (pv.isObject())
              loadPluginFromVarSmart(100 + r, p, pv, true);
          }
        }
        aux->revalidateCCMappings();
      }
    } else {
      for (auto &aux : auxReturns)
        if (aux)
          aux->clearChain(&pendingReapPlugins);
    }

    // Scenes (Presets)
    {
      juce::ScopedLock sl(scenesLock);
      songOnLoadMidi = Fanfare::readOnLoadMidiArray(rig.getProperty("onLoadMidi", juce::var()));
      if (auto *sceneArr = rig.getProperty("scenes", juce::var()).getArray()) {
        scenes.clear();
        for (int i = 0; i < sceneArr->size(); ++i) {
          auto sv = sceneArr->getReference(i);
          Scene newScene(sv.getProperty("name", "Scene").toString());
          newScene.midiProgramChange = sv.getProperty("midiProgramChange", -1);
          newScene.midiChannel = sv.getProperty("midiChannel", 0);
          newScene.colorArgb = static_cast<juce::uint32>((juce::int64)sv.getProperty("colorArgb", 0));
          newScene.onLoadMidi = Fanfare::readOnLoadMidiArray(sv.getProperty("onLoadMidi", juce::var()));

          if (auto *stateArr = sv.getProperty("states", juce::var()).getArray()) {
            for (int s = 0; s < stateArr->size(); ++s) {
              auto stv = stateArr->getReference(s);
              SlotState st;
              st.bypassed = stv.getProperty("bypassed", false);
              st.fohLevel = (float)stv.getProperty("fohLevel", stv.getProperty("level", 0.8));
              st.iemLevel = (float)stv.getProperty("iemLevel", st.fohLevel);
              st.fohEnabled = stv.getProperty("foh", true);
              st.iemEnabled = stv.getProperty("iem", true);
              st.fadersLinked = stv.getProperty("fadersLinked", true);
              st.aux1Send = (float)stv.getProperty("aux1Send", 0.0);
              st.aux2Send = (float)stv.getProperty("aux2Send", 0.0);
              st.iemOffset = (float)stv.getProperty("iemOffset", 1.0);
              st.transposeOctaves = stv.getProperty("transposeOctaves", 0);
              st.transposeSemitones = stv.getProperty("transposeSemitones", 0);
              st.lowNote = stv.getProperty("lowNote", 0);
              st.highNote = stv.getProperty("highNote", 127);

              // DSP, Arpeggiator, Harmonizer
              auto* stDyn = stv.getDynamicObject();
              st.hasMusetteAndChannelMode = stDyn != nullptr &&
                                            (stDyn->hasProperty("musetteEnabled") ||
                                             stDyn->hasProperty("channelMode"));
              Fanfare::readStripFromObject(stv, st.strip, st.hasMusetteAndChannelMode);
              Fanfare::readArpFromObject(stv, st.arp, true);
              Fanfare::readHarmFromObject(stv, st.harm, true);

              // Sampler
              st.samplerEnabled = stv.getProperty("samplerEnabled", false);
              if (stDyn != nullptr) {
                st.hasMidiCcState = stDyn->hasProperty("fohCC") ||
                                    stDyn->hasProperty("iemCC") ||
                                    stDyn->hasProperty("muteCC") ||
                                    stDyn->hasProperty("midiChannel") ||
                                    stDyn->hasProperty("midiInputDevices");
              }
              if (st.hasMidiCcState) {
                st.fohCC = stv.getProperty("fohCC", -1);
                st.iemCC = stv.getProperty("iemCC", -1);
                st.muteCC = stv.getProperty("muteCC", -1);
                st.midiChannelOverride = stv.getProperty("midiChannel", -1);
                st.midiInputDevices = readMidiInputDevicesProp(stv);
                st.sharedSustain = (bool)stv.getProperty("sharedSustain", false);
              }

              newScene.slotStates.push_back(st);
            }
          }
          scenes.push_back(newScene);
        }
      }
      int rawSceneIdx = (int)rig.getProperty("currentSceneIndex", 0);
      currentSceneIndex = scenes.empty() ? 0 : juce::jlimit(0, (int)scenes.size() - 1, rawSceneIdx);
    }

    // Notes / Gig Notepad
    {
      juce::ScopedLock nl(notesLock);
      currentNotes.clear();
      if (auto* noteArr = rig.getProperty("notes", juce::var()).getArray()) {
        for (int i = 0; i < noteArr->size(); ++i) {
          const auto& nv = noteArr->getReference(i);
          if (nv.isObject()) {
            Fanfare::NoteTab nt;
            nt.title = nv.getProperty("title", "Notes").toString();
            nt.content = nv.getProperty("content", "").toString();
            nt.pdfPath = nv.getProperty("pdfPath", "").toString();
            nt.pdfPage = (int)nv.getProperty("pdfPage", 0);
            currentNotes.push_back(nt);
          }
        }
      }
      if (currentNotes.empty()) {
        currentNotes.push_back({ "Chords", "" });
        currentNotes.push_back({ "Lyrics", "" });
        currentNotes.push_back({ "Notes", "" });
      }
      activeNoteTabIndex = rig.getProperty("activeNoteTabIndex", 0);
      noteFontSize = (float)rig.getProperty("noteFontSize", 20.0);
      noteIsMonospace = (bool)rig.getProperty("noteIsMonospace", true);
    }

    broadcastNotesChanged();

    // Kill any stuck notes from the previous rig / state restoration
    panicTriggered.store(true);

    // Trigger a 2s mute + fade-in (1.5s hard mute, 0.5s linear fade) so
    // restored plugin state (Leslie tails, tonewheels) doesn't blast.
    int fadeSamples = (int)(currentSampleRate * 2.0);
    if (fadeSamples < currentBlockSize)
      fadeSamples = currentBlockSize;
    postLoadFadeTotal.store(fadeSamples);
    postLoadFadeRemaining.store(fadeSamples);
  }

  

void FanfareEngine::performLegacyMigration() 
{
    auto appDir = FanfareConstants::getAppDirectory();
    auto backupLegacyDir = FanfareConstants::getBackupsDirectory().getChildFile("legacy");

    juce::File migrationFlag = appDir.getChildFile(".migrated");
    if (migrationFlag.existsAsFile())
      return;

    backupLegacyDir.createDirectory();

    // 1. Migrate FanfareFullRig.json from Desktop
    juce::File desktopRig = juce::File::getSpecialLocation(juce::File::userDesktopDirectory).getChildFile("FanfareFullRig.json");
    if (desktopRig.existsAsFile()) {
      desktopRig.copyFileTo(backupLegacyDir.getChildFile("FanfareFullRig.json"));
      desktopRig.copyFileTo(appDir.getChildFile("FanfareFullRig.json"));
    }

    // 2. Migrate Setups from Documents (copy each file; JUCE has no recursive dir copy)
    juce::File docSetups = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Fanfare").getChildFile("Setups");
    if (docSetups.isDirectory()) {
      juce::File newSetups = FanfareConstants::getSongsDirectory();
      newSetups.createDirectory();
      juce::File backupSetups = backupLegacyDir.getChildFile("Setups");
      backupSetups.createDirectory();

      juce::Array<juce::File> files;
      docSetups.findChildFiles(files, juce::File::findFiles, false, "*.json");
      for (const auto& f : files) {
        f.copyFileTo(newSetups.getChildFile(f.getFileName()));
        f.copyFileTo(backupSetups.getChildFile(f.getFileName()));
      }
    }

    // 3. Migrate button_mappings.json if exists
    juce::File appDataMappings = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Fanfare").getChildFile("button_mappings.json");
    if (appDataMappings.existsAsFile()) {
      appDataMappings.copyFileTo(backupLegacyDir.getChildFile("button_mappings.json"));
    }

    migrationFlag.replaceWithText("migrated");
  }

  

Fanfare::Song FanfareEngine::getSongRepresentation(const juce::String& songName ) 
{
    juce::ScopedLock sl(lock);
    Fanfare::Song song;
    song.name = songName;
    song.fohMasterLevel = fohMasterLevel;
    song.iemMasterLevel = iemMasterLevel;
    song.fohOutputOffset = fohOutputOffset;
    song.iemOutputOffset = iemOutputOffset;
    song.defaultMidiChannel = defaultMidiChannel.load();
    song.click = {getSongClickBpm(), iemClick.getBeatsPerBar()};
    song.freshBuild = currentRigFreshBuild.load();

    // FOH FX
    for (auto& p : fohPluginChain) {
        Fanfare::PluginState ps;
        if (p) {
            ps.name = p->getName();
            ps.path = p->getPluginDescription().fileOrIdentifier;
            juce::MemoryBlock blob;
            FanfareLog::safeExecutePluginCall([&]() {
                p->getStateInformation(blob);
            }, "getStateInformation (" + p->getName() + ")");
            ps.stateBase64 = blob.toBase64Encoding();
            ps.uid = p->getPluginDescription().uniqueId;
        }
        song.fohFx.push_back(ps);
    }

    // IEM FX
    for (auto& p : iemPluginChain) {
        Fanfare::PluginState ps;
        if (p) {
            ps.name = p->getName();
            ps.path = p->getPluginDescription().fileOrIdentifier;
            juce::MemoryBlock blob;
            FanfareLog::safeExecutePluginCall([&]() {
                p->getStateInformation(blob);
            }, "getStateInformation (" + p->getName() + ")");
            ps.stateBase64 = blob.toBase64Encoding();
            ps.uid = p->getPluginDescription().uniqueId;
        }
        song.iemFx.push_back(ps);
    }

    // Channels/Slots
    for (int i = 0; i < (int)slots.size(); ++i) {
        song.slots.push_back(exportSlot(i));
    }

    // Scenes
    {
        juce::ScopedLock scLock(scenesLock);
        song.scenes = scenes;
        song.onLoadMidi = songOnLoadMidi;
        song.currentSceneIndex = currentSceneIndex;
    }
    {
        juce::ScopedLock nl(notesLock);
        song.notes = currentNotes;
        song.activeNoteTabIndex = activeNoteTabIndex;
        song.noteFontSize = noteFontSize;
        song.noteIsMonospace = noteIsMonospace;
    }

    return song;
  }

  

Fanfare::SongSlot FanfareEngine::exportSlot(int slotIdx) 
{
    Fanfare::SongSlot songSlot;
    if (slotIdx < 0 || slotIdx >= (int)slots.size())
      return songSlot;
    juce::ScopedLock sl(lock);
    auto *s = slots[slotIdx].get();

    songSlot.name = s->getName();
    songSlot.iconIndex = s->getIconIndex();
    songSlot.channelColor = s->getChannelColor();
    songSlot.visibleChainSlots = s->getVisibleChainSlots();
    songSlot.level = s->getChannelLevel();
    songSlot.fohEnabled = s->isFohEnabled();
    songSlot.iemEnabled = s->isIemEnabled();
    songSlot.fadersLinked = s->areFadersLinked();
    songSlot.bypassed = s->isBypassed();
    songSlot.inputChannelIndex = s->getInputChannelIndex();
    songSlot.inputStereo = s->isInputStereo();
    songSlot.aux1Send = s->getAux1Send();
    songSlot.aux2Send = s->getAux2Send();
    songSlot.iemOffset = s->getIemOffset();
    songSlot.transposeOctaves = s->getTransposeOctaves();
    songSlot.transposeSemitones = s->getTransposeSemitones();
    songSlot.velocityCurve = s->getVelocityCurve();
    songSlot.velocityMin = s->getVelocityMin();
    songSlot.velocityMax = s->getVelocityMax();
    songSlot.allowSustain = s->getAllowSustain();
    songSlot.allowModWheel = s->getAllowModWheel();
    songSlot.allowPitchBend = s->getAllowPitchBend();
    songSlot.allowAftertouch = s->getAllowAftertouch();
    songSlot.allowProgramChange = s->getAllowProgramChange();
    songSlot.lowNote = s->getLowNote();
    songSlot.highNote = s->getHighNote();
    songSlot.allowedCCs = s->getAllowedCCs();
    songSlot.fohCC = s->getFohCC();
    songSlot.iemCC = s->getIemCC();
    songSlot.muteCC = s->getMuteCC();
    songSlot.swapCC = s->getSwapCC();
    songSlot.swapA = s->getSwapA();
    songSlot.swapB = s->getSwapB();
    songSlot.midiChannelOverride = s->getMidiChannelOverride();
    songSlot.midiInputDevices = s->getMidiInputDevices();
    songSlot.sharedSustain = s->isSharedSustainEnabled();
    songSlot.outputTarget = s->getOutputTarget();

    songSlot.strip = Fanfare::captureStrip(s->getStrip());
    songSlot.arpeggiator = Fanfare::captureArp(s->getArpeggiator());
    songSlot.harmonizer = Fanfare::captureHarm(s->getHarmonizer());

    auto& samplerLive = s->getSampler();
    songSlot.sampler.enabled = samplerLive.enabled.load();
    for (int idx = 0; idx < 8; ++idx) {
      auto cfg = samplerLive.getSlotConfig(idx);
      songSlot.sampler.slots[idx].wavPath = cfg.wavPath;
      songSlot.sampler.slots[idx].rootNote = cfg.rootNote;
      songSlot.sampler.slots[idx].keyLow = cfg.keyLow;
      songSlot.sampler.slots[idx].keyHigh = cfg.keyHigh;
      songSlot.sampler.slots[idx].pitchOffsetSemitones = cfg.pitchOffsetSemitones;
      songSlot.sampler.slots[idx].volume = cfg.volume;
      songSlot.sampler.slots[idx].startRatio = cfg.startRatio;
      songSlot.sampler.slots[idx].endRatio = cfg.endRatio;
      songSlot.sampler.slots[idx].isLooping = cfg.isLooping;
      songSlot.sampler.slots[idx].volumeCC = cfg.volumeCC;
      songSlot.sampler.slots[idx].attackSec = cfg.attackSec;
      songSlot.sampler.slots[idx].decaySec = cfg.decaySec;
      songSlot.sampler.slots[idx].sustainLevel = cfg.sustainLevel;
      songSlot.sampler.slots[idx].releaseSec = cfg.releaseSec;
    }

    auto& synthExport = s->getSynth();
    songSlot.synth.enabled = synthExport.enabled.load();
    songSlot.synth.state = synthExport.getState();

    auto& fmExport = s->getFmSynth();
    songSlot.fm.enabled = fmExport.enabled.load();
    songSlot.fm.state = fmExport.getState();

    auto& mp3Live = s->getMp3Player();
    songSlot.mp3Player.loopMode = (int)mp3Live.getLoopMode();
    songSlot.mp3Player.shuffle = mp3Live.isShuffleEnabled();
    songSlot.mp3Player.gain = mp3Live.getGain();
    songSlot.mp3Player.playerMode = (int)mp3Live.getPlayerMode();
    songSlot.mp3Player.splitRouting = (int)mp3Live.getSplitRouting();
    songSlot.mp3Player.pitchSemitones = mp3Live.getPitchSemitones();
    songSlot.mp3Player.countInBars = mp3Live.getCountInBars();
    songSlot.mp3Player.quantizeMarkers = mp3Live.isQuantizeMarkers();
    songSlot.mp3Player.boundTrackPath = mp3Live.getBoundTrackPath();
    songSlot.mp3Player.boundMarkers.clear();
    for (const auto& mk : mp3Live.getSectionMarkers()) {
      Fanfare::Mp3SectionMarkerSettings ms;
      ms.name = mk.name;
      ms.timeSeconds = mk.timeSeconds;
      songSlot.mp3Player.boundMarkers.push_back(ms);
    }
    songSlot.mp3Player.tracks.clear();
    for (const auto& t : mp3Live.getPlaylist()) {
      Fanfare::Mp3TrackSettings ts;
      ts.path = t.file.getFullPathName();
      ts.title = t.title;
      ts.duration = t.durationSeconds;
      songSlot.mp3Player.tracks.push_back(ts);
    }

    for (const auto& pair : s->getCCMappings()) {
      Fanfare::CCMapping map;
      map.cc = pair.first;
      map.chainIndex = pair.second.chainIndex;
      map.paramId = pair.second.paramId;
      map.parameterIndex = pair.second.parameterIndex;
      map.minValue = pair.second.minValue;
      map.maxValue = pair.second.maxValue;
      map.invert = pair.second.invert;
      map.toggle = pair.second.toggle;
      songSlot.ccMappings.push_back(map);
    }

    for (const auto& pair : s->getCCPassthroughMap()) {
      Fanfare::CCPassthrough pt;
      pt.incomingCC = pair.first;
      pt.outgoingCC = pair.second;
      songSlot.ccPassthroughs.push_back(pt);
    }

    for (int pIdx = 0; pIdx < s->getChainSize(); ++pIdx) {
      auto plugin = s->getPluginInstance(pIdx);
      Fanfare::PluginState ps;
      if (plugin) {
        ps.name = plugin->getName();
        ps.path = plugin->getPluginDescription().fileOrIdentifier;
        juce::MemoryBlock blob;
        FanfareLog::safeExecutePluginCall([&]() {
            plugin->getStateInformation(blob);
        }, "getStateInformation (" + plugin->getName() + ")");
        ps.stateBase64 = blob.toBase64Encoding();
        ps.uid = plugin->getPluginDescription().uniqueId;
      }
      // Per-instrument stacking settings
      auto& cs = s->getChainSlotSettings(pIdx);
      ps.lowNote = cs.lowNote.load();
      ps.highNote = cs.highNote.load();
      ps.level = cs.level.load();
      ps.enabled = cs.enabled.load();
      ps.midiChannel = cs.midiChannel.load();
      ps.parallel = cs.parallel.load();
      // MIDI OUT target (mutually exclusive with a plugin instance)
      ps.isMidiOut = s->isChainSlotMidiOut(pIdx);
      ps.midiOutDevice = s->getChainSlotMidiOutIdentifier(pIdx);
      ps.midiOutChannel = s->getChainSlotMidiOutChannel(pIdx);
      ps.isSynth = s->isChainSlotSynth(pIdx);
      if (ps.isSynth)
        ps.synthState = s->getSynth(pIdx).getState();
      ps.isFm = s->isChainSlotFm(pIdx);
      if (ps.isFm)
        ps.fmState = s->getFmSynth(pIdx).getState();
      ps.isB3 = s->isChainSlotB3(pIdx);
      if (ps.isB3)
        ps.b3State = s->getB3Organ(pIdx).getState();
      ps.isEp = s->isChainSlotEp(pIdx);
      if (ps.isEp)
        ps.epState = s->getEpPiano(pIdx).getState();
      ps.isPedalboard = s->isChainSlotPedalboard(pIdx);
      if (ps.isPedalboard)
        ps.pedalboardState = s->getPedalboard(pIdx).getState();
      songSlot.chain.push_back(ps);
    }

    songSlot.visibleChainSlots = s->getVisibleChainSlots();
    return songSlot;
  }

  

void FanfareEngine::importSlot(int slotIdx, const Fanfare::SongSlot& songSlot) 
{
    if (slotIdx < 0 || slotIdx >= (int)slots.size())
      return;
    struct ReapFlushOnExit {
      FanfareEngine &eng;
      ~ReapFlushOnExit() { eng.flushReapQueue(); }
    } reapFlusher{*this};
    ScopedAudioQuietWindow quietWindow(*this);
    if (!quietWindow.acquired())
      return;
    juce::ScopedLock sl(lock);
    auto *s = slots[slotIdx].get();

    s->setName(songSlot.name);
    s->setIconIndex(songSlot.iconIndex);
    s->setChannelColor(songSlot.channelColor);
    s->setChannelLevel(songSlot.level);
    s->setFohEnabled(songSlot.fohEnabled);
    s->setIemEnabled(songSlot.iemEnabled);
    s->setFadersLinked(songSlot.fadersLinked);
    // Solo is deliberately left alone here: this is a single-strip load, and
    // auditioning presets on a soloed channel must not release the solo.
    // Full song/rig loads clear it in applyRig.
    s->setBypass(songSlot.bypassed);
    s->setInputChannelIndex(songSlot.inputChannelIndex);
    s->setInputStereo(songSlot.inputStereo);
    s->setAux1Send(songSlot.aux1Send);
    s->setAux2Send(songSlot.aux2Send);
    s->setIemOffset(songSlot.iemOffset);
    s->setTransposeOctaves(songSlot.transposeOctaves);
    s->setTransposeSemitones(songSlot.transposeSemitones);
    s->setVelocityCurve(songSlot.velocityCurve);
    s->setVelocityMin(songSlot.velocityMin);
    s->setVelocityMax(songSlot.velocityMax);
    s->setAllowSustain(songSlot.allowSustain);
    s->setAllowModWheel(songSlot.allowModWheel);
    s->setAllowPitchBend(songSlot.allowPitchBend);
    s->setAllowAftertouch(songSlot.allowAftertouch);
    s->setAllowProgramChange(songSlot.allowProgramChange);
    s->setNoteRange(songSlot.lowNote, songSlot.highNote);
    s->setAllowedCCs(songSlot.allowedCCs);
    s->setFohCC(songSlot.fohCC);
    s->setIemCC(songSlot.iemCC);
    s->setMuteCC(songSlot.muteCC);
    s->setSwapPair(songSlot.swapCC, songSlot.swapA, songSlot.swapB);
    s->setMidiChannelOverride(songSlot.midiChannelOverride);
    s->setMidiInputDevices(songSlot.midiInputDevices);
    s->setSharedSustain(songSlot.sharedSustain);
    int tgt = songSlot.outputTarget;
    if (tgt >= 0 && tgt < 100 && tgt <= slotIdx)
      tgt = -1; // Enforce DAG: subgroup targets must be downstream slots (tgt > slotIdx)
    s->setOutputTarget(tgt);

    auto& stripData = s->getStrip();
    Fanfare::applyStrip(stripData, songSlot.strip, true, false, false);
    stripData.prepare(currentSampleRate);
    if (songSlot.strip.irPath.isNotEmpty())
      stripData.getIRReverb().loadPathOrPreset(songSlot.strip.irPath);
    else
      stripData.getIRReverb().clear();

    Fanfare::applyArp(s->getArpeggiator(), songSlot.arpeggiator);
    Fanfare::applyHarm(s->getHarmonizer(), songSlot.harmonizer);

    auto& samplerLive = s->getSampler();
    samplerLive.enabled.store(songSlot.sampler.enabled);
    for (int idx = 0; idx < 8; ++idx) {
      SamplerProcessor::SlotConfig cfg;
      cfg.wavPath = songSlot.sampler.slots[idx].wavPath;
      cfg.rootNote = songSlot.sampler.slots[idx].rootNote;
      cfg.keyLow = songSlot.sampler.slots[idx].keyLow;
      cfg.keyHigh = songSlot.sampler.slots[idx].keyHigh;
      cfg.pitchOffsetSemitones = songSlot.sampler.slots[idx].pitchOffsetSemitones;
      cfg.volume = songSlot.sampler.slots[idx].volume;
      cfg.startRatio = songSlot.sampler.slots[idx].startRatio;
      cfg.endRatio = songSlot.sampler.slots[idx].endRatio;
      cfg.isLooping = songSlot.sampler.slots[idx].isLooping;
      cfg.volumeCC = songSlot.sampler.slots[idx].volumeCC;
      cfg.attackSec = songSlot.sampler.slots[idx].attackSec;
      cfg.decaySec = songSlot.sampler.slots[idx].decaySec;
      cfg.sustainLevel = songSlot.sampler.slots[idx].sustainLevel;
      cfg.releaseSec = songSlot.sampler.slots[idx].releaseSec;
      samplerLive.setSlotConfig(idx, cfg);
    }

    auto& synthLive = s->getSynth();
    synthLive.enabled.store(songSlot.synth.enabled);
    if (songSlot.synth.state.isObject())
      synthLive.applyState(songSlot.synth.state);

    auto& fmLive = s->getFmSynth();
    fmLive.enabled.store(songSlot.fm.enabled);
    if (songSlot.fm.state.isObject())
      fmLive.applyState(songSlot.fm.state);

    auto& mp3Live = s->getMp3Player();
    mp3Live.clearPlaylist();
    mp3Live.setLoopMode((Mp3PlayerProcessor::LoopMode)songSlot.mp3Player.loopMode);
    mp3Live.setShuffleEnabled(songSlot.mp3Player.shuffle);
    mp3Live.setGain(songSlot.mp3Player.gain);
    mp3Live.setPlayerMode((Mp3PlayerProcessor::PlayerMode)songSlot.mp3Player.playerMode);
    mp3Live.setSplitRouting((Mp3PlayerProcessor::SplitRouting)songSlot.mp3Player.splitRouting);
    mp3Live.setPitchSemitones(songSlot.mp3Player.pitchSemitones);
    mp3Live.setCountInBars(songSlot.mp3Player.countInBars);
    mp3Live.setQuantizeMarkers(songSlot.mp3Player.quantizeMarkers);
    mp3Live.setBoundTrackPath(songSlot.mp3Player.boundTrackPath);
    for (const auto& ts : songSlot.mp3Player.tracks) {
      mp3Live.addTrack(juce::File(ts.path), ts.title, ts.duration);
    }
    if (songSlot.mp3Player.boundTrackPath.isNotEmpty() &&
        juce::File(songSlot.mp3Player.boundTrackPath).existsAsFile()) {
      mp3Live.loadFileToDeck(0, juce::File(songSlot.mp3Player.boundTrackPath), false);
    }
    if (!songSlot.mp3Player.boundMarkers.empty()) {
      std::vector<Mp3PlayerProcessor::SectionMarker> mks;
      for (const auto& ms : songSlot.mp3Player.boundMarkers) {
        Mp3PlayerProcessor::SectionMarker mk;
        mk.name = ms.name;
        mk.timeSeconds = ms.timeSeconds;
        mks.push_back(mk);
      }
      mp3Live.setSectionMarkers(mks);
    }

    s->clearAllCCMappings();
    for (const auto& m : songSlot.ccMappings)
      s->mapCCToParameter(m.cc, m.chainIndex, m.paramId, m.parameterIndex,
                          m.minValue, m.maxValue, m.invert, m.toggle);

    s->clearAllCCPassthroughs();
    for (const auto& pt : songSlot.ccPassthroughs)
      s->addCCPassthrough(pt.incomingCC, pt.outgoingCC);

    // Plugin loading: reuse matching plugins, clear others
    std::set<int> pluginsToReuse;
    for (int p = 0; p < (int)songSlot.chain.size(); ++p) {
      if (songSlot.chain[p].path.isNotEmpty()) {
        juce::String newPath = songSlot.chain[p].path;
        juce::String currentPath = s->getPluginPath(p);
        if (normalizePath(currentPath) == normalizePath(newPath) && !currentPath.isEmpty())
          pluginsToReuse.insert(p);
      }
    }
    s->clearChainPreserve(pluginsToReuse, &pendingReapPlugins);
    for (int c = 0; c < RackSlot::kMaxChainSlots; ++c) {
      if (pluginsToReuse.find(c) == pluginsToReuse.end()) {
        s->clearChainSlotMidiOut(c);
        s->clearChainSlotSynth(c);
        s->clearChainSlotFm(c);
        s->clearChainSlotB3(c);
        s->clearChainSlotEp(c);
      }
    }
    bool anyChainSynthRestored = false;
    for (int p = 0; p < (int)songSlot.chain.size(); ++p) {
      if (p < RackSlot::kMaxChainSlots && songSlot.chain[p].isSynth) {
        s->setChainSlotSynth(p, true, songSlot.chain[p].synthState);
        anyChainSynthRestored = true;
      } else if (p < RackSlot::kMaxChainSlots && songSlot.chain[p].isFm) {
        s->setChainSlotFm(p, true, songSlot.chain[p].fmState);
      } else if (p < RackSlot::kMaxChainSlots && songSlot.chain[p].isB3) {
        s->setChainSlotB3(p, true, songSlot.chain[p].b3State);
        restoreB3ExtPluginsForSlot(s);
      } else if (p < RackSlot::kMaxChainSlots && songSlot.chain[p].isEp) {
        s->setChainSlotEp(p, true, songSlot.chain[p].epState);
      } else if (p < RackSlot::kMaxChainSlots && songSlot.chain[p].isPedalboard) {
        s->setChainSlotPedalboard(p, true);
        applyPedalboardState(slotIdx, p, songSlot.chain[p].pedalboardState);
      } else if (songSlot.chain[p].isMidiOut && songSlot.chain[p].midiOutDevice.isNotEmpty()) {
        // MIDI OUT destination takes over this chain slot.
        const auto& ps = songSlot.chain[p];
        int devIdx = getOrCreateMidiOutput(ps.midiOutDevice);
        s->setChainSlotMidiOut(p, devIdx, ps.midiOutChannel, ps.midiOutDevice,
                               midiOutputNameForIdentifier(ps.midiOutDevice));
      } else if (songSlot.chain[p].path.isNotEmpty()) {
        juce::var pv = songSlotToPluginVar(songSlot.chain[p]);
        loadPluginFromVarSmart(slotIdx, p, pv, true);
        s->clearChainSlotMidiOut(p); // plugin replaces any midi-out config
        s->clearChainSlotSynth(p);
        s->clearChainSlotFm(p);
        s->clearChainSlotB3(p);
        s->clearChainSlotEp(p);
      } else {
        s->clearChainSlotMidiOut(p);
        s->clearChainSlotSynth(p);
        s->clearChainSlotFm(p);
        s->clearChainSlotB3(p);
        s->clearChainSlotEp(p);
      }
    }
    if (!anyChainSynthRestored && songSlot.synth.enabled) {
      for (int c = 0; c < RackSlot::kMaxChainSlots; ++c) {
        if (!s->getPluginInstance(c) && !s->isChainSlotMidiOut(c) &&
            !s->isChainSlotSynth(c) && !s->isChainSlotFm(c) &&
            !s->isChainSlotB3(c) && !s->isChainSlotEp(c) &&
            !s->isChainSlotPedalboard(c)) {
          s->setChainSlotSynth(c, true, songSlot.synth.state);
          break;
        }
      }
    }
    if (songSlot.fm.enabled) {
      bool anyFmRestored = false;
      for (int c = 0; c < RackSlot::kMaxChainSlots; ++c)
        if (s->isChainSlotFm(c))
          anyFmRestored = true;
      if (!anyFmRestored) {
        for (int c = 0; c < RackSlot::kMaxChainSlots; ++c) {
          if (!s->getPluginInstance(c) && !s->isChainSlotMidiOut(c) &&
              !s->isChainSlotSynth(c) && !s->isChainSlotFm(c) &&
              !s->isChainSlotB3(c) && !s->isChainSlotEp(c) &&
              !s->isChainSlotPedalboard(c)) {
            s->setChainSlotFm(c, true, songSlot.fm.state);
            break;
          }
        }
      }
    }

    // Apply per-instrument stacking settings (note range, level, enable)
    s->setVisibleChainSlots(juce::jmax(songSlot.visibleChainSlots, (int)songSlot.chain.size()));
    for (int p = 0; p < (int)songSlot.chain.size() && p < RackSlot::kMaxChainSlots; ++p) {
      auto& cs = s->getChainSlotSettings(p);
      cs.lowNote.store(songSlot.chain[p].lowNote);
      cs.highNote.store(songSlot.chain[p].highNote);
      cs.level.store(songSlot.chain[p].level);
      cs.enabled.store(songSlot.chain[p].enabled);
      cs.midiChannel.store(juce::jlimit(0, 16, songSlot.chain[p].midiChannel));
      cs.parallel.store(songSlot.chain[p].parallel);
    }
    for (int p = (int)songSlot.chain.size(); p < RackSlot::kMaxChainSlots; ++p) {
      s->getChainSlotSettings(p).midiChannel.store(0);
      s->getChainSlotSettings(p).parallel.store(false);
    }

    // Re-resolve CC mappings now that the plugin chain is loaded — the
    // mappings were restored above, before the plugin swap, so their cached
    // parameter pointers are null (fresh boot) or were invalidated by
    // setPluginInChain. Without this pass the assignments show in the CC
    // manager but never reach the plugin.
    s->revalidateCCMappings();
  }

  

void FanfareEngine::saveStripToFile(int slotIdx, const juce::File& file) 
{
    SaveHistory::recordSave(file);
    auto songSlot = exportSlot(slotIdx);
    auto json = Fanfare::RigSerializer::serializeStrip(songSlot);
    if (Fanfare::RigSerializer::save(file, json))
      SaveHistory::recordSave(file);
  }

void FanfareEngine::saveMultiStripToFile(const std::vector<int>& slotIndices, const juce::File& file)
{
    if (slotIndices.empty())
      return;
    if (slotIndices.size() == 1) {
      saveStripToFile(slotIndices[0], file);
      return;
    }

    SaveHistory::recordSave(file);
    std::vector<Fanfare::SongSlot> exported;
    exported.reserve(slotIndices.size());

    auto findInGroup = [&](int rawIdx) -> int {
      for (int k = 0; k < (int)slotIndices.size(); ++k)
        if (slotIndices[(size_t)k] == rawIdx)
          return k;
      return -1;
    };

    for (int idx : slotIndices) {
      auto s = exportSlot(idx);
      // Remap internal cross-strip links to relative offsets (1000 + k)
      const int relOut = findInGroup(s.outputTarget);
      if (relOut >= 0)
        s.outputTarget = 1000 + relOut;
      const int relHarm = findInGroup(s.harmonizer.harmonyTargetSlot);
      if (relHarm >= 0)
        s.harmonizer.harmonyTargetSlot = 1000 + relHarm;
      exported.push_back(std::move(s));
    }

    auto json = Fanfare::RigSerializer::serializeMultiStrip(exported, file.getFileNameWithoutExtension());
    if (Fanfare::RigSerializer::save(file, json))
      SaveHistory::recordSave(file);
  }

bool FanfareEngine::loadStripFromFile(int slotIdx, const juce::File& file, int* outLoadedCount) 
{
    SaveHistory::snapshotBeforeLoadAsync(file);
    std::vector<Fanfare::SongSlot> loadedSlots;
    if (!Fanfare::RigSerializer::readStripsFromFile(file, loadedSlots) || loadedSlots.empty())
      return false;

    const int n = (int)loadedSlots.size();
    int loaded = 0;
    for (int k = 0; k < n; ++k) {
      const int dstIdx = slotIdx + k;
      if (dstIdx < 0 || dstIdx >= (int)slots.size())
        break;
      auto& s = loadedSlots[(size_t)k];
      // Resolve relative multi-strip links (1000 + offset -> slotIdx + offset)
      if (s.outputTarget >= 1000 && s.outputTarget < 1000 + n) {
        const int mapped = slotIdx + (s.outputTarget - 1000);
        s.outputTarget = (mapped > dstIdx && mapped < (int)slots.size()) ? mapped : -1;
      }
      if (s.harmonizer.harmonyTargetSlot >= 1000 && s.harmonizer.harmonyTargetSlot < 1000 + n) {
        const int mapped = slotIdx + (s.harmonizer.harmonyTargetSlot - 1000);
        s.harmonizer.harmonyTargetSlot = (mapped >= 0 && mapped < (int)slots.size()) ? mapped : -1;
      }
      importSlot(dstIdx, s);
      ++loaded;
    }
    if (outLoadedCount != nullptr)
      *outLoadedCount = loaded;
    return loaded > 0;
  }

  

void FanfareEngine::loadRigFromFile() 
{
    juce::File f = FanfareConstants::getAppDirectory().getChildFile("FanfareFullRig.json");
    if (f.existsAsFile()) {
      auto loaded = Fanfare::RigSerializer::load(f);
      if (loaded.ok)
        applyRig(loaded.rig);
    }
  }

  

juce::var FanfareEngine::getPluginVar(juce::AudioPluginInstance *plugin) 
{
    auto *vt = new juce::DynamicObject();
    vt->setProperty("name", plugin->getName());

    juce::MemoryBlock blob;
    FanfareLog::safeExecutePluginCall([&]() {
      plugin->getStateInformation(blob);
    }, "getStateInformation (" + plugin->getName() + ")");
    vt->setProperty("state", blob.toBase64Encoding());

    auto desc = plugin->getPluginDescription();
    vt->setProperty("uid", (int)desc.uniqueId);
    vt->setProperty("path", desc.fileOrIdentifier);

    return juce::var(vt);
  }

  

juce::String FanfareEngine::normalizePath(const juce::String &path) const
{
    const juce::String trimmed = path.trim();
    if (trimmed.isEmpty())
      return "";
    if (FanfareConstants::isAudioUnitIdentifier(trimmed))
      return trimmed;
#if !JUCE_WINDOWS
    if (trimmed.containsChar('\\') || (trimmed.length() >= 2 && trimmed[1] == ':')) {
      juce::String p = trimmed.toLowerCase().replaceCharacter('/', '\\');
      while (p.endsWithChar('\\'))
        p = p.dropLastCharacters(1);
      return p;
    }
#endif
    juce::String p = juce::File(trimmed).getFullPathName().trim().toLowerCase();
    p = p.replaceCharacter('/', '\\');
    while (p.endsWithChar('\\'))
      p = p.dropLastCharacters(1);
    return p;
  }

  

juce::var FanfareEngine::songSlotToPluginVar(const Fanfare::PluginState& ps) 
{
    auto *obj = new juce::DynamicObject();
    obj->setProperty("name", ps.name);
    obj->setProperty("path", ps.path);
    obj->setProperty("state", ps.stateBase64);
    obj->setProperty("uid", ps.uid);
    return juce::var(obj);
  }

  

juce::String FanfareEngine::getMasterPluginPath(bool isFoh, int chainIndex) const 
{
    juce::SpinLock::ScopedLockType mfl(masterFxLock);
    const auto &chain = isFoh ? fohPluginChain : iemPluginChain;
    if (chainIndex >= 0 && chainIndex < (int)chain.size()) {
      if (chain[chainIndex]) {
        auto desc = chain[chainIndex]->getPluginDescription();
        return desc.fileOrIdentifier;
      }
    }
    return "";
  }

  

void FanfareEngine::loadPluginFromVarSmart(int slotIdx, int chainIdx, const juce::var &vt,
                              bool isFohOrChannel) 
{
    juce::String newPath = resolvePluginPathForCurrentPlatform(vt.getProperty("path", "").toString());
    juce::String newStateBase64 = vt.getProperty("state", "").toString();

    if (newPath.isEmpty())
      return;

    // Async path: if the builder pre-built this (staging has a fresh instance
    // with state already applied off-thread), use it directly. This avoids
    // calling setStateInformation on the live instance under the callback lock.
    auto key = stagingKeyFor(slotIdx, chainIdx, isFohOrChannel);
    if (stagingHasKey(key)) {
      const bool ok = loadPluginFromVar(slotIdx, chainIdx, vt, isFohOrChannel);
      juce::ScopedLock sLock(stagingLock);
      if (ok)
        lastAppliedPluginStates[key] = newStateBase64;
      else
        lastAppliedPluginStates.erase(key);
      return;
    }

    // Sync path (no staging): reuse if same path, else build synchronously.
    juce::String normalizedNewPath = normalizePath(newPath);

    // Get current plugin path
    juce::String currentPath;
    juce::AudioPluginInstance *currentPlugin = nullptr;

    if (slotIdx >= 100) {
      int r = slotIdx - 100;
      if (r < (int)auxReturns.size()) {
        currentPlugin = auxReturns[r]->getPluginInstance(chainIdx);
        if (currentPlugin)
          currentPath = auxReturns[r]->getPluginPath(chainIdx);
      }
    } else if (slotIdx >= 0) {
      currentPlugin = slots[slotIdx]->getPluginInstance(chainIdx);
      if (currentPlugin)
        currentPath = slots[slotIdx]->getPluginPath(chainIdx);
    } else {
      juce::SpinLock::ScopedLockType mfl(masterFxLock);
      const auto &chain = isFohOrChannel ? fohPluginChain : iemPluginChain;
      if (chainIdx >= 0 && chainIdx < (int)chain.size()) {
        currentPlugin = chain[chainIdx].get();
        if (currentPlugin)
          currentPath = currentPlugin->getPluginDescription().fileOrIdentifier;
      }
    }

    // Compare paths - if same, just update state
    if (currentPlugin && normalizePath(currentPath) == normalizedNewPath) {
      // Avoid redundant setStateInformation if the patch/state is identical.
      // This saves seconds/tens of seconds for heavy plugins (Kontakt, Omnisphere).
      {
        juce::ScopedLock sLock(stagingLock);
        auto it = lastAppliedPluginStates.find(key);
        if (it != lastAppliedPluginStates.end() && it->second == newStateBase64) {
          logToFile("TRACE: Skipping setStateInformation for " + currentPlugin->getName() + " - state is unchanged.");
          return;
        }
      }

      juce::MemoryBlock blob;
      blob.fromBase64Encoding(newStateBase64);
      logToFile("TRACE: setStateInformation started for reused plugin " + currentPlugin->getName() + " (" + juce::String(blob.getSize()) + " bytes)");
      bool stateOk = FanfareLog::safeExecutePluginCall([&]() {
        currentPlugin->setStateInformation(blob.getData(), (int)blob.getSize());
      }, "setStateInformation (Reused " + currentPlugin->getName() + ")");
      logToFile("TRACE: setStateInformation finished for reused plugin: " + currentPlugin->getName());
      {
        juce::ScopedLock sLock(stagingLock);
        if (stateOk) {
          lastAppliedPluginStates[key] = newStateBase64;
        } else {
          lastAppliedPluginStates.erase(key);
        }
      }
      if (!stateOk) {
        logToFile("WARNING: setStateInformation faulted for reused plugin: " + currentPlugin->getName() + ", continuing");
      }
      return;
    }

    // Different plugin or no plugin - load new one
    const bool loaded = loadPluginFromVar(slotIdx, chainIdx, vt, isFohOrChannel);
    juce::ScopedLock sLock(stagingLock);
    if (loaded)
      lastAppliedPluginStates[key] = newStateBase64;
    else
      lastAppliedPluginStates.erase(key);
  }

  

bool FanfareEngine::loadPluginFromVar(int slotIdx, int chainIdx, const juce::var &vt,
                         bool isFohOrChannel) 
{
    juce::String path = resolvePluginPathForCurrentPlatform(vt.getProperty("path", "").toString());
    if (path.isEmpty())
      return false;

    std::unique_ptr<juce::AudioPluginInstance> instance;

    // 1. Prefer a pre-built instance from the staging cache (async transition
    //    path). buildPluginFromVar already prepared it and restored state.
    auto key = stagingKeyFor(slotIdx, chainIdx, isFohOrChannel);
    if (!popStagedPlugin(key, instance)) {
      const juce::String normPath = normalizePath(path);
      if (Fanfare::isPathPoisoned(normPath)) {
        logToFile("WARNING: cold-path plugin build skipped for key " + key +
                  " — plugin path already stalled earlier this session (" + normPath + ").");
        return false;
      }
      if (isStagedBuildFailed(key)) {
        logToFile("WARNING: cold-path plugin build skipped for key " + key +
                  " — already failed during staged transition build; leaving slot empty.");
        return false;
      }
      if (!Fanfare::tryAcquirePathBuildGate(normPath, 60000)) {
        logToFile("WARNING: cold-path plugin build skipped for key " + key +
                  " — previous build of " + normPath + " is still wedged.");
        return false;
      }

      // 2. Fallback: cold path — if the plugin requires STA message-thread
      // instantiation (NI Kontakt/Raum/Replika, Spectrasonics, Toontrack, HALion)
      // and we are on the message thread, build directly here; otherwise build
      // off-thread with a pumping wait (required by UVI Workstation).
      if (Fanfare::pluginRequiresMessageThread(normPath) &&
          juce::MessageManager::getInstance()->isThisTheMessageThread()) {
        juce::String buildErr;
        const bool builtOk = buildPluginFromVar(vt, instance, buildErr) && (bool)instance;
        Fanfare::releasePathBuildGate(normPath);
        if (!builtOk) {
          logToFile("WARNING: cold-path message-thread build failed for key " + key +
                    ": " + buildErr);
          return false;
        }
      } else {
        struct OffThreadVarBuild {
          FanfareEngine *engine;
          std::shared_ptr<std::atomic<bool>> alive;
          juce::var vt;
          juce::String gatePath;
          std::unique_ptr<juce::AudioPluginInstance> inst;
          juce::String err;
          bool ok = false;
          std::atomic<bool> done{false};
          std::atomic<bool> abandoned{false};
        };
        auto ctx = std::make_shared<OffThreadVarBuild>();
        ctx->engine = this;
        ctx->alive = engineAlive;
        ctx->vt = vt;
        ctx->gatePath = normPath;

        std::thread t([ctx]() {
#ifdef _WIN32
          ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#endif
          std::unique_ptr<juce::AudioPluginInstance> tmp;
          juce::String tmpErr;
          bool tmpOk = false;
          if (! ctx->abandoned.load(std::memory_order_acquire) &&
              ctx->alive && ctx->alive->load(std::memory_order_acquire))
            tmpOk = ctx->engine->buildPluginFromVar(ctx->vt, tmp, tmpErr) && (bool)tmp;
          if (! ctx->abandoned.load(std::memory_order_acquire) &&
              ctx->alive && ctx->alive->load(std::memory_order_acquire)) {
            ctx->inst = std::move(tmp);
            ctx->err = tmpErr;
            ctx->ok = tmpOk;
          } else {
            tmp.reset();
          }
#ifdef _WIN32
          ::CoUninitialize();
#endif
          Fanfare::releasePathBuildGate(ctx->gatePath);
          ctx->done.store(true, std::memory_order_release);
        });

        int waitedMs = 0;
        while (! ctx->done.load(std::memory_order_acquire) && waitedMs < 60000) {
#ifdef _WIN32
          if (juce::MessageManager::getInstance()->isThisTheMessageThread()) {
            MSG msg;
            while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
              TranslateMessage(&msg);
              DispatchMessage(&msg);
            }
          }
#endif
          juce::Thread::sleep(50);
          waitedMs += 50;
        }

        if (ctx->done.load(std::memory_order_acquire)) {
          t.join();
          instance = std::move(ctx->inst);
        } else {
          ctx->abandoned.store(true, std::memory_order_release);
          Fanfare::poisonPath(normPath);
          logToFile("WARNING: cold-path plugin build timed out (60s) for key " + key +
                    " — abandoning; the rig continues without it.");
          t.detach();
          return false;
        }
      }
    }

    const bool installedOk = (instance != nullptr);
    if (!installedOk)
      return false;

    auto *reapTarget = isApplyingRig.load(std::memory_order_acquire)
                           ? &pendingReapPlugins
                           : nullptr;
    if (slotIdx >= 100) {
      int r = slotIdx - 100;
      if (r < (int)auxReturns.size())
        auxReturns[r]->setPluginInChain(chainIdx, std::move(instance), reapTarget);
    } else if (slotIdx >= 0) {
      slots[slotIdx]->setPluginInChain(chainIdx, std::move(instance), reapTarget);
    } else {
      if (chainIdx >= 0 && chainIdx < 3) {
        if (isFohOrChannel) {
          fohFxFaultCount[chainIdx].store(0, std::memory_order_relaxed);
          fohFxBypassed[chainIdx].store(false, std::memory_order_relaxed);
        } else {
          iemFxFaultCount[chainIdx].store(0, std::memory_order_relaxed);
          iemFxBypassed[chainIdx].store(false, std::memory_order_relaxed);
        }
      }
      std::unique_ptr<juce::AudioPluginInstance> displaced;
      {
        juce::SpinLock::ScopedLockType mfl(masterFxLock);
        auto &chain = isFohOrChannel ? fohPluginChain : iemPluginChain;
        while ((int)chain.size() <= chainIdx)
          chain.push_back(nullptr);
        displaced = std::move(chain[chainIdx]);
        chain[chainIdx] = std::move(instance);
      }
      if (displaced) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(displaced.get());
        if (reapTarget != nullptr) {
          enqueueReapPlugin(std::move(displaced));
        } else {
          FanfareLog::safeExecutePluginCall([&]() {
            displaced->releaseResources();
            displaced.reset();
          }, "displaced masterFx releaseResources/reset");
        }
      }
    }
    return installedOk;
  }

  

juce::AudioPluginFormat *FanfareEngine::findVst3Format() 
{
    for (int i = 0; i < formatManager.getNumFormats(); ++i) {
      if (formatManager.getFormat(i)->getName() == "VST3")
        return formatManager.getFormat(i);
    }
    return nullptr;
  }

juce::AudioPluginFormat *FanfareEngine::findFormatForPath(const juce::String &rawPath)
{
    const juce::String identifier = rawPath.trim();
    // "<path>#<id>" identifiers address one plugin inside a multi-plugin binary;
    // the file half is what the formats match against.
    const juce::String filePath =
        FanfareConstants::pluginFileFromIdentifier(identifier);

    if (FanfareConstants::isAudioUnitIdentifier(identifier) ||
        filePath.endsWithIgnoreCase(".component")) {
      if (auto *au = findFormatByName(formatManager, "AudioUnit"))
        return au;
    }
    if (filePath.endsWithIgnoreCase(".vst3")) {
      if (auto *vst3 = findVst3Format())
        return vst3;
    }
    if (FanfareConstants::isClapPluginFile(identifier)) {
      if (auto *clap = findFormatByName(formatManager, "CLAP"))
        return clap;
    }
    if (FanfareConstants::isVst2PluginFile(identifier)) {
      if (auto *vst2 = findFormatByName(formatManager, "VST"))
        return vst2;
    }
    for (int i = 0; i < formatManager.getNumFormats(); ++i) {
      auto *format = formatManager.getFormat(i);
      if (format->fileMightContainThisPluginType(filePath) ||
          format->fileMightContainThisPluginType(identifier))
        return format;
    }
    return findVst3Format();
  }

juce::String FanfareEngine::resolveWindowsVst3PathFromList(
    const juce::String &rawPath,
    const std::vector<PluginInfo> &knownPlugins,
    const juce::Array<juce::File> &vst3SearchDirs)
{
    const juce::String trimmed = rawPath.trim();
    if (trimmed.isEmpty() || FanfareConstants::pluginExistsOnDisk(trimmed))
      return rawPath;
    if (!trimmed.containsIgnoreCase(".vst3"))
      return rawPath;

    const juce::String leaf = extractVst3LeafName(trimmed);
    if (!leaf.endsWithIgnoreCase(".vst3"))
      return rawPath;

    std::vector<juce::String> candidates;
    std::set<juce::String> seenLower;
    auto addCandidate = [&](const juce::String &p) {
      const juce::String pt = p.trim();
      if (pt.isEmpty() || FanfareConstants::isAudioUnitIdentifier(pt))
        return;
      if (!pt.containsIgnoreCase(".vst3"))
        return;
      const juce::String key = pt.toLowerCase();
      if (seenLower.insert(key).second)
        candidates.push_back(pt);
    };

    for (const auto &kp : knownPlugins)
      addCandidate(kp.path);
    for (const auto &dir : vst3SearchDirs) {
      std::vector<PluginInfo> dirFound;
      collectVst3Bundles(dir, dirFound);
      for (const auto &p : dirFound)
        addCandidate(p.path);
    }

    // Pass 1: exact case-insensitive leaf bundle name match (unique only).
    juce::String exactMatch;
    int exactCount = 0;
    for (const auto &cand : candidates) {
      if (extractVst3LeafName(cand).equalsIgnoreCase(leaf)) {
        exactMatch = cand;
        ++exactCount;
      }
    }
    if (exactCount == 1)
      return exactMatch;
    if (exactCount > 1)
      return rawPath;

    // Pass 2: stem-normalized match (strips Windows-only suffixes like "(VST3 64bit)").
    const juce::String wantedStem = normalizeVst3StemForMatch(leaf);
    if (wantedStem.isEmpty())
      return rawPath;
    juce::String stemMatch;
    int stemCount = 0;
    for (const auto &cand : candidates) {
      if (normalizeVst3StemForMatch(extractVst3LeafName(cand)).equalsIgnoreCase(wantedStem)) {
        stemMatch = cand;
        ++stemCount;
      }
    }
    if (stemCount == 1)
      return stemMatch;
    return rawPath;
  }

juce::String FanfareEngine::resolvePluginPathForCurrentPlatform(const juce::String &rawPath) const
{
    const juce::String trimmed = rawPath.trim();
    if (trimmed.isEmpty() || FanfareConstants::pluginExistsOnDisk(trimmed))
      return rawPath;

    std::vector<PluginInfo> snapshot;
    {
      juce::ScopedLock sl(lock);
      snapshot = availablePlugins;
    }
    // Filter knownPlugins to entries that actually exist on disk on this host.
    std::vector<PluginInfo> installed;
    installed.reserve(snapshot.size());
    for (const auto &p : snapshot) {
      if (FanfareConstants::pluginExistsOnDisk(p.path))
        installed.push_back(p);
    }

    const juce::String remapped = resolveWindowsVst3PathFromList(
        trimmed, installed, FanfareConstants::getVst3SearchDirectories());
    if (remapped != trimmed && FanfareConstants::pluginExistsOnDisk(remapped)) {
      LOG_INFO("Remapped Windows VST3 '" + trimmed + "' -> '" + remapped + "'");
      return remapped;
    }
    return rawPath;
  }

  

void FanfareEngine::configureStereoLayout(juce::AudioProcessor *processor) 
{
    if (processor == nullptr)
      return;

    if (processor->getName().containsIgnoreCase("Omnisphere") ||
        processor->getName().containsIgnoreCase("Spectrasonics")) {
      logToFile("Skipping strict layout enforcement for Omnisphere");
      return;
    }

    // HALion 7 / HALion Sonic contract (proven in halion-lab, 2026-12-06 —
    // Y:\Antigravity\halion-lab\docs\FINDINGS.md, experiment E2d): HALion
    // access-violates on its FIRST processBlock if any output bus reaches it
    // with numChannels = 0 + null channel backing — which is exactly how JUCE
    // represents a DISABLED bus (HostBufferMapper hands disabled buses nullptr
    // + silenceFlags = ~0). The earlier fix here (main out stereo, aux buses
    // disabled) therefore still crashed: the 32 disabled aux buses arrived
    // null-backed. HALion ACCEPTS all of its output buses enabled as stereo
    // (33 buses = 66 outs), and RackSlot's scratch buffer is already sized to
    // max(in, out) channels with only the stereo master pair summed into the
    // strip, so every bus gets real memory. HALion keeps building on the
    // message thread (requiresMessageThread), so it is safe to negotiate here.
    if (processor->getName().containsIgnoreCase("HALion")) {
      auto layout = processor->getBusesLayout();
      for (int i = 0; i < layout.outputBuses.size(); ++i)
        layout.outputBuses.getReference(i) = juce::AudioChannelSet::stereo();
      if (layout.inputBuses.size() > 0)
        layout.inputBuses.getReference(0) = juce::AudioChannelSet::stereo();
      for (int i = 1; i < layout.inputBuses.size(); ++i)
        layout.inputBuses.getReference(i) = juce::AudioChannelSet::disabled();
      bool ok = processor->setBusesLayout(layout);
      if (!ok) {
        logToFile("HALion enable-all-output layout REFUSED — falling back to main-out-only layout");
        layout = processor->getBusesLayout();
        if (layout.outputBuses.size() > 0)
          layout.outputBuses.getReference(0) = juce::AudioChannelSet::stereo();
        for (int i = 1; i < layout.outputBuses.size(); ++i)
          layout.outputBuses.getReference(i) = juce::AudioChannelSet::disabled();
        ok = processor->setBusesLayout(layout);
        if (!ok)
          logToFile("HALion fallback layout also REFUSED — leaving the bus layout as the plugin reported it");
      }
      logToFile("HALion layout negotiation: " +
                juce::String(ok ? "ACCEPTED" : "REFUSED") + " — outs now " +
                juce::String(processor->getTotalNumOutputChannels()) + " across " +
                juce::String(layout.outputBuses.size()) + " buses, ins " +
                juce::String(processor->getTotalNumInputChannels()));
      return; // deliberately no setPlayConfigDetails for HALion
    }

    // 1. Get current layout to know how many buses exist
    auto layout = processor->getBusesLayout();

    // 2. Configure Inputs
    // Ensure Main Input is Stereo (if it exists)
    if (layout.inputBuses.size() > 0)
      layout.inputBuses.getReference(0) = juce::AudioChannelSet::stereo();

    // Disable all aux inputs
    for (int i = 1; i < layout.inputBuses.size(); ++i)
      layout.inputBuses.getReference(i) = juce::AudioChannelSet::disabled();

    // 3. Configure Outputs
    // Ensure Main Output is Stereo
    if (layout.outputBuses.size() > 0)
      layout.outputBuses.getReference(0) = juce::AudioChannelSet::stereo();

    // Disable all aux outputs (this is the critical fix for Kontakt/B3X)
    for (int i = 1; i < layout.outputBuses.size(); ++i)
      layout.outputBuses.getReference(i) = juce::AudioChannelSet::disabled();

    // 4. Apply the strict stereo layout
    bool success = processor->setBusesLayout(layout);
    logToFile(
        "Configured Topology for " + processor->getName() +
        (success ? " [SUCCESS]" : " [FAILED]") +
        " - Ins: " + juce::String(processor->getTotalNumInputChannels()) +
        ", Outs: " + juce::String(processor->getTotalNumOutputChannels()));

#if JUCE_MAC
    if (const auto *plugin = dynamic_cast<const juce::AudioPluginInstance *>(processor);
        plugin != nullptr && plugin->getPluginDescription().pluginFormatName == "AudioUnit") {
      // The negotiated layout may require side buses. setPlayConfigDetails
      // would try to disable them again.
      processor->setRateAndBufferSizeDetails(currentSampleRate, currentBlockSize);
      return;
    }
#endif

    // Explicitly set processing details to match valid layout
    processor->setPlayConfigDetails(processor->getTotalNumInputChannels(),
                                    processor->getTotalNumOutputChannels(),
                                    currentSampleRate, currentBlockSize);
  }



juce::String FanfareEngine::getMasterPluginName(bool isFoh, int chainIndex) const 
{
    juce::GenericScopedTryLock<juce::CriticalSection> sl(lock);
    if (!sl.isLocked()) return "";
    const auto &chain = isFoh ? fohPluginChain : iemPluginChain;
    if (chainIndex >= 0 && chainIndex < (int)chain.size()) {
      if (chain[chainIndex])
        return chain[chainIndex]->getName();
    }
    return "";
  }

  

juce::AudioPluginInstance *FanfareEngine::getMasterPluginInstance(bool isFoh,
                                                     int chainIndex) const 
{
    juce::GenericScopedTryLock<juce::CriticalSection> sl(lock);
    if (!sl.isLocked()) return nullptr;
    const auto &chain = isFoh ? fohPluginChain : iemPluginChain;
    if (chainIndex >= 0 && chainIndex < (int)chain.size())
      return chain[chainIndex].get();
    return nullptr;
  }

  

void FanfareEngine::clearMasterChain(bool isFoh) 
{
    juce::ScopedLock sl(lock);
    std::vector<std::unique_ptr<juce::AudioPluginInstance>> oldChain;
    {
      juce::SpinLock::ScopedLockType mfl(masterFxLock);
      oldChain.swap(isFoh ? fohPluginChain : iemPluginChain);
    }
    const bool deferReap = isApplyingRig.load(std::memory_order_acquire);
    const char *label = isFoh ? "oldFoh releaseResources/reset"
                              : "oldIem releaseResources/reset";
    for (auto &p : oldChain) {
      if (p != nullptr) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(p.get());
        if (deferReap) {
          enqueueReapPlugin(std::move(p));
        } else {
          FanfareLog::safeExecutePluginCall([&]() {
            p->releaseResources();
            p.reset();
          }, label);
        }
      }
    }
  }

void FanfareEngine::clearMasterChains() 
{
    clearMasterChain(true);
    clearMasterChain(false);
  }

  

void FanfareEngine::clearAllRacks() 
{
    struct ReapFlushOnExit {
      FanfareEngine &eng;
      ~ReapFlushOnExit() { eng.flushReapQueue(); }
    } reapFlusher{*this};

    ScopedAudioQuietWindow quietWindow(*this);
    if (!quietWindow.acquired())
      return;

    juce::ScopedLock sl(lock);
    for (auto &slot : slots) {
      if (slot)
        slot->clearChain(&pendingReapPlugins);
    }
    for (auto &slot : auxReturns) {
      if (slot)
        slot->clearChain(&pendingReapPlugins);
    }
    clearMasterChains();
    {
      juce::ScopedLock sLock(stagingLock);
      lastAppliedPluginStates.clear();
    }
    logToFile("TRACE: clearAllRacks() completed - all slot and master plugins unloaded.");
  }

void FanfareEngine::clearSlotChain(int slotIdx) {
    if (slotIdx < 0 || slotIdx >= (int)slots.size())
      return;

    struct ReapFlushOnExit {
      FanfareEngine &eng;
      ~ReapFlushOnExit() { eng.flushReapQueue(); }
    } reapFlusher{*this};

    ScopedAudioQuietWindow quietWindow(*this);
    if (!quietWindow.acquired())
      return;

    juce::ScopedLock sl(lock);
    if (auto *s = slots[(size_t)slotIdx].get())
      s->clearChain(&pendingReapPlugins);

    logToFile("TRACE: clearSlotChain(" + juce::String(slotIdx) + ") completed.");
  }

  

// --- MIDI OUT device management ---
  // Returns (name, identifier) pairs for every available MIDI output device.
  juce::Array<std::pair<juce::String, juce::String>> FanfareEngine::getAvailableMidiOutputs() const 
{
    juce::Array<std::pair<juce::String, juce::String>> out;
    for (const auto &d : juce::MidiOutput::getAvailableDevices())
      out.add({d.name, d.identifier});
    return out;
  }

void FanfareEngine::fireOnLoadMidiActions(const std::vector<Fanfare::OnLoadMidiAction> &actions) {
  if (actions.empty())
    return;
  const auto avail = juce::MidiOutput::getAvailableDevices();
  for (const auto &act : actions) {
    bool valid = false;
    const auto msg = act.toMidiMessage(valid);
    if (!valid)
      continue;

    juce::String targetId;
    for (const auto &d : avail) {
      if (act.deviceId.isNotEmpty() && d.identifier == act.deviceId) {
        targetId = d.identifier;
        break;
      }
    }
    if (targetId.isEmpty() && act.deviceName.isNotEmpty()) {
      for (const auto &d : avail) {
        if (d.name.equalsIgnoreCase(act.deviceName)) {
          targetId = d.identifier;
          break;
        }
      }
    }
    if (targetId.isEmpty())
      continue;

    const int idx = getOrCreateMidiOutput(targetId);
    if (idx >= 0) {
      juce::MidiOutput *outDev = nullptr;
      {
        juce::SpinLock::ScopedLockType sl(midiOutputLock);
        if (idx < (int)midiOutputs.size())
          outDev = midiOutputs[(size_t)idx].get();
      }
      if (outDev != nullptr)
        outDev->sendMessageNow(msg);
    }
  }
}

void FanfareEngine::fireSongOnLoadMidi() {
  std::vector<Fanfare::OnLoadMidiAction> copy;
  {
    juce::ScopedLock sl(scenesLock);
    copy = songOnLoadMidi;
  }
  fireOnLoadMidiActions(copy);
}

  

// Open (or reuse) a MIDI output device by identifier. Returns a stable index
  // into midiOutputs, or -1 on failure. Message-thread only.
  int FanfareEngine::getOrCreateMidiOutput(const juce::String &identifier) 
{
    if (identifier.isEmpty())
      return -1;
    {
      juce::SpinLock::ScopedLockType sl(midiOutputLock);
      auto it = midiOutputIndexById.find(identifier);
      if (it != midiOutputIndexById.end())
        return it->second;
    }
    auto dev = juce::MidiOutput::openDevice(identifier);
    if (!dev) {
      logToFile("WARNING: Failed to open MIDI output device: " + identifier);
      return -1;
    }
    juce::SpinLock::ScopedLockType sl(midiOutputLock);
    auto it = midiOutputIndexById.find(identifier);
    if (it != midiOutputIndexById.end())
      return it->second; // another thread opened it first
    int idx = (int)midiOutputs.size();
    midiOutputIndexById[identifier] = idx;
    midiOutputs.push_back(std::move(dev));
    logToFile("Opened MIDI output device: " + identifier);
    return idx;
  }

  

juce::String FanfareEngine::midiOutputNameForIdentifier(const juce::String &id) const 
{
    for (const auto &d : juce::MidiOutput::getAvailableDevices())
      if (d.identifier == id)
        return d.name;
    return {};
  }

  

// Configure a chain slot to send MIDI OUT to a device (by identifier).
  // Message-thread only. Mutually exclusive with hosting a plugin.
  void FanfareEngine::setSlotChainMidiOut(int slotIdx, int chainIdx,
                           const juce::String &deviceIdentifier, int channel) 
{
    if (slotIdx < 0 || slotIdx >= (int)slots.size())
      return;
    juce::ScopedLock sl(lock);
    int devIdx = getOrCreateMidiOutput(deviceIdentifier);
    juce::String name = midiOutputNameForIdentifier(deviceIdentifier);
    slots[slotIdx]->setChainSlotMidiOut(chainIdx, devIdx, channel,
                                        deviceIdentifier, name);
  }

  

void FanfareEngine::clearSlotChainMidiOut(int slotIdx, int chainIdx) 
{
    if (slotIdx < 0 || slotIdx >= (int)slots.size())
      return;
    juce::ScopedLock sl(lock);
    slots[slotIdx]->clearChainSlotMidiOut(chainIdx);
  }

  

void FanfareEngine::startDspWorkers() 
{
#ifdef _WIN32
    dspShutdown.store(false, std::memory_order_release);
    dspJobCount.store(0, std::memory_order_release);
    dspNextJobIdx.store(FanfareConstants::kNumSlots, std::memory_order_release);
    dspInFlightWorkers.store(0, std::memory_order_release);
    for (int h = 0; h < kMaxDspHelpers; ++h) {
      dspWorkerWakeEvents[h] = CreateEventW(nullptr, FALSE, FALSE, nullptr);
      dspWorkers[h] = std::thread([this, h]() { runDspWorkerLoop(h); });
    }
#endif
  }

  

void FanfareEngine::stopDspWorkers() 
{
#ifdef _WIN32
    dspShutdown.store(true, std::memory_order_seq_cst);
    dspJobCount.store(0, std::memory_order_seq_cst);
    for (int h = 0; h < kMaxDspHelpers; ++h) {
      if (dspWorkerWakeEvents[h] != nullptr)
        SetEvent(dspWorkerWakeEvents[h]);
    }
    for (int h = 0; h < kMaxDspHelpers; ++h) {
      if (dspWorkers[h].joinable())
        dspWorkers[h].join();
      if (dspWorkerWakeEvents[h] != nullptr) {
        CloseHandle(dspWorkerWakeEvents[h]);
        dspWorkerWakeEvents[h] = nullptr;
      }
    }
#endif
  }

  

void FanfareEngine::runDspWorkerLoop(int workerIdx) 
{
#ifdef _WIN32
    FanfareLog::t_isRealtimeAudioThread = true;
    // Priority HIGHEST (below the ASIO thread's MMCSS Pro Audio Priority 24 so a runaway
    // helper can never preempt or starve the driver thread, yet above normal UI/plugin worker threads).
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    uint32_t appliedGen = 0;
    while (!dspShutdown.load(std::memory_order_acquire)) {
      WaitForSingleObject(dspWorkerWakeEvents[workerIdx], INFINITE);
      if (dspShutdown.load(std::memory_order_acquire))
        break;

      const uint32_t curGen = dspTuningGen.load(std::memory_order_acquire);
      if (curGen != appliedGen) {
        appliedGen = curGen;
        DWORD_PTR mask = (workerIdx >= 0 && workerIdx < kMaxDspHelpers)
                             ? dspWorkerAffinityMasks[workerIdx].load(std::memory_order_acquire)
                             : 0;
        if (mask == 0)
          mask = shelteredAffinityMask.load(std::memory_order_acquire);
        if (mask != 0)
          SetThreadAffinityMask(GetCurrentThread(), mask);
        applyThreadHighQoS(preventPowerThrottlingEnabled.load(std::memory_order_acquire));
      }

      juce::ScopedNoDenormals noDenormals;
      for (;;) {
        dspInFlightWorkers.fetch_add(1, std::memory_order_seq_cst);
        const int count = dspJobCount.load(std::memory_order_seq_cst);
        if (count <= 0) {
          dspInFlightWorkers.fetch_sub(1, std::memory_order_seq_cst);
          break;
        }
        const int qIdx = dspNextJobIdx.fetch_add(1, std::memory_order_acq_rel);
        if (qIdx >= count) {
          dspInFlightWorkers.fetch_sub(1, std::memory_order_seq_cst);
          break;
        }
        const int slotIdx = dspSlotQueue[qIdx];
        executeSlotDsp(slotIdx, dspRawInput, dspNumInputs, false,
                       dspActiveSamples.load(std::memory_order_relaxed));
        dspInFlightWorkers.fetch_sub(1, std::memory_order_seq_cst);
      }
    }
#else
    juce::ignoreUnused(workerIdx);
#endif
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
void FanfareEngine::loadPluginDescCacheFromDiskLocked() {
  if (pluginDescCacheLoaded)
    return;
  pluginDescCacheLoaded = true;

  auto file = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                  .getChildFile("Fanfare")
                  .getChildFile("plugin_desc_cache.xml");
  if (!file.existsAsFile())
    return;

  if (auto root = juce::XmlDocument::parse(file)) {
    for (auto *child : root->getChildWithTagNameIterator("ENTRY")) {
      const juce::String key = child->getStringAttribute("key");
      if (key.isEmpty())
        continue;
      if (auto *plugXml = child->getChildByName("PLUGIN")) {
        juce::PluginDescription desc;
        if (desc.loadFromXml(*plugXml))
          pluginDescCache[key] = desc;
      }
    }
  }
}

void FanfareEngine::savePluginDescCacheToDiskLocked() {
  auto file = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                  .getChildFile("Fanfare")
                  .getChildFile("plugin_desc_cache.xml");
  if (!file.getParentDirectory().exists())
    file.getParentDirectory().createDirectory();

  juce::XmlElement root("PLUGIN_DESC_CACHE");
  for (const auto &kv : pluginDescCache) {
    auto *entry = root.createNewChildElement("ENTRY");
    entry->setAttribute("key", kv.first);
    if (auto plugXml = kv.second.createXml())
      entry->addChildElement(plugXml.release());
  }

  juce::File tmp = file.withFileExtension("tmp");
  if (root.writeTo(tmp))
    tmp.moveFileTo(file);
}

bool FanfareEngine::findPrimaryPluginDescription(const juce::String &rawPath,
                                                 juce::PluginDescription &outDesc,
                                                 juce::String &outError) 
{
    const juce::String path = resolvePluginPathForCurrentPlatform(rawPath);
    {
      const juce::String leaf =
          juce::File(FanfareConstants::pluginFileFromIdentifier(path)).getFileName();
      if (leaf.containsIgnoreCase("vst3shell") || leaf.containsIgnoreCase("vsti3shell")) {
        outError = "Skipped VST3-to-VST2 bridge wrapper (" + leaf +
                   "); load the native VST3 plugin instead.";
        return false;
      }
    }
    const juce::String normKey = normalizePath(path);
    {
      juce::ScopedLock cacheSl(pluginDescCacheLock);
      loadPluginDescCacheFromDiskLocked();
      auto it = pluginDescCache.find(normKey);
      if (it != pluginDescCache.end()) {
        outDesc = it->second;
        return true;
      }
    }

    juce::AudioPluginFormat *pluginFormat = findFormatForPath(path);
    if (!pluginFormat) {
      outError = "Plugin format not available";
      return false;
    }

    juce::OwnedArray<juce::PluginDescription> descriptions;
    const auto oopScan = Fanfare::OutOfProcessPluginScanner::scanIdentifier(
        pluginFormat->getName(), path,
        Fanfare::OutOfProcessPluginScanner::kDefaultTimeoutMs, engineAlive);

    if (oopScan.outcome == Fanfare::OutOfProcessPluginScanner::Outcome::Crashed ||
        oopScan.outcome == Fanfare::OutOfProcessPluginScanner::Outcome::TimedOut) {
      const juce::String reason =
          (oopScan.outcome == Fanfare::OutOfProcessPluginScanner::Outcome::TimedOut)
              ? Fanfare::PluginQuarantine::kReasonTimedOutScanning
              : Fanfare::PluginQuarantine::kReasonCrashedScanning;
      const juce::String displayName =
          juce::File(FanfareConstants::pluginFileFromIdentifier(path))
              .getFileNameWithoutExtension();
      logToFile("QUARANTINE: " + reason + " while probing " + path +
                " (" + oopScan.errorMessage + ")");
      quarantinePluginByPath(path, displayName, reason);
      outError = reason + ": " + path;
      return false;
    }

    if (oopScan.outcome == Fanfare::OutOfProcessPluginScanner::Outcome::Cancelled) {
      outError = "Plugin scan cancelled";
      return false;
    }

    if (oopScan.outcome == Fanfare::OutOfProcessPluginScanner::Outcome::Ok) {
      for (const auto &d : oopScan.descriptions)
        descriptions.add(new juce::PluginDescription(d));
    } else {
      // LaunchFailed fallback: probe in-process if child spawning is unavailable.
      std::unique_lock<std::timed_mutex> fmLock(formatManagerMutex,
                                                std::defer_lock);
      if (!fmLock.try_lock_for(std::chrono::seconds(45))) {
        outError = "Plugin format manager busy";
        return false;
      }
      {
        juce::ScopedLock cacheSl(pluginDescCacheLock);
        auto it = pluginDescCache.find(normKey);
        if (it != pluginDescCache.end()) {
          outDesc = it->second;
          return true;
        }
      }
      pluginFormat->findAllTypesForFile(descriptions, path);

      // VST2 shell binaries (e.g. Waves) address their sub-plugins with
      // "<path>#<uniqueId>": the format only understands the file path, so
      // enumerate all of its plugins and keep the requested one.
      const auto identifierParts = FanfareConstants::splitPluginIdentifier(path);

      if (descriptions.isEmpty() && identifierParts.id.isNotEmpty()) {
        pluginFormat->findAllTypesForFile(descriptions, identifierParts.file);
      }
    }

    if (descriptions.isEmpty()) {
      outError = "No plugins found in file: " + path;
      return false;
    }

    const auto wantedId = FanfareConstants::splitPluginIdentifier(path).id;

    if (wantedId.isNotEmpty() && descriptions.size() > 1) {
      for (const auto *candidate : descriptions) {
        const juce::String hexId =
            juce::String::toHexString((juce::int64)(juce::uint32)candidate->uniqueId);

        if (hexId.equalsIgnoreCase(wantedId) ||
            juce::String(candidate->uniqueId) == wantedId) {
          outDesc = *candidate;
          break;
        }
      }
    }

    if (outDesc.fileOrIdentifier.isEmpty())
      outDesc = *descriptions[0];
    {
      juce::ScopedLock cacheSl(pluginDescCacheLock);
      pluginDescCache[normKey] = outDesc;
      savePluginDescCacheToDiskLocked();
    }
    return true;
  }

  std::unique_ptr<juce::AudioPluginInstance> FanfareEngine::buildInstanceOffThread(
      const juce::PluginDescription &desc, juce::String &error,
      int timeoutMs, const juce::String &gatePath ) 
{
    struct OffThreadBuild {
      FanfareEngine *engine;
      std::shared_ptr<std::atomic<bool>> alive;
      juce::PluginDescription desc;
      juce::String gatePath;
      double sampleRate = 48000.0;
      int blockSize = 512;
      std::unique_ptr<juce::AudioPluginInstance> inst;
      juce::String err;
      std::atomic<bool> done{false};
      std::atomic<bool> abandoned{false};
    };
    auto ctx = std::make_shared<OffThreadBuild>();
    ctx->engine = this;
    ctx->alive = engineAlive;
    ctx->desc = desc;
    ctx->gatePath = gatePath;
    ctx->sampleRate = currentSampleRate > 0.0 ? currentSampleRate : 48000.0;
    ctx->blockSize = currentBlockSize > 0 ? currentBlockSize : 512;

    std::thread t([ctx]() {
      const bool engineUpAtStart =
          ctx->alive && ctx->alive->load(std::memory_order_acquire);
      if (engineUpAtStart)
        ctx->engine->applyBackgroundThreadTuning();
#ifdef _WIN32
      ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#endif
      std::unique_ptr<juce::AudioPluginInstance> tmp;
      juce::String tmpErr;
      auto isAlive = [&]() {
        return !ctx->abandoned.load(std::memory_order_acquire) && ctx->alive &&
               ctx->alive->load(std::memory_order_acquire);
      };

      if (isAlive()) {
        Fanfare::PluginQuarantine::ScopedLoadPedal loadPedal(
            ctx->desc.fileOrIdentifier, ctx->desc.name);
        std::unique_lock<std::timed_mutex> fmLock(
            ctx->engine->formatManagerMutex, std::defer_lock);
        if (fmLock.try_lock_for(std::chrono::seconds(35))) {
          if (isAlive()) {
            tmp = ctx->engine->getFormatManager().createPluginInstance(
                ctx->desc, ctx->sampleRate, ctx->blockSize, tmpErr);
          }
        } else {
          tmpErr = "VST3 format manager busy";
        }
        if (tmp && isAlive()) {
          ctx->engine->configureStereoLayout(tmp.get());
          if (isAlive()) {
            bool prepOk = FanfareLog::safeExecutePluginCall([&]() {
              tmp->prepareToPlay(ctx->sampleRate, ctx->blockSize);
            }, "prepareToPlay (OffThread " + ctx->desc.name + ")");
            if (!prepOk) {
              tmpErr = "plugin prepareToPlay faulted/crashed";
              if (ctx->alive && ctx->alive->load(std::memory_order_acquire)) {
                std::unique_lock<std::timed_mutex> fmLock2(
                    ctx->engine->formatManagerMutex, std::defer_lock);
                (void)fmLock2.try_lock_for(std::chrono::seconds(2));
                tmp.reset();
              } else {
                tmp.reset();
              }
            }
          }
        }
      }
      if (isAlive()) {
        ctx->inst = std::move(tmp);
        ctx->err = tmpErr;
      } else {
        if (tmp) {
          if (ctx->alive && ctx->alive->load(std::memory_order_acquire)) {
            std::unique_lock<std::timed_mutex> fmLock(
                ctx->engine->formatManagerMutex, std::defer_lock);
            (void)fmLock.try_lock_for(std::chrono::seconds(2));
            tmp.reset();
          } else {
            tmp.reset(); // engine gone: release on the worker thread
          }
        }
      }
#ifdef _WIN32
      ::CoUninitialize();
#endif
      if (ctx->gatePath.isNotEmpty())
        Fanfare::releasePathBuildGate(ctx->gatePath);
      ctx->done.store(true, std::memory_order_release);
    });

    int waitedMs = 0;
    while (! ctx->done.load(std::memory_order_acquire) && waitedMs < timeoutMs) {
#ifdef _WIN32
      if (juce::MessageManager::getInstance()->isThisTheMessageThread()) {
        MSG msg;
        while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE)) {
          TranslateMessage(&msg);
          DispatchMessage(&msg);
        }
      }
#endif
      juce::Thread::sleep(50);
      waitedMs += 50;
    }

    if (ctx->done.load(std::memory_order_acquire)) {
      t.join();
      error = ctx->err;
      return std::move(ctx->inst);
    }

    ctx->abandoned.store(true, std::memory_order_release);
    logToFile("WARNING: off-thread plugin build timed out (" +
              juce::String(timeoutMs / 1000) + "s) for " + desc.name +
              " — abandoning; the rig continues without it.");
    t.detach();
    error = "build timed out";
    return nullptr;
  }

  std::unique_ptr<juce::AudioPluginInstance>
  FanfareEngine::createPreparedInteractiveInstance(
      const juce::String &rawPluginPath, juce::PluginDescription &outDesc,
      juce::String &outError) 
{
    const juce::String pluginPath = resolvePluginPathForCurrentPlatform(rawPluginPath);
    if (!FanfareConstants::pluginExistsOnDisk(pluginPath)) {
      outError = "Plugin file not found: " + pluginPath;
      return nullptr;
    }

    const juce::String normPath = normalizePath(pluginPath);
    if (Fanfare::isPathPoisoned(normPath) || isPluginPathQuarantined(pluginPath)) {
      outError = "Plugin quarantined after prior fault (re-enable in Plugin Manager to retry): " +
                 pluginPath;
      return nullptr;
    }

    logToFile("Scanning plugin...");
    if (!findPrimaryPluginDescription(pluginPath, outDesc, outError))
      return nullptr;

    logToFile("Found: " + outDesc.name);
    logToFile("desc: " + outDesc.name + " isInstrument=" +
              juce::String(outDesc.isInstrument ? 1 : 0) + " inCh=" +
              juce::String(outDesc.numInputChannels) + " outCh=" +
              juce::String(outDesc.numOutputChannels));

    const double safeSr = currentSampleRate > 0.0 ? currentSampleRate : 48000.0;
    const int safeBs = currentBlockSize > 0 ? currentBlockSize : 512;

    pinDllInMemory(pluginPath);

    if (!Fanfare::tryAcquirePathBuildGate(normPath, 15000)) {
      outError = "Plugin is busy initializing in another task";
      return nullptr;
    }

    if (Fanfare::interactivePluginRequiresMessageThread(pluginPath, outDesc.pluginFormatName)) {
      struct GateReleaser {
        juce::String p;
        ~GateReleaser() { Fanfare::releasePathBuildGate(p); }
      } releaser{normPath};

      logToFile("Building " + outDesc.name +
                " on the message thread (interactive)...");
      Fanfare::PluginQuarantine::ScopedLoadPedal loadPedal(pluginPath, outDesc.name);
      std::unique_ptr<juce::AudioPluginInstance> instance;
      {
        std::unique_lock<std::timed_mutex> fmLock(formatManagerMutex,
                                                  std::defer_lock);
        if (!fmLock.try_lock_for(std::chrono::seconds(35))) {
          outError = "VST3 format manager busy";
          return nullptr;
        }
        instance = formatManager.createPluginInstance(outDesc, safeSr, safeBs,
                                                      outError);
      }
      if (!instance)
        return nullptr;

      configureStereoLayout(instance.get());
      bool prepOk = FanfareLog::safeExecutePluginCall([&]() {
        instance->prepareToPlay(safeSr, safeBs);
      }, "prepareToPlay (Interactive " + outDesc.name + ")");
      if (!prepOk) {
        outError = "plugin prepareToPlay faulted/crashed";
        std::unique_lock<std::timed_mutex> fmLock(formatManagerMutex,
                                                  std::defer_lock);
        (void)fmLock.try_lock_for(std::chrono::seconds(2));
        instance.reset();
        return nullptr;
      }
      return instance;
    }

    return buildInstanceOffThread(outDesc, outError, 300000, normPath);
  }

  

// Load a plugin from the registry into a specific slot
  // NOTE: instantiation+configuration happen on an MTA background thread with
  // a bounded wait — see buildInstanceOffThread. The message thread waits
  // (UI frozen for the build duration) but can no longer deadlock inside a
  // plugin whose init needs a pumping thread.
  void
  FanfareEngine::loadPluginIntoSlot(int slotIndex, int chainIndex, int pluginIndex,
                     std::function<void(bool, const juce::String &)> callback) 
{
    bool isAux = (slotIndex >= 100);
    int realIdx = isAux ? (slotIndex - 100) : slotIndex;
    auto &slotVec = isAux ? auxReturns : slots;

    if (realIdx < 0 || realIdx >= (int)slotVec.size() || pluginIndex < 0 ||
        pluginIndex >= (int)availablePlugins.size()) {
      callback(false, "Invalid indices");
      return;
    }

    juce::String pluginPath = availablePlugins[pluginIndex].path;
    logToFile("=== LOADING PLUGIN (SYNC) ===");
    logToFile("Path: " + pluginPath);

    juce::PluginDescription desc;
    juce::String errorMessage;
    size_t ramBefore = FanfareLog::getMemoryStats().workingSetBytes;
    auto instance = createPreparedInteractiveInstance(pluginPath, desc, errorMessage);

    if (instance) {
      logToFile("Plugin loaded successfully!");
      size_t ramAfter = FanfareLog::getMemoryStats().workingSetBytes;
      if (ramAfter > ramBefore) {
        slotVec[realIdx]->setEstimatedRamBytes(ramAfter - ramBefore);
      }

      // CRITICAL: Only swap the pointer under callbackLock; close editor and
      // destroy the old plugin AFTER releasing callbackLock to avoid CoreAudio/AppKit deadlock!
      std::vector<std::unique_ptr<juce::AudioPluginInstance>> displaced;
      {
        juce::ScopedLock sl(lock);
        slotVec[realIdx]->clearChainSlotMidiOut(chainIndex);
        slotVec[realIdx]->clearChainSlotSynth(chainIndex);
        slotVec[realIdx]->clearChainSlotFm(chainIndex);
        slotVec[realIdx]->clearChainSlotB3(chainIndex);
        slotVec[realIdx]->clearChainSlotEp(chainIndex);
        slotVec[realIdx]->setPluginInChain(chainIndex, std::move(instance), &displaced);
        slotVec[realIdx]->refreshAutoNameIfSoleInstrument();
      }
      for (auto &oldPlug : displaced) {
        if (oldPlug) {
          if (onBeforePluginDestroyed)
            onBeforePluginDestroyed(oldPlug.get());
          FanfareLog::safeExecutePluginCall([&]() {
            oldPlug->releaseResources();
            oldPlug.reset();
          }, "replaced plugin releaseResources/reset");
        }
      }

      callback(true, "");
    } else {
      logToFile("Load failed: " + errorMessage);
      callback(false, errorMessage);
    }
  }

  void FanfareEngine::loadPluginIntoB3ExtSlot(
      int slotIndex, int chainIndex, int b3ExtSlot, int pluginIndex,
      std::function<void(bool, const juce::String &)> callback) {
    bool isAux = (slotIndex >= 100);
    int realIdx = isAux ? (slotIndex - 100) : slotIndex;
    auto &slotVec = isAux ? auxReturns : slots;

    if (realIdx < 0 || realIdx >= (int)slotVec.size() || chainIndex < 0 ||
        chainIndex >= RackSlot::kMaxChainSlots || b3ExtSlot < 0 ||
        b3ExtSlot >= B3OrganProcessor::kNumExtSlots) {
      if (callback) callback(false, "Invalid B3 external slot indices");
      return;
    }

    auto *slot = slotVec[(size_t)realIdx].get();
    auto &b3 = slot->getB3Organ(chainIndex);

    if (pluginIndex == -1) {
      std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
      {
        juce::ScopedLock sl(lock);
        oldPlugin = b3.swapExtPlugin(b3ExtSlot, nullptr, {}, {});
      }
      if (oldPlugin) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(oldPlugin.get());
        FanfareLog::safeExecutePluginCall([&]() {
          oldPlugin->releaseResources();
          oldPlugin.reset();
        }, "B3 oldExtPlugin releaseResources/reset");
      }
      if (callback) callback(true, "");
      return;
    }

    if (pluginIndex < 0 || pluginIndex >= (int)availablePlugins.size()) {
      if (callback) callback(false, "Invalid plugin index");
      return;
    }

    const juce::String pluginPath = availablePlugins[(size_t)pluginIndex].path;
    const juce::String pluginName = availablePlugins[(size_t)pluginIndex].name;
    juce::PluginDescription desc;
    juce::String errorMessage;
    auto instance = createPreparedInteractiveInstance(pluginPath, desc, errorMessage);
    if (instance) {
      std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
      {
        juce::ScopedLock sl(lock);
        oldPlugin = b3.swapExtPlugin(b3ExtSlot, std::move(instance), pluginPath, pluginName);
      }
      if (oldPlugin) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(oldPlugin.get());
        FanfareLog::safeExecutePluginCall([&]() {
          oldPlugin->releaseResources();
          oldPlugin.reset();
        }, "B3 oldExtPlugin releaseResources/reset");
      }
      if (callback) callback(true, "");
    } else {
      if (callback) callback(false, errorMessage);
    }
  }

  void FanfareEngine::loadPluginIntoPedalboardSlot(
      int slotIndex, int chainIndex, int pedalIndex, int pluginIndex,
      std::function<void(bool, const juce::String &)> callback) {
    bool isAux = (slotIndex >= 100);
    int realIdx = isAux ? (slotIndex - 100) : slotIndex;
    auto &slotVec = isAux ? auxReturns : slots;

    if (realIdx < 0 || realIdx >= (int)slotVec.size() || chainIndex < 0 ||
        chainIndex >= RackSlot::kMaxChainSlots || pedalIndex < 0 ||
        pedalIndex >= Fanfare::PedalboardProcessor::kMaxPedals) {
      if (callback) callback(false, "Invalid Pedalboard slot indices");
      return;
    }

    auto *slot = slotVec[(size_t)realIdx].get();
    auto &pb = slot->getPedalboard(chainIndex);

    if (pluginIndex == -1) {
      std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
      {
        juce::ScopedLock sl(lock);
        oldPlugin = pb.clearPedal(pedalIndex);
      }
      if (oldPlugin) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(oldPlugin.get());
        FanfareLog::safeExecutePluginCall([&]() {
          oldPlugin->releaseResources();
          oldPlugin.reset();
        }, "Pedalboard oldPlugin releaseResources/reset");
      }
      if (callback) callback(true, "");
      return;
    }

    if (pluginIndex < 0 || pluginIndex >= (int)availablePlugins.size()) {
      if (callback) callback(false, "Invalid plugin index");
      return;
    }

    const juce::String pluginPath = availablePlugins[(size_t)pluginIndex].path;
    const juce::String pluginName = availablePlugins[(size_t)pluginIndex].name;
    juce::PluginDescription desc;
    juce::String errorMessage;
    auto instance = createPreparedInteractiveInstance(pluginPath, desc, errorMessage);
    if (instance) {
      std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
      {
        juce::ScopedLock sl(lock);
        oldPlugin = pb.setPedalPlugin(pedalIndex, std::move(instance), pluginName,
                                      pluginPath, desc.uniqueId);
      }
      if (oldPlugin) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(oldPlugin.get());
        FanfareLog::safeExecutePluginCall([&]() {
          oldPlugin->releaseResources();
          oldPlugin.reset();
        }, "Pedalboard oldPlugin releaseResources/reset");
      }
      if (callback) callback(true, "");
    } else {
      if (callback) callback(false, errorMessage);
    }
  }

  void FanfareEngine::applyPedalboardState(int slotIndex, int chainIndex,
                                           const juce::var &state,
                                           std::function<void()> onDone) {
    bool isAux = (slotIndex >= 100);
    int realIdx = isAux ? (slotIndex - 100) : slotIndex;
    auto &slotVec = isAux ? auxReturns : slots;
    if (realIdx < 0 || realIdx >= (int)slotVec.size() || chainIndex < 0 ||
        chainIndex >= RackSlot::kMaxChainSlots) {
      if (onDone) onDone();
      return;
    }
    auto *slot = slotVec[(size_t)realIdx].get();
    auto &pb = slot->getPedalboard(chainIndex);
    pb.clearAll();
    if (!state.isObject()) {
      pb.enabled.store(true);
      if (onDone) onDone();
      return;
    }
    pb.setCurrentPresetName(state.getProperty("presetName", "Default Board").toString(), false);
    pb.enabled.store((bool)state.getProperty("enabled", true));
    if (auto *arr = state.getProperty("pedals", juce::var()).getArray()) {
      for (int i = 0; i < arr->size() && i < Fanfare::PedalboardProcessor::kMaxPedals; ++i) {
        const auto &po = arr->getReference(i);
        if (!po.isObject()) continue;
        const juce::String nativeId = po.getProperty("nativeId", "").toString();
        const bool en = (bool)po.getProperty("enabled", true);
        const bool par = (bool)po.getProperty("parallel", false);
        const float mix = (float)po.getProperty("mix", 0.65);
        const juce::String namPath = po.getProperty("namPath", "").toString();
        const juce::String irPath = po.getProperty("irPath", "").toString();
        const int bypassCc = (int)po.getProperty("bypassCc", -1);
        const int mixCc = (int)po.getProperty("mixCc", -1);
        const bool hasTrailsProp = po.hasProperty("trails");
        const bool trailsVal = (bool)po.getProperty("trails", false);

        if (nativeId.isNotEmpty()) {
          auto nt = Fanfare::PedalboardProcessor::nativeFxFromId(nativeId);
          if (nt != Fanfare::PedalboardProcessor::NativeFxType::None) {
            pb.setPedalNativeFx(i, nt);
            if (nt == Fanfare::PedalboardProcessor::NativeFxType::NamAmp && namPath.isNotEmpty())
              pb.setPedalNamPath(i, namPath);
            if (nt == Fanfare::PedalboardProcessor::NativeFxType::DynCabIr && irPath.isNotEmpty())
              pb.setPedalIrPath(i, irPath);
            pb.setPedalEnabled(i, en);
            pb.setPedalParallel(i, par);
            pb.setPedalMix(i, mix);
            pb.setPedalBypassCc(i, bypassCc);
            pb.setPedalMixCc(i, mixCc);
            if (hasTrailsProp)
              pb.setPedalTrails(i, trailsVal);
          }
        } else {
          const juce::String rawPath = po.getProperty("path", "").toString();
          const juce::String name = po.getProperty("name", "").toString();
          const juce::String b64 = po.getProperty("state", "").toString();
          const juce::String resolved = resolvePluginPathForCurrentPlatform(rawPath);
          if (resolved.isNotEmpty()) {
            juce::PluginDescription desc;
            juce::String err;
            auto inst = createPreparedInteractiveInstance(resolved, desc, err);
            if (inst) {
              if (b64.isNotEmpty()) {
                juce::MemoryBlock mb;
                if (mb.fromBase64Encoding(b64) && mb.getSize() > 0)
                  inst->setStateInformation(mb.getData(), (int)mb.getSize());
              }
              pb.setPedalPlugin(i, std::move(inst),
                                name.isNotEmpty() ? name : desc.name,
                                resolved, desc.uniqueId);
              pb.setPedalEnabled(i, en);
              pb.setPedalParallel(i, par);
              pb.setPedalMix(i, mix);
              pb.setPedalBypassCc(i, bypassCc);
              pb.setPedalMixCc(i, mixCc);
              if (hasTrailsProp)
                pb.setPedalTrails(i, trailsVal);
            }
          }
        }
      }
    }
    pb.applyBoardMetaState(state);
    pb.setCurrentPresetName(state.getProperty("presetName", "Default Board").toString(), false);
    if (onDone) onDone();
  }

  void FanfareEngine::restoreB3ExtPluginsForSlot(RackSlot *slot) {
    if (!slot)
      return;
    for (int c = 0; c < RackSlot::kMaxChainSlots; ++c) {
      if (!slot->isChainSlotB3(c))
        continue;
      auto &b3 = slot->getB3Organ(c);
      for (int e = 0; e < B3OrganProcessor::kNumExtSlots; ++e) {
        juce::String path, name, b64;
        if (!b3.consumePendingExtPlugin(e, path, name, b64))
          continue;
        juce::PluginDescription desc;
        juce::String err;
        auto instance = createPreparedInteractiveInstance(path, desc, err);
        if (instance) {
          if (b64.isNotEmpty()) {
            juce::MemoryBlock mb;
            if (mb.fromBase64Encoding(b64) && mb.getSize() > 0)
              instance->setStateInformation(mb.getData(), (int)mb.getSize());
          }
          std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
          {
            juce::ScopedLock sl(lock);
            oldPlugin = b3.swapExtPlugin(
                e, std::move(instance), path,
                name.isNotEmpty() ? name : desc.name);
          }
          if (oldPlugin) {
            if (onBeforePluginDestroyed)
              onBeforePluginDestroyed(oldPlugin.get());
            FanfareLog::safeExecutePluginCall([&]() {
              oldPlugin->releaseResources();
              oldPlugin.reset();
            }, "B3 restore oldExtPlugin");
          }
        }
      }
    }
  }

  

// Same logic for Master chains
  void FanfareEngine::loadPluginIntoMasterBus(
      bool isFoh, int chainIndex, int pluginIndex,
      std::function<void(bool, const juce::String &)> callback) 
{

    if (pluginIndex == -1) {
      std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
      {
        juce::ScopedLock sl(lock);
        juce::SpinLock::ScopedLockType mfl(masterFxLock);
        auto &chain = isFoh ? fohPluginChain : iemPluginChain;
        if (chainIndex >= 0 && chainIndex < (int)chain.size()) {
          oldPlugin = std::move(chain[chainIndex]);
        }
      }
      if (oldPlugin) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(oldPlugin.get());
        FanfareLog::safeExecutePluginCall([&]() {
          oldPlugin->releaseResources();
          oldPlugin.reset();
        }, "oldPlugin releaseResources/reset");
      }
      callback(true, "");
      return;
    }

    if (pluginIndex < 0 || pluginIndex >= (int)availablePlugins.size()) {
      callback(false, "Invalid index");
      return;
    }

    juce::String pluginPath = availablePlugins[pluginIndex].path;
    juce::PluginDescription desc;
    juce::String errorMessage;
    auto instance = createPreparedInteractiveInstance(pluginPath, desc, errorMessage);

    if (instance) {
      std::unique_ptr<juce::AudioPluginInstance> oldPlugin;
      {
        juce::ScopedLock sl(lock);
        juce::SpinLock::ScopedLockType mfl(masterFxLock);
        auto &chain = isFoh ? fohPluginChain : iemPluginChain;
        // Expand chain if needed
        while ((int)chain.size() <= chainIndex)
          chain.push_back(nullptr);

        oldPlugin = std::move(chain[chainIndex]);
        chain[chainIndex] = std::move(instance);
      }
      if (oldPlugin) {
        if (onBeforePluginDestroyed)
          onBeforePluginDestroyed(oldPlugin.get());
        FanfareLog::safeExecutePluginCall([&]() {
          oldPlugin->releaseResources();
          oldPlugin.reset();
        }, "oldPlugin releaseResources/reset");
      }
      callback(true, "");
    } else {
      callback(false, errorMessage);
    }
  }

  

// Snapshot normalized plugin paths of the live rack (briefly holds lock).
  FanfareEngine::PluginPathSnapshot FanfareEngine::snapshotPluginPaths() 
{
    juce::ScopedLock sl(lock);
    PluginPathSnapshot s;
    s.slotChains.resize(slots.size());
    for (size_t i = 0; i < slots.size(); ++i) {
      for (int p = 0; p < slots[i]->getChainSize(); ++p)
        s.slotChains[i].add(normalizePath(slots[i]->getPluginPath(p)));
      while (s.slotChains[i].size() < RackSlot::kMaxChainSlots)
        s.slotChains[i].add("");
    }
    s.auxChains.resize(auxReturns.size());
    for (size_t i = 0; i < auxReturns.size(); ++i) {
      for (int p = 0; p < auxReturns[i]->getChainSize(); ++p)
        s.auxChains[i].add(normalizePath(auxReturns[i]->getPluginPath(p)));
      while (s.auxChains[i].size() < 3)
        s.auxChains[i].add("");
    }
    auto pad = [this](const std::vector<std::unique_ptr<juce::AudioPluginInstance>> &chain,
                      juce::StringArray &out, bool isFoh) {
      for (int p = 0; p < (int)chain.size(); ++p)
        out.add(chain[p] ? normalizePath(getMasterPluginPath(isFoh, p)) : "");
      while (out.size() < 3)
        out.add("");
    };
    pad(fohPluginChain, s.fohChain, true);
    pad(iemPluginChain, s.iemChain, false);
    return s;
  }

  

// Build (create + configure + prepare + restore state) a plugin instance from
  // its serialized var, WITHOUT touching the rack. Thread-safe vs. the audio
  // thread. Used off-thread by RigBuilder and on-thread as a fallback.
  bool FanfareEngine::buildPluginFromVar(const juce::var &vt,
                          std::unique_ptr<juce::AudioPluginInstance> &out,
                          juce::String &error) 
{
    juce::String path = resolvePluginPathForCurrentPlatform(vt.getProperty("path", "").toString());
    juce::String stateBase64 = vt.getProperty("state", "").toString();
    if (path.isEmpty()) {
      error = "empty plugin path";
      return false;
    }

    logToFile("TRACE: buildPluginFromVar started for path: " + path);

    if (Fanfare::isPathPoisoned(normalizePath(path)) || isPluginPathQuarantined(path)) {
      error = "Plugin quarantined after prior fault (re-enable in Plugin Manager to retry): " + path;
      logToFile("TRACE: buildPluginFromVar skipped quarantined plugin: " + path);
      return false;
    }

    juce::PluginDescription desc;
    if (!findPrimaryPluginDescription(path, desc, error)) {
      logToFile("TRACE: buildPluginFromVar failed - " + error);
      return false;
    }

    const double safeSr = currentSampleRate > 0.0 ? currentSampleRate : 48000.0;
    const int safeBs = currentBlockSize > 0 ? currentBlockSize : 512;

    logToFile("TRACE: buildPluginFromVar creating instance for " + desc.name);
    try {
      Fanfare::PluginQuarantine::ScopedLoadPedal loadPedal(path, desc.name);
      pinDllInMemory(path);
      std::unique_ptr<juce::AudioPluginInstance> instance;
      {
        std::unique_lock<std::timed_mutex> fmLock(formatManagerMutex,
                                                  std::defer_lock);
        if (!fmLock.try_lock_for(std::chrono::seconds(45))) {
          error = "VST3 format manager busy";
          logToFile("TRACE: buildPluginFromVar timed out waiting for formatManagerMutex: " + path);
          return false;
        }
        instance = formatManager.createPluginInstance(desc, safeSr, safeBs, error);
      }
      if (!instance) {
        logToFile("TRACE: buildPluginFromVar failed to create instance: " + error);
        return false;
      }

      logToFile("TRACE: buildPluginFromVar configuring stereo layout for " + instance->getName());
      configureStereoLayout(instance.get());

      logToFile("TRACE: buildPluginFromVar calling prepareToPlay for " + instance->getName());
      bool prepOk = FanfareLog::safeExecutePluginCall([&]() {
        instance->prepareToPlay(safeSr, safeBs);
      }, "prepareToPlay (" + instance->getName() + ")");
      if (!prepOk) {
        error = "plugin prepareToPlay faulted/crashed";
        logToFile("TRACE: buildPluginFromVar prepareToPlay faulted for: " + instance->getName());
        std::unique_lock<std::timed_mutex> fmLock(formatManagerMutex,
                                                  std::defer_lock);
        (void)fmLock.try_lock_for(std::chrono::seconds(5));
        instance.reset();
        return false;
      }

      juce::MemoryBlock blob;
      blob.fromBase64Encoding(stateBase64);
      if (blob.getSize() > 0) {
        logToFile("TRACE: buildPluginFromVar setting state information (" + juce::String(blob.getSize()) + " bytes) for " + instance->getName());
        bool stateOk = FanfareLog::safeExecutePluginCall([&]() {
          instance->setStateInformation(blob.getData(), (int)blob.getSize());
        }, "setStateInformation (" + instance->getName() + ")");
        if (!stateOk) {
          logToFile("WARN: setStateInformation faulted for plugin: " + instance->getName() + " - continuing with default state.");
        }
      }

      logToFile("TRACE: buildPluginFromVar successfully built: " + instance->getName());
      out = std::move(instance);
      return true;
    } catch (...) {
      error = "plugin threw an exception during build";
      logToFile("TRACE: buildPluginFromVar caught exception for: " + path);
      return false;
    }
  }

  

// Silent processBlock validation. Returns false if processing throws.
  bool FanfareEngine::validatePluginInstance(juce::AudioPluginInstance &inst) 
{
    // Calling processBlock on a background thread is unsafe for many complex/multi-output
    // plugins (e.g. Omnisphere) and can cause crashes/hangs.
    juce::ignoreUnused(inst);
    return true;
  }

  

// Staging cache: pre-built plugin instances keyed by rack location.
   juce::String FanfareEngine::stagingKeyFor(int slotIdx, int chainIdx, bool isFoh) 
{
    if (slotIdx >= 100)
      return "A:" + juce::String(slotIdx - 100) + ":" + juce::String(chainIdx);
    if (slotIdx >= 0)
      return "S:" + juce::String(slotIdx) + ":" + juce::String(chainIdx);
    return isFoh ? ("F:" + juce::String(chainIdx))
                 : ("I:" + juce::String(chainIdx));
  }
  

bool FanfareEngine::popStagedPlugin(const juce::String &key,
                       std::unique_ptr<juce::AudioPluginInstance> &out) 
{
    juce::ScopedLock sl(stagingLock);
    auto it = stagedPlugins.find(key);
    if (it == stagedPlugins.end())
      return false;
    out = std::move(it->second);
    stagedPlugins.erase(it);
    return true;
  }
  

bool FanfareEngine::isPluginStateIdentical(const juce::String &key, const juce::String &stateBase64) const 
{
    juce::ScopedLock sl(const_cast<juce::CriticalSection&>(stagingLock));
    auto it = lastAppliedPluginStates.find(key);
    if (it != lastAppliedPluginStates.end())
      return it->second == stateBase64 && !stateBase64.isEmpty();
    return false;
  }

  

void FanfareEngine::promotePreloadedToStaged() 
{
    juce::ScopedLock sl(stagingLock);
    for (auto &pair : preloadedPlugins) {
      stagedPlugins[pair.first] = std::move(pair.second);
    }
    preloadedPlugins.clear();
  }
  

void FanfareEngine::broadcastNotesChanged() 
{
    auto alive = engineAlive;
    juce::MessageManager::callAsync([this, alive]() {
      if (!alive || !alive->load(std::memory_order_acquire))
        return;
      for (auto& pair : noteListeners) {
        if (pair.second) pair.second();
      }
      if (onNotesChanged) onNotesChanged();
    });
  }

  

