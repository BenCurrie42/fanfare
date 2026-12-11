// tools/selftest.cpp - headless self-test harness for Fanfare.
// NOT part of the app build. Links against the app objects (minus Main.obj)
// and exercises the real load path without a GUI, audio device, or any
// power/affinity changes (those live in MainComponent, not the engine).
//
// Usage:
//   selftest <song.json> [--parse-only]   load one song, run all checks
//   selftest --web <port>                 start the tablet web server, idle
//
// Exit code: 0 = all checks passed, 1 = failures, 2 = usage error.

#include <JuceHeader.h>
#include "AppSettings.h"
#include "AudioSettingsXml.h"
#include "ControllerTemplateLibrary.h"
#include "CpuTopology.h"
#include "FanfareEngine.h"
#include "GlitchTelemetry.h"
#include "HelpLauncher.h"
#include "LiveMidiMonitorState.h"
#include "MasterOutputLimiter.h"
#include "NoteRangeComponent.h"
#include "PianoKeyGeometry.h"
#include "SamplerDragPayloads.h"
#include "StageKeyboardDock.h"
#include "OutOfProcessPluginScanner.h"
#include "PluginQuarantine.h"
#include "RigBuilder.h"
#include "FanfareConstants.h"
#include "PluginBuildGate.h"
#include "SetupMidiTriggers.h"
#include "StripState.h"
#include "LushReverb.h"
#include "PedalboardProcessor.h"
#include "Synth/Fm/FmSynthProcessor.h"
#include "YoutubeDownloadManager.h"
#include "Web/OpenRigWebServer.h"
#include <atomic>
#include <cmath>
#include <limits>
#ifndef _WIN32
#include <csignal>
#endif
#include <cstdio>
#include <functional>
#include <thread>

