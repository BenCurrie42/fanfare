#pragma once

#include <JuceHeader.h>
#include "Logger.h"
#include "ChannelStripProcessor.h"
#include "BpmDetector.h"
#include "TimeStretcher.h"
#include "Database/LibraryDatabase.h"
#include <vector>
#include <map>
#include <random>
#include <atomic>
#include <cmath>

// ===== BISECT SWITCH (Oct 12): MP3 machinery disabled for the T14 Gen 3
// storm investigation. The per-slot constructors were spinning up 2
// high-priority threads + SQLite + bank-folder probing x25 instances at
// every launch. Flip to true to restore everything.
inline constexpr bool kMp3DecksEnabled = true;

// Serves pre-decoded PCM straight from RAM. The audio callback does a pure
// memcpy per block — no codec, no disk, no cache misses, no decode spikes at
// tight buffer sizes (tracks are decoded once at load; RAM is abundant).
class InMemAudioReader : public juce::AudioFormatReader {
public:
    explicit InMemAudioReader(juce::AudioBuffer<float>* src, double sr)
        : juce::AudioFormatReader(nullptr, "InMemPCM"), source(src) {
        sampleRate = sr > 0.0 ? sr : 44100.0;
        numChannels = (unsigned int)juce::jmax(1, src->getNumChannels());
        bitsPerSample = 32;
        lengthInSamples = (juce::int64)src->getNumSamples();
        usesFloatingPointData = true;
    }

    bool readSamples(int* const* destSamples, int numDestChannels, int startOffsetInDest,
                     juce::int64 startSampleInFile, int numSamplesToRead) override {
        if (source == nullptr)
            return false;
        const juce::int64 total = source->getNumSamples();
        const int srcChans = source->getNumChannels();
        for (int ch = 0; ch < numDestChannels; ++ch) {
            if (destSamples[ch] == nullptr)
                continue;
            float* dst = reinterpret_cast<float*>(destSamples[ch]) + startOffsetInDest;
            const float* srcData = source->getReadPointer(juce::jmin(ch, srcChans - 1));
            for (int i = 0; i < numSamplesToRead; ++i) {
                juce::int64 pos = startSampleInFile + i;
                dst[i] = (pos >= 0 && pos < total) ? srcData[(int)pos] : 0.0f;
            }
        }
        return true;
    }

private:
    juce::AudioBuffer<float>* source;
};

class Mp3PlayerProcessor : private juce::AsyncUpdater {
public:
    enum class LoopMode { Off, RepeatTrack, RepeatAll };

    enum class SyncMode {
        CleanVinyl = 0, // High-order resampler (0 artifacts, pristine audio, vinyl/CDJ style)
        KeyLock = 1     // Time-stretch with pitch lock (WSOLA)
    };

    enum class PlayerMode {
        DjBreak = 0,      // Dual-deck DJ & Break Music (crossfader, Auto-DJ, banks)
        BackingTrack = 1  // Stage-safe Backing Track Engine (auto-stop, markers, split FOH/IEM, transpose, count-in)
    };

    enum class SplitRouting {
        Stereo = 0,           // Standard stereo to strip (FOH + IEM per strip faders)
        LeftFohRightIem = 1,  // Left -> FOH (dual-mono), Right -> IEM/Click only
        RightFohLeftIem = 2   // Right -> FOH (dual-mono), Left -> IEM/Click only
    };

    struct SectionMarker {
        juce::String name;
        double timeSeconds = 0.0;
    };

    struct TrackInfo {
        juce::File file;
        juce::String title;
        double durationSeconds = 0.0;
        float bpm = 0.0f;
        double firstBeatSeconds = 0.0;
        double cueInSeconds = 0.0;
        double cueOutSeconds = 0.0;
        std::vector<SectionMarker> markers;

        double getEffectiveStart() const { return juce::jmax(0.0, cueInSeconds); }
        double getEffectiveEnd() const {
            return (cueOutSeconds > cueInSeconds && cueOutSeconds <= durationSeconds) ? cueOutSeconds : durationSeconds;
        }
        double getEffectiveDuration() const {
            double s = getEffectiveStart();
            double e = getEffectiveEnd();
            return (e > s) ? (e - s) : (durationSeconds > s ? (durationSeconds - s) : durationSeconds);
        }
        bool hasCues() const {
            return cueInSeconds > 0.0 || (cueOutSeconds > 0.0 && cueOutSeconds < durationSeconds);
        }
    };

    struct PlaylistBank {
        int index = 0;
        juce::String name;
        juce::String folderPath;
        std::vector<TrackInfo> tracks;
    };

    struct Listener {
        virtual ~Listener() = default;
        virtual void mp3PlayStarted() {}
        virtual void mp3TrackChanged() {}
        virtual void mp3PlaylistChanged() {}
        virtual void mp3BanksChanged() {}
    };

    void addListener(Listener* l) { listeners.add(l); }
    void removeListener(Listener* l) { listeners.remove(l); }

    Mp3PlayerProcessor() {
        if (!kMp3DecksEnabled) return;
        formatManager.registerBasicFormats();
        formatManager.registerFormat(new juce::FlacAudioFormat(), true);
        formatManager.registerFormat(new juce::OggVorbisAudioFormat(), true);
        
        bufferingThreadA.startThread(juce::Thread::Priority::normal);
        bufferingThreadB.startThread(juce::Thread::Priority::normal);

        loadBpmCache();
        initializeDefaultBanks();
        loadBanksFromSettings();
        loadLastFolderFromSettings();
    }

    ~Mp3PlayerProcessor() {
        isShuttingDown.store(true);
        cancelPendingUpdate();
        if (aliveToken)
            aliveToken->store(false, std::memory_order_release);
        playing.store(false);
        
        stopDeckInternal(0);
        stopDeckInternal(1);

        bufferingThreadA.stopThread(1000);
        bufferingThreadB.stopThread(1000);
    }

private:
    void handleAsyncUpdate() override {
        if (isShuttingDown.load()) return;
        if (deckAStopPending.exchange(false, std::memory_order_acq_rel))
            deckA.transportSource.stop();
        if (deckBStopPending.exchange(false, std::memory_order_acq_rel))
            deckB.transportSource.stop();
        if (autoDjAdvancePending.exchange(false, std::memory_order_acq_rel))
            nextTrack(true);
        if (trackFinishPending.exchange(false, std::memory_order_acq_rel))
            onTrackFinished();
        if (pauseFadeCompletePending.exchange(false, std::memory_order_acq_rel)) {
            deckA.transportSource.stop();
            deckB.transportSource.stop();
            pauseFadeGain.store(1.0f, std::memory_order_relaxed);
            if (stopRewindPending.exchange(false, std::memory_order_acq_rel)) {
                double resetPos = deckA.trackInfo.cueInSeconds > 0.0 ? deckA.trackInfo.cueInSeconds : 0.0;
                deckA.transportSource.setPosition(resetPos);
            }
            notifyTrackChanged();
        }
        if (countInStartPending.exchange(false, std::memory_order_acq_rel)) {
            if (deckA.isLoaded.load()) {
                deckA.transportSource.start();
                deckA.isPlaying.store(true);
                playing.store(true);
                notifyPlayStarted();
                notifyTrackChanged();
            }
        }
        if (pendingSeekFlag.exchange(false, std::memory_order_acq_rel)) {
            double seekSec = pendingSeekSeconds.load(std::memory_order_relaxed);
            if (deckA.isLoaded.load()) {
                deckA.transportSource.setPosition(juce::jmax(0.0, seekSec));
                notifyTrackChanged();
            }
        }
    }

    void notifyPlayStarted() {
        if (!isShuttingDown.load())
            listeners.call([](Listener& l) { l.mp3PlayStarted(); });
    }
    void notifyTrackChanged() {
        if (!isShuttingDown.load())
            listeners.call([](Listener& l) { l.mp3TrackChanged(); });
    }
    void notifyPlaylistChanged() {
        if (!isShuttingDown.load())
            listeners.call([](Listener& l) { l.mp3PlaylistChanged(); });
    }
    void notifyBanksChanged() {
        if (!isShuttingDown.load())
            listeners.call([](Listener& l) { l.mp3BanksChanged(); });
    }
public:

    // --- Deck State Struct ---
    struct Deck {
        int deckId = 0; // 0 = Deck A, 1 = Deck B
        std::unique_ptr<juce::AudioFormatReaderSource> rawSource;
        juce::AudioTransportSource transportSource;
        juce::MemoryBlock trackMemory;
        juce::AudioBuffer<float> decodedPCM; // full track as PCM (decoded at load)
        double decodedSR = 44100.0;
        TrackInfo trackInfo;

        TimeStretcher timeStretcher;

        std::atomic<bool> isLoaded{false};
        std::atomic<bool> isPlaying{false};
        std::atomic<float> gain{0.0f};
        std::atomic<float> tempoRatio{1.0f};
        std::atomic<int> pitchSemitones{0};

        double sourceSampleRate = 44100.0;
        double currentHostSampleRate = 44100.0;
        juce::AudioBuffer<float> rawBuffer;
        juce::AudioBuffer<float> buffer;

        void prepare(double hostSampleRate, int maxBlockSize) {
            currentHostSampleRate = hostSampleRate > 0.0 ? hostSampleRate : 44100.0;
            int allocSize = juce::jmax(maxBlockSize * 2, 32768);
            rawBuffer.setSize(2, allocSize, false, false, true);
            rawBuffer.clear();
            buffer.setSize(2, allocSize, false, false, true);
            buffer.clear();
            timeStretcher.prepare(currentHostSampleRate, allocSize);
            transportSource.prepareToPlay(allocSize, currentHostSampleRate);
        }

        void reset() {
            isPlaying.store(false);
            isLoaded.store(false);
            gain.store(0.0f);
            tempoRatio.store(1.0f);
            sourceSampleRate = 44100.0;
            timeStretcher.reset();
            timeStretcher.setTempoRatio(1.0f);

            transportSource.stop();
            transportSource.setSource(nullptr);
            rawSource.reset();
            decodedPCM.setSize(0, 0, false, false, true);
            decodedSR = 44100.0;
            trackMemory.setSize(0);
            trackInfo = TrackInfo();
        }

        void setTempoRatio(float ratio) {
            tempoRatio.store(juce::jlimit(0.80f, 1.25f, ratio));
            timeStretcher.setTempoRatio(ratio);
        }

        float getTempoRatio() const {
            return tempoRatio.load();
        }

        // Flawless Native JUCE Audio Streaming with Pitch/KeyLock Support
        void renderBlock(int numSamples, bool useKeyLock) {
            if (!isPlaying.load() || !isLoaded.load()) {
                buffer.clear();
                return;
            }

            float userRatio = tempoRatio.load();
            int st = pitchSemitones.load(std::memory_order_relaxed);

            if (st != 0) {
                float pitchFactor = std::pow(2.0f, (float)st / 12.0f);
                rawBuffer.clear();
                juce::AudioSourceChannelInfo info(&rawBuffer, 0, numSamples);
                transportSource.getNextAudioBlock(info);

                buffer.clear();
                timeStretcher.processWithPitch(rawBuffer, buffer, numSamples, pitchFactor);
            } else if (useKeyLock && std::abs(userRatio - 1.0f) > 0.002f) {
                // Key-Lock Mode: AudioTransportSource resamples source to host DAC rate -> WSOLA stretches tempo without pitch shift
                rawBuffer.clear();
                juce::AudioSourceChannelInfo info(&rawBuffer, 0, numSamples);
                transportSource.getNextAudioBlock(info);

                buffer.clear();
                timeStretcher.process(rawBuffer, buffer, numSamples);
            } else {
                // Clean Studio Mode: AudioTransportSource directly renders pristine anti-aliased stream
                buffer.clear();
                juce::AudioSourceChannelInfo info(&buffer, 0, numSamples);
                transportSource.getNextAudioBlock(info);
            }
        }
    };

