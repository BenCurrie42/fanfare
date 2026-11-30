#pragma once

#include <JuceHeader.h>
#include <memory>

namespace Fanfare {

/**
 * RT-safe wrapper around NeuralAmpModelerCore (`nam::DSP`).
 * Uses PIMPL so Eigen/NAM C++20 headers never leak into C++17 translation units.
 */
class NamEngine {
public:
  NamEngine();
  ~NamEngine();

  NamEngine(const NamEngine &) = delete;
  NamEngine &operator=(const NamEngine &) = delete;

  void prepare(double sampleRate, int maxBlockSize);
  bool loadModel(const juce::File &namFile, juce::String &errorOut);
  void unload();

  bool isLoaded() const noexcept;
  juce::String getModelPath() const;
  juce::String getModelName() const;

  void process(float *left, float *right, int numSamples,
               float driveAmount) noexcept;

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};

} // namespace Fanfare
