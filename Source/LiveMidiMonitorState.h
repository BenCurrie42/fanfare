#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <cstdint>

namespace Fanfare {

/**
 * Lock-free atomic state tracking live incoming/auditioned MIDI activity for
 * the Stage Keyboard Dock. Updated safely from MIDI/audio/UI threads and
 * polled at UI refresh rate with zero allocations or mutex locks.
 */
class LiveMidiMonitorState {
public:
  void noteOn(int note) noexcept {
    if (note < 0 || note > 127)
      return;
    if (note < 64)
      activeNotesLo.fetch_or(uint64_t{1} << note, std::memory_order_relaxed);
    else
      activeNotesHi.fetch_or(uint64_t{1} << (note - 64), std::memory_order_relaxed);
  }

  void noteOff(int note) noexcept {
    if (note < 0 || note > 127)
      return;
    if (note < 64)
      activeNotesLo.fetch_and(~(uint64_t{1} << note), std::memory_order_relaxed);
    else
      activeNotesHi.fetch_and(~(uint64_t{1} << (note - 64)), std::memory_order_relaxed);
  }

  void clearNotes() noexcept {
    activeNotesLo.store(0, std::memory_order_relaxed);
    activeNotesHi.store(0, std::memory_order_relaxed);
  }

  void resetAll() noexcept {
    clearNotes();
    pitchBend.store(8192, std::memory_order_relaxed);
    modWheel.store(0, std::memory_order_relaxed);
    sustainPedal.store(false, std::memory_order_relaxed);
  }

  void handleMessage(const juce::MidiMessage &msg) noexcept {
    if (msg.isNoteOn()) {
      if (msg.getVelocity() > 0)
        noteOn(msg.getNoteNumber());
      else
        noteOff(msg.getNoteNumber());
    } else if (msg.isNoteOff()) {
      noteOff(msg.getNoteNumber());
    } else if (msg.isAllNotesOff() || msg.isAllSoundOff()) {
      clearNotes();
    } else if (msg.isPitchWheel()) {
      pitchBend.store(juce::jlimit(0, 16383, msg.getPitchWheelValue()),
                      std::memory_order_relaxed);
    } else if (msg.isController()) {
      const int cc = msg.getControllerNumber();
      const int val = msg.getControllerValue();
      if (cc == 1)
        modWheel.store(juce::jlimit(0, 127, val), std::memory_order_relaxed);
      else if (cc == 64)
        sustainPedal.store(val >= 64, std::memory_order_relaxed);
      else if (cc == 120 || cc == 123)
        clearNotes();
    }
  }

  bool isNoteActive(int note) const noexcept {
    if (note < 0 || note > 127)
      return false;
    if (note < 64)
      return (activeNotesLo.load(std::memory_order_relaxed) & (uint64_t{1} << note)) != 0;
    return (activeNotesHi.load(std::memory_order_relaxed) & (uint64_t{1} << (note - 64))) != 0;
  }

  void getSnapshot(uint64_t &lo, uint64_t &hi, int &pb, int &mw,
                   bool &sus) const noexcept {
    lo = activeNotesLo.load(std::memory_order_relaxed);
    hi = activeNotesHi.load(std::memory_order_relaxed);
    pb = pitchBend.load(std::memory_order_relaxed);
    mw = modWheel.load(std::memory_order_relaxed);
    sus = sustainPedal.load(std::memory_order_relaxed);
  }

private:
  std::atomic<uint64_t> activeNotesLo{0};
  std::atomic<uint64_t> activeNotesHi{0};
  std::atomic<int> pitchBend{8192};
  std::atomic<int> modWheel{0};
  std::atomic<bool> sustainPedal{false};
};

} // namespace Fanfare
