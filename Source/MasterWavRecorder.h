#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <cmath>
#include <memory>

#include "FanfareConstants.h"

// ============================================================================
// MasterWavRecorder — Lock-free stereo 24-bit Main-output WAV recorder &
// audition player for Fanfare.
//
// Audio thread:
//   - recordBlock() pushes stereo samples into juce::AudioFormatWriter::ThreadedWriter
//     via a try-lock (never blocks, zero heap allocations).
//   - mixPlaybackBlock() reads from a pre-decoded, pre-resampled stereo buffer
//     via a try-lock (never blocks, zero disk I/O on the audio thread).
// ============================================================================
class MasterWavRecorder {
public:
  MasterWavRecorder() : writerThread("Fanfare WAV Writer") {
    formatManager.registerBasicFormats();
    recordingsDir = FanfareConstants::getAppDirectory().getChildFile("recordings");
    writerThread.startThread(juce::Thread::Priority::normal);
  }

  ~MasterWavRecorder() {
    stopRecording();
    stopPlayback();
    writerThread.stopThread(2000);
  }

  void prepare(double sampleRate) {
    if (sampleRate > 8000.0)
      currentSampleRate.store(sampleRate, std::memory_order_relaxed);
  }

  double getSampleRate() const {
    return currentSampleRate.load(std::memory_order_relaxed);
  }

  juce::File getRecordingsDirectory() const {
    juce::SpinLock::ScopedLockType sl(metaLock);
    return recordingsDir;
  }

  void setRecordingsDirectory(const juce::File &dir) {
    if (dir == juce::File())
      return;
    juce::SpinLock::ScopedLockType sl(metaLock);
    recordingsDir = dir;
  }

  bool isRecording() const {
    return recordingActive.load(std::memory_order_acquire);
  }

  double getRecordedSeconds() const {
    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    const int64_t n = recordedSamples.load(std::memory_order_relaxed);
    return sr > 0.0 ? (double)n / sr : 0.0;
  }

  juce::File getActiveRecordingFile() const {
    juce::SpinLock::ScopedLockType sl(metaLock);
    return activeFile;
  }

  juce::File getLastSavedFile() const {
    juce::SpinLock::ScopedLockType sl(metaLock);
    return lastSavedFile;
  }

  juce::String getLastError() const {
    juce::SpinLock::ScopedLockType sl(metaLock);
    return lastError;
  }

  bool startRecording(const juce::String &desiredBaseName = {}) {
    stopRecording();

    juce::File dir = getRecordingsDirectory();
    if (!dir.isDirectory() && !dir.createDirectory()) {
      juce::SpinLock::ScopedLockType sl(metaLock);
      lastError = "Could not create recordings folder: " + dir.getFullPathName();
      return false;
    }

    juce::String base = juce::File::createLegalFileName(desiredBaseName.trim());
    if (base.endsWithIgnoreCase(".wav"))
      base = base.dropLastCharacters(4);
    if (base.isEmpty()) {
      auto now = juce::Time::getCurrentTime();
      base = "Fanfare_" + now.formatted("%Y-%m-%d_%H-%M-%S");
    }

    juce::File target = dir.getChildFile(base + ".wav");
    int suffix = 2;
    while (target.existsAsFile() && suffix < 1000) {
      target = dir.getChildFile(base + "_" + juce::String(suffix++) + ".wav");
    }

    auto stream = std::unique_ptr<juce::FileOutputStream>(target.createOutputStream());
    if (!stream || !stream->openedOk()) {
      juce::SpinLock::ScopedLockType sl(metaLock);
      lastError = "Could not open file for writing: " + target.getFullPathName();
      return false;
    }

    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> rawWriter(
        wav.createWriterFor(stream.get(), sr, 2, 24, {}, 0));
    if (!rawWriter) {
      juce::SpinLock::ScopedLockType sl(metaLock);
      lastError = "Could not initialize 24-bit WAV writer.";
      return false;
    }
    stream.release(); // owned by rawWriter

    auto tw = std::make_unique<juce::AudioFormatWriter::ThreadedWriter>(
        rawWriter.release(), writerThread, 65536);

    {
      juce::SpinLock::ScopedLockType sl(writerLock);
      threadedWriter = std::move(tw);
      activeWriter.store(threadedWriter.get(), std::memory_order_release);
    }
    {
      juce::SpinLock::ScopedLockType sl(metaLock);
      activeFile = target;
      lastError.clear();
    }
    recordedSamples.store(0, std::memory_order_relaxed);
    recordingActive.store(true, std::memory_order_release);
    return true;
  }

