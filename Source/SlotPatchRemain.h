/*
  ==============================================================================

    Scene Patch Remain — per-strip note, sustain and drain bookkeeping.

    A scene recall is allowed to mute a strip, narrow its key range, transpose
    it, or reroute its MIDI channel/device without cutting the notes that strip
    is currently holding. This helper holds the per-strip state that makes that
    possible:

      * which raw MIDI note is sounding and at which pitch it was sent, so the
        matching Note-Off still lands on the original pitch after a transpose
        change;
      * whether CC64 sustain is holding notes open on this strip;
      * whether a release has to be rescued because the scene rerouted the
        strip's MIDI input devices;
      * a drain state machine that keeps a newly soft-bypassed strip rendering
        until its notes are released and its tail has decayed to silence.

    Audio-thread contract: fixed-size storage, no allocation, no locks. Every
    member the message thread touches is a std::atomic.
  ==============================================================================
*/

#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace Fanfare {

class SlotPatchRemain {
public:
  static constexpr int kNumNotes = 128;
  static constexpr int kNoPitch = -1;

  // Below this block peak (about -80 dBFS) a block counts as silent.
  static constexpr float kSilenceThresholdLinear = 1e-4f;
  // Consecutive silent blocks required before a drain is finished.
  static constexpr int kSilenceHoldBlocks = 8;
  // Drain cap once the player has released the keys and the pedal.
  static constexpr double kMaxDrainSeconds = 8.0;
  // Absolute drain cap, so a stuck note or a drone cannot render forever.
  static constexpr double kMaxHeldDrainSeconds = 30.0;

  SlotPatchRemain() noexcept { clearAll(); }
  SlotPatchRemain(const SlotPatchRemain &) = delete;
  SlotPatchRemain &operator=(const SlotPatchRemain &) = delete;

  // --- Note tracking (audio thread) -----------------------------------------

  // Remember the pitch this raw note was sent at. Retriggering the same raw
  // note does not double-count it. If the same raw note was already open at a
  // different pitch (e.g. after a transpose change), returns that old pitch so
  // the router can emit a Note-Off for it first; otherwise returns kNoPitch.
  int recordActiveNote(int rawNote, int sentNote) noexcept {
    if (rawNote < 0 || rawNote >= kNumNotes)
      return kNoPitch;
    const auto pitch = (int8_t)std::clamp(sentNote, 0, 127);
    const int8_t prev = sentPitch[rawNote].exchange(pitch, std::memory_order_relaxed);
    if (prev == kNoPitch) {
      heldNotes.fetch_add(1, std::memory_order_relaxed);
      return kNoPitch;
    }
    return (prev != pitch) ? (int)prev : kNoPitch;
  }

  // Marks the raw note released and returns the pitch it was opened at. Returns
  // false when this raw note was never opened on this strip.
  bool consumeActiveNote(int rawNote, int &outSentNote) noexcept {
    if (rawNote < 0 || rawNote >= kNumNotes)
      return false;
    const int8_t pitch =
        sentPitch[rawNote].exchange((int8_t)kNoPitch, std::memory_order_relaxed);
    if (pitch == kNoPitch)
      return false;
    outSentNote = (int)pitch;
    heldNotes.fetch_sub(1, std::memory_order_relaxed);
    return true;
  }

  bool isNoteTracked(int rawNote) const noexcept {
    if (rawNote < 0 || rawNote >= kNumNotes)
      return false;
    return sentPitch[rawNote].load(std::memory_order_relaxed) >= 0;
  }

  bool hasActiveNotes() const noexcept {
    return heldNotes.load(std::memory_order_relaxed) > 0;
  }
  int activeNoteCount() const noexcept {
    return heldNotes.load(std::memory_order_relaxed);
  }

  // --- Sustain pedal (CC64) with multi-device OR-merging --------------------
  // Each MIDI device feeding this strip gets its own bit in `sustainDeviceMask`.
  // Lifting Pedal B while Pedal A is still held clears only Pedal B's bit and
  // returns false (suppressing CC64=0) so Pedal A's chord is never dropped.

  static constexpr uint32_t kMergedDeviceBit = (1u << 31);

  // Updates sustain state for `deviceBit`. Returns true if the CC64 message
  // should be forwarded to the plugin (always true on pedal-down; true on
  // pedal-up only when ALL pedals holding this strip have been released).
  bool updateSustainForDevice(uint32_t deviceBit, bool held) noexcept {
    const uint32_t bit = (deviceBit != 0u) ? deviceBit : kMergedDeviceBit;
    if (held) {
      sustainDeviceMask.fetch_or(bit, std::memory_order_relaxed);
      sustainHeld.store(true, std::memory_order_relaxed);
      return true;
    }
    const uint32_t prev = sustainDeviceMask.fetch_and(~bit, std::memory_order_relaxed);
    const uint32_t next = prev & ~bit;
    if (next == 0u) {
      sustainHeld.store(false, std::memory_order_relaxed);
      return true;
    }
    return false;
  }

