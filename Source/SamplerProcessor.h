#pragma once

#include <JuceHeader.h>

class CustomSamplerSound : public juce::SynthesiserSound {
public:
    CustomSamplerSound(const juce::String& /*name*/,
                       juce::AudioFormatReader& reader,
                       const juce::BigInteger& midiNotes,
                       int midiNoteForNormalPitch,
                       double attackTimeSecs,
                       double releaseTimeSecs,
                       double maxSampleLengthSeconds)
        : sourceSampleRate(reader.sampleRate),
          length((int)juce::jmin<juce::int64>(
              reader.lengthInSamples,
              (juce::int64)(maxSampleLengthSeconds * sourceSampleRate)))
    {
        if (length > 0) {
            data.reset(new juce::AudioBuffer<float>(juce::jmin(2, (int)reader.numChannels), length));
            reader.read(data.get(), 0, length, 0, true, true);
        }
        
        midiNotesRange = midiNotes;
        normalPitchMidiNote = midiNoteForNormalPitch;
        params.attack = attackTimeSecs;
        params.release = releaseTimeSecs;
    }
    
    bool appliesToNote(int midiNoteNumber) override {
        return midiNotesRange[midiNoteNumber];
    }
    
    bool appliesToChannel(int /*midiChannel*/) override {
        return true;
    }
    
    std::atomic<float> volume{1.0f};
    std::atomic<float> pitchOffsetSemitones{0.0f};
    std::atomic<int> rootNote{60};
    std::atomic<float> startRatio{0.0f};
    std::atomic<float> endRatio{1.0f};
    std::atomic<bool> isLooping{false};
    std::atomic<int> volumeCC{-1};
    std::atomic<float> attackSec{0.005f};
    std::atomic<float> decaySec{0.25f};
    std::atomic<float> sustainLevel{1.0f};
    std::atomic<float> releaseSec{0.15f};
    
    double sourceSampleRate = 0.0;
    int length = 0;
    std::unique_ptr<juce::AudioBuffer<float>> data;
    juce::BigInteger midiNotesRange;
    int normalPitchMidiNote = 60;
    
    struct EnvelopeParams {
        double attack = 0.005;
        double release = 0.1;
    } params;
};

class CustomSamplerVoice : public juce::SynthesiserVoice {
public:
    CustomSamplerVoice() {}
    
    bool canPlaySound(juce::SynthesiserSound* sound) override {
        return dynamic_cast<CustomSamplerSound*>(sound) != nullptr;
    }
    
    void startNote(int midiNoteNumber, float velocity, juce::SynthesiserSound* sound, int /*currentPitchWheelPosition*/) override {
        if (auto* s = dynamic_cast<CustomSamplerSound*>(sound)) {
            double sr = getSampleRate();
            if (sr <= 0.0) sr = 44100.0;

            double pitchOffset = s->pitchOffsetSemitones.load();
            double noteOffset = midiNoteNumber - s->rootNote.load() + pitchOffset;
            pitchRatio = std::pow(2.0, noteOffset / 12.0) * (s->sourceSampleRate / sr);
            
            const float safeStart = juce::jlimit(0.0f, 0.999f, s->startRatio.load());
            sourceSamplePosition = (double)safeStart * (double)juce::jmax(0, s->length - 1);
            noteVelocity = velocity;
            lgain = noteVelocity * s->volume.load();
            rgain = lgain;
            
            const float atk = juce::jlimit(0.0005f, 5.0f, s->attackSec.load());
            const float dec = juce::jlimit(0.005f, 5.0f, s->decaySec.load());
            const float sus = juce::jlimit(0.0f, 1.0f, s->sustainLevel.load());
            const float rel = juce::jlimit(0.005f, 8.0f, s->releaseSec.load());

            sustainTarget = sus;
            if (atk > 0.001f) {
                envelopeLevel = 0.0f;
                envelopeAttackStep = 1.0f / (float)std::max(1.0, (double)atk * sr);
                envStage = EnvStage::Attack;
            } else {
                envelopeLevel = 1.0f;
                envelopeAttackStep = 1.0f;
                envStage = (sus < 0.999f) ? EnvStage::Decay : EnvStage::Sustain;
            }
            envelopeDecayCoeff = 1.0f - (float)std::exp(-1.0 / (std::max(0.002, (double)dec * 0.35) * sr));
            envelopeReleaseCoeff = 1.0f - (float)std::exp(-1.0 / (std::max(0.002, (double)rel * 0.35) * sr));
            isOneShotNote = !s->isLooping.load();
        }
    }
    
