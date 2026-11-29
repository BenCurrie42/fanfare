#pragma once

#include <JuceHeader.h>
#include <cmath>

namespace FanfareSynth::Dsp {

class SynthEq3Band {
public:
  void prepare(double sampleRate) noexcept {
    sr = juce::jmax(8000.0, sampleRate);
    reset();
    forceRecalc = true;
  }

  void reset() noexcept {
    low.reset();
    mid.reset();
    high.reset();
  }

  void process(float *left, float *right, int numSamples, bool enabled,
               float lowDb, float midDb, float midFreqHz,
               float highDb) noexcept {
    if (!enabled || numSamples <= 0)
      return;

    const bool lowActive = std::abs(lowDb) >= 0.02f;
    const bool midActive = std::abs(midDb) >= 0.02f;
    const bool highActive = std::abs(highDb) >= 0.02f;
    if (!lowActive && !midActive && !highActive)
      return;

    if (forceRecalc || std::abs(lowDb - lastLowDb) > 1e-4f ||
        std::abs(midDb - lastMidDb) > 1e-4f ||
        std::abs(midFreqHz - lastMidFreq) > 1e-3f ||
        std::abs(highDb - lastHighDb) > 1e-4f) {
      updateCoefficients(lowDb, midDb, midFreqHz, highDb);
      lastLowDb = lowDb;
      lastMidDb = midDb;
      lastMidFreq = midFreqHz;
      lastHighDb = highDb;
      forceRecalc = false;
    }

    for (int i = 0; i < numSamples; ++i) {
      double l = (double)left[i];
      double r = (double)right[i];
      if (lowActive) {
        l = low.processL(l);
        r = low.processR(r);
      }
      if (midActive) {
        l = mid.processL(l);
        r = mid.processR(r);
      }
      if (highActive) {
        l = high.processL(l);
        r = high.processR(r);
      }
      left[i] = (float)l;
      right[i] = (float)r;
    }
  }

private:
  struct StereoBiquad {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    double z1L = 0.0, z2L = 0.0;
    double z1R = 0.0, z2R = 0.0;

    void reset() noexcept { z1L = z2L = z1R = z2R = 0.0; }

    inline double processL(double x) noexcept {
      const double y = b0 * x + z1L;
      z1L = b1 * x - a1 * y + z2L;
      z2L = b2 * x - a2 * y;
      return y;
    }

    inline double processR(double x) noexcept {
      const double y = b0 * x + z1R;
      z1R = b1 * x - a1 * y + z2R;
      z2R = b2 * x - a2 * y;
      return y;
    }

    void setLowShelf(double freqHz, double gainDb, double slope,
                     double sampleRate) noexcept {
      const double f = juce::jlimit(20.0, sampleRate * 0.45, freqHz);
      const double A = std::pow(10.0, gainDb / 40.0);
      const double w0 = juce::MathConstants<double>::twoPi * f / sampleRate;
      const double cosW = std::cos(w0);
      const double sinW = std::sin(w0);
      const double alpha =
          sinW * 0.5 * std::sqrt((A + 1.0 / A) * (1.0 / slope - 1.0) + 2.0);
      const double twoSqrtAAlpha = 2.0 * std::sqrt(A) * alpha;

      const double a0 = (A + 1.0) + (A - 1.0) * cosW + twoSqrtAAlpha;
      const double invA0 = 1.0 / a0;
      b0 = A * ((A + 1.0) - (A - 1.0) * cosW + twoSqrtAAlpha) * invA0;
      b1 = 2.0 * A * ((A - 1.0) - (A + 1.0) * cosW) * invA0;
      b2 = A * ((A + 1.0) - (A - 1.0) * cosW - twoSqrtAAlpha) * invA0;
      a1 = -2.0 * ((A - 1.0) + (A + 1.0) * cosW) * invA0;
      a2 = ((A + 1.0) + (A - 1.0) * cosW - twoSqrtAAlpha) * invA0;
    }

    void setPeaking(double freqHz, double gainDb, double Q,
                    double sampleRate) noexcept {
      const double f = juce::jlimit(20.0, sampleRate * 0.45, freqHz);
      const double A = std::pow(10.0, gainDb / 40.0);
      const double w0 = juce::MathConstants<double>::twoPi * f / sampleRate;
      const double cosW = std::cos(w0);
      const double sinW = std::sin(w0);
      const double alpha = sinW / (2.0 * juce::jmax(0.1, Q));

      const double a0 = 1.0 + alpha / A;
      const double invA0 = 1.0 / a0;
      b0 = (1.0 + alpha * A) * invA0;
      b1 = (-2.0 * cosW) * invA0;
      b2 = (1.0 - alpha * A) * invA0;
      a1 = (-2.0 * cosW) * invA0;
      a2 = (1.0 - alpha / A) * invA0;
    }

    void setHighShelf(double freqHz, double gainDb, double slope,
                      double sampleRate) noexcept {
      const double f = juce::jlimit(20.0, sampleRate * 0.45, freqHz);
      const double A = std::pow(10.0, gainDb / 40.0);
      const double w0 = juce::MathConstants<double>::twoPi * f / sampleRate;
      const double cosW = std::cos(w0);
      const double sinW = std::sin(w0);
      const double alpha =
          sinW * 0.5 * std::sqrt((A + 1.0 / A) * (1.0 / slope - 1.0) + 2.0);
      const double twoSqrtAAlpha = 2.0 * std::sqrt(A) * alpha;

      const double a0 = (A + 1.0) - (A - 1.0) * cosW + twoSqrtAAlpha;
      const double invA0 = 1.0 / a0;
      b0 = A * ((A + 1.0) + (A - 1.0) * cosW + twoSqrtAAlpha) * invA0;
      b1 = -2.0 * A * ((A - 1.0) + (A + 1.0) * cosW) * invA0;
      b2 = A * ((A + 1.0) + (A - 1.0) * cosW - twoSqrtAAlpha) * invA0;
      a1 = 2.0 * ((A - 1.0) - (A + 1.0) * cosW) * invA0;
      a2 = ((A + 1.0) - (A - 1.0) * cosW - twoSqrtAAlpha) * invA0;
    }
  };

  void updateCoefficients(float lowDb, float midDb, float midFreqHz,
                          float highDb) noexcept {
    low.setLowShelf(100.0, (double)lowDb, 0.85, sr);
    mid.setPeaking((double)midFreqHz, (double)midDb, 1.1, sr);
    high.setHighShelf(5500.0, (double)highDb, 0.85, sr);
  }

  double sr = 48000.0;
  StereoBiquad low, mid, high;
  float lastLowDb = 0.0f;
  float lastMidDb = 0.0f;
  float lastMidFreq = 1000.0f;
  float lastHighDb = 0.0f;
  bool forceRecalc = true;
};

} // namespace FanfareSynth::Dsp