  void setSustain(bool held) noexcept {
    if (held) {
      sustainDeviceMask.fetch_or(kMergedDeviceBit, std::memory_order_relaxed);
      sustainHeld.store(true, std::memory_order_relaxed);
    } else {
      sustainDeviceMask.store(0u, std::memory_order_relaxed);
      sustainHeld.store(false, std::memory_order_relaxed);
    }
  }
  bool isSustainHeld() const noexcept {
    return sustainHeld.load(std::memory_order_relaxed);
  }

  // Forget every held note and the pedal. Used by PANIC and song switches.
  void clearAll() noexcept {
    for (auto &pitch : sentPitch)
      pitch.store((int8_t)kNoPitch, std::memory_order_relaxed);
    heldNotes.store(0, std::memory_order_relaxed);
    sustainDeviceMask.store(0u, std::memory_order_relaxed);
    sustainHeld.store(false, std::memory_order_relaxed);
  }

  // --- Release rescue -------------------------------------------------------

  // Set by loadScene when it changes a strip's MIDI input devices while the
  // strip is holding notes: the releases may now arrive on a device stream the
  // strip no longer listens to, so the router has to hand them over explicitly.
  void setReleaseRescue(bool needed) noexcept {
    releaseRescue.store(needed, std::memory_order_relaxed);
  }
  bool isReleaseRescue() const noexcept {
    return releaseRescue.load(std::memory_order_relaxed);
  }

  // --- Drain state machine --------------------------------------------------
  // startDrain/cancelDrain run on the message thread; the audio thread feeds
  // updateDrainAfterBlock() once per rendered block and clears the flag.

  void startDrain() noexcept {
    if (!draining.exchange(true, std::memory_order_acq_rel)) {
      silentBlocks.store(0, std::memory_order_relaxed);
      tailDrainSamples.store(0, std::memory_order_relaxed);
      totalDrainSamples.store(0, std::memory_order_relaxed);
    }
  }
  void cancelDrain() noexcept {
    draining.store(false, std::memory_order_acq_rel);
  }
  bool isDraining() const noexcept {
    return draining.load(std::memory_order_acquire);
  }

  // Call once per rendered block while draining. Returns true when the drain
  // has finished, or when it was not running to begin with.
  bool updateDrainAfterBlock(float blockPeakLinear, int numSamples,
                             double sampleRate) noexcept {
    if (!draining.load(std::memory_order_acquire))
      return true;

    const int samples = std::max(0, numSamples);
    const int total = totalDrainSamples.load(std::memory_order_relaxed) + samples;
    totalDrainSamples.store(total, std::memory_order_relaxed);
    const double sr = (sampleRate > 0.0) ? sampleRate : 44100.0;

    if (hasActiveNotes() || isSustainHeld()) {
      // Keys or pedal still down: keep rendering, but never past the hard cap.
      silentBlocks.store(0, std::memory_order_relaxed);
      tailDrainSamples.store(0, std::memory_order_relaxed);
    } else {
      const int tail = tailDrainSamples.load(std::memory_order_relaxed) + samples;
      tailDrainSamples.store(tail, std::memory_order_relaxed);
      if (blockPeakLinear < kSilenceThresholdLinear)
        silentBlocks.fetch_add(1, std::memory_order_relaxed);
      else
        silentBlocks.store(0, std::memory_order_relaxed);

      if (silentBlocks.load(std::memory_order_relaxed) >= kSilenceHoldBlocks ||
          tail >= (int)(kMaxDrainSeconds * sr)) {
        draining.store(false, std::memory_order_release);
        return true;
      }
    }

    if (total >= (int)(kMaxHeldDrainSeconds * sr)) {
      draining.store(false, std::memory_order_release);
      return true;
    }
    return false;
  }

private:
  std::atomic<int8_t> sentPitch[kNumNotes];
  std::atomic<int> heldNotes{0};
  std::atomic<uint32_t> sustainDeviceMask{0};
  std::atomic<bool> sustainHeld{false};
  std::atomic<bool> releaseRescue{false};
  std::atomic<bool> draining{false};
  std::atomic<int> silentBlocks{0};
  std::atomic<int> tailDrainSamples{0};
  std::atomic<int> totalDrainSamples{0};
};

} // namespace Fanfare