    void stopNote(float /*velocity*/, bool allowTailOff) override {
        if (!allowTailOff) {
            envStage = EnvStage::Idle;
            clearCurrentNote();
            return;
        }
        // True One-Shot mode: ignore key release so the sample plays to its end.
        // Loop mode: enter ADSR Release so the looped tail fades out cleanly.
        if (isOneShotNote)
            return;
        if (auto* s = dynamic_cast<CustomSamplerSound*>(getCurrentlyPlayingSound().get())) {
            double sr = getSampleRate();
            if (sr <= 0.0) sr = 44100.0;
            const float rel = juce::jlimit(0.005f, 8.0f, s->releaseSec.load());
            envelopeReleaseCoeff = 1.0f - (float)std::exp(-1.0 / (std::max(0.002, (double)rel * 0.35) * sr));
        }
        envStage = EnvStage::Release;
    }
    
    void pitchWheelMoved(int /*newPitchWheelValue*/) override {}
    void controllerMoved(int /*controllerNumber*/, int /*newControllerValue*/) override {}
    
    void renderNextBlock(juce::AudioBuffer<float>& outputBuffer, int startSample, int numSamples) override {
        auto* sound = dynamic_cast<CustomSamplerSound*>(getCurrentlyPlayingSound().get());
        if (sound == nullptr || sound->data == nullptr || sound->length <= 0)
            return;
            
        auto& data = *sound->data;
        const int numChannels = data.getNumChannels();
        if (numChannels <= 0 || data.getNumSamples() <= 0)
            return;
        const int safeLen = juce::jmin(sound->length, data.getNumSamples());
        const float safeStartRatio = juce::jlimit(0.0f, 0.999f, sound->startRatio.load());
        const float safeEndRatio = juce::jlimit(safeStartRatio + 0.001f, 1.0f, sound->endRatio.load());
        const int startSampleInt = juce::jlimit(0, juce::jmax(0, safeLen - 2), (int)(safeStartRatio * (float)(safeLen - 1)));
        const int endSample = juce::jlimit(startSampleInt + 1, safeLen, (int)(safeEndRatio * (float)safeLen));
        const int loopLen = juce::jmax(1, endSample - startSampleInt);
        const bool looping = sound->isLooping.load();
        const int loopXfade = looping ? juce::jmin(128, loopLen / 4) : 0;
        const float targetGain = noteVelocity * sound->volume.load();
        
        while (--numSamples >= 0) {
            if (sourceSamplePosition >= (double)endSample || sourceSamplePosition >= (double)safeLen) {
                if (looping) {
                    const double span = (double)loopLen;
                    sourceSamplePosition -= std::floor((sourceSamplePosition - (double)startSampleInt) / span) * span;
                    sourceSamplePosition = juce::jlimit((double)startSampleInt, (double)(safeLen - 1), sourceSamplePosition);
                } else {
                    envStage = EnvStage::Idle;
                    clearCurrentNote();
                    break;
                }
            }
            int pos = juce::jlimit(0, safeLen - 1, (int)sourceSamplePosition);
            
            auto alpha = juce::jlimit(0.0f, 1.0f, (float)(sourceSamplePosition - pos));
            auto nextPos = pos + 1 < safeLen ? pos + 1 : pos;
            
            float outL = 0.0f;
            float outR = 0.0f;
            
            if (numChannels == 1) {
                float s0 = data.getSample(0, pos);
                float s1 = data.getSample(0, nextPos);
                outL = s0 + alpha * (s1 - s0);
                outR = outL;
            } else {
                float s0_L = data.getSample(0, pos);
                float s1_L = data.getSample(0, nextPos);
                outL = s0_L + alpha * (s1_L - s0_L);
                
                float s0_R = data.getSample(1, pos);
                float s1_R = data.getSample(1, nextPos);
                outR = s0_R + alpha * (s1_R - s0_R);
            }

            if (loopXfade > 8 && pos >= endSample - loopXfade) {
                const int offsetFromFade = pos - (endSample - loopXfade);
                const float xAlpha = juce::jlimit(0.0f, 1.0f, (float)offsetFromFade / (float)loopXfade);
                const int wrapPos = juce::jlimit(0, safeLen - 1, startSampleInt + offsetFromFade);
                const float wrapL = data.getSample(0, wrapPos);
                const float wrapR = (numChannels == 1) ? wrapL : data.getSample(1, wrapPos);
                outL = outL * (1.0f - xAlpha) + wrapL * xAlpha;
                outR = outR * (1.0f - xAlpha) + wrapR * xAlpha;
            }
            
            lgain += 0.005f * (targetGain - lgain);
            float currentGain = lgain * envelopeLevel;
            outL *= currentGain;
            outR *= currentGain;
            
            switch (envStage) {
                case EnvStage::Attack:
                    envelopeLevel += envelopeAttackStep;
                    if (envelopeLevel >= 1.0f) {
                        envelopeLevel = 1.0f;
                        envStage = (looping && sustainTarget < 0.999f) ? EnvStage::Decay : EnvStage::Sustain;
                    }
                    break;
                case EnvStage::Decay:
                    envelopeLevel += envelopeDecayCoeff * (sustainTarget - envelopeLevel);
                    if (std::abs(envelopeLevel - sustainTarget) < 0.0005f) {
                        envelopeLevel = sustainTarget;
                        envStage = EnvStage::Sustain;
                    }
                    break;
                case EnvStage::Sustain:
                    break;
                case EnvStage::Release:
                    envelopeLevel -= envelopeReleaseCoeff * envelopeLevel;
                    if (envelopeLevel <= 0.0004f) {
                        envelopeLevel = 0.0f;
                        envStage = EnvStage::Idle;
                        clearCurrentNote();
                        numSamples = 0;
                    }
                    break;
                case EnvStage::Idle:
                    clearCurrentNote();
                    numSamples = 0;
                    break;
            }
            if (envStage == EnvStage::Idle)
                break;
            
            if (outputBuffer.getNumChannels() > 1) {
                outputBuffer.addSample(0, startSample, outL);
                outputBuffer.addSample(1, startSample, outR);
            } else {
                outputBuffer.addSample(0, startSample, (outL + outR) * 0.5f);
            }
            
            sourceSamplePosition += pitchRatio;
            startSample++;
        }
    }
    
private:
    enum class EnvStage { Idle, Attack, Decay, Sustain, Release };
    double sourceSamplePosition = 0.0;
    double pitchRatio = 1.0;
    float noteVelocity = 1.0f;
    float lgain = 0.0f, rgain = 0.0f;
    float envelopeLevel = 1.0f;
    float sustainTarget = 1.0f;
    float envelopeAttackStep = 0.01f;
    float envelopeDecayCoeff = 0.001f;
    float envelopeReleaseCoeff = 0.001f;
    EnvStage envStage = EnvStage::Idle;
    bool isOneShotNote = true;
};