namespace {

template <typename CheckFn>
void runDefectRegressionTests(CheckFn&& check) {
    // MasterOutputLimiter: brickwall ceiling, NaN safety, stereo linking, unity passthrough
    {
        Fanfare::MasterOutputLimiter lim;
        lim.prepare(48000.0, {-0.3f, 1.2f, 50.0f, 64});
        const float ceiling = lim.getCeilingLinear();

        // Quiet signal passes through with 0 dB gain reduction
        std::vector<float> qL(256, 0.1f), qR(256, -0.1f);
        const auto qPeaks = lim.processStereo(qL.data(), qR.data(), 256);
        check(std::abs(qPeaks.peakL - 0.1f) < 1e-4f &&
                  std::abs(qPeaks.peakR - 0.1f) < 1e-4f &&
                  std::abs(lim.getGainReductionDb()) < 1e-3f,
              "MasterOutputLimiter: quiet signal passes at unity with zero GR");

        // Hot +12 dBFS signal is capped at ceiling and reports negative gain reduction
        std::vector<float> hL(512), hR(512);
        for (int i = 0; i < 512; ++i) {
            hL[(size_t)i] = 4.0f * std::sin((float)i * 0.1f);
            hR[(size_t)i] = 0.5f * std::sin((float)i * 0.1f);
        }
        const auto hPeaks = lim.processStereo(hL.data(), hR.data(), 512);
        check(hPeaks.peakL <= ceiling + 1e-5f && hPeaks.peakR <= ceiling + 1e-5f &&
                  lim.getGainReductionDb() < -6.0f,
              "MasterOutputLimiter: hot signal is strictly capped below ceiling with GR telemetry");

        // NaN injection mutes 64 samples without poisoning limiter envelope
        lim.reset();
        std::vector<float> nL(256, 0.25f), nR(256, 0.25f);
        nL[0] = std::numeric_limits<float>::quiet_NaN();
        const auto nPeaks = lim.processStereo(nL.data(), nR.data(), 256);
        bool allFinite = true;
        for (float v : nL)
            if (!std::isfinite(v)) allFinite = false;
        check(allFinite && nL[0] == 0.0f && nL[32] == 0.0f && nL[128] > 0.2f && nPeaks.peakL > 0.2f,
              "MasterOutputLimiter: NaN triggers mute hold and recovers cleanly without poisoning envelope");
    }

    // PluginQuarantine: dead-man's-pedal round-trip + crash recovery + engine quarantine enforcement
    {
        const juce::File tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                       .getChildFile("fanfare_selftest_quarantine_" + juce::Uuid().toString());
        tempDir.createDirectory();
        auto& q = Fanfare::PluginQuarantine::getInstance();
        q.setStorageDirectoryForTesting(tempDir);

        // Clean scoped load writes and then deletes the pedal file
        {
            Fanfare::PluginQuarantine::ScopedLoadPedal pedal("C:/Fake/Healthy.vst3", "Healthy");
            check(q.getPedalFile().existsAsFile(),
                  "PluginQuarantine: ScopedLoadPedal writes pedal file while load is active");
        }
        check(!q.getPedalFile().existsAsFile(),
              "PluginQuarantine: ScopedLoadPedal deletes pedal file after clean load");

        // Simulated crash leaves pedal on disk; next startup recovers and clears it
        q.beginLoad("C:/Fake/Crasher.vst3", "Crasher");
        check(q.getPedalFile().existsAsFile(),
              "PluginQuarantine: simulated crash leaves pedal file on disk");
        const auto recovered = q.consumeCrashedLoadPedals();
        check(recovered.size() == 1 &&
                  recovered[0].path == "C:/Fake/Crasher.vst3" &&
                  recovered[0].name == "Crasher" &&
                  !q.getPedalFile().existsAsFile(),
              "PluginQuarantine: consumeCrashedLoadPedals recovers crashed plugin and cleans up pedal");

        q.clearTestingDirectory();
        tempDir.deleteRecursively();
    }

    // OutOfProcessPluginScanner: XML round-trip + live worker IPC (ok, crash, timeout)
    {
        const juce::File tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                       .getChildFile("fanfare_selftest_oop_" + juce::Uuid().toString());
        tempDir.createDirectory();

        juce::OwnedArray<juce::PluginDescription> srcDescs;
        auto* d = new juce::PluginDescription();
        d->name = "TestSynth";
        d->pluginFormatName = "VST3";
        d->manufacturerName = "FanfareTest";
        d->fileOrIdentifier = "C:/Fake/TestSynth.vst3";
        d->uniqueId = 0x12345678;
        d->isInstrument = true;
        srcDescs.add(d);

        const juce::File xmlFile = tempDir.getChildFile("descs.xml");
        std::vector<juce::PluginDescription> loadedDescs;
        check(Fanfare::OutOfProcessPluginScanner::writeDescriptionsXml(xmlFile, srcDescs) &&
                  Fanfare::OutOfProcessPluginScanner::readDescriptionsXml(xmlFile, loadedDescs) &&
                  loadedDescs.size() == 1 &&
                  loadedDescs[0].name == "TestSynth" &&
                  loadedDescs[0].uniqueId == 0x12345678,
              "OutOfProcessPluginScanner: PluginDescription XML round-trips cleanly");

        const juce::File selfExe = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
        const auto okScan = Fanfare::OutOfProcessPluginScanner::scanIdentifier(
            "VST3", tempDir.getChildFile("nonexistent.vst3").getFullPathName(), 5000, nullptr, selfExe);
        check(okScan.outcome == Fanfare::OutOfProcessPluginScanner::Outcome::Ok &&
                  okScan.descriptions.empty(),
              "OutOfProcessPluginScanner: child worker IPC completes cleanly for missing plugin");

        // Simulated worker crash (non-zero exit code)
        const juce::File crashReq = tempDir.getChildFile("crash_req.json");
        crashReq.replaceWithText(R"({"format":"VST3","identifier":"x","outputFile":"x","testCrash":true})");
        juce::ChildProcess crashChild;
        bool crashStarted = crashChild.start(juce::StringArray{
            selfExe.getFullPathName(), Fanfare::OutOfProcessPluginScanner::kWorkerFlag,
            crashReq.getFullPathName()});
        crashChild.waitForProcessToFinish(5000);
        check(crashStarted && crashChild.getExitCode() == 139,
              "OutOfProcessPluginScanner: simulated worker crash exits non-zero without affecting parent");

        // Simulated worker hang killed by timeout
        const juce::File hangReq = tempDir.getChildFile("hang_req.json");
        hangReq.replaceWithText(R"({"format":"VST3","identifier":"x","outputFile":"x","testSleepMs":6000})");
        juce::ChildProcess hangChild;
        bool hangStarted = hangChild.start(juce::StringArray{
            selfExe.getFullPathName(), Fanfare::OutOfProcessPluginScanner::kWorkerFlag,
            hangReq.getFullPathName()});
        bool finishedEarly = hangChild.waitForProcessToFinish(350);
        if (!finishedEarly)
            hangChild.kill();
        check(hangStarted && !finishedEarly,
              "OutOfProcessPluginScanner: hung worker is detected and terminated cleanly");

        tempDir.deleteRecursively();
    }

    {
        FanfareEngine eng;
        eng.setSongClickBpm(93.0);
        eng.getClickTrack().setBeatsPerBar(6);
        eng.setMasterBpm(145.0); // Simulate the live BPM received from MIDI clock.
        const auto saved = eng.exportRigToJson();
        const auto typed = eng.getSongRepresentation();
        const auto savedClick = Fanfare::RigSerializer::readSongClickSettings(juce::JSON::parse(saved));
        check(savedClick.bpm == 93.0 && savedClick.beatsPerBar == 6 &&
                  typed.click.bpm == 93.0 && typed.click.beatsPerBar == 6,
              "Song click: saves the chosen BPM and signature instead of the live MIDI clock BPM");

        Fanfare::Song roundTripped;
        check(Fanfare::RigSerializer::varToSong(Fanfare::RigSerializer::songToVar(typed), roundTripped) &&
                  roundTripped.click.bpm == 93.0 && roundTripped.click.beatsPerBar == 6,
              "Song click: typed serialization round-trips tempo and signature");

        eng.setSongClickBpm(112.0);
        eng.getClickTrack().setBeatsPerBar(3);
        eng.getClickTrack().setEnabled(true);
        eng.importRigFromJson(saved);
        check(eng.getSongClickBpm() == 93.0 && eng.getMasterBpm() == 93.0 &&
                  eng.getClickTrack().getBpm() == 93.0f && eng.getClickTrack().getBeatsPerBar() == 6 &&
                  eng.getClickTrack().isEnabled(),
              "Song click: restores saved tempo and signature while preserving the running state");
        eng.importRigFromJson(R"({"version":2,"channels":[]})");
        eng.importRigFromJson(R"({"version":2,"clickBpm":"bad","clickBeatsPerBar":0,"channels":[]})");
        check(eng.getSongClickBpm() == 93.0 && eng.getClickTrack().getBeatsPerBar() == 6,
              "Song click: missing or invalid fields preserve the current settings");
    }

    // Defect 1: compMakeupDb & compPreset persist through rig, scene, strip, and RigSerializer
    {
        FanfareEngine eng;
        auto* s0 = eng.getSlot(0);
        s0->getStrip().compEnabled.store(true);
        s0->getStrip().compAmount.store(0.65f);
        s0->getStrip().compMakeupDb.store(7.5f);
        s0->getStrip().compPreset.store(3);

        const auto exportedJson = eng.exportRigToJson();

        // Overwrite with distinct values, then re-import exported JSON
        s0->getStrip().compEnabled.store(false);
        s0->getStrip().compAmount.store(0.0f);
        s0->getStrip().compMakeupDb.store(-5.0f);
        s0->getStrip().compPreset.store(0);
        eng.importRigFromJson(exportedJson);
        check(s0->getStrip().compEnabled.load() &&
              std::abs(s0->getStrip().compAmount.load() - 0.65f) < 1e-4f &&
              std::abs(s0->getStrip().compMakeupDb.load() - 7.5f) < 1e-4f &&
              s0->getStrip().compPreset.load() == 3,
              "D1: rig export/import preserves compMakeupDb and compPreset");

        // Scene snapshot/recall round-trip
        eng.saveCurrentStateToScene(0);
        s0->getStrip().compMakeupDb.store(-3.0f);
        s0->getStrip().compPreset.store(1);
        eng.loadScene(0);
        check(std::abs(s0->getStrip().compMakeupDb.load() - 7.5f) < 1e-4f &&
              s0->getStrip().compPreset.load() == 3,
              "D1: scene save/load restores compMakeupDb and compPreset");

        // Strip file round-trip
        const auto exportedSlot = eng.exportSlot(0);
        const auto stripJson = Fanfare::RigSerializer::serializeStrip(exportedSlot);
        const auto tempStrip = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("fanfare_selftest_defect1_strip.json");
        tempStrip.deleteFile();
        tempStrip.replaceWithText(stripJson);
        Fanfare::SongSlot loadedSlot;
        const bool readStripOk = Fanfare::RigSerializer::readStripFromFile(tempStrip, loadedSlot);
        tempStrip.deleteFile();
        eng.importSlot(1, loadedSlot);
        check(readStripOk &&
              std::abs(eng.getSlot(1)->getStrip().compMakeupDb.load() - 7.5f) < 1e-4f &&
              eng.getSlot(1)->getStrip().compPreset.load() == 3,
              "D1: strip serialize/read/import preserves compMakeupDb and compPreset");

        // RigSerializer Song model round-trip and legacy default fallback
        Fanfare::Song parsedSong;
        const bool varOk = Fanfare::RigSerializer::varToSong(juce::JSON::parse(exportedJson), parsedSong);
        Fanfare::Song reparsedSong;
        const bool serOk = varOk && Fanfare::RigSerializer::varToSong(
            juce::JSON::parse(Fanfare::RigSerializer::serializeSong(parsedSong)), reparsedSong);
        check(serOk && !reparsedSong.slots.empty() &&
              std::abs(reparsedSong.slots[0].strip.compMakeupDb - 7.5f) < 1e-4f &&
              reparsedSong.slots[0].strip.compPreset == 3,
              "D1: RigSerializer preserves compMakeupDb and compPreset");

        auto legacyVar = juce::JSON::parse(exportedJson);
        if (auto* chans = legacyVar.getProperty("channels", juce::var()).getArray()) {
            if (!chans->isEmpty()) {
                if (auto* stripObj = chans->getReference(0).getProperty("strip", juce::var()).getDynamicObject()) {
                    stripObj->removeProperty("compMakeupDb");
                    stripObj->removeProperty("compPreset");
                }
            }
        }
        if (auto* scs = legacyVar.getProperty("scenes", juce::var()).getArray()) {
            if (!scs->isEmpty()) {
                if (auto* sts = scs->getReference(0).getProperty("states", juce::var()).getArray()) {
                    if (!sts->isEmpty()) {
                        if (auto* stObj = sts->getReference(0).getDynamicObject()) {
                            stObj->removeProperty("compMakeupDb");
                            stObj->removeProperty("compPreset");
                        }
                    }
                }
            }
        }
        Fanfare::Song legacySong;
        const bool legacyOk = Fanfare::RigSerializer::varToSong(legacyVar, legacySong);
        check(legacyOk && !legacySong.slots.empty() &&
              std::abs(legacySong.slots[0].strip.compMakeupDb - 0.0f) < 1e-4f &&
              legacySong.slots[0].strip.compPreset == 0 &&
              !legacySong.scenes.empty() && !legacySong.scenes[0].slotStates.empty() &&
              std::abs(legacySong.scenes[0].slotStates[0].strip.compMakeupDb - 0.0f) < 1e-4f &&
              legacySong.scenes[0].slotStates[0].strip.compPreset == 0,
              "D1: missing compMakeupDb/compPreset default safely to 0");
    }

    // Defect 2: per-layer MIDI channel persists across rig, clear/reload, and strip files
    {
        FanfareEngine eng;
        auto* s0 = eng.getSlot(0);
        s0->setChainSlotSynth(0, true);
        s0->getChainSlotSettings(0).midiChannel.store(7);
        s0->setChainSlotFm(1, true);
        s0->getChainSlotSettings(1).midiChannel.store(12);

        const auto rigJson = eng.exportRigToJson();
        s0->getChainSlotSettings(0).midiChannel.store(0);
        s0->getChainSlotSettings(1).midiChannel.store(0);
        eng.clearAllRacks();
        eng.importRigFromJson(rigJson);
        check(s0->getChainSlotSettings(0).midiChannel.load() == 7 &&
              s0->getChainSlotSettings(1).midiChannel.load() == 12,
              "D2: rig export/clear/import preserves per-layer midiChannel");

        const auto slotModel = eng.exportSlot(0);
        const auto stripJson = Fanfare::RigSerializer::serializeStrip(slotModel);
        const auto tempStrip = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("fanfare_selftest_defect2_strip.json");
        tempStrip.deleteFile();
        tempStrip.replaceWithText(stripJson);
        Fanfare::SongSlot loadedStrip;
        const bool readOk = Fanfare::RigSerializer::readStripFromFile(tempStrip, loadedStrip);
        tempStrip.deleteFile();
        eng.importSlot(2, loadedStrip);
        check(readOk &&
              eng.getSlot(2)->getChainSlotSettings(0).midiChannel.load() == 7 &&
              eng.getSlot(2)->getChainSlotSettings(1).midiChannel.load() == 12,
              "D2: strip serialize/read/import preserves per-layer midiChannel");

        auto noChVar = juce::JSON::parse(rigJson);
        if (auto* chans = noChVar.getProperty("channels", juce::var()).getArray()) {
            if (!chans->isEmpty()) {
                if (auto* chArr = chans->getReference(0).getProperty("chain", juce::var()).getArray()) {
                    for (int p = 0; p < chArr->size(); ++p) {
                        if (auto* po = chArr->getReference(p).getDynamicObject())
                            po->removeProperty("midiChannel");
                    }
                }
            }
        }
        eng.applyRig(noChVar);
        check(s0->getChainSlotSettings(0).midiChannel.load() == 0 &&
              s0->getChainSlotSettings(1).midiChannel.load() == 0,
              "D2: loading JSON without layer midiChannel resets layer channel to 0 (Strip)");
    }

    // Defect 3: arpeggiator defaults agree across live processor, scene SlotState, and SongSlot::ArpParams
    {
        SimpleArpeggiator arp;
        SlotState st;
        Fanfare::SongSlot::ArpParams ap;
        check(std::abs(arp.bpm.load() - FanfareConstants::kDefaultArpBpm) < 1e-4f &&
              arp.octavesUp.load() == FanfareConstants::kDefaultArpOctavesUp &&
              arp.octavesDown.load() == FanfareConstants::kDefaultArpOctavesDown &&
              std::abs(arp.gate.load() - FanfareConstants::kDefaultArpGate) < 1e-4f &&
              arp.patternIdx.load() == FanfareConstants::kDefaultArpPatternIdx &&
              std::abs(st.arp.bpm - FanfareConstants::kDefaultArpBpm) < 1e-4f &&
              st.arp.octavesUp == FanfareConstants::kDefaultArpOctavesUp &&
              st.arp.octavesDown == FanfareConstants::kDefaultArpOctavesDown &&
              std::abs(st.arp.gate - FanfareConstants::kDefaultArpGate) < 1e-4f &&
              st.arp.patternIdx == FanfareConstants::kDefaultArpPatternIdx &&
              std::abs(ap.bpm - FanfareConstants::kDefaultArpBpm) < 1e-4f &&
              ap.octavesUp == FanfareConstants::kDefaultArpOctavesUp &&
              ap.octavesDown == FanfareConstants::kDefaultArpOctavesDown &&
              std::abs(ap.gate - FanfareConstants::kDefaultArpGate) < 1e-4f &&
              ap.patternIdx == FanfareConstants::kDefaultArpPatternIdx,
              "D3: arpeggiator defaults match FanfareConstants::kDefaultArp* everywhere");
    }

    {
        using Action = SetupMidiTriggers::BackingAction;
        const auto playKey = SetupMidiTriggers::backingTriggerKey(1, Action::playPause);
        const auto stopKey = SetupMidiTriggers::backingTriggerKey(1, Action::fadeStop);
        const auto play = SetupMidiTriggers::parseBackingTrigger(playKey);
        const auto stop = SetupMidiTriggers::parseBackingTrigger(stopKey);
        check(play && stop && play->slotIndex == 1 && stop->slotIndex == 1 &&
                  play->action == Action::playPause && stop->action == Action::fadeStop &&
                  !SetupMidiTriggers::parseBackingTrigger(playKey + ".json"),
              "Backing Track MIDI: Strip 1 supports independent Play/Pause and Fade Stop bindings");
        check(!SetupMidiTriggers::parseBackingTrigger(
                  SetupMidiTriggers::backingTriggerKey(0, Action::playPause)),
              "Backing Track MIDI: the Monitor In slot is excluded");
    }

    // Defect 4: MP3 ListenerList supports auto-unbypass and external listeners simultaneously
    {
        struct CountingMp3Listener : Mp3PlayerProcessor::Listener {
            int playStartedCount = 0;
            void mp3PlayStarted() override { ++playStartedCount; }
        };

        const auto tempWav = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                 .getChildFile("fanfare_selftest_mp3_listener.wav");
        tempWav.deleteFile();
        bool wavWritten = false;
        {
            juce::WavAudioFormat wavFormat;
            std::unique_ptr<juce::FileOutputStream> fos(tempWav.createOutputStream());
            if (fos && fos->openedOk()) {
                std::unique_ptr<juce::AudioFormatWriter> writer(
                    wavFormat.createWriterFor(fos.get(), 44100.0, 2, 16, {}, 0));
                if (writer) {
                    fos.release();
                    juce::AudioBuffer<float> silence(2, 4410);
                    silence.clear();
                    wavWritten = writer->writeFromAudioSampleBuffer(silence, 0, silence.getNumSamples());
                }
            }
        }

        auto mp3Slot = std::make_unique<RackSlot>("TestMp3");
        mp3Slot->setBypass(true);
        mp3Slot->getMp3Player().prepare(44100.0, 512);
        CountingMp3Listener listener;
        mp3Slot->getMp3Player().addListener(&listener);

        const bool loaded = wavWritten && mp3Slot->getMp3Player().loadFileToDeck(0, tempWav, false);
        mp3Slot->getMp3Player().play();

        check(loaded && !mp3Slot->isBypassed() && listener.playStartedCount >= 1,
              "D4: MP3 play notifies both RackSlot auto-unbypass and external listener");

        mp3Slot->getMp3Player().stop();
        mp3Slot->getMp3Player().removeListener(&listener);
        tempWav.deleteFile();
    }

    // SlotPatchRemain: per-strip scene Patch Remain bookkeeping
    {
        using PatchRemain = Fanfare::SlotPatchRemain;
        constexpr double sr = 48000.0;
        constexpr int block = 256;

        // A note is released at the pitch it was opened at, even if the scene
        // changed the strip's transpose while it was held.
        {
            PatchRemain pr;
            pr.recordActiveNote(60, 60);
            check(pr.hasActiveNotes(), "PatchRemain: a sent note is tracked");
            pr.recordActiveNote(60, 60); // retrigger must not double-count
            check(pr.activeNoteCount() == 1,
                  "PatchRemain: retriggering the same raw note is not double-counted");
            int sent = -1;
            check(!pr.consumeActiveNote(61, sent),
                  "PatchRemain: a note the strip never opened is not released");
            check(pr.consumeActiveNote(60, sent) && sent == 60,
                  "PatchRemain: Note-Off returns the pitch the note was opened at");
            check(!pr.hasActiveNotes(),
                  "PatchRemain: releasing a note clears the active count");
            check(!pr.consumeActiveNote(60, sent),
                  "PatchRemain: a second release of the same note is ignored");

            PatchRemain up;
            up.recordActiveNote(64, 76); // opened with transpose +12
            check(up.consumeActiveNote(64, sent) && sent == 76,
                  "PatchRemain: a transposed note is released at its sent pitch");
        }

        // A drain keeps running while keys or the pedal are down, then ends
        // after a short run of silent blocks once everything is released.
        {
            PatchRemain pr;
            pr.recordActiveNote(60, 60);
            pr.startDrain();
            bool finished = false;
            for (int b = 0; b < 100; ++b)
                finished = pr.updateDrainAfterBlock(0.0f, block, sr);
            check(pr.isDraining() && !finished,
                  "PatchRemain: a drain runs on while a note is held, even in silence");

            int sent = -1;
            pr.consumeActiveNote(60, sent);
            int silentBlocks = 0;
            while (pr.isDraining() && silentBlocks < 1000) {
                ++silentBlocks;
                pr.updateDrainAfterBlock(0.0f, block, sr);
            }
            check(silentBlocks == PatchRemain::kSilenceHoldBlocks,
                  "PatchRemain: the drain ends after the silence hold once released");
        }

        {
            PatchRemain pr;
            pr.startDrain();
            pr.setSustain(true);
            for (int b = 0; b < 100; ++b)
                pr.updateDrainAfterBlock(0.0f, block, sr);
            check(pr.isDraining(),
                  "PatchRemain: CC64 sustain keeps a drain open in silence");
            pr.setSustain(false);
            for (int b = 0; b < PatchRemain::kSilenceHoldBlocks; ++b)
                pr.updateDrainAfterBlock(0.0f, block, sr);
            check(!pr.isDraining(),
                  "PatchRemain: releasing the pedal lets the drain finish");
        }

        // A decaying tail above the silence floor keeps the strip alive.
        {
            PatchRemain pr;
            pr.startDrain();
            for (int b = 0; b < 40; ++b)
                pr.updateDrainAfterBlock(0.25f, block, sr);
            check(pr.isDraining(),
                  "PatchRemain: an audible tail keeps the drain alive");
        }

        // Neither a drone nor a stuck note can render forever.
        {
            PatchRemain pr;
            pr.startDrain();
            int relBlocks = 0;
            while (pr.isDraining() && relBlocks < 100000) {
                ++relBlocks;
                pr.updateDrainAfterBlock(0.5f, block, sr);
            }
            const int wantBlocks =
                (int)(PatchRemain::kMaxDrainSeconds * sr) / block;
            check(!pr.isDraining() && relBlocks == wantBlocks,
                  "PatchRemain: a drone that never decays is cut by the drain cap");

            PatchRemain held;
            held.recordActiveNote(60, 60);
            held.startDrain();
            int heldBlocks = 0;
            while (held.isDraining() && heldBlocks < 100000) {
                ++heldBlocks;
                held.updateDrainAfterBlock(0.5f, block, sr);
            }
            const int wantHeldBlocks =
                (int)(PatchRemain::kMaxHeldDrainSeconds * sr) / block;
            check(!held.isDraining() && heldBlocks == wantHeldBlocks,
                  "PatchRemain: a note held forever is bounded by the hard drain cap");
        }

        // cancelDrain ends a drain at once (manual MUTE / PANIC).
        {
            PatchRemain pr;
            pr.recordActiveNote(60, 60);
            pr.startDrain();
            pr.cancelDrain();
            check(!pr.isDraining(),
                  "PatchRemain: cancelDrain stops a drain immediately");
            pr.clearAll();
            check(!pr.hasActiveNotes() && !pr.isSustainHeld(),
                  "PatchRemain: clearAll forgets notes and the pedal");
        }
    }
}

// Scene Patch Remain, driven through the real processAudio.
//
// Strip 0 hosts the built-in synth. Three scenes are saved from the live rack:
// 0 keeps the strip live, 1 mutes it, 2 transposes it up an octave. Recalling a
// scene must never cut a held note: a muted strip rings out and drains, and a
// transpose change no longer panics the whole rack. Manual MUTE keeps its
// immediate-silence behaviour.
template <typename CheckFn>
void runPatchRemainTests(CheckFn&& check) {
    constexpr int kBlockSize = 512;
    constexpr double kSampleRate = 44100.0;

    FanfareEngine engine;
    engine.prepareToPlay(kBlockSize, kSampleRate);

    auto* s0 = engine.getSlot(0);
    s0->setChainSlotSynth(0, true);
    s0->getChainSlotSettings(0).enabled.store(true);
    s0->setBypass(false);
    s0->setFohEnabled(true);
    s0->setChannelLevel(0.8f);
    s0->setMidiChannelOverride(0);

    juce::AudioBuffer<float> inBuf(2, kBlockSize);
    inBuf.clear();
    juce::AudioBuffer<float> outBuf(4, kBlockSize);
    const float* inPtrs[2] = {inBuf.getReadPointer(0), inBuf.getReadPointer(1)};
    float* outPtrs[4] = {outBuf.getWritePointer(0), outBuf.getWritePointer(1),
                         outBuf.getWritePointer(2), outBuf.getWritePointer(3)};

    auto render = [&](juce::MidiBuffer& midi) {
        for (int ch = 0; ch < 4; ++ch)
            juce::FloatVectorOperations::clear(outPtrs[ch], kBlockSize);
        engine.processAudio(inPtrs, 2, outPtrs, 4, kBlockSize, midi);
        float peak = 0.0f;
        for (int ch = 0; ch < 4; ++ch) {
            for (int n = 0; n < kBlockSize; ++n)
                peak = juce::jmax(peak, std::abs(outPtrs[ch][n]));
        }
        return peak;
    };
    auto renderSilent = [&]() {
        juce::MidiBuffer empty;
        return render(empty);
    };

    // Baseline before any scene work: the strip has to make sound at all, so a
    // later silence means the scene transition did it, not the harness.
    juce::MidiBuffer baselineOn;
    baselineOn.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
    render(baselineOn);
    float baselinePeak = 0.0f;
    for (int blk = 0; blk < 3; ++blk)
        baselinePeak = juce::jmax(baselinePeak, renderSilent());
    std::printf("  patch-remain baseline peak=%.6f slotPeak=%.6f active=%d\n",
                baselinePeak, s0->getLeftPeak(), (int)s0->hasActivePlugins());
    check(baselinePeak > 1e-4f,
          "PatchRemain: the strip plays a held note before any scene work");
    juce::MidiBuffer baselineOff;
    baselineOff.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    render(baselineOff);

    engine.saveCurrentStateToScene(0); // strip 0 live
    s0->setBypass(true);
    engine.saveCurrentStateToScene(1); // strip 0 muted
    s0->setBypass(false);
    s0->setTransposeOctaves(1); // +12 semitones
    engine.saveCurrentStateToScene(2); // strip 0 transposed
    s0->setTransposeOctaves(0);
    engine.loadScene(0);
    check(!s0->isBypassed() && !s0->isDraining(),
          "PatchRemain: the live scene leaves the strip playing, no drain");

    // Setting up the scenes toggled the strip's mute by hand, which queues an
    // un-bypass panic for the next block. A running audio callback always
    // flushes that before anybody plays; flush it here too, otherwise the panic
    // wipes out the very first note-on of this test.
    renderSilent();
    renderSilent();

    juce::MidiBuffer noteOn;
    noteOn.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
    render(noteOn);
    float preSwitchPeak = 0.0f;
    for (int blk = 0; blk < 3; ++blk)
        preSwitchPeak = juce::jmax(preSwitchPeak, renderSilent());
    std::printf("  patch-remain held-note peak=%.6f slotPeak=%.6f\n", preSwitchPeak,
                s0->getLeftPeak());
    check(preSwitchPeak > 1e-4f,
          "PatchRemain: the held note is audible before the scene switch");

    // --- Scene mutes the strip while the note is held -----------------------
    engine.loadScene(1);
    check(s0->isBypassed() && s0->isDraining(),
          "PatchRemain: a scene muting a strip with held notes starts a drain");

    float ringingPeak = 0.0f;
    for (int blk = 0; blk < 4; ++blk)
        ringingPeak = juce::jmax(ringingPeak, renderSilent());
    std::printf("  patch-remain muted-strip ringing peak=%.6f\n", ringingPeak);
    check(ringingPeak > 1e-4f,
          "PatchRemain: the muted strip keeps ringing while the note is held");

    juce::MidiBuffer lateNoteOn;
    lateNoteOn.addEvent(juce::MidiMessage::noteOn(1, 64, (juce::uint8)100), 0);
    render(lateNoteOn);
    check(!s0->getPatchRemain().isNoteTracked(64),
          "PatchRemain: new notes are not opened on a muted strip");

    juce::MidiBuffer noteOff;
    noteOff.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    render(noteOff);
    check(!s0->getPatchRemain().hasActiveNotes(),
          "PatchRemain: the Note-Off still reaches the muted strip");

    int drainBlocks = 0;
    while (s0->isDraining() && drainBlocks < 2000) {
        ++drainBlocks;
        renderSilent();
    }
    check(!s0->isDraining(),
          "PatchRemain: the drain ends once the released tail has decayed");
    check(renderSilent() < 1e-6f,
          "PatchRemain: the drained strip is silent");

    // --- Scene changes transpose while the note is held --------------------
    engine.loadScene(0);
    check(!s0->isBypassed(), "PatchRemain: recalling the live scene un-mutes the strip");

    juce::MidiBuffer noteOn2;
    noteOn2.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
    render(noteOn2);
    engine.loadScene(2);
    renderSilent();
    check(s0->getTransposeOctaves() == 1,
          "PatchRemain: the transposing scene applied its transpose");
    check(s0->getPatchRemain().isNoteTracked(60),
          "PatchRemain: a transpose change does not panic the held note away");

    juce::MidiBuffer noteOff2;
    noteOff2.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    render(noteOff2);
    check(!s0->getPatchRemain().hasActiveNotes(),
          "PatchRemain: the Note-Off releases the original pitch after a transpose change");

    // --- Manual MUTE keeps its immediate-silence behaviour ------------------
    engine.loadScene(0);
    juce::MidiBuffer noteOn3;
    noteOn3.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
    render(noteOn3);
    renderSilent();
    s0->setBypass(true);
    check(!s0->isDraining() && !s0->isAudioActive(),
          "PatchRemain: manual MUTE cuts the strip without starting a drain");
    float mutePeak = 0.0f;
    for (int blk = 0; blk < 3; ++blk)
        mutePeak = juce::jmax(mutePeak, renderSilent());
    check(mutePeak < 1e-6f, "PatchRemain: manual MUTE silences the strip immediately");

    // --- Multi-device sustain OR-merging + Shared Sustain (CC64) ------------
    {
        Fanfare::SlotPatchRemain pr;
        check(pr.updateSustainForDevice(1u << 0, true) && pr.isSustainHeld(),
              "SharedSustain: Pedal A down latches sustain");
        check(pr.updateSustainForDevice(1u << 1, true) && pr.isSustainHeld(),
              "SharedSustain: Pedal B down while A held keeps sustain active");
        check(!pr.updateSustainForDevice(1u << 1, false) && pr.isSustainHeld(),
              "SharedSustain: lifting Pedal B suppresses CC64=0 while Pedal A is still held");
        check(pr.updateSustainForDevice(1u << 0, false) && !pr.isSustainHeld(),
              "SharedSustain: lifting Pedal A releases sustain once all pedals are up");
    }

    {
        // Strip 0 listens only to Device 1 (bit 1). Device 0 (bit 0) is another keyboard.
        s0->setBypass(false);
        s0->setMidiInputDeviceMask(1u << 1);
        s0->setSharedSustain(false);
        s0->getPatchRemain().clearAll();

        juce::MidiBuffer mergedEmpty;
        juce::MidiBuffer devBufs[2];
        devBufs[0].addEvent(juce::MidiMessage::noteOn(1, 62, (juce::uint8)100), 0);
        devBufs[0].addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), 0);
        outBuf.clear();
        engine.processAudio(inPtrs, 2, outPtrs, 4, kBlockSize, mergedEmpty, devBufs, 2);
        check(!s0->getPatchRemain().isNoteTracked(62) && !s0->getPatchRemain().isSustainHeld(),
              "SharedSustain: when OFF, Device 0 notes and sustain stay isolated from Device 1 strip");