    // --- Audio Preparation & Processing ---
    void prepare(double sampleRate, int maxBlockSize = 8192) {
        if (!kMp3DecksEnabled) return;
        currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
        int allocSize = juce::jmax(maxBlockSize, 16384);

        deckA.prepare(currentSampleRate, allocSize);
        deckB.prepare(currentSampleRate, allocSize);
        mixBuffer.setSize(2, allocSize, false, false, true);
        mixBuffer.clear();
        iemSplitBuffer.setSize(2, allocSize, false, false, true);
        iemSplitBuffer.clear();
        hasIemSplitAudio.store(false, std::memory_order_relaxed);

        levelerL.prepare(currentSampleRate);
        levelerR.prepare(currentSampleRate);
        levelerL.setPreset(1); // MP3 Track Leveler Preset
        levelerR.setPreset(1);
        levelerL.setEnabled(true);
        levelerR.setEnabled(true);
    }

    void processBlock(juce::AudioBuffer<float>& outBuffer) {
        if (!kMp3DecksEnabled) return;
        hasIemSplitAudio.store(false, std::memory_order_relaxed);
        if (isShuttingDown.load()) return;

        int numSamples = outBuffer.getNumSamples();
        int numChannels = outBuffer.getNumChannels();
        int capSamples = mixBuffer.getNumSamples();
        if (capSamples < numSamples) numSamples = capSamples;

        // Sample-accurate Backing Track Count-In (routed strictly to iemSplitBuffer -> IEM bus)
        if (countInActive.load(std::memory_order_acquire)) {
            iemSplitBuffer.clear(0, numSamples);
            double sr = currentSampleRate > 8000.0 ? currentSampleRate : 44100.0;
            float bpm = countInBpm.load(std::memory_order_relaxed);
            if (bpm < 30.0f || bpm > 260.0f) bpm = 120.0f;
            int samplesPerBeat = juce::jmax(64, (int)std::lround(sr * 60.0 / (double)bpm));
            const float decay = std::exp(-1.0f / (0.015f * (float)sr));

            float* iL = iemSplitBuffer.getWritePointer(0);
            float* iR = iemSplitBuffer.getNumChannels() > 1 ? iemSplitBuffer.getWritePointer(1) : nullptr;
            bool finishedNow = false;

            for (int i = 0; i < numSamples; ++i) {
                if (countInSamplesRemaining <= 0) {
                    finishedNow = true;
                    break;
                }
                if (countInSampleInBeat == 0) {
                    countInEnv = (countInBeatIndex % 4 == 0) ? 1.0f : 0.65f;
                    countInPhase = 0.0f;
                }
                float freq = (countInBeatIndex % 4 == 0) ? 1320.0f : 880.0f;
                countInPhase += freq / (float)sr;
                if (countInPhase >= 1.0f) countInPhase -= 1.0f;
                float tick = std::sin(countInPhase * juce::MathConstants<float>::twoPi) * countInEnv * 0.40f;
                countInEnv *= decay;

                iL[i] += tick;
                if (iR != nullptr) iR[i] += tick;

                countInSampleInBeat++;
                if (countInSampleInBeat >= samplesPerBeat) {
                    countInSampleInBeat = 0;
                    countInBeatIndex++;
                }
                countInSamplesRemaining--;
                if (countInSamplesRemaining <= 0) {
                    finishedNow = true;
                    break;
                }
            }
            hasIemSplitAudio.store(true, std::memory_order_release);
            if (finishedNow) {
                countInActive.store(false, std::memory_order_release);
                countInStartPending.store(true, std::memory_order_release);
                triggerAsyncUpdate();
            }
            if (!playing.load()) return;
        }

        if (!playing.load()) return;

        mixBuffer.clear();

        juce::SpinLock::ScopedTryLockType lock(audioLock);
        if (!lock.isLocked()) return;

        // Process active crossfade progression
        float xfadeDuration = crossfadeDurationSec.load();
        float xfadeStep = (xfadeDuration > 0.05f && currentSampleRate > 0.0) 
            ? (float)(1.0 / (xfadeDuration * currentSampleRate)) : 1.0f;

        bool useKeyLock = (syncMode.load() == SyncMode::KeyLock);

        // Render Deck A
        bool deckAPlaying = deckA.isPlaying.load() && deckA.isLoaded.load();
        if (deckAPlaying) {
            deckA.renderBlock(numSamples, useKeyLock);
        }

        // Render Deck B
        bool deckBPlaying = deckB.isPlaying.load() && deckB.isLoaded.load();
        if (deckBPlaying) {
            deckB.renderBlock(numSamples, useKeyLock);
        }

        // Sample-by-sample Equal Power Crossfade Mixing
        float* mixL = mixBuffer.getWritePointer(0);
        float* mixR = mixBuffer.getNumChannels() > 1 ? mixBuffer.getWritePointer(1) : nullptr;

        const float* deckAL = deckA.buffer.getReadPointer(0);
        const float* deckAR = deckA.buffer.getNumChannels() > 1 ? deckA.buffer.getReadPointer(1) : nullptr;

        const float* deckBL = deckB.buffer.getReadPointer(0);
        const float* deckBR = deckB.buffer.getNumChannels() > 1 ? deckB.buffer.getReadPointer(1) : nullptr;

        for (int i = 0; i < numSamples; ++i) {
            if (isCrossfading.load()) {
                float curProg = crossfadeProgress.load();
                int targetDeck = activeDeckIndex.load();
                if (targetDeck == 1) {
                    // Fading from A to B
                    curProg = juce::jmin(1.0f, curProg + xfadeStep);
                    crossfadeProgress.store(curProg);
                    if (curProg >= 1.0f) {
                        manualCrossfadePos.store(-1.0f);
                        isCrossfading.store(false);
                        deckA.isPlaying.store(false);
                        deckA.gain.store(0.0f);
                        deckAStopPending.store(true, std::memory_order_release);
                        triggerAsyncUpdate();
                    }
                } else {
                    // Fading from B to A
                    curProg = juce::jmax(0.0f, curProg - xfadeStep);
                    crossfadeProgress.store(curProg);
                    if (curProg <= 0.0f) {
                        manualCrossfadePos.store(-1.0f);
                        isCrossfading.store(false);
                        deckB.isPlaying.store(false);
                        deckB.gain.store(0.0f);
                        deckBStopPending.store(true, std::memory_order_release);
                        triggerAsyncUpdate();
                    }
                }
            }

            // Calculate Equal-Power (3dB Sine/Cosine) gains
            float prog = crossfadeProgress.load(); // 0 = Deck A fully active, 1 = Deck B fully active
            if (manualCrossfadePos.load() >= 0.0f) {
                prog = manualCrossfadePos.load();
            }

            float gainA = std::cos(prog * 1.57079632679f); // cos(prog * pi/2)
            float gainB = std::sin(prog * 1.57079632679f); // sin(prog * pi/2)

            if (!deckA.isPlaying.load()) gainA = 0.0f;
            if (!deckB.isPlaying.load()) gainB = 0.0f;

            deckA.gain.store(gainA);
            deckB.gain.store(gainB);

            float sL = 0.0f;
            float sR = 0.0f;

            if (deckAPlaying) {
                sL += deckAL[i] * gainA;
                if (deckAR != nullptr) sR += deckAR[i] * gainA;
                else sR += deckAL[i] * gainA;
            }

            if (deckBPlaying) {
                sL += deckBL[i] * gainB;
                if (deckBR != nullptr) sR += deckBR[i] * gainB;
                else sR += deckBL[i] * gainB;
            }

            mixL[i] = sL;
            if (mixR != nullptr) mixR[i] = sR;
        }

        // Apply Leveler Dynamics (Auto-Normalization)
        if (levelerEnabled.load()) {
            float* chL = mixBuffer.getWritePointer(0);
            float* chR = mixBuffer.getNumChannels() > 1 ? mixBuffer.getWritePointer(1) : nullptr;
            for (int i = 0; i < numSamples; ++i) {
                chL[i] = levelerL.process(chL[i]);
                if (chR != nullptr) chR[i] = levelerR.process(chR[i]);
            }
        }

        // Master Gain Scaling
        float g = gain.load();
        mixBuffer.applyGain(0, numSamples, g);

        // Optional pause/stop fade-out
        if (pauseFadeActive.load(std::memory_order_acquire)) {
            float fg = pauseFadeGain.load(std::memory_order_relaxed);
            const float fadeDur = stopFadeQuick.load(std::memory_order_relaxed) ? 0.25f : xfadeDuration;
            const float fadeStep = (fadeDur > 0.05f && currentSampleRate > 0.0)
                ? (float)(1.0 / (fadeDur * currentSampleRate)) : 1.0f;
            float* chL = mixBuffer.getWritePointer(0);
            float* chR = mixBuffer.getNumChannels() > 1 ? mixBuffer.getWritePointer(1) : nullptr;
            bool finishedFade = false;
            for (int i = 0; i < numSamples; ++i) {
                fg = juce::jmax(0.0f, fg - fadeStep);
                chL[i] *= fg;
                if (chR != nullptr) chR[i] *= fg;
                if (fg <= 0.0f && !finishedFade) {
                    finishedFade = true;
                }
            }
            pauseFadeGain.store(fg, std::memory_order_relaxed);
            if (finishedFade) {
                pauseFadeActive.store(false, std::memory_order_release);
                stopFadeQuick.store(false, std::memory_order_relaxed);
                deckA.isPlaying.store(false);
                deckB.isPlaying.store(false);
                playing.store(false);
                pauseFadeCompletePending.store(true, std::memory_order_release);
                triggerAsyncUpdate();
            }
        }

        // Split-Stereo Routing (Track -> FOH, Click/Cue -> IEM only)
        const SplitRouting split = splitRouting.load(std::memory_order_relaxed);
        if (split != SplitRouting::Stereo && mixBuffer.getNumChannels() >= 2) {
            float* chL = mixBuffer.getWritePointer(0);
            float* chR = mixBuffer.getWritePointer(1);
            float* iemL = iemSplitBuffer.getWritePointer(0);
            float* iemR = iemSplitBuffer.getNumChannels() > 1 ? iemSplitBuffer.getWritePointer(1) : nullptr;
            for (int i = 0; i < numSamples; ++i) {
                float fohSample = (split == SplitRouting::LeftFohRightIem) ? chL[i] : chR[i];
                float iemSample = (split == SplitRouting::LeftFohRightIem) ? chR[i] : chL[i];
                chL[i] = fohSample;
                chR[i] = fohSample;
                iemL[i] += iemSample;
                if (iemR != nullptr) iemR[i] += iemSample;
            }
            hasIemSplitAudio.store(true, std::memory_order_release);
        }

        // Sum directly into target outBuffer
        for (int ch = 0; ch < numChannels; ++ch) {
            int srcCh = juce::jmin(ch, mixBuffer.getNumChannels() - 1);
            outBuffer.addFrom(ch, 0, mixBuffer, srcCh, 0, numSamples);
        }

        // Auto-DJ / Backing Track Section Loop & Marker Quantize Detection
        int activeIdx = activeDeckIndex.load();
        Deck& curDeck = (activeIdx == 0) ? deckA : deckB;
        if (curDeck.isPlaying.load() && !isCrossfading.load() &&
            !pauseFadeActive.load(std::memory_order_acquire)) {
            double curPos = curDeck.transportSource.getCurrentPosition();
            double curLen = curDeck.transportSource.getLengthInSeconds();
            const bool isBacking = (playerMode.load(std::memory_order_relaxed) == PlayerMode::BackingTrack);

            if (isBacking && activeIdx == 0 && !curDeck.trackInfo.markers.empty()) {
                // 1. Check quantized jump to queued marker
                int qIdx = queuedMarkerIndex.load(std::memory_order_acquire);
                if (qIdx >= 0 && qIdx < (int)curDeck.trackInfo.markers.size()) {
                    bool doJumpNow = !quantizeMarkers.load(std::memory_order_relaxed);
                    if (!doJumpNow && curDeck.trackInfo.bpm >= 40.0f) {
                        double beatDur = 60.0 / (double)curDeck.trackInfo.bpm;
                        double barDur = beatDur * 4.0;
                        double rel = curPos - curDeck.trackInfo.firstBeatSeconds;
                        double phase = std::fmod(juce::jmax(0.0, rel), barDur);
                        double blockSec = (double)numSamples / (currentSampleRate > 0.0 ? currentSampleRate : 44100.0);
                        if (phase <= blockSec * 1.5 || (barDur - phase) <= blockSec * 1.5)
                            doJumpNow = true;
                    } else if (!doJumpNow) {
                        doJumpNow = true;
                    }
                    if (doJumpNow) {
                        queuedMarkerIndex.store(-1, std::memory_order_release);
                        pendingSeekSeconds.store(curDeck.trackInfo.markers[(size_t)qIdx].timeSeconds, std::memory_order_relaxed);
                        pendingSeekFlag.store(true, std::memory_order_release);
                        triggerAsyncUpdate();
                    }
                }

                // 2. Check active section loop
                int lIdx = loopSectionIndex.load(std::memory_order_acquire);
                if (lIdx >= 0 && lIdx < (int)curDeck.trackInfo.markers.size() && !pendingSeekFlag.load(std::memory_order_relaxed)) {
                    double secStart = curDeck.trackInfo.markers[(size_t)lIdx].timeSeconds;
                    double secEnd = (lIdx + 1 < (int)curDeck.trackInfo.markers.size())
                        ? curDeck.trackInfo.markers[(size_t)(lIdx + 1)].timeSeconds
                        : ((curDeck.trackInfo.cueOutSeconds > secStart) ? curDeck.trackInfo.cueOutSeconds : curLen);
                    if (secEnd > secStart + 0.1 && curPos >= secEnd - 0.03) {
                        pendingSeekSeconds.store(secStart, std::memory_order_relaxed);
                        pendingSeekFlag.store(true, std::memory_order_release);
                        triggerAsyncUpdate();
                    }
                }
            }

            double effectiveEnd = curLen;
            if (curDeck.trackInfo.cueOutSeconds > curDeck.trackInfo.cueInSeconds && curDeck.trackInfo.cueOutSeconds < curLen) {
                effectiveEnd = curDeck.trackInfo.cueOutSeconds;
            }

            if (curLen > 5.0) {
                double remaining = effectiveEnd - curPos;
                float xfadeSec = crossfadeDurationSec.load();
                if (!isBacking && autoDjEnabled.load() && remaining <= (double)xfadeSec && remaining > 0.1) {
                    // One-shot latch prevents queueing hundreds of full-track decodes while message thread loads next song
                    if (!autoDjAdvanceLatched.exchange(true, std::memory_order_acq_rel)) {
                        autoDjAdvancePending.store(true, std::memory_order_release);
                        triggerAsyncUpdate();
                    }
                } else if (remaining <= 0.05 || curDeck.transportSource.hasStreamFinished()) {
                    if (!trackFinishLatched.exchange(true, std::memory_order_acq_rel)) {
                        trackFinishPending.store(true, std::memory_order_release);
                        triggerAsyncUpdate();
                    }
                }
            }
        }
    }