  juce::File stopRecording() {
    recordingActive.store(false, std::memory_order_release);
    std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> oldWriter;
    {
      juce::SpinLock::ScopedLockType sl(writerLock);
      activeWriter.store(nullptr, std::memory_order_release);
      oldWriter = std::move(threadedWriter);
    }
    // Destroy outside writerLock so the audio thread never stalls waiting for disk flush.
    oldWriter.reset();

    juce::File saved;
    {
      juce::SpinLock::ScopedLockType sl(metaLock);
      if (activeFile.existsAsFile()) {
        lastSavedFile = activeFile;
        saved = activeFile;
      }
      activeFile = juce::File();
    }
    return saved;
  }

  // ---- Audio Thread: Record Main L/R ----
  void recordBlock(const float *left, const float *right, int numSamples) noexcept {
    if (!recordingActive.load(std::memory_order_acquire) || numSamples <= 0 || left == nullptr)
      return;
    juce::SpinLock::ScopedTryLockType sl(writerLock);
    if (!sl.isLocked())
      return;
    auto *w = activeWriter.load(std::memory_order_acquire);
    if (w == nullptr)
      return;
    const float *channels[2] = {left, right != nullptr ? right : left};
    w->write(channels, numSamples);
    recordedSamples.fetch_add(numSamples, std::memory_order_relaxed);
  }

  // ---- Audition Playback (Message thread load -> Lock-free audio thread read) ----
  bool loadFileForPlayback(const juce::File &file) {
    if (!file.existsAsFile())
      return false;
    std::unique_ptr<juce::AudioFormatReader> reader(formatManager.createReaderFor(file));
    if (!reader || reader->lengthInSamples <= 0)
      return false;

    // Cap in-memory audition buffer to 15 minutes to keep RAM bounded.
    const double targetSr = currentSampleRate.load(std::memory_order_relaxed);
    const int64_t maxSrcSamples = (int64_t)(reader->sampleRate * 900.0);
    const int srcLen = (int)juce::jmin(reader->lengthInSamples, maxSrcSamples);

    juce::AudioBuffer<float> raw(2, srcLen);
    raw.clear();
    reader->read(&raw, 0, srcLen, 0, true, reader->numChannels > 1);
    if (reader->numChannels == 1)
      raw.copyFrom(1, 0, raw, 0, 0, srcLen);

    juce::AudioBuffer<float> resampled;
    if (std::abs(reader->sampleRate - targetSr) > 1.0 && targetSr > 8000.0) {
      const double ratio = reader->sampleRate / targetSr;
      const int dstLen = juce::jmax(1, (int)std::ceil((double)srcLen / ratio));
      resampled.setSize(2, dstLen);
      for (int ch = 0; ch < 2; ++ch) {
        juce::LagrangeInterpolator interp;
        interp.process(ratio, raw.getReadPointer(ch), resampled.getWritePointer(ch), dstLen);
      }
    } else {
      resampled = std::move(raw);
    }

    {
      juce::SpinLock::ScopedLockType sl(playLock);
      playing.store(false, std::memory_order_release);
      playBuffer = std::move(resampled);
      playPos.store(0, std::memory_order_relaxed);
      playLength.store(playBuffer.getNumSamples(), std::memory_order_relaxed);
    }
    {
      juce::SpinLock::ScopedLockType sl(metaLock);
      loadedFile = file;
    }
    return true;
  }

  void setPlaying(bool shouldPlay) {
    if (shouldPlay && playLength.load(std::memory_order_relaxed) <= 0)
      return;
    if (shouldPlay && playPos.load(std::memory_order_relaxed) >= playLength.load(std::memory_order_relaxed))
      playPos.store(0, std::memory_order_relaxed);
    playing.store(shouldPlay, std::memory_order_release);
  }