        // Turn Shared Sustain ON: Device 0's notes still stay isolated, but its CC64 sustains Strip 0.
        s0->setSharedSustain(true);
        outBuf.clear();
        engine.processAudio(inPtrs, 2, outPtrs, 4, kBlockSize, mergedEmpty, devBufs, 2);
        check(!s0->getPatchRemain().isNoteTracked(62) && s0->getPatchRemain().isSustainHeld(),
              "SharedSustain: when ON, Device 0 sustain reaches Device 1 strip without bleeding notes");

        // Serialization round-trip via exportRigToJson / importRigFromJson
        const auto savedJson = engine.exportRigToJson();
        s0->setSharedSustain(false);
        engine.importRigFromJson(savedJson);
        check(s0->isSharedSustainEnabled(),
              "SharedSustain: rig export/import round-trips sharedSustain per strip");

        s0->setSharedSustain(false);
        s0->setMidiInputDeviceMask(RackSlot::kAllMidiDevicesMask);
    }
}

template <typename CheckFn>
void runOfflineRenderTest(CheckFn&& check) {
    FanfareEngine engine;
    constexpr int kBlockSize = 512;
    constexpr double kSampleRate = 44100.0;
    engine.prepareToPlay(kBlockSize, kSampleRate);

    auto* s0 = engine.getSlot(0);
    s0->setChainSlotSynth(0, true);
    s0->getChainSlotSettings(0).enabled.store(true);
    s0->setBypass(false);
    s0->setFohEnabled(true);
    s0->setChannelLevel(0.8f);
    s0->setMidiChannelOverride(0);
    s0->getStrip().compEnabled.store(true);
    s0->getStrip().compAmount.store(0.5f);
    s0->getStrip().compMakeupDb.store(3.0f);
    s0->getStrip().compPreset.store(2);
    s0->getStrip().eqEnabled.store(true);

    juce::AudioBuffer<float> inBuf(2, kBlockSize);
    inBuf.clear();
    juce::AudioBuffer<float> outBuf(4, kBlockSize);
    const float* inPtrs[2] = {inBuf.getReadPointer(0), inBuf.getReadPointer(1)};
    float* outPtrs[4] = {
        outBuf.getWritePointer(0), outBuf.getWritePointer(1),
        outBuf.getWritePointer(2), outBuf.getWritePointer(3)
    };

    float maxPeak = 0.0f;
    bool allFinite = true;
    for (int blk = 0; blk < 10; ++blk) {
        juce::MidiBuffer midi;
        if (blk == 0)
            midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
        if (blk == 6)
            midi.addEvent(juce::MidiMessage::noteOff(1, 60), 0);

        outBuf.clear();
        engine.processAudio(inPtrs, 2, outPtrs, 4, kBlockSize, midi);

        for (int ch = 0; ch < outBuf.getNumChannels(); ++ch) {
            const float* rp = outBuf.getReadPointer(ch);
            for (int n = 0; n < kBlockSize; ++n) {
                const float v = rp[n];
                if (!std::isfinite(v))
                    allFinite = false;
                else
                    maxPeak = juce::jmax(maxPeak, std::abs(v));
            }
        }
    }

    const bool underrun = engine.consumeAudioUnderrun();
    std::printf("  offline-render active peak=%.6f finite=%d underrun=%d\n",
                maxPeak, (int)allFinite, (int)underrun);
    check(allFinite && maxPeak > 1e-4f && maxPeak < 10.0f && !underrun,
          "OfflineRender: built-in synth produces finite bounded non-silent audio");

    s0->setBypass(true);
    for (int blk = 0; blk < 20; ++blk) {
        juce::MidiBuffer emptyMidi;
        outBuf.clear();
        engine.processAudio(inPtrs, 2, outPtrs, 4, kBlockSize, emptyMidi);
    }

    float bypassPeak = 0.0f;
    bool bypassFinite = true;
    {
        juce::MidiBuffer emptyMidi;
        outBuf.clear();
        engine.processAudio(inPtrs, 2, outPtrs, 4, kBlockSize, emptyMidi);
        for (int ch = 0; ch < outBuf.getNumChannels(); ++ch) {
            const float* rp = outBuf.getReadPointer(ch);
            for (int n = 0; n < kBlockSize; ++n) {
                const float v = rp[n];
                if (!std::isfinite(v))
                    bypassFinite = false;
                else
                    bypassPeak = juce::jmax(bypassPeak, std::abs(v));
            }
        }
    }
    std::printf("  offline-render bypassed peak=%.6f finite=%d\n",
                bypassPeak, (int)bypassFinite);
    check(bypassFinite && bypassPeak < 1e-6f,
          "OfflineRender: bypassed slot renders silence");
}