class SamplerProcessor {
public:
    SamplerProcessor() {
        formatManager.registerBasicFormats();
        
        // 16 voices is plenty for 8 simple one-shot pads
        for (int i = 0; i < 16; ++i)
            synth.addVoice(new CustomSamplerVoice());
    }
    
    void prepare(double sampleRate) {
        currentSampleRate = sampleRate;
        synth.setCurrentPlaybackSampleRate(sampleRate);
    }
    
    void reset() {
        synth.allNotesOff(0, false);
    }

    void processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) {
        if (!enabled.load()) {
            if (wasEnabled.exchange(false)) {
                synth.allNotesOff(0, true);
            }
            return;
        }
        wasEnabled.store(true);

        juce::SpinLock::ScopedTryLockType lock(configLock);
        if (!lock.isLocked())
            return;

        for (const auto meta : midiMessages) {
            auto msg = meta.getMessage();
            if (msg.isController()) {
                int ccNum = msg.getControllerNumber();
                int ccVal = msg.getControllerValue();
                for (int i = 0; i < 8; ++i) {
                    if (configs[i].volumeCC >= 0 && ccNum == configs[i].volumeCC) {
                        float newVol = (ccVal / 127.0f) * 1.5f;
                        configs[i].volume = newVol;
                        if (sounds[i]) sounds[i]->volume.store(newVol);
                    }
                }
            }
        }
            
        synth.renderNextBlock(buffer, midiMessages, 0, buffer.getNumSamples());
    }
    
    struct SlotConfig {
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
    
    void setSlotConfig(int slotIdx, const SlotConfig& config) {
        if (slotIdx < 0 || slotIdx >= 8) return;

        bool pathChanged = false;
        {
            juce::SpinLock::ScopedLockType sl(configLock);
            pathChanged = (configs[slotIdx].wavPath != config.wavPath);
            if (!pathChanged) {
                configs[slotIdx] = config;
                applyParamsToSound(sounds[slotIdx].get(), config);
                rebuildActivePadNoteMaskLocked();
                return;
            }
        }

        // Decode WAV file off-lock so real-time audio rendering never stalls on disk I/O
        juce::ReferenceCountedObjectPtr<CustomSamplerSound> nextSound;
        if (config.wavPath.isNotEmpty()) {
            juce::File file(config.wavPath);
            if (file.existsAsFile()) {
                std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(file));
                if (reader != nullptr) {
                    nextSound = new CustomSamplerSound(
                        "slot_" + juce::String(slotIdx),
                        *reader,
                        buildKeysMask(config.keyLow, config.keyHigh),
                        config.rootNote,
                        0.005,
                        0.1,
                        10.0
                    );
                    applyParamsToSound(nextSound.get(), config);
                }
            }
        }

        juce::ReferenceCountedObjectPtr<CustomSamplerSound> oldSound;
        {
            juce::SpinLock::ScopedLockType sl(configLock);
            configs[slotIdx] = config;
            oldSound = sounds[slotIdx];
            if (oldSound != nullptr) {
                for (int i = synth.getNumSounds() - 1; i >= 0; --i) {
                    if (synth.getSound(i) == oldSound.get())
                        synth.removeSound(i);
                }
            }
            sounds[slotIdx] = nextSound;
            if (nextSound != nullptr)
                synth.addSound(nextSound.get());
            rebuildActivePadNoteMaskLocked();
        }
    }

    bool hasActivePadForNote(int noteNum) const noexcept {
        if (noteNum < 0 || noteNum >= 128)
            return false;
        if (noteNum < 64)
            return (activePadNotesLo.load(std::memory_order_acquire) & (uint64_t{1} << noteNum)) != 0;
        return (activePadNotesHi.load(std::memory_order_acquire) & (uint64_t{1} << (noteNum - 64))) != 0;
    }
    
    SlotConfig getSlotConfig(int slotIdx) const {
        if (slotIdx < 0 || slotIdx >= 8) return {};
        juce::SpinLock::ScopedLockType sl(configLock);
        return configs[slotIdx];
    }
    
    std::atomic<bool> enabled{false};