    // Copies any split-stereo Click/Cue or Count-In audio strictly into the IEM bus (never FOH).
    void copySplitIemTo(juce::AudioBuffer<float>& iemBus, int numSamples) const noexcept {
        if (!hasIemSplitAudio.load(std::memory_order_acquire) || numSamples <= 0)
            return;
        const int n = juce::jmin(numSamples, iemSplitBuffer.getNumSamples(), iemBus.getNumSamples());
        const int chans = juce::jmin(iemBus.getNumChannels(), iemSplitBuffer.getNumChannels());
        const float g = gain.load(std::memory_order_relaxed);
        for (int ch = 0; ch < chans; ++ch) {
            iemBus.addFrom(ch, 0, iemSplitBuffer, ch, 0, n, g);
        }
    }

    // --- Dual-Deck Playback & Crossfading Actions ---
    void play() {
        pauseFadeActive.store(false, std::memory_order_release);
        pauseFadeGain.store(1.0f, std::memory_order_relaxed);
        pauseFadeCompletePending.store(false, std::memory_order_release);
        if (!deckA.isLoaded.load() && !deckB.isLoaded.load()) {
            if (!playlist.empty()) {
                playTrack(0, true);
            }
            return;
        }

        int activeIdx = activeDeckIndex.load();
        Deck& curDeck = (activeIdx == 0) ? deckA : deckB;

        if (curDeck.isLoaded.load()) {
            autoDjAdvanceLatched.store(false, std::memory_order_release);
            autoDjAdvancePending.store(false, std::memory_order_release);
            trackFinishLatched.store(false, std::memory_order_release);
            trackFinishPending.store(false, std::memory_order_release);
            if (curDeck.transportSource.hasStreamFinished()) {
                curDeck.transportSource.setPosition(curDeck.trackInfo.cueInSeconds > 0.0 ? curDeck.trackInfo.cueInSeconds : 0.0);
            }
            const bool isBacking = (playerMode.load(std::memory_order_relaxed) == PlayerMode::BackingTrack);
            const int ciBars = countInBars.load(std::memory_order_relaxed);
            if (isBacking && activeIdx == 0 && ciBars > 0 && !curDeck.isPlaying.load()) {
                double sr = currentSampleRate > 8000.0 ? currentSampleRate : 44100.0;
                float bpm = curDeck.trackInfo.bpm >= 40.0f ? curDeck.trackInfo.bpm : 120.0f;
                int samplesPerBeat = juce::jmax(64, (int)std::lround(sr * 60.0 / (double)bpm));
                countInBpm.store(bpm, std::memory_order_relaxed);
                countInSampleInBeat = 0;
                countInBeatIndex = 0;
                countInEnv = 0.0f;
                countInPhase = 0.0f;
                countInSamplesRemaining = samplesPerBeat * 4 * ciBars;
                countInStartPending.store(false, std::memory_order_release);
                countInActive.store(true, std::memory_order_release);
                notifyTrackChanged();
                return;
            }
            curDeck.transportSource.start();
            curDeck.isPlaying.store(true);
            playing.store(true);
            notifyPlayStarted();
            notifyTrackChanged();
        }
    }

    void pause() {
        countInActive.store(false, std::memory_order_release);
        countInStartPending.store(false, std::memory_order_release);
        pauseFadeActive.store(false, std::memory_order_release);
        stopFadeQuick.store(false, std::memory_order_relaxed);
        pauseFadeGain.store(1.0f, std::memory_order_relaxed);
        pauseFadeCompletePending.store(false, std::memory_order_release);
        deckA.transportSource.stop();
        deckB.transportSource.stop();
        deckA.isPlaying.store(false);
        deckB.isPlaying.store(false);
        playing.store(false);
        notifyTrackChanged();
    }

    void togglePlayPause() {
        if (playing.load() || countInActive.load(std::memory_order_acquire))
            pause();
        else
            play();
    }

    void stopWithFadeOut() {
        countInActive.store(false, std::memory_order_release);
        countInStartPending.store(false, std::memory_order_release);
        if (!playing.load() || currentSampleRate <= 0.0) {
            stopAndRewind();
            return;
        }
        pauseFadeGain.store(1.0f, std::memory_order_relaxed);
        stopFadeQuick.store(true, std::memory_order_relaxed);
        stopRewindPending.store(true, std::memory_order_release);
        pauseFadeCompletePending.store(false, std::memory_order_release);
        pauseFadeActive.store(true, std::memory_order_release);
        notifyTrackChanged();
    }

    void stopAndRewind() {
        countInActive.store(false, std::memory_order_release);
        countInStartPending.store(false, std::memory_order_release);
        pauseFadeActive.store(false, std::memory_order_release);
        stopFadeQuick.store(false, std::memory_order_relaxed);
        pauseFadeGain.store(1.0f, std::memory_order_relaxed);
        pauseFadeCompletePending.store(false, std::memory_order_release);
        deckA.transportSource.stop();
        deckB.transportSource.stop();
        deckA.isPlaying.store(false);
        deckB.isPlaying.store(false);
        playing.store(false);
        if (deckA.isLoaded.load()) {
            double resetPos = deckA.trackInfo.cueInSeconds > 0.0 ? deckA.trackInfo.cueInSeconds : 0.0;
            deckA.transportSource.setPosition(resetPos);
        }
        notifyTrackChanged();
    }

    // Fade out over the current Xfade duration, then pause at the position
    // reached at the end of the fade. Xfade Cut (<= 0.05s) pauses immediately.
    void pauseWithFadeOut() {
        if (!playing.load())
            return;
        const float xfadeDuration = crossfadeDurationSec.load();
        if (xfadeDuration <= 0.05f || currentSampleRate <= 0.0) {
            pause();
            return;
        }
        if (!pauseFadeActive.load(std::memory_order_acquire)) {
            pauseFadeGain.store(1.0f, std::memory_order_relaxed);
            pauseFadeCompletePending.store(false, std::memory_order_release);
            pauseFadeActive.store(true, std::memory_order_release);
            notifyTrackChanged();
        }
    }

    bool isFadingOutToPause() const {
        return pauseFadeActive.load(std::memory_order_acquire);
    }

    void stop() {
        pauseFadeActive.store(false, std::memory_order_release);
        pauseFadeGain.store(1.0f, std::memory_order_relaxed);
        pauseFadeCompletePending.store(false, std::memory_order_release);
        autoDjAdvanceLatched.store(false, std::memory_order_release);
        autoDjAdvancePending.store(false, std::memory_order_release);
        trackFinishLatched.store(false, std::memory_order_release);
        trackFinishPending.store(false, std::memory_order_release);
        stopDeckInternal(0);
        stopDeckInternal(1);
        playing.store(false);
        notifyTrackChanged();
    }

    void playTrack(int index, bool startPlaying = true) {
        juce::ScopedLock sl(playlistLock);
        if (index < 0 || index >= (int)playlist.size()) return;

        pauseFadeActive.store(false, std::memory_order_release);
        pauseFadeGain.store(1.0f, std::memory_order_relaxed);
        pauseFadeCompletePending.store(false, std::memory_order_release);
        autoDjAdvanceLatched.store(false, std::memory_order_release);
        autoDjAdvancePending.store(false, std::memory_order_release);
        trackFinishLatched.store(false, std::memory_order_release);
        trackFinishPending.store(false, std::memory_order_release);
        currentTrackIndex = index;
        const auto& track = playlist[index];

        // Determine which deck to load into
        int activeIdx = activeDeckIndex.load();
        int targetDeckIdx = 0;

        if (!deckA.isLoaded.load() && !deckB.isLoaded.load()) {
            // Initial load into Deck A
            targetDeckIdx = 0;
            loadTrackIntoDeck(0, track.file, track);
            crossfadeProgress.store(0.0f);
            activeDeckIndex.store(0);
            manualCrossfadePos.store(-1.0f);
        isCrossfading.store(false);
            if (startPlaying) {
                deckA.transportSource.start();
                deckA.isPlaying.store(true);
                playing.store(true);
            }
        } else {
            // Load into alternate deck and crossfade
            targetDeckIdx = 1 - activeIdx;
            loadTrackIntoDeck(targetDeckIdx, track.file, track);

            if (startPlaying) {
                Deck& targetDeck = (targetDeckIdx == 0) ? deckA : deckB;
                Deck& outgoingDeck = (targetDeckIdx == 0) ? deckB : deckA;

                targetDeck.transportSource.start();
                targetDeck.isPlaying.store(true);
                playing.store(true);
                activeDeckIndex.store(targetDeckIdx);

                // Auto Beat-Sync if enabled
                if (beatSyncEnabled.load()) {
                    syncDeckToOther(targetDeckIdx);
                }

                float dur = crossfadeDurationSec.load();
                if (dur > 0.05f && outgoingDeck.isPlaying.load()) {
                    // Start smooth crossfade
                    isCrossfading.store(true);
                } else {
                    // Instant cut
                    manualCrossfadePos.store(-1.0f);
        isCrossfading.store(false);
                    crossfadeProgress.store((targetDeckIdx == 0) ? 0.0f : 1.0f);
                    outgoingDeck.transportSource.stop();
                    outgoingDeck.isPlaying.store(false);
                    outgoingDeck.gain.store(0.0f);
                }
            }
        }

        notifyTrackChanged();
    }