// Solo, driven through the real processAudio.
//
// Two strips are fed steady DC from the test inputs, 0.25 into strip 0 and
// 0.125 into strip 1, so the value left on each bus says exactly which strips
// got through. Strip 2 is a group with no input of its own: it only passes on
// what its members send it.
//
// The same scenario list runs once per engine path. A MIDI OUT chain slot
// makes a strip count as a DSP candidate without touching its audio, so with
// two such strips the engine takes its parallel path, whose three summing
// loops are written separately from the sequential one.
template <typename CheckFn>
void runSoloRenderTest(CheckFn&& check) {
    constexpr int kBlockSize = 512;
    constexpr double kSampleRate = 44100.0;

    auto runOnPath = [&](const char* path, bool parallel) {
        FanfareEngine engine;
        engine.prepareToPlay(kBlockSize, kSampleRate);
        engine.setParallelProcessingEnabled(parallel);
        engine.setActiveDspHelperLimit(1);

        auto setup = [](RackSlot* s, int inputChannel) {
            s->setChainSlotMidiOut(0, -1, 1, juce::String(), juce::String());
            s->setBypass(false);
            s->setSoloed(false);
            s->setInputChannelIndex(inputChannel);
            s->setInputStereo(false);
            s->setChannelLevel(1.0f);
            s->setFohEnabled(true);
            s->setIemEnabled(true);
            s->setOutputTarget(-1);
        };
        RackSlot* s0 = engine.getSlot(0);
        RackSlot* s1 = engine.getSlot(1);
        RackSlot* s2 = engine.getSlot(2);
        setup(s0, 0);
        setup(s1, 1);
        setup(s2, -1);

        juce::AudioBuffer<float> inBuf(2, kBlockSize);
        juce::FloatVectorOperations::fill(inBuf.getWritePointer(0), 0.25f, kBlockSize);
        juce::FloatVectorOperations::fill(inBuf.getWritePointer(1), 0.125f, kBlockSize);
        juce::AudioBuffer<float> outBuf(4, kBlockSize);
        const float* inPtrs[2] = {inBuf.getReadPointer(0), inBuf.getReadPointer(1)};
        float* outPtrs[4] = {
            outBuf.getWritePointer(0), outBuf.getWritePointer(1),
            outBuf.getWritePointer(2), outBuf.getWritePointer(3)
        };

        // Mirrors the engine's rule for the strips set up here; every other strip is muted.
        auto dspCandidates = [&]() {
            const bool groupIsTarget = s0->getOutputTarget() == 2 || s1->getOutputTarget() == 2;
            int n = 0;
            for (int i = 0; i < 3; ++i) {
                RackSlot* s = engine.getSlot(i);
                const bool isTarget = (i == 2) && groupIsTarget;
                if (!isTarget && !s->isBypassed() && s->hasActivePlugins())
                    ++n;
            }
            return n;
        };

        // Two blocks, so nothing is still ramping. Reports the last FOH-L and IEM-L sample.
        auto render = [&](float& foh, float& iem) {
            juce::MidiBuffer emptyMidi;
            for (int blk = 0; blk < 2; ++blk) {
                outBuf.clear();
                engine.processAudio(inPtrs, 2, outPtrs, 4, kBlockSize, emptyMidi);
            }
            foh = outBuf.getSample(0, kBlockSize - 1);
            iem = outBuf.getSample(2, kBlockSize - 1);
        };
        auto isCut = [](RackSlot* s) { return s->isSoloCut(); };

        int parallelScenarios = 0;
        auto expectBuses = [&](const char* what, float wantFoh, float wantIem,
                               bool cut0, bool cut1, bool cut2) {
            float foh = 0.0f, iem = 0.0f;
            render(foh, iem);
            const int candidates = dspCandidates();
            if (parallel && candidates > 1)
                ++parallelScenarios;
            const bool ok = std::abs(foh - wantFoh) < 1e-4f && std::abs(iem - wantIem) < 1e-4f &&
                            isCut(s0) == cut0 && isCut(s1) == cut1 && isCut(s2) == cut2;
            std::printf("  solo %-4s %-44s FOH %.3f (want %.3f)  IEM %.3f (want %.3f)  "
                        "cut %d%d%d (want %d%d%d)  dsp %d\n",
                        path, what, foh, wantFoh, iem, wantIem,
                        (int)isCut(s0), (int)isCut(s1), (int)isCut(s2), (int)cut0, (int)cut1, (int)cut2,
                        candidates);
            check(ok, (juce::String("Solo [") + path + "]: " + what).toRawUTF8());
        };

        // Until strip 2 becomes a group below, it is just an unmuted strip with no
        // input: while a solo is active that excludes it, it is cut like any other.
        expectBuses("nothing soloed", 0.375f, 0.375f, false, false, false);
        s0->setSoloed(true);
        expectBuses("solo strip 0", 0.25f, 0.25f, false, true, true);
        s1->setSoloed(true);
        expectBuses("solo strips 0 and 1", 0.375f, 0.375f, false, false, true);
        s0->setSoloed(false);
        expectBuses("release strip 0, strip 1 stays soloed", 0.125f, 0.125f, true, false, true);
        s1->setBypass(true);
        expectBuses("mute the only soloed strip: none left", 0.25f, 0.25f, false, false, false);
        s1->setBypass(false);
        expectBuses("unmute it: the solo re-engages", 0.125f, 0.125f, true, false, true);
        s1->setSoloed(false);

        // Strip 0 now feeds group 2. Members reach IEM directly; the group reaches FOH only.
        s0->setOutputTarget(2);
        expectBuses("strip 0 into group 2, nothing soloed", 0.375f, 0.375f, false, false, false);
        s0->setSoloed(true);
        expectBuses("solo a member: its group passes it", 0.25f, 0.25f, false, true, false);
        s0->setSoloed(false);
        s2->setSoloed(true);
        expectBuses("solo the group: its members pass", 0.25f, 0.25f, false, true, false);
        s2->setSoloed(false);
        s1->setSoloed(true);
        expectBuses("solo the strip outside the group", 0.125f, 0.125f, true, false, true);
        s2->setBypass(true);
        expectBuses("same, group muted: no member leaks", 0.125f, 0.125f, true, false, false);
        s1->setSoloed(false);
        s0->setSoloed(true);
        expectBuses("solo a member of a muted group", 0.0f, 0.25f, false, true, false);
        s2->setBypass(false);
        s0->setSoloed(false);
        expectBuses("all released", 0.375f, 0.375f, false, false, false);

        if (parallel)
            check(parallelScenarios >= 10,
                  "Solo [par]: the scenarios had the two DSP candidates the parallel path needs");
    };

    runOnPath("seq", false);
    runOnPath("par", true);
}

template <typename CheckFn>
void runPhase2Tests(CheckFn&& check) {
    // Item 1: StripState canonical JSON codecs + legacy scene musette/channelMode handling
    {
        Fanfare::ChannelStripSettings src;
        src.gateEnabled = true;
        src.gateThreshold = -42.5f;
        src.eqEnabled = true;
        src.eqCurveMode = true;
        src.hpfFreq = 85.0f;
        src.lowShelfGain = 2.5f;
        src.highShelfGain = -1.5f;
        src.eqVolGain = 1.0f;
        src.eqMasterGain = -0.5f;
        src.eqBands[3] = 4.25f;
        src.compEnabled = true;
        src.compAmount = 0.72f;
        src.compMakeupDb = 5.5f;
        src.compPreset = 2;
        src.chorusEnabled = true;
        src.chorusRate = 2.3f;
        src.chorusMix = 0.45f;
        src.delayEnabled = true;
        src.delayMode = 3;
        src.delayTimeMs = 420.0f;
        src.delayFeedback = 0.48f;
        src.delayTone = 4800.0f;
        src.delayMix = 0.31f;
        src.reverbEnabled = true;
        src.reverbSize = 0.77f;
        src.reverbMix = 0.28f;
        src.irEnabled = true;
        src.irMix = 0.4f;
        src.irPath = "Hall";
        src.musetteEnabled = true;
        src.musetteCents = 14.0f;
        src.musetteMode = 2;
        src.musetteMix = 0.33f;
        src.channelMode = 2;

        juce::DynamicObject::Ptr stripObj = new juce::DynamicObject();
        Fanfare::writeStripToObject(*stripObj, src, true);
        Fanfare::ChannelStripSettings dst;
        Fanfare::readStripFromObject(juce::var(stripObj.get()), dst, true);
        check(dst.gateEnabled == src.gateEnabled &&
              std::abs(dst.gateThreshold - src.gateThreshold) < 1e-4f &&
              dst.eqCurveMode == src.eqCurveMode &&
              std::abs(dst.eqBands[3] - src.eqBands[3]) < 1e-4f &&
              std::abs(dst.compMakeupDb - src.compMakeupDb) < 1e-4f &&
              dst.compPreset == src.compPreset &&
              dst.delayMode == src.delayMode &&
              dst.irPath == src.irPath &&
              dst.musetteEnabled == src.musetteEnabled &&
              dst.musetteMode == src.musetteMode &&
              dst.channelMode == src.channelMode,
              "Item1: writeStripToObject/readStripFromObject round-trips all fields");

        Fanfare::ArpParams arpSrc{true, 134.0f, 2, 1, 0.65f, 2};
        Fanfare::HarmParams harmSrc{true, 2, 1, 1, 5};
        for (bool scenePrefixed : {false, true}) {
            juce::DynamicObject::Ptr obj = new juce::DynamicObject();
            Fanfare::writeArpToObject(*obj, arpSrc, scenePrefixed);
            Fanfare::writeHarmToObject(*obj, harmSrc, scenePrefixed);
            Fanfare::ArpParams arpDst;
            Fanfare::HarmParams harmDst;
            Fanfare::readArpFromObject(juce::var(obj.get()), arpDst, scenePrefixed);
            Fanfare::readHarmFromObject(juce::var(obj.get()), harmDst, scenePrefixed);
            check(arpDst.enabled == arpSrc.enabled &&
                  std::abs(arpDst.bpm - arpSrc.bpm) < 1e-4f &&
                  arpDst.octavesUp == arpSrc.octavesUp &&
                  arpDst.octavesDown == arpSrc.octavesDown &&
                  std::abs(arpDst.gate - arpSrc.gate) < 1e-4f &&
                  arpDst.patternIdx == arpSrc.patternIdx &&
                  harmDst.enabled == harmSrc.enabled &&
                  harmDst.octavesUp == harmSrc.octavesUp &&
                  harmDst.octavesDown == harmSrc.octavesDown &&
                  harmDst.africaMode == harmSrc.africaMode &&
                  harmDst.harmonyTargetSlot == harmSrc.harmonyTargetSlot,
                  scenePrefixed ? "Item1: scene-prefixed Arp/Harm JSON round-trip OK"
                                : "Item1: song-nested Arp/Harm JSON round-trip OK");
        }

        // Legacy scene JSON without musette/channelMode must NOT clobber live musette/channelMode;
        // newly captured scenes DO snapshot and restore musette/channelMode.
        FanfareEngine eng;
        auto* s0 = eng.getSlot(0);
        const auto baseJson = eng.exportRigToJson();
        auto legacyRig = juce::JSON::parse(baseJson);
        if (auto* scs = legacyRig.getProperty("scenes", juce::var()).getArray()) {
            if (!scs->isEmpty()) {
                if (auto* sts = scs->getReference(0).getProperty("states", juce::var()).getArray()) {
                    if (!sts->isEmpty()) {
                        if (auto* stObj = sts->getReference(0).getDynamicObject()) {
                            stObj->removeProperty("musetteEnabled");
                            stObj->removeProperty("musetteCents");
                            stObj->removeProperty("musette3Reed");
                            stObj->removeProperty("musetteMode");
                            stObj->removeProperty("musetteMix");
                            stObj->removeProperty("channelMode");
                        }
                    }
                }
            }
        }
        eng.applyRig(legacyRig);
        s0->getStrip().musetteEnabled.store(true);
        s0->getStrip().channelMode.store(2);
        eng.loadScene(0);
        check(s0->getStrip().musetteEnabled.load() == true &&
              s0->getStrip().channelMode.load() == 2,
              "Item1: legacy scene without musette/channelMode preserves live values");

        eng.saveCurrentStateToScene(0);
        s0->getStrip().musetteEnabled.store(false);
        s0->getStrip().channelMode.store(0);
        eng.loadScene(0);
        check(s0->getStrip().musetteEnabled.load() == true &&
              s0->getStrip().channelMode.load() == 2,
              "Item1: newly captured scene snapshots and restores musette/channelMode");
    }

    // Item 6: AppSettings isolated persistence, .bak creation, and corrupt-file guard
    {
        const auto tmpFile = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                 .getChildFile("fanfare_selftest_appsettings.json");
        const auto bakFile = tmpFile.getSiblingFile(tmpFile.getFileName() + ".bak");
        tmpFile.deleteFile();
        bakFile.deleteFile();

        {
            Fanfare::AppSettings s1(tmpFile);
            check(s1.setBool("flagA", true) &&
                  s1.setInt("portNum", 8123) &&
                  s1.setString("bindScope", "lan") &&
                  s1.update([](juce::DynamicObject& o) { o.setProperty("extra", "ok"); }),
                  "Item6: AppSettings writes typed values atomically");
            check(bakFile.existsAsFile(), "Item6: AppSettings writes .bak backup on update");

            Fanfare::AppSettings s2(tmpFile);
            check(s2.getBool("flagA", false) == true &&
                  s2.getInt("portNum", 0) == 8123 &&
                  s2.getString("bindScope") == "lan" &&
                  s2.getString("extra") == "ok",
                  "Item6: fresh AppSettings instance reloads persisted values");
        }

        const juce::String corruptRaw = "{not valid json";
        tmpFile.replaceWithText(corruptRaw);
        {
            Fanfare::AppSettings sCorrupt(tmpFile);
            const bool writeOk = sCorrupt.setBool("flagA", false);
            check(!writeOk && tmpFile.loadFileAsString() == corruptRaw,
                  "Item6: AppSettings refuses to clobber corrupt non-empty JSON");
        }
        tmpFile.deleteFile();
        bakFile.deleteFile();
    }

    // Item 7: WebServer bind scope (Off / Loopback), auth gating, and offline manual extraction
    {
        FanfareEngine eng;
        OpenRig::WebServer server(eng, nullptr);

        check(server.startServer(0, OpenRig::WebServer::BindScope::Off) && !server.isRunning(),
              "Item7: BindScope::Off keeps server stopped");

        const int testPort = 18924;
        const bool startedLoopback =
            server.startServer(testPort, OpenRig::WebServer::BindScope::Loopback);
        check(startedLoopback && server.isRunning() &&
              server.getBindScope() == OpenRig::WebServer::BindScope::Loopback,
              "Item7: BindScope::Loopback starts server cleanly");

        int authStatus = 0;
        juce::String authBody;
        if (auto stream = juce::URL("http://127.0.0.1:" + juce::String(testPort) +
                                    "/api/status?token=" + server.getSessionToken())
                              .createInputStream(juce::URL::InputStreamOptions(
                                                     juce::URL::ParameterHandling::inAddress)
                                                     .withConnectionTimeoutMs(2000)
                                                     .withStatusCode(&authStatus))) {
            authBody = stream->readEntireStreamAsString();
        }
        const auto parsedStatus = juce::JSON::parse(authBody);
        check(authStatus == 200 && parsedStatus.isObject() &&
              (bool)parsedStatus.getProperty("ok", false),
              "Item7: authenticated GET /api/status returns 200 JSON over loopback");

        int unauthStatus = 0;
        (void)juce::URL("http://127.0.0.1:" + juce::String(testPort) + "/api/status")
            .createInputStream(juce::URL::InputStreamOptions(
                                   juce::URL::ParameterHandling::inAddress)
                                   .withConnectionTimeoutMs(2000)
                                   .withStatusCode(&unauthStatus));
        check(unauthStatus == 401, "Item7: unauthenticated GET /api/status returns 401");

        server.stopServer();
        check(!server.isRunning(), "Item7: WebServer stopServer shuts down cleanly");

        const juce::File manualFile = Fanfare::ensureOfflineManualExtracted();
        const juce::File cssFile = manualFile.getParentDirectory()
                                       .getChildFile("assets-readonly")
                                       .getChildFile("css")
                                       .getChildFile("main.css");
        check(manualFile.existsAsFile() && manualFile.getSize() > 1000 &&
              cssFile.existsAsFile(),
              "Item7: offline manual extracts without running web server");
    }
}

