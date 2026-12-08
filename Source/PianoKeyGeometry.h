#pragma once

#include "ThemeManager.h"
#include <JuceHeader.h>
#include <cmath>

namespace Fanfare::PianoKeyGeometry {

inline constexpr int kMinNote = 0;   // C-1
inline constexpr int kMaxNote = 127; // G9
inline constexpr int kTotalWhiteKeys = 75;
inline constexpr float kBlackKeyWidthRatio = 0.54f;
inline constexpr float kBlackKeyHeightRatio = 0.62f;

inline bool isBlackKey(int note) noexcept {
  const int m = ((note % 12) + 12) % 12;
  return m == 1 || m == 3 || m == 6 || m == 8 || m == 10;
}

inline int countWhiteKeysBefore(int note) noexcept {
  int count = 0;
  const int clamped = juce::jlimit(kMinNote, kMaxNote + 1, note);
  for (int n = kMinNote; n < clamped; ++n) {
    if (!isBlackKey(n))
      ++count;
  }
  return count;
}

inline float blackKeyLeftX(float bedX, int whitesBefore, float whiteW,
                           int note) noexcept {
  const float blackW = whiteW * kBlackKeyWidthRatio;
  const int m = ((note % 12) + 12) % 12;
  float fracOffset = -0.50f;
  switch (m) {
    case 1:  fracOffset = -0.58f; break; // C#
    case 3:  fracOffset = -0.42f; break; // D#
    case 6:  fracOffset = -0.60f; break; // F#
    case 8:  fracOffset = -0.50f; break; // G#
    case 10: fracOffset = -0.40f; break; // A#
    default: break;
  }
  return bedX + (float)whitesBefore * whiteW + fracOffset * blackW;
}

inline void computeNoteXSpan(const juce::Rectangle<float> &bed, int note,
                             float &leftX, float &rightX) noexcept {
  const float whiteW = bed.getWidth() / (float)kTotalWhiteKeys;
  if (note < kMinNote) {
    leftX = bed.getX();
    rightX = bed.getX();
    return;
  }
  if (note > kMaxNote) {
    leftX = bed.getRight();
    rightX = bed.getRight();
    return;
  }
  const int whitesBefore = countWhiteKeysBefore(note);
  if (isBlackKey(note)) {
    const float bw = whiteW * kBlackKeyWidthRatio;
    const float bx = blackKeyLeftX(bed.getX(), whitesBefore, whiteW, note);
    leftX = bx;
    rightX = bx + bw;
  } else {
    leftX = bed.getX() + (float)whitesBefore * whiteW;
    rightX = leftX + whiteW;
  }
}

inline int mapXToKeyboardNote(const juce::Rectangle<float> &bed,
                              float x) noexcept {
  if (bed.getWidth() <= 0.0f)
    return 60;
  const float whiteW = bed.getWidth() / (float)kTotalWhiteKeys;
  const float clampedX = juce::jlimit(bed.getX(), bed.getRight() - 0.01f, x);
  const float bw = whiteW * kBlackKeyWidthRatio;

  for (int n = kMinNote; n <= kMaxNote; ++n) {
    if (!isBlackKey(n))
      continue;
    const float bx = blackKeyLeftX(bed.getX(), countWhiteKeysBefore(n), whiteW, n);
    if (clampedX >= bx && clampedX <= bx + bw)
      return n;
  }

  const int whiteIdx = juce::jlimit(
      0, kTotalWhiteKeys - 1,
      (int)std::floor((clampedX - bed.getX()) / juce::jmax(0.01f, whiteW)));
  int seen = 0;
  for (int n = kMinNote; n <= kMaxNote; ++n) {
    if (!isBlackKey(n)) {
      if (seen == whiteIdx)
        return n;
      ++seen;
    }
  }
  return kMaxNote;
}

inline int hitTestPianoKey(const juce::Rectangle<float> &bed,
                           juce::Point<float> pos,
                           float blackHeightRatio = kBlackKeyHeightRatio) noexcept {
  if (bed.getWidth() <= 0.0f)
    return 60;
  const float whiteW = bed.getWidth() / (float)kTotalWhiteKeys;
  const float blackW = whiteW * kBlackKeyWidthRatio;
  const float blackH = bed.getHeight() * blackHeightRatio;
  const float clampedX = juce::jlimit(bed.getX(), bed.getRight() - 0.01f, pos.x);

  if (pos.y <= bed.getY() + blackH) {
    for (int n = kMinNote; n <= kMaxNote; ++n) {
      if (!isBlackKey(n))
        continue;
      const float bx = blackKeyLeftX(bed.getX(), countWhiteKeysBefore(n), whiteW, n);
      if (clampedX >= bx && clampedX <= bx + blackW)
        return n;
    }
  }

  const int whiteIdx = juce::jlimit(
      0, kTotalWhiteKeys - 1,
      (int)std::floor((clampedX - bed.getX()) / juce::jmax(0.01f, whiteW)));
  int seen = 0;
  for (int n = kMinNote; n <= kMaxNote; ++n) {
    if (!isBlackKey(n)) {
      if (seen == whiteIdx)
        return n;
      ++seen;
    }
  }
  return kMinNote;
}

inline juce::Colour layerColour(int layerIdx) {
  switch (layerIdx) {
    case 0:
      return ThemeManager::get(Theme::Role::accent);
    case 1:
      return ThemeManager::get(Theme::Role::ok);
    case 2:
      return ThemeManager::get(Theme::Role::warn);
    default:
      return ThemeManager::get(Theme::Role::accent)
          .interpolatedWith(ThemeManager::get(Theme::Role::ok), 0.5f)
          .brighter(0.28f);
  }
}

} // namespace Fanfare::PianoKeyGeometry