    void nextTrack(bool autoCrossfade = true) {
        juce::ScopedLock sl(playlistLock);
        if (playlist.empty()) return;

        int nextIdx = currentTrackIndex + 1;
        if (shuffleEnabled && playlist.size() > 1) {
            std::random_device rd;
            std::mt19937 g(rd());
            std::uniform_int_distribution<int> dis(0, (int)playlist.size() - 1);
            int randIdx = dis(g);
            if (randIdx == currentTrackIndex) randIdx = (randIdx + 1) % playlist.size();
            nextIdx = randIdx;
        } else if (nextIdx >= (int)playlist.size()) {
            if (loopMode == LoopMode::RepeatAll) {
                nextIdx = 0;
            } else {
                // Reached end of non-repeating playlist: if track already finished, stop cleanly
                int activeIdx = activeDeckIndex.load();
                Deck& cur = (activeIdx == 0) ? deckA : deckB;
                if (cur.transportSource.hasStreamFinished() ||
                    (cur.transportSource.getLengthInSeconds() > 0.0 &&
                     cur.transportSource.getLengthInSeconds() - cur.transportSource.getCurrentPosition() <= 0.1)) {
                    stop();
                }
                return;
            }
        }

        playTrack(nextIdx, autoCrossfade);
    }

    void prevTrack() {
        juce::ScopedLock sl(playlistLock);
        if (playlist.empty()) return;

        // If playing for > 3 seconds, restart current track
        if (getPosition() > 3.0) {
            setPosition(0.0);
            return;
        }

        int prevIdx = currentTrackIndex - 1;
        if (prevIdx < 0) {
            prevIdx = (loopMode == LoopMode::RepeatAll) ? ((int)playlist.size() - 1) : 0;
        }

        playTrack(prevIdx, true);
    }

    bool loadTrackIntoDeck(int deckId, const juce::File& file, const TrackInfo& info) {
        if (!kMp3DecksEnabled) return false;
        if (!file.existsAsFile()) return false;

        Deck& targetDeck = (deckId == 0) ? deckA : deckB;
        auto& bufferThread = (deckId == 0) ? bufferingThreadA : bufferingThreadB;

        // Reset target deck
        {
            juce::SpinLock::ScopedLockType al(audioLock);
            targetDeck.reset();
        }

        // Cache file into memory for instant seek & glitch-free streaming
        juce::FileInputStream fin(file);
        if (fin.openedOk()) {
            targetDeck.trackMemory.setSize((size_t)fin.getTotalLength());
            fin.read(targetDeck.trackMemory.getData(), (size_t)targetDeck.trackMemory.getSize());

            auto memStream = std::make_unique<juce::MemoryInputStream>(targetDeck.trackMemory.getData(), targetDeck.trackMemory.getSize(), false);
            std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(std::move(memStream)));

            if (reader != nullptr) {
                double srcRate = (reader->sampleRate > 0.0) ? reader->sampleRate : currentSampleRate;
                targetDeck.sourceSampleRate = srcRate;

                // Decode the whole track to RAM before wiring the transport:
                // the file is already fully in trackMemory so decode runs at
                // ~50-100x realtime, and afterwards the audio thread serves
                // pure PCM with no codec in its path. Cap at ~20 minutes
                // (~420 MB PCM); longer files fall back to streaming.
                juce::int64 len = reader->lengthInSamples;
                bool decoded = false;
                if (len > 0 && len <= 52800000) {
                    targetDeck.decodedPCM.setSize(
                        juce::jmax(2, (int)reader->numChannels), (int)len,
                        false, false, true);
                    if (reader->read(&targetDeck.decodedPCM, 0, (int)len, 0, true, true)) {
                        targetDeck.decodedSR = srcRate;
                        decoded = true;
                        logToFile("Mp3 deck: decoded " + juce::String(len) +
                                  " samples to RAM (" +
                                  juce::String((int)(targetDeck.decodedPCM.getNumSamples() * targetDeck.decodedPCM.getNumChannels() * 4 / 1024 / 1024)) +
                                  " MB) — audio thread is codec-free.");
                    } else {
                        targetDeck.decodedPCM.setSize(0, 0, false, false, true);
                    }
                }

                if (decoded) {
                    auto memReader = std::make_unique<InMemAudioReader>(&targetDeck.decodedPCM, srcRate);
                    targetDeck.rawSource = std::make_unique<juce::AudioFormatReaderSource>(memReader.release(), true);
                    // Pure-RAM source: no read-ahead thread, no BufferingAudioReader,
                    // no cache misses — reads are memcpys.
                    targetDeck.transportSource.setSource(targetDeck.rawSource.get(), 0, nullptr, srcRate, 2);
                } else {
                    // Fallback for oversized tracks: legacy streaming path
                    targetDeck.rawSource = std::make_unique<juce::AudioFormatReaderSource>(reader.release(), true);
                    targetDeck.transportSource.setSource(targetDeck.rawSource.get(), 65536, &bufferThread, srcRate, 2);
                }
                targetDeck.transportSource.prepareToPlay(4096, currentSampleRate);

                juce::SpinLock::ScopedLockType al(audioLock);
                targetDeck.trackInfo = info;
                targetDeck.isLoaded.store(true);

                if (info.cueInSeconds > 0.0) {
                    targetDeck.transportSource.setPosition(info.cueInSeconds);
                } else {
                    targetDeck.transportSource.setPosition(0.0);
                }

                targetDeck.setTempoRatio(1.0f);
                return true;
            }
        }

