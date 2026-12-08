#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <cmath>

namespace Fanfare {

//==============================================================================
// MasterOutputLimiter
//
// Zero-latency, lock-free, zero-allocation stereo-linked brickwall safety
// limiter for the master output buses (FOH and IEM).
//
// Signal flow per stereo sample pair:
//   1. Pre-limiter NaN / Inf guard with 64-sample mute hold (prevents a
//      misbehaving plugin from poisoning the envelope follower's gain state).
//   2. Stereo-linked peak detector with instant attack and smooth exponential
//      release to keep transients under the ceiling without pumping.
//   3. Soft-knee saturation into a hard brickwall clamp at `ceilingLinear` so
//      no sample can ever exceed the configured ceiling.
//==============================================================================
class MasterOutputLimiter {
public:
    struct Config {
        float ceilingDb = -0.3f;
        float kneeWidthDb = 1.5f;
        float releaseMs = 60.0f;
        int nanMuteHoldSamples = 64;
    };

    MasterOutputLimiter() = default;

    void prepare(double sampleRate, const Config& cfg) noexcept {
        config = cfg;
        const double safeSr = (sampleRate > 1000.0) ? sampleRate : 48000.0;
        ceilingLinear = juce::jlimit(0.1f, 1.0f, juce::Decibels::decibelsToGain(config.ceilingDb));
        kneeStartLinear = juce::jlimit(
            0.05f, ceilingLinear,
            juce::Decibels::decibelsToGain(config.ceilingDb - juce::jmax(0.0f, config.kneeWidthDb)));
        const double releaseSec = juce::jmax(0.005, (double)config.releaseMs * 0.001);
        releaseCoeff = (float)std::exp(-1.0 / (releaseSec * safeSr));
        reset();
    }

    void reset() noexcept {
        gain = 1.0f;
        nanHoldL = 0;
        nanHoldR = 0;
        lastGainReductionDb.store(0.0f, std::memory_order_relaxed);
    }

    void setEnabled(bool shouldEnable) noexcept {
        enabled.store(shouldEnable, std::memory_order_relaxed);
    }

    bool isEnabled() const noexcept {
        return enabled.load(std::memory_order_relaxed);
    }

    float getCeilingLinear() const noexcept { return ceilingLinear; }

    // Most recent block's peak gain reduction in dB (0.0 or negative).
    float getGainReductionDb() const noexcept {
        return lastGainReductionDb.load(std::memory_order_relaxed);
    }

    struct BlockPeaks {
        float peakL = 0.0f;
        float peakR = 0.0f;
    };

    // Utility for direct hardware outputs: NaN/Inf mute hold + 0 dBFS hard ceiling.
    static void sanitizeBuffer(float* data, int n, int& nanHold,
                               int holdSamples = 64) noexcept {
        if (data == nullptr || n <= 0)
            return;
        for (int s = 0; s < n; ++s) {
            float v = sanitizeSample(data[s], nanHold, holdSamples);
            data[s] = juce::jlimit(-1.0f, 1.0f, v);
        }
    }

    // Process a stereo (or mono, when right == nullptr) bus in place.
    // Returns post-limiter linear peaks for metering.
    BlockPeaks processStereo(float* left, float* right, int numSamples) noexcept {
        BlockPeaks peaks;
        if (left == nullptr || numSamples <= 0)
            return peaks;

        const bool limiterActive = enabled.load(std::memory_order_relaxed);
        const float ceilLin = ceilingLinear;
        const float kneeStart = kneeStartLinear;
        const float kneeRange = juce::jmax(1e-6f, ceilLin - kneeStart);
        const float rel = releaseCoeff;
        const int holdCount = config.nanMuteHoldSamples;

        float g = gain;
        float minGain = 1.0f;

        for (int s = 0; s < numSamples; ++s) {
            float l = sanitizeSample(left[s], nanHoldL, holdCount);
            float r = (right != nullptr) ? sanitizeSample(right[s], nanHoldR, holdCount) : l;

            if (limiterActive) {
                const float absL = std::abs(l);
                const float absR = std::abs(r);
                const float linkedPeak = (absL > absR) ? absL : absR;

                // Instant attack when peak exceeds ceiling; exponential release back to unity.
                const float targetGain = (linkedPeak > ceilLin) ? (ceilLin / linkedPeak) : 1.0f;
                if (targetGain < g) {
                    g = targetGain;
                } else {
                    g = targetGain + rel * (g - targetGain);
                    if (g > 1.0f)
                        g = 1.0f;
                }

                if (g < minGain)
                    minGain = g;

                l = softClipToCeiling(l * g, kneeStart, kneeRange, ceilLin);
                if (right != nullptr)
                    r = softClipToCeiling(r * g, kneeStart, kneeRange, ceilLin);
            } else {
                // Even when the limiter is bypassed, keep the 0 dBFS hard ceiling for DAC safety.
                l = juce::jlimit(-1.0f, 1.0f, l);
                if (right != nullptr)
                    r = juce::jlimit(-1.0f, 1.0f, r);
            }

            left[s] = l;
            const float outAbsL = std::abs(l);
            if (outAbsL > peaks.peakL)
                peaks.peakL = outAbsL;

            if (right != nullptr) {
                right[s] = r;
                const float outAbsR = std::abs(r);
                if (outAbsR > peaks.peakR)
                    peaks.peakR = outAbsR;
            }
        }

        gain = g;
        if (right == nullptr)
            peaks.peakR = peaks.peakL;

        const float grDb = (minGain < 0.9999f)
                               ? juce::Decibels::gainToDecibels(minGain, -60.0f)
                               : 0.0f;
        lastGainReductionDb.store(grDb, std::memory_order_relaxed);
        return peaks;
    }

private:
    static inline float sanitizeSample(float v, int& holdCounter, int holdSamples) noexcept {
        if (!std::isfinite(v)) {
            holdCounter = holdSamples;
            return 0.0f;
        }
        if (holdCounter > 0) {
            --holdCounter;
            return 0.0f;
        }
        return v;
    }

    static inline float softClipToCeiling(float v, float kneeStart, float kneeRange,
                                          float ceiling) noexcept {
        const float av = std::abs(v);
        if (av <= kneeStart)
            return v;
        const float excess = av - kneeStart;
        const float shaped = kneeStart + kneeRange * (excess / (kneeRange + excess));
        const float clamped = (shaped < ceiling) ? shaped : ceiling;
        return (v >= 0.0f) ? clamped : -clamped;
    }

    Config config;
    float ceilingLinear = 0.96605088f;   // -0.3 dBFS
    float kneeStartLinear = 0.81283052f; // -1.8 dBFS
    float releaseCoeff = 0.99965f;
    float gain = 1.0f;
    int nanHoldL = 0;
    int nanHoldR = 0;
    std::atomic<bool> enabled{true};
    std::atomic<float> lastGainReductionDb{0.0f};
};

} // namespace Fanfare