  void stopPlayback() {
    playing.store(false, std::memory_order_release);
    playPos.store(0, std::memory_order_relaxed);
  }

  bool isPlaying() const {
    return playing.load(std::memory_order_acquire);
  }

  void seekNorm(float norm) {
    const int len = playLength.load(std::memory_order_relaxed);
    if (len <= 0)
      return;
    const int pos = juce::jlimit(0, len - 1, (int)(juce::jlimit(0.0f, 1.0f, norm) * (float)len));
    playPos.store(pos, std::memory_order_relaxed);
  }

  float getPlaybackProgress() const {
    const int len = playLength.load(std::memory_order_relaxed);
    if (len <= 0)
      return 0.0f;
    return juce::jlimit(0.0f, 1.0f, (float)playPos.load(std::memory_order_relaxed) / (float)len);
  }

  double getPlaybackPositionSeconds() const {
    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    return sr > 0.0 ? (double)playPos.load(std::memory_order_relaxed) / sr : 0.0;
  }

  double getPlaybackDurationSeconds() const {
    const double sr = currentSampleRate.load(std::memory_order_relaxed);
    return sr > 0.0 ? (double)playLength.load(std::memory_order_relaxed) / sr : 0.0;
  }

  juce::File getLoadedPlaybackFile() const {
    juce::SpinLock::ScopedLockType sl(metaLock);
    return loadedFile;
  }

  void setPlaybackGain(float g) {
    playbackGain.store(juce::jlimit(0.0f, 1.5f, g), std::memory_order_relaxed);
  }

  float getPlaybackGain() const {
    return playbackGain.load(std::memory_order_relaxed);
  }

  // ---- Audio Thread: Mix audition playback into FOH (and optional IEM) stereo bus ----
  void mixPlaybackBlock(float *left, float *right, int numSamples,
                        float *left2 = nullptr, float *right2 = nullptr) noexcept {
    if (!playing.load(std::memory_order_acquire) || numSamples <= 0 || left == nullptr)
      return;
    juce::SpinLock::ScopedTryLockType sl(playLock);
    if (!sl.isLocked())
      return;
    const int total = playBuffer.getNumSamples();
    int pos = playPos.load(std::memory_order_relaxed);
    if (total <= 0 || pos >= total) {
      playing.store(false, std::memory_order_release);
      return;
    }
    const int toCopy = juce::jmin(numSamples, total - pos);
    const float g = playbackGain.load(std::memory_order_relaxed);
    const float *srcL = playBuffer.getReadPointer(0) + pos;
    const float *srcR = playBuffer.getReadPointer(playBuffer.getNumChannels() > 1 ? 1 : 0) + pos;
    juce::FloatVectorOperations::addWithMultiply(left, srcL, g, toCopy);
    if (right != nullptr)
      juce::FloatVectorOperations::addWithMultiply(right, srcR, g, toCopy);
    if (left2 != nullptr)
      juce::FloatVectorOperations::addWithMultiply(left2, srcL, g, toCopy);
    if (right2 != nullptr)
      juce::FloatVectorOperations::addWithMultiply(right2, srcR, g, toCopy);
    pos += toCopy;
    playPos.store(pos, std::memory_order_relaxed);
    if (pos >= total)
      playing.store(false, std::memory_order_release);
  }

private:
  juce::TimeSliceThread writerThread;
  juce::AudioFormatManager formatManager;

  juce::SpinLock writerLock;
  std::unique_ptr<juce::AudioFormatWriter::ThreadedWriter> threadedWriter;
  std::atomic<juce::AudioFormatWriter::ThreadedWriter *> activeWriter{nullptr};
  std::atomic<bool> recordingActive{false};
  std::atomic<int64_t> recordedSamples{0};
  std::atomic<double> currentSampleRate{44100.0};

  juce::SpinLock playLock;
  juce::AudioBuffer<float> playBuffer;
  std::atomic<bool> playing{false};
  std::atomic<int> playPos{0};
  std::atomic<int> playLength{0};
  std::atomic<float> playbackGain{0.90f};

  mutable juce::SpinLock metaLock;
  juce::File recordingsDir;
  juce::File activeFile;
  juce::File lastSavedFile;
  juce::File loadedFile;
  juce::String lastError;
};