        return false;
    }

    void stopDeckInternal(int deckId) {
        juce::SpinLock::ScopedLockType al(audioLock);
        Deck& deck = (deckId == 0) ? deckA : deckB;
        deck.reset();
    }

    bool loadFileToDeck(int deckId, const juce::File& file, bool autoPlay = false) {
        if (!file.existsAsFile()) return false;
        TrackInfo info;
        info.file = file;
        info.title = file.getFileNameWithoutExtension();

        // Check BPM & Cues from cache
        {
            juce::ScopedLock sl(bpmCacheLock);
            auto it = bpmCache.find(file.getFullPathName());
            if (it != bpmCache.end()) {
                info.bpm = it->second.bpm;
                info.firstBeatSeconds = it->second.firstBeatSeconds;
                info.cueInSeconds = it->second.cueInSeconds;
                info.cueOutSeconds = it->second.cueOutSeconds;
            }
        }

        std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(file));
        if (reader != nullptr) {
            info.durationSeconds = (double)reader->lengthInSamples / reader->sampleRate;
        }

        bool loaded = loadTrackIntoDeck(deckId, file, info);
        if (loaded) {
            Deck& d = (deckId == 0) ? deckA : deckB;
            if (autoPlay) {
                d.transportSource.start();
                d.isPlaying.store(true);
                playing.store(true);
                activeDeckIndex.store(deckId);
                crossfadeProgress.store((deckId == 0) ? 0.0f : 1.0f);
            }
            if (info.bpm <= 0.0f) {
                analyzeTrackBpm(-1, file);
            }
            notifyTrackChanged();
        }
        return loaded;
    }

    void playDeck(int deckId) {
        Deck& d = (deckId == 0) ? deckA : deckB;
        if (d.isLoaded.load()) {
            autoDjAdvanceLatched.store(false, std::memory_order_release);
            autoDjAdvancePending.store(false, std::memory_order_release);
            trackFinishLatched.store(false, std::memory_order_release);
            trackFinishPending.store(false, std::memory_order_release);
            if (d.transportSource.hasStreamFinished()) {
                d.transportSource.setPosition(d.trackInfo.cueInSeconds > 0.0 ? d.trackInfo.cueInSeconds : 0.0);
            }
            d.transportSource.start();
            d.isPlaying.store(true);
            playing.store(true);
            activeDeckIndex.store(deckId);
            notifyPlayStarted();
            notifyTrackChanged();
        }
    }

    void pauseDeck(int deckId) {
        Deck& d = (deckId == 0) ? deckA : deckB;
        d.transportSource.stop();
        d.isPlaying.store(false);
        if (!deckA.isPlaying.load() && !deckB.isPlaying.load()) {
            playing.store(false);
        }
        notifyTrackChanged();
    }

    void stopDeck(int deckId) {
        stopDeckInternal(deckId);
        if (!deckA.isPlaying.load() && !deckB.isPlaying.load()) {
            playing.store(false);
        }
        notifyTrackChanged();
    }

    double getDeckPosition(int deckId) const {
        const Deck& d = (deckId == 0) ? deckA : deckB;
        if (d.isLoaded.load()) {
            return d.transportSource.getCurrentPosition();
        }
        return 0.0;
    }

    double getDeckLength(int deckId) const {
        const Deck& d = (deckId == 0) ? deckA : deckB;
        if (d.isLoaded.load()) {
            return d.transportSource.getLengthInSeconds();
        }
        return 0.0;
    }

    void setDeckPosition(int deckId, double seconds) {
        autoDjAdvanceLatched.store(false, std::memory_order_release);
        autoDjAdvancePending.store(false, std::memory_order_release);
        trackFinishLatched.store(false, std::memory_order_release);
        trackFinishPending.store(false, std::memory_order_release);
        juce::SpinLock::ScopedLockType al(audioLock);
        Deck& d = (deckId == 0) ? deckA : deckB;
        if (d.isLoaded.load()) {
            d.transportSource.setPosition(seconds);
        }
    }

    bool isDeckPlaying(int deckId) const {
        const Deck& d = (deckId == 0) ? deckA : deckB;
        return d.isPlaying.load();
    }

    bool isDeckLoaded(int deckId) const {
        const Deck& d = (deckId == 0) ? deckA : deckB;
        return d.isLoaded.load();
    }

    float getDeckBpm(int deckId) const {
        const Deck& d = (deckId == 0) ? deckA : deckB;
        return d.trackInfo.bpm;
    }

    float getDeckTempoRatio(int deckId) const {
        const Deck& d = (deckId == 0) ? deckA : deckB;
        return d.getTempoRatio();
    }

    void setDeckTempoRatio(int deckId, float ratio) {
        Deck& d = (deckId == 0) ? deckA : deckB;
        d.setTempoRatio(ratio);
        notifyTrackChanged();
    }

    void resetDeckTempo(int deckId) {
        Deck& d = (deckId == 0) ? deckA : deckB;
        d.setTempoRatio(1.0f);
        notifyTrackChanged();
    }

    void setBeatSyncEnabled(bool enabled) {
        beatSyncEnabled.store(enabled);
    }

    bool isBeatSyncEnabled() const {
        return beatSyncEnabled.load();
    }

    void setSyncMode(SyncMode mode) {
        syncMode.store(mode);
        saveBanksToSettings();
        notifyTrackChanged();
    }

    SyncMode getSyncMode() const {
        return syncMode.load();
    }

    void syncDeckToOther(int targetSlaveDeckId) {
        int masterDeckId = 1 - targetSlaveDeckId;
        Deck& master = (masterDeckId == 0) ? deckA : deckB;
        Deck& slave = (targetSlaveDeckId == 0) ? deckA : deckB;

        if (!master.isLoaded.load() || !slave.isLoaded.load()) return;
        float masterBpm = master.trackInfo.bpm;
        float slaveBpm = slave.trackInfo.bpm;

        if (masterBpm >= 40.0f && slaveBpm >= 40.0f) {
            float ratio = masterBpm / slaveBpm;
            slave.setTempoRatio(ratio);

            // If master is playing, quantize / align downbeat
            if (master.isPlaying.load()) {
                double masterPos = master.transportSource.getCurrentPosition();
                double beatPeriodMaster = 60.0 / masterBpm;
                double beatPhase = std::fmod(masterPos - master.trackInfo.firstBeatSeconds, beatPeriodMaster);
                if (beatPhase < 0.0) beatPhase += beatPeriodMaster;

                // Nudge slave so its beat phase matches master
                double slaveBeatPeriod = 60.0 / slaveBpm;
                double slavePos = slave.transportSource.getCurrentPosition();
                double currentSlavePhase = std::fmod(slavePos - slave.trackInfo.firstBeatSeconds, slaveBeatPeriod);
                if (currentSlavePhase < 0.0) currentSlavePhase += slaveBeatPeriod;

                double diff = beatPhase - currentSlavePhase;
                if (std::abs(diff) > 0.005) {
                    setDeckPosition(targetSlaveDeckId, juce::jmax(0.0, slavePos + diff));
                }
            }

            notifyTrackChanged();
        }
    }

    void triggerCrossfadeToDeck(int targetDeckId, float customDuration = -1.0f) {
        if (targetDeckId != 0 && targetDeckId != 1) return;
        Deck& target = (targetDeckId == 0) ? deckA : deckB;
        if (!target.isLoaded.load()) return;

        pauseFadeActive.store(false, std::memory_order_release);
        pauseFadeGain.store(1.0f, std::memory_order_relaxed);
        pauseFadeCompletePending.store(false, std::memory_order_release);

        // Auto Beat-Sync if enabled
        if (beatSyncEnabled.load()) {
            syncDeckToOther(targetDeckId);
        }

        // Start the target deck's transport if it isn't already running
        if (!target.transportSource.isPlaying()) {
            if (target.transportSource.hasStreamFinished()) {
                target.transportSource.setPosition(
                    target.trackInfo.cueInSeconds > 0.0 ? target.trackInfo.cueInSeconds : 0.0);
            }
            target.transportSource.start();
        }

        // Preserve any manual crossfader position as the fade starting point
        const float manualPos = manualCrossfadePos.load();
        if (manualPos >= 0.0f)
            crossfadeProgress.store(juce::jlimit(0.0f, 1.0f, manualPos));
        manualCrossfadePos.store(-1.0f);

        float dur = (customDuration > 0.0f) ? customDuration : crossfadeDurationSec.load();
        if (dur <= 0.05f) {
            isCrossfading.store(false);
            crossfadeProgress.store((targetDeckId == 0) ? 0.0f : 1.0f);
            activeDeckIndex.store(targetDeckId);
            target.isPlaying.store(true);
            stopDeckInternal(1 - targetDeckId);
            playing.store(true);
        } else {
            crossfadeDurationSec.store(dur);
            activeDeckIndex.store(targetDeckId);
            target.isPlaying.store(true);
            isCrossfading.store(true);
            playing.store(true);
        }
        notifyPlayStarted();
        notifyTrackChanged();
    }

    // --- Playlist & Bank Management ---
    void addTrack(const juce::File& file, const juce::String& title, double durationSeconds) {
        if (!file.existsAsFile()) return;
        TrackInfo info;
        info.file = file;
        info.title = title.isNotEmpty() ? title : file.getFileNameWithoutExtension();
        info.durationSeconds = durationSeconds;

        {
            juce::ScopedLock sl(bpmCacheLock);
            auto it = bpmCache.find(file.getFullPathName());
            if (it != bpmCache.end()) {
                info.bpm = it->second.bpm;
                info.firstBeatSeconds = it->second.firstBeatSeconds;
            }
        }

        int newIdx = 0;
        {
            juce::ScopedLock sl(playlistLock);
            playlist.push_back(info);
            newIdx = (int)playlist.size() - 1;
        }

        if (info.bpm <= 0.0f) {
            analyzeTrackBpm(newIdx, file);
        }

        notifyPlaylistChanged();
    }

    void addFile(const juce::File& file) {
        if (!kMp3DecksEnabled) return;
        if (!file.existsAsFile()) return;
        setLastFolder(file);
        juce::String ext = file.getFileExtension().toLowerCase();
        if (ext == ".mp3" || ext == ".wav" || ext == ".flac" || ext == ".ogg" || ext == ".aiff" || ext == ".m4a" || ext == ".aac") {
            TrackInfo info;
            info.file = file;
            info.title = file.getFileNameWithoutExtension();

            {
                juce::ScopedLock sl(bpmCacheLock);
                auto it = bpmCache.find(file.getFullPathName());
                if (it != bpmCache.end()) {
                    info.bpm = it->second.bpm;
                    info.firstBeatSeconds = it->second.firstBeatSeconds;
                }
            }

            std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(file));
            if (reader != nullptr) {
                info.durationSeconds = (double)reader->lengthInSamples / reader->sampleRate;
            }

            int newIdx = 0;
            {
                juce::ScopedLock sl(playlistLock);
                playlist.push_back(info);
                newIdx = (int)playlist.size() - 1;
            }

            if (info.bpm <= 0.0f) {
                analyzeTrackBpm(newIdx, file);
            }

            notifyPlaylistChanged();
        }
    }

    void addFolder(const juce::File& folder) {
        if (!folder.isDirectory()) return;
        setLastFolder(folder);
        auto files = folder.findChildFiles(juce::File::findFiles, false);
        for (const auto& f : files) {
            addFile(f);
        }
    }

    void removeTrack(int index) {
        juce::ScopedLock sl(playlistLock);
        if (index >= 0 && index < (int)playlist.size()) {
            playlist.erase(playlist.begin() + index);
            if (currentTrackIndex == index) {
                stop();
                currentTrackIndex = -1;
            } else if (currentTrackIndex > index) {
                currentTrackIndex--;
            }
            notifyPlaylistChanged();
        }
    }

    void moveTrack(int fromIndex, int toIndex) {
        juce::ScopedLock sl(playlistLock);
        int num = (int)playlist.size();
        if (fromIndex < 0 || fromIndex >= num || toIndex < 0 || toIndex >= num || fromIndex == toIndex) return;

        TrackInfo item = playlist[fromIndex];
        playlist.erase(playlist.begin() + fromIndex);
        playlist.insert(playlist.begin() + toIndex, item);

        if (currentTrackIndex == fromIndex) {
            currentTrackIndex = toIndex;
        } else if (fromIndex < currentTrackIndex && toIndex >= currentTrackIndex) {
            currentTrackIndex--;
        } else if (fromIndex > currentTrackIndex && toIndex <= currentTrackIndex) {
            currentTrackIndex++;
        }

        notifyPlaylistChanged();
    }

    void clearPlaylist() {
        stop();
        juce::ScopedLock sl(playlistLock);
        playlist.clear();
        currentTrackIndex = -1;
        notifyPlaylistChanged();
    }

    const std::vector<TrackInfo>& getPlaylist() const { return playlist; }
    std::vector<TrackInfo> getPlaylistSnapshot() const {
        juce::ScopedLock sl(playlistLock);
        return playlist;
    }
    int getCurrentTrackIndex() const { return currentTrackIndex; }

    void setTrackBpm(int trackIdx, float bpm) {
        juce::ScopedLock sl(playlistLock);
        if (trackIdx >= 0 && trackIdx < (int)playlist.size()) {
            playlist[trackIdx].bpm = bpm;
            auto path = playlist[trackIdx].file.getFullPathName();
            {
                juce::ScopedLock bl(bpmCacheLock);
                bpmCache[path].bpm = bpm;
                bpmCache[path].firstBeatSeconds = playlist[trackIdx].firstBeatSeconds;
                saveBpmCache();
            }
            Fanfare::LibraryDatabase::getInstance().updateBpm(path, bpm, playlist[trackIdx].firstBeatSeconds);
            notifyPlaylistChanged();
        }
    }

    void setTrackCueIn(int trackIndex, double cueInSec) {
        juce::ScopedLock sl(playlistLock);
        if (trackIndex >= 0 && trackIndex < (int)playlist.size()) {
            playlist[trackIndex].cueInSeconds = juce::jmax(0.0, cueInSec);
            auto fullPath = playlist[trackIndex].file.getFullPathName();
            {
                juce::ScopedLock bl(bpmCacheLock);
                bpmCache[fullPath].cueInSeconds = playlist[trackIndex].cueInSeconds;
                saveBpmCache();
            }
            Fanfare::LibraryDatabase::getInstance().updateCues(fullPath, playlist[trackIndex].cueInSeconds, playlist[trackIndex].cueOutSeconds);
            if (currentTrackIndex == trackIndex) {
                int activeIdx = activeDeckIndex.load();
                Deck& curDeck = (activeIdx == 0) ? deckA : deckB;
                curDeck.trackInfo.cueInSeconds = playlist[trackIndex].cueInSeconds;
            }
            notifyPlaylistChanged();
            notifyTrackChanged();
        }
    }

    void setTrackCueOut(int trackIndex, double cueOutSec) {
        juce::ScopedLock sl(playlistLock);
        if (trackIndex >= 0 && trackIndex < (int)playlist.size()) {
            playlist[trackIndex].cueOutSeconds = juce::jmax(0.0, cueOutSec);
            auto fullPath = playlist[trackIndex].file.getFullPathName();
            {
                juce::ScopedLock bl(bpmCacheLock);
                bpmCache[fullPath].cueOutSeconds = playlist[trackIndex].cueOutSeconds;
                saveBpmCache();
            }
            Fanfare::LibraryDatabase::getInstance().updateCues(fullPath, playlist[trackIndex].cueInSeconds, playlist[trackIndex].cueOutSeconds);
            if (currentTrackIndex == trackIndex) {
                int activeIdx = activeDeckIndex.load();
                Deck& curDeck = (activeIdx == 0) ? deckA : deckB;
                curDeck.trackInfo.cueOutSeconds = playlist[trackIndex].cueOutSeconds;
            }
            notifyPlaylistChanged();
            notifyTrackChanged();
        }
    }

    void clearTrackCues(int trackIndex) {
        juce::ScopedLock sl(playlistLock);
        if (trackIndex >= 0 && trackIndex < (int)playlist.size()) {
            playlist[trackIndex].cueInSeconds = 0.0;
            playlist[trackIndex].cueOutSeconds = 0.0;
            auto fullPath = playlist[trackIndex].file.getFullPathName();
            {
                juce::ScopedLock bl(bpmCacheLock);
                bpmCache[fullPath].cueInSeconds = 0.0;
                bpmCache[fullPath].cueOutSeconds = 0.0;
                saveBpmCache();
            }
            Fanfare::LibraryDatabase::getInstance().updateCues(fullPath, 0.0, 0.0);
            if (currentTrackIndex == trackIndex) {
                int activeIdx = activeDeckIndex.load();
                Deck& curDeck = (activeIdx == 0) ? deckA : deckB;
                curDeck.trackInfo.cueInSeconds = 0.0;
                curDeck.trackInfo.cueOutSeconds = 0.0;
            }
            notifyPlaylistChanged();
            notifyTrackChanged();
        }
    }

    void setDeckCueIn(int deckId) {
        Deck& d = (deckId == 0) ? deckA : deckB;
        if (d.isLoaded.load()) {
            double curPos = d.transportSource.getCurrentPosition();
            d.trackInfo.cueInSeconds = curPos;
            juce::String path = d.trackInfo.file.getFullPathName();
            {
                juce::ScopedLock bl(bpmCacheLock);
                bpmCache[path].cueInSeconds = curPos;
                saveBpmCache();
            }
            Fanfare::LibraryDatabase::getInstance().updateCues(path, curPos, d.trackInfo.cueOutSeconds);
            {
                juce::ScopedLock pl(playlistLock);
                for (auto& t : playlist) {
                    if (t.file.getFullPathName() == path) {
                        t.cueInSeconds = curPos;
                    }
                }
            }
            notifyPlaylistChanged();
            notifyTrackChanged();
        }
    }

    void setDeckCueOut(int deckId) {
        Deck& d = (deckId == 0) ? deckA : deckB;
        if (d.isLoaded.load()) {
            double curPos = d.transportSource.getCurrentPosition();
            d.trackInfo.cueOutSeconds = curPos;
            juce::String path = d.trackInfo.file.getFullPathName();
            {
                juce::ScopedLock bl(bpmCacheLock);
                bpmCache[path].cueOutSeconds = curPos;
                saveBpmCache();
            }
            Fanfare::LibraryDatabase::getInstance().updateCues(path, d.trackInfo.cueInSeconds, curPos);
            {
                juce::ScopedLock pl(playlistLock);
                for (auto& t : playlist) {
                    if (t.file.getFullPathName() == path) {
                        t.cueOutSeconds = curPos;
                    }
                }
            }
            notifyPlaylistChanged();
            notifyTrackChanged();
        }
    }

    void clearDeckCues(int deckId) {
        Deck& d = (deckId == 0) ? deckA : deckB;
        if (d.isLoaded.load()) {
            d.trackInfo.cueInSeconds = 0.0;
            d.trackInfo.cueOutSeconds = 0.0;
            juce::String path = d.trackInfo.file.getFullPathName();
            {
                juce::ScopedLock bl(bpmCacheLock);
                bpmCache[path].cueInSeconds = 0.0;
                bpmCache[path].cueOutSeconds = 0.0;
                saveBpmCache();
            }
            Fanfare::LibraryDatabase::getInstance().updateCues(path, 0.0, 0.0);
            {
                juce::ScopedLock pl(playlistLock);
                for (auto& t : playlist) {
                    if (t.file.getFullPathName() == path) {
                        t.cueInSeconds = 0.0;
                        t.cueOutSeconds = 0.0;
                    }
                }
            }
            notifyPlaylistChanged();
            notifyTrackChanged();
        }
    }

    double getTotalPlaylistEffectiveDuration() const {
        juce::ScopedLock sl(playlistLock);
        double total = 0.0;
        float xfade = crossfadeDurationSec.load();
        for (size_t i = 0; i < playlist.size(); ++i) {
            double dur = playlist[i].getEffectiveDuration();
            if (i > 0) dur = juce::jmax(0.0, dur - (double)xfade);
            total += dur;
        }
        return total;
    }

    // --- Smart Sequence & Playlist Arranging Algorithms ---
    void sortPlaylistByBpm(bool ascending) {
        juce::ScopedLock sl(playlistLock);
        if (playlist.size() <= 1) return;

        juce::String currentPath;
        if (currentTrackIndex >= 0 && currentTrackIndex < (int)playlist.size()) {
            currentPath = playlist[currentTrackIndex].file.getFullPathName();
        }

        std::stable_sort(playlist.begin(), playlist.end(), [ascending](const TrackInfo& a, const TrackInfo& b) {
            float bpmA = (a.bpm > 0.0f) ? a.bpm : (ascending ? 9999.0f : -9999.0f);
            float bpmB = (b.bpm > 0.0f) ? b.bpm : (ascending ? 9999.0f : -9999.0f);
            return ascending ? (bpmA < bpmB) : (bpmA > bpmB);
        });

        // Re-locate currentTrackIndex
        if (currentPath.isNotEmpty()) {
            for (int i = 0; i < (int)playlist.size(); ++i) {
                if (playlist[i].file.getFullPathName() == currentPath) {
                    currentTrackIndex = i;
                    break;
                }
            }
        }

        notifyPlaylistChanged();
    }

    void sortPlaylistMinimalDelta(int startTrackIndex = 0) {
        juce::ScopedLock sl(playlistLock);
        int n = (int)playlist.size();
        if (n <= 2) return;

        startTrackIndex = juce::jlimit(0, n - 1, startTrackIndex);
        juce::String currentPath;
        if (currentTrackIndex >= 0 && currentTrackIndex < n) {
            currentPath = playlist[currentTrackIndex].file.getFullPathName();
        }

        std::vector<TrackInfo> remaining = playlist;
        std::vector<TrackInfo> ordered;
        ordered.reserve(n);

        ordered.push_back(remaining[startTrackIndex]);
        remaining.erase(remaining.begin() + startTrackIndex);

        auto bpmDist = [](float a, float b) -> float {
            if (a <= 0.0f || b <= 0.0f) return 50.0f;
            float dDirect = std::abs(a - b);
            float dDouble = std::abs(a * 2.0f - b);
            float dHalf = std::abs(a * 0.5f - b);
            return juce::jmin(dDirect, juce::jmin(dDouble, dHalf));
        };

        while (!remaining.empty()) {
            float lastBpm = ordered.back().bpm;
            int bestIdx = 0;
            float bestDist = 99999.0f;

            for (int i = 0; i < (int)remaining.size(); ++i) {
                float dist = bpmDist(lastBpm, remaining[i].bpm);
                if (dist < bestDist) {
                    bestDist = dist;
                    bestIdx = i;
                }
            }

            ordered.push_back(remaining[bestIdx]);
            remaining.erase(remaining.begin() + bestIdx);
        }

        playlist = ordered;

        if (currentPath.isNotEmpty()) {
            for (int i = 0; i < (int)playlist.size(); ++i) {
                if (playlist[i].file.getFullPathName() == currentPath) {
                    currentTrackIndex = i;
                    break;
                }
            }
        }

        notifyPlaylistChanged();
    }

    void sortPlaylistEnergyWave() {
        juce::ScopedLock sl(playlistLock);
        int n = (int)playlist.size();
        if (n <= 2) return;

        juce::String currentPath;
        if (currentTrackIndex >= 0 && currentTrackIndex < n) {
            currentPath = playlist[currentTrackIndex].file.getFullPathName();
        }

        // Partition into 3 tiers: Warmup (<105 BPM), Mid (105-122 BPM), Peak (>122 BPM)
        std::vector<TrackInfo> warmup, mid, peak, unknown;
        for (const auto& t : playlist) {
            if (t.bpm <= 0.0f) unknown.push_back(t);
            else if (t.bpm < 105.0f) warmup.push_back(t);
            else if (t.bpm <= 122.0f) mid.push_back(t);
            else peak.push_back(t);
        }

        auto bpmAsc = [](const TrackInfo& a, const TrackInfo& b) { return a.bpm < b.bpm; };
        std::stable_sort(warmup.begin(), warmup.end(), bpmAsc);
        std::stable_sort(mid.begin(), mid.end(), bpmAsc);
        std::stable_sort(peak.begin(), peak.end(), bpmAsc);

        // Build Wave 1 & Wave 2
        std::vector<TrackInfo> ordered;
        ordered.reserve(n);

        auto takeFrom = [](std::vector<TrackInfo>& src, size_t count, std::vector<TrackInfo>& dst) {
            size_t take = juce::jmin(count, src.size());
            for (size_t i = 0; i < take; ++i) {
                dst.push_back(src[0]);
                src.erase(src.begin());
            }
        };

        // Wave 1: First half of warmup, first half of mid, first half of peak
        takeFrom(warmup, (warmup.size() + 1) / 2, ordered);
        takeFrom(mid, (mid.size() + 1) / 2, ordered);
        takeFrom(peak, (peak.size() + 1) / 2, ordered);

        // Wave 2: Remaining warmup/mid, then peak crescendo
        takeFrom(warmup, warmup.size(), ordered);
        takeFrom(mid, mid.size(), ordered);
        takeFrom(peak, peak.size(), ordered);

        // Append any unanalyzed tracks
        for (const auto& u : unknown) ordered.push_back(u);

        playlist = ordered;

        if (currentPath.isNotEmpty()) {
            for (int i = 0; i < (int)playlist.size(); ++i) {
                if (playlist[i].file.getFullPathName() == currentPath) {
                    currentTrackIndex = i;
                    break;
                }
            }
        }

        notifyPlaylistChanged();
    }

    void fitPlaylistToDuration(double targetMinutes) {
        juce::ScopedLock sl(playlistLock);
        if (playlist.empty() || targetMinutes <= 0.0) return;

        double targetSeconds = targetMinutes * 60.0;
        double accum = 0.0;
        float xfade = crossfadeDurationSec.load();

        std::vector<TrackInfo> fitted;
        for (size_t i = 0; i < playlist.size(); ++i) {
            double eff = playlist[i].getEffectiveDuration();
            if (i > 0) eff = juce::jmax(0.0, eff - (double)xfade);
            
            if (accum + eff <= targetSeconds + 45.0 || fitted.empty()) {
                fitted.push_back(playlist[i]);
                accum += eff;
                if (accum >= targetSeconds - 15.0) break;
            }
        }

        if (!fitted.empty()) {
            playlist = fitted;
            if (currentTrackIndex >= (int)playlist.size()) {
                currentTrackIndex = 0;
            }
            notifyPlaylistChanged();
        }
    }

    // --- Playlist Preset Banks ---
    void initializeDefaultBanks() {
        banks.clear();
        banks.push_back({ 0, "HITS", "", {} });
        banks.push_back({ 1, "OLDIES", "", {} });
        banks.push_back({ 2, "DINNER", "", {} });
        banks.push_back({ 3, "DANCE", "", {} });
        banks.push_back({ 4, "BALLADS", "", {} });
        banks.push_back({ 5, "BREAK", "", {} });
    }

    const std::vector<PlaylistBank>& getBanks() const { return banks; }
    std::vector<PlaylistBank> getBanksSnapshot() const {
        juce::ScopedLock sl(playlistLock);
        return banks;
    }

    void assignBankFolder(int bankIndex, const juce::File& folder, const juce::String& optionalName = "") {
        if (bankIndex < 0 || bankIndex >= (int)banks.size()) return;
        if (!folder.isDirectory()) return;

        banks[bankIndex].folderPath = folder.getFullPathName();
        if (optionalName.isNotEmpty()) {
            banks[bankIndex].name = optionalName;
        }

        banks[bankIndex].tracks.clear();
        auto files = folder.findChildFiles(juce::File::findFiles, false);
        for (const auto& f : files) {
            juce::String ext = f.getFileExtension().toLowerCase();
            if (ext == ".mp3" || ext == ".wav" || ext == ".flac" || ext == ".ogg" || ext == ".aiff" || ext == ".m4a" || ext == ".aac") {
                TrackInfo info;
                info.file = f;
                info.title = f.getFileNameWithoutExtension();
                std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(f));
                if (reader != nullptr) {
                    info.durationSeconds = (double)reader->lengthInSamples / reader->sampleRate;
                }
                {
                    juce::ScopedLock sl(bpmCacheLock);
                    auto it = bpmCache.find(f.getFullPathName());
                    if (it != bpmCache.end()) {
                        info.bpm = it->second.bpm;
                        info.firstBeatSeconds = it->second.firstBeatSeconds;
                        info.cueInSeconds = it->second.cueInSeconds;
                        info.cueOutSeconds = it->second.cueOutSeconds;
                    }
                }
                banks[bankIndex].tracks.push_back(info);
            }
        }

        saveBanksToSettings();
        notifyBanksChanged();
    }

    void loadBank(int bankIndex, bool startPlaying = true) {
        if (bankIndex < 0 || bankIndex >= (int)banks.size()) return;
        const auto& bank = banks[bankIndex];

        std::vector<TrackInfo> newTracks = bank.tracks;
        if (newTracks.empty() && bank.folderPath.isNotEmpty()) {
            juce::File f(bank.folderPath);
            if (f.isDirectory()) {
                assignBankFolder(bankIndex, f, bank.name);
                newTracks = banks[bankIndex].tracks;
            }
        }

        if (newTracks.empty()) return;

        activeBankIndex = bankIndex;
        bool wasPlaying = playing.load();

        {
            juce::ScopedLock sl(playlistLock);
            playlist = newTracks;
            currentTrackIndex = 0;
        }

        notifyPlaylistChanged();
        notifyBanksChanged();

        // Trigger background BPM detection for unanalyzed tracks in bank
        for (int i = 0; i < (int)playlist.size(); ++i) {
            if (playlist[i].bpm <= 0.0f) {
                analyzeTrackBpm(i, playlist[i].file);
            }
        }

        if (startPlaying || wasPlaying) {
            playTrack(0, true);
        }
    }

    int getActiveBankIndex() const { return activeBankIndex; }

    void saveBanksToSettings() {
        auto playlistsDir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Fanfare").getChildFile("Playlists");
        if (!playlistsDir.exists()) playlistsDir.createDirectory();

        auto file = playlistsDir.getChildFile("playlist_banks.json");
        auto* root = new juce::DynamicObject();
        juce::Array<juce::var> bankArray;

        for (const auto& b : banks) {
            auto* bo = new juce::DynamicObject();
            bo->setProperty("index", b.index);
            bo->setProperty("name", b.name);
            bo->setProperty("folderPath", b.folderPath);
            bankArray.add(juce::var(bo));
        }

        root->setProperty("banks", bankArray);
        root->setProperty("crossfadeSec", (double)crossfadeDurationSec.load());
        root->setProperty("autoDj", autoDjEnabled.load());
        root->setProperty("beatSync", beatSyncEnabled.load());
        root->setProperty("syncMode", (int)syncMode.load());

        file.replaceWithText(juce::JSON::toString(juce::var(root)));
    }

    void loadBanksFromSettings() {
        auto file = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Fanfare").getChildFile("Playlists").getChildFile("playlist_banks.json");
        if (!file.existsAsFile()) return;

        auto parsed = juce::JSON::parse(file);
        if (parsed.isObject()) {
            crossfadeDurationSec.store((float)parsed.getProperty("crossfadeSec", 4.0));
            autoDjEnabled.store((bool)parsed.getProperty("autoDj", true));
            beatSyncEnabled.store((bool)parsed.getProperty("beatSync", false));
            syncMode.store((SyncMode)(int)parsed.getProperty("syncMode", 0));

            if (auto* arr = parsed.getProperty("banks", juce::var()).getArray()) {
                for (int i = 0; i < arr->size() && i < (int)banks.size(); ++i) {
                    const auto& v = arr->getReference(i);
                    if (v.isObject()) {
                        banks[i].name = v.getProperty("name", banks[i].name).toString();
                        banks[i].folderPath = v.getProperty("folderPath", "").toString();
                        if (banks[i].folderPath.isNotEmpty()) {
                            juce::File dir(banks[i].folderPath);
                            if (dir.isDirectory()) {
                                assignBankFolder(i, dir, banks[i].name);
                            }
                        }
                    }
                }
            }
        }
    }

    // --- State Accessors & Controls ---
    bool isPlaying() const { return playing.load(); }

    bool hasLoadedTrack() const { return isDeckLoaded(0) || isDeckLoaded(1); }

    int getPlaylistCount() const {
        juce::ScopedLock sl(playlistLock);
        return (int)playlist.size();
    }

    bool hasAnyTracks() const {
        if (isDeckLoaded(0) || isDeckLoaded(1))
            return true;
        juce::ScopedLock sl(playlistLock);
        return !playlist.empty();
    }

    juce::String getCurrentOrFirstTrackTitle() const {
        const int activeIdx = activeDeckIndex.load();
        const Deck& activeDeck = (activeIdx == 0) ? deckA : deckB;
        if (activeDeck.isLoaded.load() && activeDeck.trackInfo.title.isNotEmpty())
            return activeDeck.trackInfo.title;
        const Deck& otherDeck = (activeIdx == 0) ? deckB : deckA;
        if (otherDeck.isLoaded.load() && otherDeck.trackInfo.title.isNotEmpty())
            return otherDeck.trackInfo.title;
        juce::ScopedLock sl(playlistLock);
        if (!playlist.empty()) {
            const int idx = juce::jlimit(0, (int)playlist.size() - 1, currentTrackIndex);
            return playlist[(size_t)idx].title;
        }
        return {};
    }
    
    double getPosition() const {
        return getDeckPosition(activeDeckIndex.load());
    }

    double getLength() const {
        return getDeckLength(activeDeckIndex.load());
    }

    void setPosition(double seconds) {
        setDeckPosition(activeDeckIndex.load(), seconds);
    }

    void setGain(float g) { gain.store(juce::jlimit(0.0f, 2.0f, g)); }
    float getGain() const { return gain.load(); }

    void setCrossfadeDuration(float seconds) { crossfadeDurationSec.store(juce::jlimit(0.0f, 15.0f, seconds)); }
    float getCrossfadeDuration() const { return crossfadeDurationSec.load(); }

    void setAutoDjEnabled(bool enabled) { autoDjEnabled.store(enabled); }
    bool isAutoDjEnabled() const { return autoDjEnabled.load(); }

    void setManualCrossfadePos(float pos) {
        const float clamped = juce::jlimit(0.0f, 1.0f, pos);
        isCrossfading.store(false);
        crossfadeProgress.store(clamped);
        manualCrossfadePos.store(clamped);
    }
    float getManualCrossfadePos() const { return manualCrossfadePos.load(); }

    float getDeckAGain() const { return deckA.gain.load(); }
    float getDeckBGain() const { return deckB.gain.load(); }
    int getActiveDeckIndex() const { return activeDeckIndex.load(); }
    bool getIsCrossfading() const { return isCrossfading.load(); }
    const TrackInfo& getDeckATrack() const { return deckA.trackInfo; }
    const TrackInfo& getDeckBTrack() const { return deckB.trackInfo; }

    void setLoopMode(LoopMode mode) { loopMode = mode; }
    LoopMode getLoopMode() const { return loopMode; }

    void setShuffleEnabled(bool s) { shuffleEnabled = s; }
    bool isShuffleEnabled() const { return shuffleEnabled; }

    void setLevelerEnabled(bool enabled) { levelerEnabled.store(enabled); }
    bool isLevelerEnabled() const { return levelerEnabled.load(); }
    FanfareDSP::SimpleComp& getLevelerReference() { return levelerL; }

    juce::File getLastFolder() const {
        if (lastFolderPath.isNotEmpty()) {
            juce::File f(lastFolderPath);
            if (f.exists()) return f.isDirectory() ? f : f.getParentDirectory();
        }
        return juce::File::getSpecialLocation(juce::File::userMusicDirectory);
    }

    void setLastFolder(const juce::File& f) {
        if (f.exists()) {
            juce::File dir = f.isDirectory() ? f : f.getParentDirectory();
            lastFolderPath = dir.getFullPathName();
            saveLastFolderToSettings();
        }
    }

    void saveLastFolderToSettings() {
        auto appData = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Fanfare");
        if (!appData.exists()) appData.createDirectory();
        auto settingsFile = appData.getChildFile("mp3_last_folder.txt");
        settingsFile.replaceWithText(lastFolderPath);
    }

    void loadLastFolderFromSettings() {
        auto settingsFile = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Fanfare").getChildFile("mp3_last_folder.txt");
        if (settingsFile.existsAsFile()) {
            lastFolderPath = settingsFile.loadFileAsString().trim();
        }
    }

    void savePlaylist(const juce::File& targetFile) const {
        juce::ScopedLock sl(playlistLock);
        juce::File file = targetFile;
        if (file.getFileExtension().isEmpty()) {
            file = file.withFileExtension("m3u");
        }

        if (file.getFileExtension().equalsIgnoreCase(".json")) {
            auto* obj = new juce::DynamicObject();
            juce::Array<juce::var> arr;
            for (const auto& t : playlist) {
                auto* to = new juce::DynamicObject();
                to->setProperty("path", t.file.getFullPathName());
                to->setProperty("title", t.title);
                to->setProperty("duration", t.durationSeconds);
                to->setProperty("bpm", (double)t.bpm);
                to->setProperty("cueIn", t.cueInSeconds);
                to->setProperty("cueOut", t.cueOutSeconds);
                arr.add(juce::var(to));
            }
            obj->setProperty("tracks", arr);
            file.replaceWithText(juce::JSON::toString(juce::var(obj)));
        } else {
            // Extended M3U playlist format with Fanfare BPM & cue point tags
            juce::String text = "#EXTM3U\n";
            for (const auto& t : playlist) {
                text += "#EXTINF:" + juce::String((int)t.durationSeconds) + "," + t.title + "\n";
                if (t.bpm > 0.0f || t.hasCues()) {
                    text += "#EXT-FANFARE:bpm=" + juce::String(t.bpm, 1) + 
                            ",cue_in=" + juce::String(t.cueInSeconds, 2) + 
                            ",cue_out=" + juce::String(t.cueOutSeconds, 2) + "\n";
                }
                text += t.file.getFullPathName() + "\n";
            }
            file.replaceWithText(text);
        }
    }

    void loadPlaylist(const juce::File& file) {
        if (!file.existsAsFile()) return;
        clearPlaylist();

        // Check if file content is JSON
        auto text = file.loadFileAsString();
        if (text.trimStart().startsWithChar('{')) {
            auto parsed = juce::JSON::parse(file);
            if (auto* obj = parsed.getDynamicObject()) {
                if (auto* arr = obj->getProperty("tracks").getArray()) {
                    for (const auto& v : *arr) {
                        if (auto* to = v.getDynamicObject()) {
                            juce::File f(to->getProperty("path").toString());
                            if (f.existsAsFile()) {
                                TrackInfo info;
                                info.file = f;
                                info.title = to->getProperty("title").toString();
                                if (info.title.isEmpty()) info.title = f.getFileNameWithoutExtension();
                                info.durationSeconds = (double)to->getProperty("duration");
                                info.bpm = (float)(double)to->getProperty("bpm");
                                info.cueInSeconds = (double)to->getProperty("cueIn");
                                info.cueOutSeconds = (double)to->getProperty("cueOut");
                                {
                                    juce::ScopedLock pl(playlistLock);
                                    playlist.push_back(info);
                                }
                            }
                        }
                    }
                    notifyPlaylistChanged();
                    return;
                }
            }
        }

        // Otherwise parse as Extended M3U or path list
        juce::StringArray lines;
        file.readLines(lines);
        float nextBpm = 0.0f;
        double nextCueIn = 0.0, nextCueOut = 0.0;

        for (const auto& line : lines) {
            auto trimmed = line.trim();
            if (trimmed.isEmpty()) continue;

            if (trimmed.startsWithIgnoreCase("#EXT-FANFARE:")) {
                auto tagData = trimmed.substring(13);
                juce::StringArray pairs;
                pairs.addTokens(tagData, ",;", "\"");
                for (const auto& p : pairs) {
                    if (p.startsWithIgnoreCase("bpm=")) nextBpm = (float)p.substring(4).getDoubleValue();
                    else if (p.startsWithIgnoreCase("cue_in=")) nextCueIn = p.substring(7).getDoubleValue();
                    else if (p.startsWithIgnoreCase("cue_out=")) nextCueOut = p.substring(8).getDoubleValue();
                }
            } else if (!trimmed.startsWith("#")) {
                juce::File f(trimmed);
                if (!juce::File::isAbsolutePath(trimmed)) {
                    f = file.getParentDirectory().getChildFile(trimmed);
                }
                if (f.existsAsFile()) {
                    TrackInfo info;
                    info.file = f;
                    info.title = f.getFileNameWithoutExtension();
                    info.bpm = nextBpm;
                    info.cueInSeconds = nextCueIn;
                    info.cueOutSeconds = nextCueOut;

                    std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(f));
                    if (reader != nullptr) {
                        info.durationSeconds = (double)reader->lengthInSamples / reader->sampleRate;
                    }
                    {
                        juce::ScopedLock pl(playlistLock);
                        playlist.push_back(info);
                    }
                    if (info.bpm <= 0.0f) {
                        analyzeTrackBpm((int)playlist.size() - 1, f);
                    }
                }
                nextBpm = 0.0f;
                nextCueIn = 0.0;
                nextCueOut = 0.0;
            }
        }
        notifyPlaylistChanged();
    }

    void loadBpmCache() {
        Fanfare::LibraryDatabase::getInstance().open();

        auto file = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Fanfare").getChildFile("Playlists").getChildFile("bpm_cache.json");
        if (file.existsAsFile()) {
            Fanfare::LibraryDatabase::getInstance().autoMigrateFromJson(file);
        }

        auto records = Fanfare::LibraryDatabase::getInstance().getAllTracks();
        juce::ScopedLock sl(bpmCacheLock);
        bpmCache.clear();
        for (const auto& r : records) {
            CachedBpm cb;
            cb.bpm = r.bpm;
            cb.firstBeatSeconds = r.firstBeatSeconds;
            cb.cueInSeconds = r.cueInSeconds;
            cb.cueOutSeconds = r.cueOutSeconds;
            bpmCache[r.filePath] = cb;
        }
    }

