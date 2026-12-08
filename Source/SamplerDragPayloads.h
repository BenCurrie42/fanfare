#pragma once

#include "BoutiqueLookAndFeel.h"
#include "ThemeManager.h"
#include <JuceHeader.h>

namespace Fanfare {

/** Shared drag-and-drop payload and badge renderer for Sampler Pad -> Stage Keyboard assignment. */
struct SamplerPadDragPayload {
  static constexpr const char *kKind = "fanfare.samplerPad";

  int slotIndex = -1;
  int padIndex = -1;
  juce::String sampleName;

  static juce::var toVar(int slotIdx, int padIdx, const juce::String &name) {
    auto *obj = new juce::DynamicObject();
    obj->setProperty("kind", juce::String(kKind));
    obj->setProperty("slotIndex", slotIdx);
    obj->setProperty("padIndex", padIdx);
    obj->setProperty("sampleName", name);
    return juce::var(obj);
  }

  static bool fromVar(const juce::var &v, SamplerPadDragPayload &out) {
    auto *obj = v.getDynamicObject();
    if (obj == nullptr)
      return false;
    if (obj->getProperty("kind").toString() != kKind)
      return false;

    const int padIdx = (int)obj->getProperty("padIndex");
    if (padIdx < 0 || padIdx >= 8)
      return false;

    out.slotIndex = (int)obj->getProperty("slotIndex");
    out.padIndex = padIdx;
    out.sampleName = obj->getProperty("sampleName").toString();
    return true;
  }

  static bool isSupportedAudioFile(const juce::File &f) {
    const juce::String ext = f.getFileExtension().toLowerCase();
    return ext == ".wav" || ext == ".aif" || ext == ".aiff" ||
           ext == ".flac" || ext == ".ogg" || ext == ".mp3";
  }

  static juce::ScaledImage createDragBadge(int padIdx, const juce::String &name) {
    constexpr int logicalW = 208;
    constexpr int logicalH = 26;
    constexpr float scale = 2.0f;

    juce::Image img(juce::Image::ARGB, (int)(logicalW * scale),
                    (int)(logicalH * scale), true);
    juce::Graphics g(img);
    g.addTransform(juce::AffineTransform::scale(scale));

    const auto bounds = juce::Rectangle<float>(0.0f, 0.0f, (float)logicalW, (float)logicalH).reduced(0.5f);
    g.setColour(ThemeManager::get(Theme::Role::panel).withAlpha(0.96f));
    g.fillRoundedRectangle(bounds, 4.0f);
    g.setColour(ThemeManager::get(Theme::Role::accent));
    g.drawRoundedRectangle(bounds, 4.0f, 1.2f);

    auto inner = bounds.reduced(4.0f, 3.0f);
    auto tag = inner.removeFromLeft(44.0f);
    g.setColour(ThemeManager::get(Theme::Role::accent).withAlpha(0.24f));
    g.fillRoundedRectangle(tag, 3.0f);
    g.setColour(ThemeManager::get(Theme::Role::text));
    g.setFont(BoutiqueLookAndFeel::condensedFont(11.5f, 0.04f));
    g.drawText("PAD " + juce::String(padIdx + 1), tag, juce::Justification::centred, false);

    inner.removeFromLeft(6.0f);
    const juce::String label = name.isNotEmpty() ? name : "Empty Pad";
    g.setColour(name.isNotEmpty() ? ThemeManager::get(Theme::Role::text)
                                  : ThemeManager::get(Theme::Role::textDim));
    g.setFont(BoutiqueLookAndFeel::uiFont(11.0f));
    g.drawText(label, inner, juce::Justification::centredLeft, true);

    return juce::ScaledImage(img, scale);
  }
};

} // namespace Fanfare