template <typename CheckFn>
void runPhase3Tests(CheckFn&& check) {
    // Items 2 & 7: IWebHost decoupling, dispatchApiPost table, and plugin mirror unregistration
    {
        struct MockWebHost final : public OpenRig::IWebHost {
            int lastRecalledScene = -1;
            juce::File lastLoadedRig;
            int lastLoadedSetlistIdx = -1;
            double cpuUsage = 17.5;
            int underruns = 3;
            bool thermalWarn = false;
            int cpuTempC = 64;
            juce::String thermalBadge = "THERMAL";

            void recallSnapshot(int sceneIdx) override { lastRecalledScene = sceneIdx; }
            void loadRigFromFile(const juce::File& file, int targetSetlistIndex = -1) override {
                lastLoadedRig = file;
                lastLoadedSetlistIdx = targetSetlistIndex;
            }
            double getCpuUsage() override { return cpuUsage; }
            int getAudioUnderruns() const override { return underruns; }
            bool isThermalWarningActive() const override { return thermalWarn; }
            int getCpuTemperatureCelsius() const override { return cpuTempC; }
            juce::String getThermalBadgeText() const override { return thermalBadge; }
        };

        FanfareEngine eng;
        MockWebHost host;
        OpenRig::WebServer server(eng, &host);

        const auto unknownRes = juce::JSON::parse(
            server.dispatchApiPost("/api/does/not/exist", juce::var()));
        check(unknownRes.isObject() &&
              !(bool)unknownRes.getProperty("ok", true) &&
              unknownRes.getProperty("error", "").toString() == "endpoint not found",
              "Phase3: unknown POST route returns endpoint not found");

        const auto panicRes = juce::JSON::parse(
            server.dispatchApiPost("/api/panic", juce::var()));
        check(panicRes.isObject() && (bool)panicRes.getProperty("ok", false),
              "Phase3: POST /api/panic dispatches cleanly via command table");

        juce::DynamicObject::Ptr badScenePayload = new juce::DynamicObject();
        badScenePayload->setProperty("index", 99999);
        const auto badSceneRes = juce::JSON::parse(
            server.dispatchApiPost("/api/scenes/select",
                                   juce::var(badScenePayload.get())));
        check(badSceneRes.isObject() &&
              !(bool)badSceneRes.getProperty("ok", true),
              "Phase3: POST /api/scenes/select validates bounds via command table");

        void* const handleA = reinterpret_cast<void*>(static_cast<uintptr_t>(0x1234));
        void* const handleB = reinterpret_cast<void*>(static_cast<uintptr_t>(0x9999));
        server.registerPluginMirrorSource(nullptr, handleA, "TestPlugin");
        check(server.hasPluginMirrorTarget(),
              "Phase3: registerPluginMirrorSource registers active target");

        server.unregisterPluginMirrorSource(nullptr, handleB);
        check(server.hasPluginMirrorTarget(),
              "Phase3: unregisterPluginMirrorSource ignores mismatched window handle");

        server.unregisterPluginMirrorSource(nullptr, handleA);
        check(!server.hasPluginMirrorTarget(),
              "Phase3: unregisterPluginMirrorSource clears matching window handle");
    }

    // Item 2: CpuTopology & GlitchTelemetry extracted from MainComponent
    {
        check(Fanfare::countBitsInMask(0b10110ULL) == 3,
              "Phase3: countBitsInMask counts set bits accurately");
        const auto topo = Fanfare::queryCpuTopology();
#ifdef _WIN32
        check(topo.sysMask != 0 && !topo.physicalCoreMasks.empty(),
              "Phase3: queryCpuTopology detects Windows processor masks");
#else
        (void)topo;
        check(true, "Phase3: queryCpuTopology compiles cleanly off-Windows");
#endif

        Fanfare::GlitchTelemetry telemetry;
        const juce::int64 t0 = juce::Time::getHighResolutionTicks();
        const juce::int64 normalStep =
            juce::Time::secondsToHighResolutionTicks(0.0029);
        const juce::int64 glitchStep =
            juce::Time::secondsToHighResolutionTicks(0.050);
        const juce::int64 sleepStep =
            juce::Time::secondsToHighResolutionTicks(6.0);

        telemetry.recordCallbackArrival(t0, 128, 44100.0, false, 0);
        telemetry.recordCallbackDurationMs(1.1, 2.9);
        telemetry.recordCallbackArrival(t0 + normalStep, 128, 44100.0, false, 0);
        telemetry.recordCallbackDurationMs(1.2, 2.9);
        check(telemetry.getAudioUnderruns() == 0,
              "Phase3: normal callback interval records zero underruns");

        const juce::int64 tGlitch = t0 + normalStep + glitchStep;
        telemetry.recordCallbackArrival(tGlitch, 128, 44100.0, false, 0);
        double actual = 0.0, expected = 0.0, duration = 0.0;
        const bool hadPending = telemetry.consumePendingGlitch(actual, expected, duration);
        check(telemetry.getAudioUnderruns() == 1 && hadPending &&
              actual >= 45.0 && expected > 2.0 && duration > 1.0,
              "Phase3: stalled callback increments underrun count and captures pending glitch");

        int late = 0, heavy = 0;
        double maxInt = 0.0, maxDur = 0.0;
        const bool hadJitter = telemetry.drainJitterStats(late, heavy, maxInt, maxDur);
        check(hadJitter && late == 1 && heavy == 0 && maxInt >= 45.0,
              "Phase3: drainJitterStats returns late callback count and max interval");

        // Multi-second OS sleep/hibernate gap (>5000ms with <500ms callback duration) must not increment underruns
        telemetry.recordCallbackArrival(tGlitch + sleepStep, 128, 44100.0, false, 0);
        check(telemetry.getAudioUnderruns() == 1,
              "Phase3: sleep/suspend timestamp gap suppresses fake underrun");

        const auto tmpLog = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("fanfare_selftest_glitch_log.txt");
        tmpLog.deleteFile();
        telemetry.logAudioGlitch(50.0, 2.9, 1.2, "CPU: 12%", "RAM: 500MB", "OK");
        telemetry.logAudioNanSpike(1, 42, 0.0f);
        telemetry.flushGlitchLog(tmpLog);
        const juce::String logText = tmpLog.loadFileAsString();
        check(tmpLog.existsAsFile() &&
              logText.contains("[AUDIO UNDERRUN GLITCH]") &&
              logText.contains("[SAMPLE CORRUPTION / NAN SPIKE]"),
              "Phase3: GlitchTelemetry batches and flushes glitch + NaN entries to disk");
        telemetry.flushGlitchLog(tmpLog);
        check(tmpLog.loadFileAsString() == logText,
              "Phase3: second flushGlitchLog is a no-op once buffer is drained");
        tmpLog.deleteFile();
    }

    // MacPhase2: AU identifier handling, bundle-aware exists check, and safe Windows -> macOS VST3 remapping
    {
        check(FanfareConstants::isAudioUnitIdentifier("AudioUnit:Synths/aumu,NiK8,NiMa"),
              "MacPhase2: recognizes AudioUnit identifier");
        check(!FanfareConstants::isAudioUnitIdentifier("/Library/Audio/Plug-Ins/VST3/Kontakt 8.vst3"),
              "MacPhase2: does not confuse VST3 path with AudioUnit identifier");
        check(FanfareConstants::pluginExistsOnDisk("AudioUnit:Synths/aumu,NiK8,NiMa"),
              "MacPhase2: AudioUnit identifier passes pluginExistsOnDisk");

        const auto tmpBundle = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("FanfareTestPlugin.vst3");
        tmpBundle.deleteRecursively();
        tmpBundle.createDirectory();
        check(FanfareConstants::pluginExistsOnDisk(tmpBundle.getFullPathName()),
              "MacPhase2: directory-bundle .vst3 passes pluginExistsOnDisk");
        tmpBundle.deleteRecursively();

        FanfareEngine eng;
        check(eng.normalizePath("AudioUnit:Synths/aumu,NiK8,NiMa") == "AudioUnit:Synths/aumu,NiK8,NiMa",
              "MacPhase2: normalizePath preserves AudioUnit identifier case");

        const std::vector<FanfareEngine::PluginInfo> macInstalled = {
            {"Kontakt 8", "/Library/Audio/Plug-Ins/VST3/Kontakt 8.vst3"},
            {"JUNO-106", "/Library/Audio/Plug-Ins/VST3/Roland/JUNO-106.vst3"},
            {"UVIWorkstation", "/Library/Audio/Plug-Ins/VST3/UVIWorkstation.vst3"},
            {"Super 8 (AU)", "AudioUnit:Synths/aumu,NiS8,NiMa"},
            {"DupA", "/Library/Audio/Plug-Ins/VST3/A/Dup.vst3"},
            {"DupB", "/Library/Audio/Plug-Ins/VST3/B/Dup.vst3"},
        };

        // The Windows root below is deliberately not a real install folder: the
        // remap runs on paths that must not already exist on the build machine.
        check(FanfareEngine::resolveWindowsVst3PathFromList(
                  "D:\\VST3Library\\Kontakt 8.vst3", macInstalled) ==
                  "/Library/Audio/Plug-Ins/VST3/Kontakt 8.vst3",
              "MacPhase2: remaps exact Windows VST3 filename to macOS VST3");
        check(FanfareEngine::resolveWindowsVst3PathFromList(
                  "D:\\VST3Library\\Roland\\JUNO-106\\JUNO-106(VST3 64bit).vst3", macInstalled) ==
                  "/Library/Audio/Plug-Ins/VST3/Roland/JUNO-106.vst3",
              "MacPhase2: remaps (VST3 64bit) suffixed Windows VST3 to macOS VST3");
        check(FanfareEngine::resolveWindowsVst3PathFromList(
                  "D:\\VST3Library\\UVIWorkstation.vst3\\Contents\\x86_64-win\\UVIWorkstation.vst3", macInstalled) ==
                  "/Library/Audio/Plug-Ins/VST3/UVIWorkstation.vst3",
              "MacPhase2: unwraps Windows VST3 inner Contents/x86_64-win path");
        check(FanfareEngine::resolveWindowsVst3PathFromList(
                  "D:\\VST3Library\\Super 8.vst3", macInstalled) ==
                  "D:\\VST3Library\\Super 8.vst3",
              "MacPhase2: never remaps Windows VST3 path to an AudioUnit identifier");
        check(FanfareEngine::resolveWindowsVst3PathFromList(
                  "D:\\VST3Library\\Dup.vst3", macInstalled) ==
                  "D:\\VST3Library\\Dup.vst3",
              "MacPhase2: refuses ambiguous multiple-match VST3 remapping");
    }

    // PluginHosts: VST2 / CLAP identifiers, format routing, existence checks and
    // rig persistence. These run without any plugin installed.
    {
        // --- identifier parsing ---
        const auto clapParts = FanfareConstants::splitPluginIdentifier(
            "C:\\Program Files\\Common Files\\CLAP\\u-he.clap#com.u-he.Diva");
        check(clapParts.file == "C:\\Program Files\\Common Files\\CLAP\\u-he.clap" &&
                  clapParts.id == "com.u-he.Diva",
              "PluginHosts: splits a CLAP 'path#pluginId' identifier");

        const auto vst2Parts = FanfareConstants::splitPluginIdentifier(
            "C:\\Program Files\\VstPlugins\\WaveShell1-VST 14.0.dll#4e0a1b2c");
        check(vst2Parts.file.endsWithIgnoreCase(".dll") && vst2Parts.id == "4e0a1b2c",
              "PluginHosts: splits a VST2 shell 'path#uniqueId' identifier");

        const auto plainParts =
            FanfareConstants::splitPluginIdentifier("/Library/Audio/Plug-Ins/VST3/Kontakt 8.vst3");
        check(plainParts.file == "/Library/Audio/Plug-Ins/VST3/Kontakt 8.vst3" &&
                  plainParts.id.isEmpty(),
              "PluginHosts: plain plugin paths have no sub-plugin id");

        check(FanfareConstants::pluginFileFromIdentifier("AudioUnit:Synths/aumu,NiK8,NiMa") ==
                  "AudioUnit:Synths/aumu,NiK8,NiMa",
              "PluginHosts: AudioUnit identifiers survive identifier normalization");

        // --- format detection ---
        check(FanfareConstants::isClapPluginFile("C:/Plugins/u-he.clap#com.u-he.Diva") &&
                  !FanfareConstants::isClapPluginFile("C:/Plugins/Foo.vst"),
              "PluginHosts: .clap detection ignores the sub-plugin suffix");

        check(FanfareConstants::isVst2PluginFile("C:/VST/WaveShell1.dll#4e0a1b2c") &&
                  FanfareConstants::isVst2PluginFile("/Library/Audio/Plug-Ins/VST/Foo.vst") &&
                  !FanfareConstants::isVst2PluginFile("C:/VST3/Foo.vst3#uid"),
              "PluginHosts: VST2 detection covers .dll / .vst and skips .vst3");

        check(FanfareConstants::pluginFormatTag("C:/Plugins/u-he.clap#com.u-he.Diva") == "(CLAP)" &&
                  FanfareConstants::pluginFormatTag("C:/VST/WaveShell1.dll#4e0a1b2c") == "(VST2)" &&
                  FanfareConstants::pluginFormatTag("C:/VST3/Foo.vst3") == "(VST3)" &&
                  FanfareConstants::pluginFormatTag("AudioUnit:Synths/aumu,NiK8,NiMa") == "(AU)" &&
                  FanfareConstants::pluginFormatTag("http://example.com/lv2/foo") == "(LV2)",
              "PluginHosts: display tags mirror the existing AU / LV2 / VST3 conventions");

        // --- pluginExistsOnDisk with a sub-plugin id ---
        const auto tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory);
        const auto tempClap = tempDir.getChildFile("FanfareSelftestHost.clap");
        const auto tempDll = tempDir.getChildFile("FanfareSelftestHost.dll");
        tempClap.deleteRecursively();
        tempDll.deleteFile();

        tempClap.createDirectory(); // macOS-style .clap bundle
        tempDll.replaceWithText("stub");

        check(FanfareConstants::pluginExistsOnDisk(tempClap.getFullPathName() + "#com.vendor.plugin"),
              "PluginHosts: .clap bundle with '#pluginId' exists on disk");
        check(FanfareConstants::pluginExistsOnDisk(tempDll.getFullPathName() + "#4e0a1b2c"),
              "PluginHosts: VST2 dll with '#uniqueId' exists on disk");
        check(!FanfareConstants::pluginExistsOnDisk(
                  tempDir.getChildFile("FanfareSelftestMissing.dll").getFullPathName() + "#4e0a1b2c"),
              "PluginHosts: missing VST2 dll with '#uniqueId' is reported missing");

        tempClap.deleteRecursively();
        tempDll.deleteFile();

        // --- format routing ---
        FanfareEngine eng;
        if (auto* clapFormat = eng.findFormatForPath("C:/Plugins/u-he.clap#com.u-he.Diva"))
            check(clapFormat->getName() == "CLAP",
                  "PluginHosts: findFormatForPath routes a CLAP identifier to the CLAP format");
        else
            check(false, "PluginHosts: findFormatForPath returns a format for a CLAP identifier");

        if (auto* vst2Format = eng.findFormatForPath("C:/VST/WaveShell1.dll#4e0a1b2c"))
            check(vst2Format->getName() == "VST",
                  "PluginHosts: findFormatForPath routes a VST2 shell identifier to the VST format");
        else
            check(false, "PluginHosts: findFormatForPath returns a format for a VST2 identifier");

        if (auto* vst3Format = eng.findFormatForPath("C:/VST3/Foo.vst3"))
            check(vst3Format->getName() == "VST3",
                  "PluginHosts: findFormatForPath still routes .vst3 to VST3");
        else
            check(false, "PluginHosts: findFormatForPath returns a format for a .vst3 path");

        // --- rig / strip persistence of "#id" identifiers ---
        Fanfare::SongSlot hostSlot;
        hostSlot.name = "HostSlot";

        Fanfare::PluginState clapPlugin;
        clapPlugin.name = "Diva (CLAP)";
        clapPlugin.path = "C:\\Program Files\\Common Files\\CLAP\\u-he.clap#com.u-he.Diva";
        clapPlugin.stateBase64 = "AAAA";
        clapPlugin.uid = 4242;
        hostSlot.chain.push_back(clapPlugin);

        Fanfare::PluginState vst2Plugin;
        vst2Plugin.name = "WaveShell (VST2)";
        vst2Plugin.path = "C:\\Program Files\\VstPlugins\\WaveShell1-VST 14.0.dll#4e0a1b2c";
        hostSlot.chain.push_back(vst2Plugin);

        const auto hostStripJson = Fanfare::RigSerializer::serializeStrip(hostSlot);
        const auto tempStripHost = tempDir.getChildFile("fanfare_selftest_pluginhosts_strip.json");
        tempStripHost.deleteFile();
        tempStripHost.replaceWithText(hostStripJson);

        Fanfare::SongSlot reloadedHost;
        const bool hostStripOk =
            Fanfare::RigSerializer::readStripFromFile(tempStripHost, reloadedHost);
        tempStripHost.deleteFile();

        check(hostStripOk && reloadedHost.chain.size() == 2 &&
                  reloadedHost.chain[0].path == clapPlugin.path &&
                  reloadedHost.chain[0].uid == 4242 &&
                  reloadedHost.chain[0].stateBase64 == "AAAA" &&
                  reloadedHost.chain[1].path == vst2Plugin.path,
              "PluginHosts: strip round-trip preserves CLAP and VST2 '#id' identifiers");

        Fanfare::Song hostSong;
        hostSong.name = "HostSong";
        hostSong.slots.push_back(hostSlot);

        Fanfare::Song parsedHostSong;
        const bool hostSongOk = Fanfare::RigSerializer::varToSong(
            juce::JSON::parse(Fanfare::RigSerializer::serializeSong(hostSong)), parsedHostSong);

        check(hostSongOk && !parsedHostSong.slots.empty() &&
                  parsedHostSong.slots[0].chain.size() == 2 &&
                  parsedHostSong.slots[0].chain[0].path == clapPlugin.path &&
                  parsedHostSong.slots[0].chain[1].path == vst2Plugin.path,
              "PluginHosts: rig round-trip preserves CLAP and VST2 '#id' identifiers");
    }
}