private:
    struct CachedBpm {
        float bpm = 0.0f;
        double firstBeatSeconds = 0.0;
        double cueInSeconds = 0.0;
        double cueOutSeconds = 0.0;
    };

    void saveBpmCache() {
        auto playlistsDir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Fanfare").getChildFile("Playlists");
        if (!playlistsDir.exists()) playlistsDir.createDirectory();
        auto file = playlistsDir.getChildFile("bpm_cache.json");

        juce::DynamicObject::Ptr root = new juce::DynamicObject();
        {
            juce::ScopedLock sl(bpmCacheLock);
            for (const auto& pair : bpmCache) {
                juce::DynamicObject::Ptr bo = new juce::DynamicObject();
                bo->setProperty("bpm", (double)pair.second.bpm);
                bo->setProperty("firstBeat", pair.second.firstBeatSeconds);
                bo->setProperty("cueIn", pair.second.cueInSeconds);
                bo->setProperty("cueOut", pair.second.cueOutSeconds);
                root->setProperty(pair.first, juce::var(bo.get()));
            }
        }
        file.replaceWithText(juce::JSON::toString(juce::var(root.get())));
    }

    void analyzeTrackBpm(int trackIndex, const juce::File& file) {
        if (!file.existsAsFile()) return;
        juce::String fullPath = file.getFullPathName();

        // Check SQLite / memory cache first
        {
            juce::ScopedLock sl(bpmCacheLock);
            auto it = bpmCache.find(fullPath);
            if (it != bpmCache.end()) {
                juce::ScopedLock pl(playlistLock);
                if (trackIndex >= 0 && trackIndex < (int)playlist.size()) {
                    playlist[trackIndex].bpm = it->second.bpm;
                    playlist[trackIndex].firstBeatSeconds = it->second.firstBeatSeconds;
                    playlist[trackIndex].cueInSeconds = it->second.cueInSeconds;
                    playlist[trackIndex].cueOutSeconds = it->second.cueOutSeconds;
                    notifyPlaylistChanged();
                }
                return;
            }
        }

        // Launch background BPM detection with lifetime token + message-thread marshaling
        auto alive = aliveToken;
        BpmDetector::detectBpmAsync(formatManager, file, [this, alive, fullPath, trackIndex](const BpmDetector::BpmResult& res) {
            if (!alive || !alive->load(std::memory_order_acquire) || !res.success || res.bpm <= 0.0f)
                return;

            Fanfare::LibraryDatabase::getInstance().updateBpm(fullPath, res.bpm, res.firstBeatSeconds);

            juce::MessageManager::callAsync([this, alive, fullPath, trackIndex, res]() {
                if (!alive || !alive->load(std::memory_order_acquire) || isShuttingDown.load())
                    return;
                {
                    juce::ScopedLock sl(bpmCacheLock);
                    bpmCache[fullPath].bpm = res.bpm;
                    bpmCache[fullPath].firstBeatSeconds = res.firstBeatSeconds;
                    saveBpmCache();
                }
                {
                    juce::ScopedLock pl(playlistLock);
                    if (trackIndex >= 0 && trackIndex < (int)playlist.size() && playlist[trackIndex].file.getFullPathName() == fullPath) {
                        playlist[trackIndex].bpm = res.bpm;
                        playlist[trackIndex].firstBeatSeconds = res.firstBeatSeconds;
                    }
                }
                {
                    juce::SpinLock::ScopedLockType al(audioLock);
                    if (deckA.isLoaded.load() && deckA.trackInfo.file.getFullPathName() == fullPath) {
                        deckA.trackInfo.bpm = res.bpm;
                        deckA.trackInfo.firstBeatSeconds = res.firstBeatSeconds;
                    }
                    if (deckB.isLoaded.load() && deckB.trackInfo.file.getFullPathName() == fullPath) {
                        deckB.trackInfo.bpm = res.bpm;
                        deckB.trackInfo.firstBeatSeconds = res.firstBeatSeconds;
                    }
                }
                notifyPlaylistChanged();
                notifyTrackChanged();
            });
        });
    }