private:
    static juce::BigInteger buildKeysMask(int keyLow, int keyHigh) {
        juce::BigInteger keys;
        const int low = juce::jlimit(0, 127, juce::jmin(keyLow, keyHigh));
        const int high = juce::jlimit(0, 127, juce::jmax(keyLow, keyHigh));
        keys.setRange(low, high - low + 1, true);
        return keys;
    }

    static void applyParamsToSound(CustomSamplerSound* sound, const SlotConfig& config) {
        if (sound == nullptr) return;
        sound->volume.store(config.volume);
        sound->pitchOffsetSemitones.store(config.pitchOffsetSemitones);
        sound->rootNote.store(config.rootNote);
        sound->startRatio.store(config.startRatio);
        sound->endRatio.store(config.endRatio);
        sound->isLooping.store(config.isLooping);
        sound->volumeCC.store(config.volumeCC);
        sound->attackSec.store(juce::jlimit(0.0005f, 5.0f, config.attackSec));
        sound->decaySec.store(juce::jlimit(0.005f, 5.0f, config.decaySec));
        sound->sustainLevel.store(juce::jlimit(0.0f, 1.0f, config.sustainLevel));
        sound->releaseSec.store(juce::jlimit(0.005f, 8.0f, config.releaseSec));
        sound->midiNotesRange = buildKeysMask(config.keyLow, config.keyHigh);
    }

    void rebuildActivePadNoteMaskLocked() noexcept {
        uint64_t lo = 0;
        uint64_t hi = 0;
        for (int i = 0; i < 8; ++i) {
            if (configs[i].wavPath.isEmpty())
                continue;
            const int low = juce::jlimit(0, 127, juce::jmin(configs[i].keyLow, configs[i].keyHigh));
            const int high = juce::jlimit(0, 127, juce::jmax(configs[i].keyLow, configs[i].keyHigh));
            for (int n = low; n <= high; ++n) {
                if (n < 64)
                    lo |= (uint64_t{1} << n);
                else
                    hi |= (uint64_t{1} << (n - 64));
            }
        }
        activePadNotesLo.store(lo, std::memory_order_release);
        activePadNotesHi.store(hi, std::memory_order_release);
    }

    std::atomic<bool> wasEnabled{false};
    std::atomic<uint64_t> activePadNotesLo{0};
    std::atomic<uint64_t> activePadNotesHi{0};
    juce::Synthesiser synth;
    juce::AudioFormatManager formatManager;
    double currentSampleRate = 44100.0;
    
    mutable juce::SpinLock configLock;
    SlotConfig configs[8];
    juce::ReferenceCountedObjectPtr<CustomSamplerSound> sounds[8];
};