template <typename CheckFn>
void runEvaluationRegressionTests(CheckFn&& check) {
    // M6.1: PedalboardProcessor state serialization round-trip
    {
        Fanfare::PedalboardProcessor pb;
        pb.prepareToPlay(48000.0, 512);
        pb.enabled.store(true);
        pb.setCurrentPresetName("EvalTestBoard");
        pb.setPedalNativeFx(0, Fanfare::PedalboardProcessor::NativeFxType::TubeDrive);
        pb.setPedalEnabled(0, true);
        pb.setPedalParallel(0, true);
        pb.setPedalMix(0, 0.37f);
        pb.setPedalNativeFx(1, Fanfare::PedalboardProcessor::NativeFxType::DynCabIr);
        pb.setPedalIrPath(1, "builtin://warm_cab_2x12");

        const auto st = pb.getState();
        auto* pedalsArr = st.getProperty("pedals", juce::var()).getArray();
        bool p0Ok = false, p1Ok = false;
        if (pedalsArr != nullptr && pedalsArr->size() >= 2) {
            const auto& p0 = pedalsArr->getReference(0);
            const auto& p1 = pedalsArr->getReference(1);
            p0Ok = p0.getProperty("nativeId", "").toString() == "native:tube_drive" &&
                   (bool)p0.getProperty("enabled", false) &&
                   (bool)p0.getProperty("parallel", false) &&
                   std::abs((double)p0.getProperty("mix", 0.0) - 0.37) < 1e-3;
            p1Ok = p1.getProperty("nativeId", "").toString() == "native:dyn_cab_ir" &&
                   p1.getProperty("irPath", "").toString() == "builtin://warm_cab_2x12";
        }
        check(st.getProperty("presetName", "").toString() == "EvalTestBoard" &&
                  (bool)st.getProperty("enabled", false) && p0Ok && p1Ok,
              "Eval-M6: PedalboardProcessor getState() serializes native pedals, mix, parallel & IR path");
    }

    // M6.2: LushReverb NaN resilience
    {
        FanfareDSP::LushReverb rev;
        rev.prepare(48000.0);
        std::vector<float> bufL(256, 0.0f), bufR(256, 0.0f);
        bufL[0] = std::numeric_limits<float>::quiet_NaN();
        bufR[0] = std::numeric_limits<float>::quiet_NaN();
        bufL[1] = 0.5f;
        bufR[1] = -0.5f;
        rev.processStereo(bufL.data(), bufR.data(), 256, FanfareDSP::LushReverb::Hall, 0.7f, 0.4f, 0.5f, 0.5f);

        std::fill(bufL.begin(), bufL.end(), 0.25f);
        std::fill(bufR.begin(), bufR.end(), 0.25f);
        rev.processStereo(bufL.data(), bufR.data(), 256, FanfareDSP::LushReverb::Hall, 0.7f, 0.4f, 0.5f, 0.5f);
        bool allFinite = true;
        for (int i = 0; i < 256; ++i) {
            if (!std::isfinite(bufL[(size_t)i]) || !std::isfinite(bufR[(size_t)i])) {
                allFinite = false;
                break;
            }
        }
        check(allFinite, "Eval-D21: LushReverb recovers to finite output after NaN input");
    }

    // M6.3: FanfareEngine::applyRig resets slots on short or absent channels array
    {
        FanfareEngine eng;
        eng.prepareToPlay(512, 48000.0);
        if (auto* s3 = eng.getSlot(3)) {
            s3->setName("DirtySlot");
            s3->setBypass(false);
            s3->setChannelLevel(0.95f);
        }

        // Short channels array (only 1 slot)
        auto* shortRig = new juce::DynamicObject();
        juce::Array<juce::var> chans;
        auto* c0 = new juce::DynamicObject();
        c0->setProperty("name", "Lead");
        chans.add(juce::var(c0));
        shortRig->setProperty("channels", chans);
        eng.applyRig(juce::var(shortRig));

        const bool trailingReset = eng.getSlot(3) != nullptr &&
                                   eng.getSlot(3)->getName() == "Slot 4" &&
                                   eng.getSlot(3)->isBypassed();
        check(trailingReset, "Eval-D5: applyRig resets trailing slots when channels array is short");

        // Absent channels key
        auto* emptyRig = new juce::DynamicObject();
        eng.applyRig(juce::var(emptyRig));
        const bool slot0Reset = eng.getSlot(0) != nullptr &&
                                eng.getSlot(0)->getName() == "Slot 1" &&
                                eng.getSlot(0)->isBypassed();
        check(slot0Reset, "Eval-D5: applyRig resets all slots when channels key is absent");
    }

    // M6.4: FmSynthProcessor::prepare(0.0, 512) clamps sample rate safely
    {
        FmSynthProcessor fm;
        fm.prepare(0.0, 512);
        juce::AudioBuffer<float> buf(2, 512);
        buf.clear();
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 10);
        fm.processBlock(buf, midi);
        bool finiteOk = true;
        for (int ch = 0; ch < 2; ++ch) {
            const float* p = buf.getReadPointer(ch);
            for (int i = 0; i < 512; ++i) {
                if (!std::isfinite(p[i])) {
                    finiteOk = false;
                    break;
                }
            }
        }
        check(finiteOk, "Eval-D20/D3: FmSynthProcessor::prepare(0.0) clamps rate and renders finite sub-block audio");
    }

    // ControllerTemplateLibrary: embedded count, non-CC filtering, fullName, CK88 drawbar row
    {
        const auto& templates = Fanfare::ControllerTemplateLibrary::all();
        check(templates.size() >= 75, "Templates: all 75 CC-carrying embedded controller templates load");
        bool foundCk = false;
        bool nordNoDup = false;
        bool padGridNoZeroCc = true;
        for (const auto& t : templates) {
            if (t.id == "yamaha-ck61-ck73-ck88") {
                foundCk = t.hasDrawbarRow &&
                          t.drawbars9 == std::array<int, 9>{{77, 78, 79, 80, 81, 82, 83, 85, 86}};
            }
            if (t.id == "nord-stage-3") {
                nordNoDup = (t.fullName() == "Nord Stage 3");
            }
            if (t.id == "akai-apc-mini-mk2") {
                for (const auto& c : t.controls) {
                    if (c.cc == 0)
                        padGridNoZeroCc = false;
                }
            }
        }
        check(foundCk, "Templates: Yamaha CK61/73/88 drawbar row matches 77-83,85-86");
        check(nordNoDup, "Templates: fullName avoids doubled manufacturer prefix");
        check(padGridNoZeroCc, "Templates: note-only controls are not imported as CC 0");
    }

    // AudioSettingsXml: a CoreAudio input device with no active channels is not reopened
    {
        auto setupXml = [](const char* inChans, const char* deviceType = "CoreAudio") {
            juce::XmlElement xml("DEVICESETUP");
            xml.setAttribute("deviceType", deviceType);
            xml.setAttribute("audioOutputDeviceName", "Roland Digital Piano");
            xml.setAttribute("audioInputDeviceName", "Roland Digital Piano");
            if (inChans != nullptr)
                xml.setAttribute("audioDeviceInChans", inChans);
            return xml;
        };

        auto noChannels = setupXml("0");
        Fanfare::AudioSettingsXml::dropInputDeviceWithoutChannels(noChannels);
        check(!noChannels.hasAttribute("audioInputDeviceName") &&
                  noChannels.getStringAttribute("audioOutputDeviceName") == "Roland Digital Piano",
              "AudioSettingsXml: input with zero channels is dropped, output kept");

        auto defaultChannels = setupXml(nullptr);
        Fanfare::AudioSettingsXml::dropInputDeviceWithoutChannels(defaultChannels);
        check(!defaultChannels.hasAttribute("audioInputDeviceName"),
              "AudioSettingsXml: input with no saved channel list is dropped");

        auto activeChannels = setupXml("11");
        Fanfare::AudioSettingsXml::dropInputDeviceWithoutChannels(activeChannels);
        check(activeChannels.getStringAttribute("audioInputDeviceName") == "Roland Digital Piano",
              "AudioSettingsXml: input with active channels is kept");

        auto asioNoChannels = setupXml("0", "ASIO");
        Fanfare::AudioSettingsXml::dropInputDeviceWithoutChannels(asioNoChannels);
        check(asioNoChannels.getStringAttribute("audioInputDeviceName") == "Roland Digital Piano",
              "AudioSettingsXml: non-CoreAudio setups are left alone");
    }

    // LiveMidiMonitorState + StageKeyboardDock range programming
    {
        Fanfare::LiveMidiMonitorState mon;
        mon.handleMessage(juce::MidiMessage::noteOn(1, 36, (juce::uint8)100));
        mon.handleMessage(juce::MidiMessage::noteOn(1, 96, (juce::uint8)90));
        mon.handleMessage(juce::MidiMessage::controllerEvent(1, 1, 77));
        mon.handleMessage(juce::MidiMessage::controllerEvent(1, 64, 127));
        mon.handleMessage(juce::MidiMessage::pitchWheel(1, 12000));

        uint64_t lo = 0, hi = 0;
        int pb = 0, mw = 0;
        bool sus = false;
        mon.getSnapshot(lo, hi, pb, mw, sus);
        check(mon.isNoteActive(36) && mon.isNoteActive(96) && !mon.isNoteActive(60) &&
                  mw == 77 && sus && pb == 12000,
              "StageKeyboard: LiveMidiMonitorState tracks low/high notes, PB, MW, and Sustain");

        mon.handleMessage(juce::MidiMessage::noteOff(1, 36));
        check(!mon.isNoteActive(36) && mon.isNoteActive(96),
              "StageKeyboard: noteOff clears individual note without affecting held notes");

        mon.handleMessage(juce::MidiMessage::controllerEvent(1, 123, 0));
        check(!mon.isNoteActive(96),
              "StageKeyboard: CC 123 All Notes Off clears all held notes");

        FanfareEngine eng;
        if (auto* slot = eng.getSlot(1))
            slot->setChainSlotSynth(0, true);
        Fanfare::StageKeyboardDock::Callbacks cbs;
        Fanfare::StageKeyboardDock dock(eng, mon, std::move(cbs));
        check(Fanfare::StageKeyboardDock::kMinNote == 0 &&
                  Fanfare::StageKeyboardDock::kMaxNote == 127,
              "StageKeyboard: exposes full 128-MIDI-note (C-1..G9) keybed range");
        dock.setBounds(0, 0, 1700, Fanfare::StageKeyboardDock::kExpandedHeight);
        dock.setTargetSlotIndex(1);
        dock.setActiveLayer(0);
        dock.armRangeLearn();
        check(dock.isLearning(), "StageKeyboard: armRangeLearn enters MIDI learn mode");
        dock.handleMidiNote(36);
        check(dock.isLearning(), "StageKeyboard: first learned key keeps learner armed for high key");
        dock.handleMidiNote(84);
        auto* slot = eng.getSlot(1);
        check(!dock.isLearning() && slot != nullptr &&
                  slot->getChainSlotSettings(0).lowNote.load() == 36 &&
                  slot->getChainSlotSettings(0).highNote.load() == 84 &&
                  slot->getLowNote() == 36 && slot->getHighNote() == 84,
              "StageKeyboard: two-key learn programs layer 1 and syncs overall strip range");

        // Extended keyswitch + upper octave range learn across 128 notes
        dock.armRangeLearn();
        dock.handleMidiNote(12);  // C0 keyswitch
        dock.handleMidiNote(115); // G8 high note
        check(!dock.isLearning() && slot != nullptr &&
                  slot->getChainSlotSettings(0).lowNote.load() == 12 &&
                  slot->getChainSlotSettings(0).highNote.load() == 115 &&
                  slot->getLowNote() == 12 && slot->getHighNote() == 115,
              "StageKeyboard: extended low/high range learn (C0..G8) programs layer and strip");

        // Interop with non-modal NoteRangeComponent
        if (slot != nullptr) {
            NoteRangeComponent nr(*slot, {}, &mon, 0);
            int syncedLayer = -1;
            nr.onActiveSocketChanged = [&](int sock) {
                syncedLayer = sock;
                dock.setActiveLayer(sock);
            };
            check(nr.isLearning() && nr.getActiveSocket() == 0,
                  "NoteRange+StageKeyboard: NoteRangeComponent starts armed on active socket 0");
            nr.handleMidiNote(48);
            nr.handleMidiNote(72);
            check(!nr.isLearning() &&
                      slot->getChainSlotSettings(0).lowNote.load() == 48 &&
                      slot->getChainSlotSettings(0).highNote.load() == 72,
                  "NoteRange+StageKeyboard: two-key learn updates socket 0 and disarms");
            nr.setActiveSocket(1, true);
            if (nr.onActiveSocketChanged)
                nr.onActiveSocketChanged(nr.getActiveSocket());
            check(syncedLayer == 1 && dock.getActiveLayer() == 1,
                  "NoteRange+StageKeyboard: active socket syncs to StageKeyboardDock layer");

            // Sampler pad drag payload + StageKeyboard drop assignment + split-strip note gate
            const auto payloadVar = Fanfare::SamplerPadDragPayload::toVar(1, 2, "snare.wav");
            Fanfare::SamplerPadDragPayload parsedPayload;
            Fanfare::SamplerPadDragPayload bogusPayload;
            check(Fanfare::SamplerPadDragPayload::fromVar(payloadVar, parsedPayload) &&
                      parsedPayload.slotIndex == 1 && parsedPayload.padIndex == 2 &&
                      parsedPayload.sampleName == "snare.wav" &&
                      !Fanfare::SamplerPadDragPayload::fromVar(juce::var("not_a_pad"), bogusPayload),
                  "SamplerDrag: payload serializes/deserializes and rejects non-pad drags");

            int editedSlot = -1;
            int editedPad = -1;
            Fanfare::StageKeyboardDock::Callbacks samplerCbs;
            samplerCbs.onSamplerEdited = [&](int sIdx, int pIdx) {
                editedSlot = sIdx;
                editedPad = pIdx;
            };
            Fanfare::StageKeyboardDock samplerDock(eng, mon, std::move(samplerCbs));
            samplerDock.setBounds(0, 0, 1700, Fanfare::StageKeyboardDock::kExpandedHeight);

            const juce::File tmpWav = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                          .getChildFile("fanfare_sampler_drag_test.wav");
            tmpWav.deleteFile();
            {
                juce::WavAudioFormat wavFmt;
                if (auto out = tmpWav.createOutputStream()) {
                    std::unique_ptr<juce::AudioFormatWriter> writer(
                        wavFmt.createWriterFor(out.release(), 44100.0, 1, 16, {}, 0));
                    if (writer != nullptr) {
                        juce::AudioBuffer<float> silence(1, 64);
                        silence.clear();
                        writer->writeFromAudioSampleBuffer(silence, 0, 64);
                    }
                }
            }

            {
                auto padCfg = slot->getSampler().getSlotConfig(2);
                padCfg.wavPath = tmpWav.getFullPathName();
                slot->getSampler().setSlotConfig(2, padCfg);
            }

            const bool singleOk = samplerDock.assignSamplerPadToNote(1, 2, 24, false);
            const auto singleCfg = slot->getSampler().getSlotConfig(2);
            check(singleOk && editedSlot == 1 && editedPad == 2 &&
                      slot->getSampler().enabled.load() &&
                      singleCfg.keyLow == 24 && singleCfg.keyHigh == 24 && singleCfg.rootNote == 24,
                  "SamplerDrag: single drop assigns keyLow=keyHigh=rootNote and enables sampler");

            // Layer 1 split to 60..96 while pad 2 lives at C1 (24)
            slot->getChainSlotSettings(0).lowNote.store(60);
            slot->getChainSlotSettings(0).highNote.store(96);
            slot->syncStripNoteRangeFromLayers();
            check(slot->getSampler().hasActivePadForNote(24) &&
                      slot->isNoteInRange(24) &&
                      !slot->isNoteInRange(30) &&
                      slot->isNoteInRange(64),
                  "SamplerDrag: active sampler pad bypasses split-layer block on assigned key");

            const bool extendOk = samplerDock.assignSamplerPadToNote(1, 2, 36, true);
            const auto extCfg = slot->getSampler().getSlotConfig(2);
            check(extendOk && extCfg.keyLow == 24 && extCfg.keyHigh == 36 &&
                      slot->isNoteInRange(30),
                  "SamplerDrag: Shift+drop extends pad key range and updates note gate");

            {
                auto padCfg = slot->getSampler().getSlotConfig(2);
                padCfg.wavPath.clear();
                slot->getSampler().setSlotConfig(2, padCfg);
            }
            tmpWav.deleteFile();

            // 4-Layer parity (chainIndex == 3) across RackSlot, NoteRangeComponent, and StageKeyboardDock
            check(RackSlot::kMaxChainSlots == 4 &&
                      NoteRangeComponent::kNumSockets == 4 &&
                      Fanfare::StageKeyboardDock::kNumLayers == 4,
                  "FourLayerParity: RackSlot, NoteRangeComponent, and StageKeyboardDock expose 4 layers");

            slot->setChainSlotSynth(3, true);
            const bool layer4SynthOk = slot->isChainSlotSynth(3) &&
                                       (&slot->getSynth(3) != &slot->getSynth(2));
            slot->setChainSlotSynth(3, false);
            slot->setChainSlotEp(3, true);
            const bool layer4EpOk = slot->isChainSlotEp(3) &&
                                    (&slot->getEpPiano(3) != &slot->getEpPiano(2));
            check(layer4SynthOk && layer4EpOk,
                  "FourLayerParity: built-in synth and EP engines instantiate distinct slot-4 processors");

            slot->getSampler().enabled.store(false);
            slot->getChainSlotSettings(0).enabled.store(false);
            slot->getChainSlotSettings(1).enabled.store(false);
            slot->getChainSlotSettings(2).enabled.store(false);
            slot->getChainSlotSettings(3).enabled.store(true);
            slot->getChainSlotSettings(3).lowNote.store(72);
            slot->getChainSlotSettings(3).highNote.store(96);
            slot->syncStripNoteRangeFromLayers();
            check(slot->getLowNote() == 72 && slot->getHighNote() == 96 &&
                      slot->isNoteInRange(84) && !slot->isNoteInRange(60),
                  "FourLayerParity: layer 4 note range syncs strip envelope and gates incoming MIDI");
            slot->setChainSlotEp(3, false);

            nr.setActiveSocket(3, true);
            if (nr.onActiveSocketChanged)
                nr.onActiveSocketChanged(nr.getActiveSocket());
            nr.handleMidiNote(60);
            nr.handleMidiNote(84);
            samplerDock.setSelectedSamplerPad(5);
            check(nr.getActiveSocket() == 3 && dock.getActiveLayer() == 3 &&
                      slot->getChainSlotSettings(3).lowNote.load() == 60 &&
                      slot->getChainSlotSettings(3).highNote.load() == 84 &&
                      samplerDock.getSelectedSamplerPad() == 5,
                  "FourLayerParity: NoteRangeComponent socket 4 learn syncs with StageKeyboardDock L4 and pad selection");

            // PianoKeyGeometry contiguous keys & 128-note hit-testing
            const juce::Rectangle<float> geomBed(0.0f, 0.0f, 1500.0f, 70.0f);
            float c4L = 0.0f, c4R = 0.0f, cs4L = 0.0f, cs4R = 0.0f, d4L = 0.0f, d4R = 0.0f;
            Fanfare::PianoKeyGeometry::computeNoteXSpan(geomBed, 60, c4L, c4R);
            Fanfare::PianoKeyGeometry::computeNoteXSpan(geomBed, 61, cs4L, cs4R);
            Fanfare::PianoKeyGeometry::computeNoteXSpan(geomBed, 62, d4L, d4R);
            bool all128HitOk = true;
            for (int n = Fanfare::PianoKeyGeometry::kMinNote; n <= Fanfare::PianoKeyGeometry::kMaxNote; ++n) {
                float lx = 0.0f, rx = 0.0f;
                Fanfare::PianoKeyGeometry::computeNoteXSpan(geomBed, n, lx, rx);
                const float cx = 0.5f * (lx + rx);
                const float cy = Fanfare::PianoKeyGeometry::isBlackKey(n) ? 10.0f : 60.0f;
                if (Fanfare::PianoKeyGeometry::hitTestPianoKey(geomBed, {cx, cy}) != n) {
                    all128HitOk = false;
                    break;
                }
            }
            check(std::abs(c4R - d4L) < 1.0e-3f && cs4L < c4R && cs4R > d4L && all128HitOk,
                  "PianoKeyGeometry: contiguous white keys, overlapping black keys, and exact 128-note hit-testing");
        }
    }
}