public:
    // --- Backing Track Engine API ---
    void setPlayerMode(PlayerMode m) {
        playerMode.store(m, std::memory_order_relaxed);
        if (m == PlayerMode::BackingTrack) {
            activeDeckIndex.store(0);
            crossfadeProgress.store(0.0f);
            isCrossfading.store(false);
        }
        notifyTrackChanged();
    }
    PlayerMode getPlayerMode() const { return playerMode.load(std::memory_order_relaxed); }

    bool hasBackingTrackForMidi() const {
        return getPlayerMode() == PlayerMode::BackingTrack && isDeckLoaded(0);
    }

    bool isBackingTrackFadePending() const {
        return isFadingOutToPause() || pauseFadeCompletePending.load(std::memory_order_acquire);
    }

    void setSplitRouting(SplitRouting r) {
        splitRouting.store(r, std::memory_order_relaxed);
        notifyTrackChanged();
    }
    SplitRouting getSplitRouting() const { return splitRouting.load(std::memory_order_relaxed); }

    void setPitchSemitones(int st) {
        int clamped = juce::jlimit(-6, 6, st);
        pitchSemitones.store(clamped, std::memory_order_relaxed);
        deckA.pitchSemitones.store(clamped, std::memory_order_relaxed);
        deckB.pitchSemitones.store(clamped, std::memory_order_relaxed);
        notifyTrackChanged();
    }
    int getPitchSemitones() const { return pitchSemitones.load(std::memory_order_relaxed); }

    void setCountInBars(int bars) {
        countInBars.store(juce::jlimit(0, 2, bars), std::memory_order_relaxed);
        notifyTrackChanged();
    }
    int getCountInBars() const { return countInBars.load(std::memory_order_relaxed); }
    bool isCountingIn() const { return countInActive.load(std::memory_order_acquire); }

    void setQuantizeMarkers(bool q) { quantizeMarkers.store(q, std::memory_order_relaxed); }
    bool isQuantizeMarkers() const { return quantizeMarkers.load(std::memory_order_relaxed); }

    void setBoundTrackPath(const juce::String& p) { boundTrackPath = p; }
    juce::String getBoundTrackPath() const { return boundTrackPath; }

    std::vector<SectionMarker> getSectionMarkers() const {
        juce::SpinLock::ScopedLockType al(audioLock);
        return deckA.trackInfo.markers;
    }

    void setSectionMarkers(const std::vector<SectionMarker>& newMarkers) {
        {
            juce::SpinLock::ScopedLockType al(audioLock);
            deckA.trackInfo.markers = newMarkers;
            std::sort(deckA.trackInfo.markers.begin(), deckA.trackInfo.markers.end(),
                      [](const SectionMarker& a, const SectionMarker& b) { return a.timeSeconds < b.timeSeconds; });
        }
        loopSectionIndex.store(-1, std::memory_order_release);
        queuedMarkerIndex.store(-1, std::memory_order_release);
        notifyTrackChanged();
    }

    void addSectionMarkerAtPlayhead(const juce::String& name) {
        double pos = deckA.isLoaded.load() ? deckA.transportSource.getCurrentPosition() : 0.0;
        {
            juce::SpinLock::ScopedLockType al(audioLock);
            SectionMarker m;
            m.name = name.isNotEmpty() ? name : ("Marker " + juce::String((int)deckA.trackInfo.markers.size() + 1));
            m.timeSeconds = juce::jmax(0.0, pos);
            deckA.trackInfo.markers.push_back(m);
            std::sort(deckA.trackInfo.markers.begin(), deckA.trackInfo.markers.end(),
                      [](const SectionMarker& a, const SectionMarker& b) { return a.timeSeconds < b.timeSeconds; });
        }
        notifyTrackChanged();
    }

    void removeSectionMarker(int idx) {
        {
            juce::SpinLock::ScopedLockType al(audioLock);
            if (idx >= 0 && idx < (int)deckA.trackInfo.markers.size())
                deckA.trackInfo.markers.erase(deckA.trackInfo.markers.begin() + idx);
        }
        if (loopSectionIndex.load() == idx) loopSectionIndex.store(-1);
        if (queuedMarkerIndex.load() == idx) queuedMarkerIndex.store(-1);
        notifyTrackChanged();
    }

    void jumpToMarker(int idx) {
        if (!deckA.isLoaded.load()) return;
        if (idx < 0 || idx >= (int)deckA.trackInfo.markers.size()) return;
        if (deckA.isPlaying.load() && quantizeMarkers.load(std::memory_order_relaxed) && deckA.trackInfo.bpm >= 40.0f) {
            queuedMarkerIndex.store(idx, std::memory_order_release);
        } else {
            double t = deckA.trackInfo.markers[(size_t)idx].timeSeconds;
            deckA.transportSource.setPosition(juce::jmax(0.0, t));
            queuedMarkerIndex.store(-1, std::memory_order_release);
        }
        notifyTrackChanged();
    }

    void setLoopSection(int idx) {
        if (idx < 0 || idx >= (int)deckA.trackInfo.markers.size() || loopSectionIndex.load() == idx)
            loopSectionIndex.store(-1, std::memory_order_release);
        else
            loopSectionIndex.store(idx, std::memory_order_release);
        notifyTrackChanged();
    }
    int getLoopSectionIndex() const { return loopSectionIndex.load(std::memory_order_acquire); }
    int getQueuedMarkerIndex() const { return queuedMarkerIndex.load(std::memory_order_acquire); }

