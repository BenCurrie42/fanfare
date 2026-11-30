#include "NamEngine.h"

#include <NAM/get_dsp.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <exception>
#include <filesystem>
#include <vector>

namespace Fanfare {

struct NamEngine::Impl {
  juce::SpinLock lock;
  std::unique_ptr<nam::DSP> model;
  std::atomic<bool> loaded{false};
  std::vector<NAM_SAMPLE> inBuf;
  std::vector<NAM_SAMPLE> outBuf;
  double sr = 48000.0;
  int maxBlock = 2048;
  juce::String modelPath;
  juce::String modelName;
};

NamEngine::NamEngine() : impl(std::make_unique<Impl>()) {
  impl->inBuf.resize(4096, 0.0);
  impl->outBuf.resize(4096, 0.0);
}

NamEngine::~NamEngine() = default;

void NamEngine::prepare(double sampleRate, int maxBlockSize) {
  const double safeSr = sampleRate > 8000.0 ? sampleRate : 48000.0;
  const int safeBlock = juce::jmax(2048, maxBlockSize);

  juce::SpinLock::ScopedLockType sl(impl->lock);
  impl->sr = safeSr;
  impl->maxBlock = safeBlock;
  if ((int)impl->inBuf.size() < safeBlock)
    impl->inBuf.resize((size_t)safeBlock, 0.0);
  if ((int)impl->outBuf.size() < safeBlock)
    impl->outBuf.resize((size_t)safeBlock, 0.0);
  if (impl->model) {
    impl->model->SetPrewarmOnReset(true);
    impl->model->Reset(impl->sr, impl->maxBlock);
  }
}

bool NamEngine::loadModel(const juce::File &namFile, juce::String &errorOut) {
  errorOut.clear();
  if (!namFile.existsAsFile()) {
    errorOut = "File not found: " + namFile.getFullPathName();
    return false;
  }
  try {
    nam::dspData cfg;
    const auto pathStr = namFile.getFullPathName().toStdString();
    auto next = nam::get_dsp(std::filesystem::path(pathStr), cfg);
    if (!next) {
      errorOut = "Could not load NAM capture.";
      return false;
    }

    double curSr = 48000.0;
    int curBlock = 2048;
    {
      juce::SpinLock::ScopedLockType sl(impl->lock);
      curSr = impl->sr;
      curBlock = impl->maxBlock;
    }

    next->SetPrewarmOnReset(true);
    next->Reset(curSr, curBlock);

    std::unique_ptr<nam::DSP> oldModel;
    {
      juce::SpinLock::ScopedLockType sl(impl->lock);
      oldModel = std::move(impl->model);
      impl->model = std::move(next);
      impl->modelPath = namFile.getFullPathName();
      impl->modelName = namFile.getFileNameWithoutExtension();
      impl->loaded.store(true, std::memory_order_release);
    }
    return true;
  } catch (const std::exception &e) {
    errorOut = e.what();
    return false;
  } catch (...) {
    errorOut = "Unknown error loading NAM capture.";
    return false;
  }
}

void NamEngine::unload() {
  std::unique_ptr<nam::DSP> oldModel;
  {
    juce::SpinLock::ScopedLockType sl(impl->lock);
    oldModel = std::move(impl->model);
    impl->modelPath.clear();
    impl->modelName.clear();
    impl->loaded.store(false, std::memory_order_release);
  }
}

bool NamEngine::isLoaded() const noexcept {
  return impl->loaded.load(std::memory_order_acquire);
}

juce::String NamEngine::getModelPath() const {
  juce::SpinLock::ScopedLockType sl(impl->lock);
  return impl->modelPath;
}

juce::String NamEngine::getModelName() const {
  juce::SpinLock::ScopedLockType sl(impl->lock);
  return impl->modelName;
}

void NamEngine::process(float *left, float *right, int numSamples,
                        float driveAmount) noexcept {
  if (!impl->loaded.load(std::memory_order_relaxed) || !left || !right ||
      numSamples <= 0)
    return;

  juce::SpinLock::ScopedTryLockType sl(impl->lock);
  if (!sl.isLocked() || !impl->model)
    return;

  // 0.5 => unity (0 dB); 0.0 => -12 dB; 1.0 => +12 dB
  const float db = (juce::jlimit(0.0f, 1.0f, driveAmount) - 0.5f) * 24.0f;
  const float inGain = std::pow(10.0f, db * 0.05f);
  const float outTrim = 1.0f / std::max(1.0f, std::sqrt(inGain));

  const int cap = (int)std::min(impl->inBuf.size(), impl->outBuf.size());
  int offset = 0;
  while (offset < numSamples) {
    const int n = std::min(numSamples - offset, cap);
    if (n <= 0)
      break;

    for (int i = 0; i < n; ++i)
      impl->inBuf[(size_t)i] =
          (NAM_SAMPLE)(0.5f * (left[offset + i] + right[offset + i]) * inGain);

    NAM_SAMPLE *inPtrs[1] = {impl->inBuf.data()};
    NAM_SAMPLE *outPtrs[1] = {impl->outBuf.data()};
    impl->model->process(inPtrs, outPtrs, n);

    for (int i = 0; i < n; ++i) {
      const float y =
          std::clamp((float)impl->outBuf[(size_t)i] * outTrim, -4.0f, 4.0f);
      left[offset + i] = y;
      right[offset + i] = y;
    }
    offset += n;
  }
}

} // namespace Fanfare