int runSelftestBody(int argc, char** argv, std::atomic<bool>& run) {
    int failures = 0;
    auto check = [&](bool cond, const char* msg) {
        std::printf("  [%s] %s\n", cond ? "PASS" : "FAIL", msg);
        if (!cond)
            ++failures;
    };

    // Core security, RT hygiene, and build-gate unit checks
    check(YoutubeDownloadManager::isValidDownloadUrl("https://www.youtube.com/watch?v=dQw4w9WgXcQ"),
          "M1: valid https URL accepted");
    check(!YoutubeDownloadManager::isValidDownloadUrl("--exec calc.exe"),
          "M1: leading dash option-injection rejected");
    check(!YoutubeDownloadManager::isValidDownloadUrl("file:///C:/Windows/System32/calc.exe"),
          "M1: non-http scheme rejected");
    check(!YoutubeDownloadManager::isValidDownloadUrl("https://example.com/a b"),
          "M1: whitespace in URL rejected");
    check(Fanfare::pluginRequiresMessageThread("C:\\Program Files\\Common Files\\VST3\\Kontakt 8.vst3"),
          "L5: Kontakt 8 matches message-thread requirement");
    check(!Fanfare::pluginRequiresMessageThread("C:\\Users\\driver\\VST3\\CleanSynth.vst3"),
          "L5: parent directory named 'driver' does not false-positive");
    const juce::String cleanVst3("CleanSynth.VST3");
    check(!Fanfare::pluginRequiresMessageThread(cleanVst3),
          "L5: ordinary VST3 keeps the existing rig-build routing");
#if JUCE_MAC
    check(Fanfare::interactivePluginRequiresMessageThread(cleanVst3, "VST3"),
          "L5: macOS routes interactive VST3 loads to the message thread");
#else
    check(!Fanfare::interactivePluginRequiresMessageThread(cleanVst3, "VST3"),
          "L5: interactive VST3 keeps the existing non-macOS routing");
#endif
    const juce::String analogLabPath("\\library\\audio\\plug-ins\\vst3\\analog lab v.vst3");
#if JUCE_MAC
    check(Fanfare::pluginRequiresMessageThread(analogLabPath),
          "macOS: saved Analog Lab V instances use the message thread");
#else
    check(!Fanfare::pluginRequiresMessageThread(analogLabPath),
          "Non-macOS: Analog Lab V keeps its existing build routing");
#endif
    check(FanfareEngine::stagingKeyFor(-1, 0, true).isNotEmpty(),
          "H2: master FX staging key is non-empty");

    if (juce::String(argv[1]) == "--unit") {
        auto& triggers = SetupMidiTriggers::getInstance();
        using CcEdge = SetupMidiTriggers::CcEdge;
        check(triggers.trackCcEdge(104, 0, 3) == CcEdge::none &&
                  triggers.trackCcEdge(104, 64, 3) == CcEdge::press,
              "Click MIDI: a CC press is detected at the activation threshold");
        check(triggers.trackCcEdge(104, 127, 3) == CcEdge::none &&
                  triggers.trackCcEdge(104, 63, 3) == CcEdge::none &&
                  triggers.trackCcEdge(104, 65, 3) == CcEdge::none,
              "Click MIDI: a held slider and jitter around the threshold don't retrigger");
        check(triggers.trackCcEdge(104, 0, 4) == CcEdge::none &&
                  triggers.trackCcEdge(104, 127, 3) == CcEdge::none &&
                  triggers.trackCcEdge(104, 48, 3) == CcEdge::release &&
                  triggers.trackCcEdge(104, 0, 3) == CcEdge::none &&
                  triggers.trackCcEdge(104, 127, 3) == CcEdge::press,
              "Click MIDI: only releasing the same CC on the same channel rearms it");
        runDefectRegressionTests(check);
        runOfflineRenderTest(check);
        runPatchRemainTests(check);
        runSoloRenderTest(check);
        runPhase2Tests(check);
        runPhase3Tests(check);
        runEvaluationRegressionTests(check);
        return failures ? 1 : 0;
    }

    if (juce::String(argv[1]) == "--offline-render") {
        runOfflineRenderTest(check);
        runPatchRemainTests(check);
        runSoloRenderTest(check);
        return failures ? 1 : 0;
    }

    if (juce::String(argv[1]) == "--web") {
        const int port = argc > 2 ? std::atoi(argv[2]) : 8080;
        FanfareEngine engine;
        OpenRig::WebServer server(engine, nullptr);
        const bool started = server.startServer(port);
        std::printf("web server on 127.0.0.1:%d started=%d\n", port, (int)started);
        check(started, "web server starts");
        while (run.load())
            juce::Thread::sleep(200);
        server.stopServer();
        return started ? 0 : 1;
    }

    const bool parseOnly = argc > 2 && juce::String(argv[2]) == "--parse-only";
    juce::File file(argv[1]);
    std::printf("== %s (%lld bytes)\n", file.getFileName().toRawUTF8(),
                (long long)file.getSize());
    std::fflush(stdout);
    if (!file.existsAsFile()) {
        std::printf("  [FAIL] file exists\n");
        return 1;
    }

    const auto text = file.loadFileAsString();
    const auto t0 = juce::Time::getCurrentTime();
    const auto parsed = juce::JSON::parse(text);
    const double parseMs = (juce::Time::getCurrentTime() - t0).inMilliseconds();
    check(parsed.isObject(), "song JSON parses to an object");
    std::printf("  parse: %.1f ms\n", parseMs);
    if (!parsed.isObject()) {
        return 1;
    }

    FanfareEngine engine;
    if (!parseOnly) {
        const auto t1 = juce::Time::getCurrentTime();
        auto res = Fanfare::RigBuilder::build(engine, parsed);
        const double buildMs = (juce::Time::getCurrentTime() - t1).inMilliseconds();
        std::printf("  build: ok=%d built=%d reused=%d failed=%d in %.0f ms\n",
                    (int)res.ok, res.builtCount, res.reusedCount,
                    (int)res.failedEntries.size(), buildMs);
        for (auto& fe : res.failedEntries)
            std::printf("    failed-entry: %s\n", fe.key.toRawUTF8());
        if (!res.error.isEmpty())
            std::printf("    error: %s\n", res.error.toRawUTF8());
        check(res.ok, "RigBuilder::build reports ok");

        int slotsWithPlugins = 0, totalChain = 0;
        for (int i = 0; i < FanfareConstants::kNumSlots; ++i) {
            auto* s = engine.getSlot(i);
            totalChain += s->getChainSize();
            if (s->hasActivePlugins())
                ++slotsWithPlugins;
        }
        std::printf("  live slots with plugins: %d, total chain entries: %d (built/staged: %d)\n",
                    slotsWithPlugins, totalChain, res.builtCount + res.reusedCount);
        check(res.builtCount + res.reusedCount > 0, "plugins were built/staged by RigBuilder");

        engine.getSlot(1)->setBypass(true);
        engine.saveCurrentStateToScene(0);
        engine.getSlot(1)->setBypass(false);
        engine.loadScene(0);
        check(engine.getSlot(1)->isBypassed(), "scene save/recall restores slot bypass");

        const auto e1 = engine.exportRigToJson();
        engine.clearAllRacks();
        auto res2 = Fanfare::RigBuilder::build(engine, juce::JSON::parse(e1));
        const auto e2 = engine.exportRigToJson();
        std::printf("  round-trip: export1=%d bytes export2=%d bytes rebuilt=%d\n",
                    (int)e1.length(), (int)e2.length(), res2.builtCount + res2.reusedCount);
        check(e1 == e2, "export->rebuild->export is byte-stable");
        std::printf("  [INFO] rebuild after clear: built=%d reused=%d (staging cache may serve these)\n",
                    res2.builtCount, res2.reusedCount);
    }

    std::printf("== %s: %s (%d failures)\n", file.getFileName().toRawUTF8(),
                failures ? "FAIL" : "OK", failures);
    return failures ? 1 : 0;
}

} // namespace