private:
    void onTrackFinished() {
        if (isShuttingDown.load()) return;
        if (playerMode.load(std::memory_order_relaxed) == PlayerMode::BackingTrack) {
            if (loopMode == LoopMode::RepeatTrack) {
                double startPos = deckA.trackInfo.cueInSeconds > 0.0 ? deckA.trackInfo.cueInSeconds : 0.0;
                deckA.transportSource.setPosition(startPos);
                deckA.transportSource.start();
                deckA.isPlaying.store(true);
                playing.store(true);
                trackFinishLatched.store(false, std::memory_order_release);
            } else {
                // Stage-safe Auto-Stop: stop cleanly and rewind to Cue-In, never auto-advance!
                stopAndRewind();
            }
            return;
        }
        if (loopMode == LoopMode::RepeatTrack && currentTrackIndex >= 0) {
            playTrack(currentTrackIndex, true);
        } else {
            nextTrack(true);
        }
    }

    juce::AudioFormatManager formatManager;
    juce::TimeSliceThread bufferingThreadA{"Mp3BufferingThreadA"};
    juce::TimeSliceThread bufferingThreadB{"Mp3BufferingThreadB"};

    Deck deckA{0};
    Deck deckB{1};
    juce::AudioBuffer<float> mixBuffer;
    juce::AudioBuffer<float> iemSplitBuffer;
    std::atomic<bool> hasIemSplitAudio{false};
    juce::SpinLock audioLock;

    FanfareDSP::SimpleComp levelerL, levelerR;
    std::atomic<bool> levelerEnabled{true};

    std::shared_ptr<std::atomic<bool>> aliveToken = std::make_shared<std::atomic<bool>>(true);
    std::atomic<bool> autoDjAdvanceLatched{false};
    std::atomic<bool> autoDjAdvancePending{false};
    std::atomic<bool> trackFinishLatched{false};
    std::atomic<bool> trackFinishPending{false};
    juce::ListenerList<Listener> listeners;
    std::atomic<bool> playing{false};
    std::atomic<bool> pauseFadeActive{false};
    std::atomic<bool> stopFadeQuick{false};
    std::atomic<bool> stopRewindPending{false};
    std::atomic<float> pauseFadeGain{1.0f};
    std::atomic<bool> pauseFadeCompletePending{false};

    // Backing Track Engine state
    std::atomic<PlayerMode> playerMode{PlayerMode::DjBreak};
    std::atomic<SplitRouting> splitRouting{SplitRouting::Stereo};
    std::atomic<int> pitchSemitones{0};
    std::atomic<int> countInBars{0};
    std::atomic<bool> quantizeMarkers{true};
    std::atomic<int> loopSectionIndex{-1};
    std::atomic<int> queuedMarkerIndex{-1};
    std::atomic<bool> pendingSeekFlag{false};
    std::atomic<double> pendingSeekSeconds{0.0};
    std::atomic<bool> countInActive{false};
    std::atomic<bool> countInStartPending{false};
    std::atomic<float> countInBpm{120.0f};
    int countInSamplesRemaining = 0;
    int countInSampleInBeat = 0;
    int countInBeatIndex = 0;
    float countInEnv = 0.0f;
    float countInPhase = 0.0f;
    juce::String boundTrackPath;
    std::atomic<bool> isShuttingDown{false};
    std::atomic<bool> deckAStopPending{false};
    std::atomic<bool> deckBStopPending{false};
    std::atomic<float> gain{1.0f};

    std::atomic<int> activeDeckIndex{0}; // 0 = Deck A, 1 = Deck B
    std::atomic<bool> isCrossfading{false};
    std::atomic<float> crossfadeProgress{0.0f}; // 0.0 (Deck A) to 1.0 (Deck B)
    std::atomic<float> crossfadeDurationSec{4.0f}; // 4 seconds equal-power crossfade
    std::atomic<bool> autoDjEnabled{true};
    std::atomic<bool> beatSyncEnabled{false};
    std::atomic<SyncMode> syncMode{SyncMode::CleanVinyl};
    std::atomic<float> manualCrossfadePos{-1.0f};

    double currentSampleRate = 44100.0;
    int currentTrackIndex = -1;
    LoopMode loopMode = LoopMode::Off;
    bool shuffleEnabled = false;
    juce::String lastFolderPath;

    mutable juce::CriticalSection playlistLock;
    std::vector<TrackInfo> playlist;

    mutable juce::CriticalSection bpmCacheLock;
    std::map<juce::String, CachedBpm> bpmCache;

    std::vector<PlaylistBank> banks;
    int activeBankIndex = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Mp3PlayerProcessor)
};