#if JUCE_MAC
namespace juce { extern void initialiseNSApplication(); }
#endif

int main(int argc, char** argv) {
#ifndef _WIN32
    std::signal(SIGPIPE, SIG_IGN);
#endif
    if (argc < 2) {
        std::printf("usage: selftest <song.json> [--parse-only] | --web <port> | --unit | --offline-render\n");
        return 2;
    }

    if (argc >= 3 && std::strcmp(argv[1], Fanfare::OutOfProcessPluginScanner::kWorkerFlag) == 0) {
        juce::ScopedJuceInitialiser_GUI gui;
        return Fanfare::OutOfProcessPluginScanner::runWorkerForRequestFile(juce::File(argv[2]));
    }

    std::atomic<bool> run{true};
#if JUCE_MAC
    juce::initialiseNSApplication();
    juce::ScopedJuceInitialiser_GUI gui;
    auto* mm = juce::MessageManager::getInstance();
    int exitCode = 0;
    struct SelftestWorker : juce::Thread {
        int argc;
        char** argv;
        std::atomic<bool>& runFlag;
        juce::MessageManager* msgMgr;
        int& outCode;
        SelftestWorker(int c, char** v, std::atomic<bool>& r, juce::MessageManager* m, int& ec)
            : juce::Thread("selftest-worker", 8 * 1024 * 1024),
              argc(c), argv(v), runFlag(r), msgMgr(m), outCode(ec) {}
        void run() override {
            outCode = runSelftestBody(argc, argv, runFlag);
            msgMgr->stopDispatchLoop();
        }
    } worker(argc, argv, run, mm, exitCode);
    worker.startThread();
    mm->runDispatchLoop();
    worker.stopThread(5000);
    return exitCode;
#else
    std::atomic<bool> ready{false};
    juce::MessageManager* mm = nullptr;
    std::thread pump([&] {
        juce::ScopedJuceInitialiser_GUI gui;
        mm = juce::MessageManager::getInstance();
        ready.store(true);
        mm->runDispatchLoop();
    });
    while (!ready.load())
        juce::Thread::sleep(5);

    const int exitCode = runSelftestBody(argc, argv, run);
    mm->stopDispatchLoop();
    pump.join();
    return exitCode;
#endif
}
