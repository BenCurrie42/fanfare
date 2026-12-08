#pragma once
// Internal shared declarations for the MainComponent translation units
// (split out of MainComponent.cpp mechanically; do not edit by hand).
#include <JuceHeader.h>
#include "ThemeManager.h"
#include "Logger.h"
#include "PluginWindowCcBar.h"

namespace {
// Procedurally renders a gear icon for the settings ImageButton (no asset dep).
juce::Image createGearImage(int size, juce::Colour colour) {
  juce::Image img(juce::Image::ARGB, size, size, true);
  juce::Graphics g(img);
  g.setColour(colour);

  const float cx = size * 0.5f;
  const float cy = size * 0.5f;
  const float bodyR = size * 0.34f;
  const float toothR = size * 0.46f;
  const int teeth = 8;

  juce::Path gear;
  for (int i = 0; i < teeth; ++i) {
    float a0 = juce::MathConstants<float>::twoPi * (i + 0.08f) / teeth;
    float a1 = juce::MathConstants<float>::twoPi * (i + 0.42f) / teeth;
    float a2 = juce::MathConstants<float>::twoPi * (i + 0.5f) / teeth;
    float a3 = juce::MathConstants<float>::twoPi * (i + 0.92f) / teeth;
    auto p = [&](float ang, float r) {
      gear.lineTo(cx + r * std::cos(ang), cy + r * std::sin(ang));
    };
    if (i == 0)
      gear.startNewSubPath(cx + bodyR * std::cos(a0), cy + bodyR * std::sin(a0));
    p(a0, bodyR);
    p(a1, toothR);
    p(a2, toothR);
    p(a3, bodyR);
  }
  gear.closeSubPath();
  g.fillPath(gear);

  // Center hole (drawn in panel colour to read as a hole on the dark header)
  g.setColour(ThemeManager::get(Theme::Role::background));
  g.fillEllipse(cx - size * 0.16f, cy - size * 0.16f, size * 0.32f,
                size * 0.32f);
  return img;
}
} // namespace

class PluginWindow : public juce::DocumentWindow {
public:
  std::function<void()> onWindowClosed;
  std::function<void(juce::Component*, void*)> onBeforeDestroyEditor;
  juce::AudioPluginInstance* pluginInstance = nullptr;
  bool editorDestroyed = false;

  PluginWindow(const juce::String &name, juce::Component *content,
               juce::AudioPluginInstance *pi, juce::Component *owner = nullptr,
               RackSlot *rackSlot = nullptr, int chainIdx = 0,
               const juce::String &stripTitle = {})
      : DocumentWindow(name, ThemeManager::get(Theme::Role::panel),
                       DocumentWindow::closeButton |
                           DocumentWindow::minimiseButton),
        pluginInstance(pi) {
    setUsingNativeTitleBar(true);
    setResizable(true, false);
#if JUCE_MAC
    isAudioUnit = pi != nullptr && pi->getPluginDescription().pluginFormatName == "AudioUnit";
#else
    juce::ignoreUnused(owner);
#endif
    juce::Component *windowContent = content;
    if (rackSlot != nullptr && content != nullptr) {
      ccBarWrapper = new Fanfare::PluginEditorWithCcBar(
          content, pi, rackSlot, chainIdx,
          stripTitle.isNotEmpty() ? stripTitle : name);
      windowContent = ccBarWrapper;
    }
    setContentOwned(windowContent, true);
    const int preShowW = windowContent != nullptr ? windowContent->getWidth() : 0;
    const int preShowH = windowContent != nullptr ? windowContent->getHeight() : 0;
#if JUCE_MAC
    if (isAudioUnit) {
      const auto &displays = juce::Desktop::getInstance().getDisplays();
      const auto *display = owner ? displays.getDisplayForRect(owner->getScreenBounds())
                                  : displays.getPrimaryDisplay();
      if (display != nullptr)
        fitAudioUnitWindowTo(display->userArea, true);
    } else
#endif
    if (windowContent != nullptr)
      centreWithSize(windowContent->getWidth(), windowContent->getHeight());
    setVisible(true);
    if (!isAudioUnit && windowContent != nullptr &&
        (windowContent->getWidth() != preShowW ||
         windowContent->getHeight() != preShowH))
      centreWithSize(windowContent->getWidth(), windowContent->getHeight());
    showEditor();
  }

  void showEditor() {
#if JUCE_MAC
    if (isAudioUnit) {
      if (isMinimised())
        setMinimised(false);
      const auto &displays = juce::Desktop::getInstance().getDisplays();
      if (const auto *display = displays.getDisplayForRect(getScreenBounds()))
        fitAudioUnitWindowTo(display->userArea, false);
    }
#endif
    toFront(true);
  }

  bool usesAudioUnitWindowPlacement() const { return isAudioUnit; }

  // Tear down the hosted VST3 IPlugView / AudioProcessorEditor synchronously
  // while both the parent DocumentWindow HWND and the owning AudioPluginInstance
  // are still alive (avoiding use-after-free when unloading plugins).
  void destroyEditorNow() {
    onWindowClosed = nullptr;
    if (editorDestroyed)
      return;
    editorDestroyed = true;
    if (auto beforeDestroy = std::move(onBeforeDestroyEditor)) {
      void* nativeHandle = getPeer() ? getPeer()->getNativeHandle() : nullptr;
      auto *editorComp = ccBarWrapper != nullptr ? ccBarWrapper->getHostedEditor()
                                                 : getContentComponent();
      beforeDestroy(editorComp, nativeHandle);
    }
    setVisible(false);
    if (ccBarWrapper != nullptr) {
      ccBarWrapper->teardownEditor();
      ccBarWrapper = nullptr;
    }
    if (getContentComponent() != nullptr) {
      FanfareLog::safeExecutePluginCall([this]() {
        clearContentComponent();
      }, "PluginEditor destructor");
    }
    pluginInstance = nullptr;
  }

  ~PluginWindow() override {
    destroyEditorNow();
  }

  void closeButtonPressed() override {
    if (onWindowClosed)
      onWindowClosed();
  }

private:
  Fanfare::PluginEditorWithCcBar *ccBarWrapper = nullptr;
#if JUCE_MAC
  void childBoundsChanged(juce::Component *child) override {
    juce::Rectangle<int> workArea;
    if (isAudioUnit && isShowing() && child == getContentComponent()) {
      const auto &displays = juce::Desktop::getInstance().getDisplays();
      if (const auto *display = displays.getDisplayForRect(getScreenBounds()))
        workArea = display->userArea;
    }
    DocumentWindow::childBoundsChanged(child);
    // Cocoa Audio Unit views can report their preferred size after opening.
    if (!workArea.isEmpty())
      fitAudioUnitWindowTo(workArea, false);
  }

  void fitAudioUnitWindowTo(juce::Rectangle<int> workArea, bool centre) {
    if (adjustingAudioUnitBounds)
      return;
    juce::ScopedValueSetter<bool> adjusting(adjustingAudioUnitBounds, true);
    juce::BorderSize<int> frame;
    if (const auto *peer = getPeer()) {
      if (const auto frameSize = peer->getFrameSizeIfPresent())
        frame = *frameSize;
    }
    auto outerBounds = frame.addedTo(getBounds());
    if (centre)
      outerBounds = outerBounds.withCentre(workArea.getCentre());
    setBounds(frame.subtractedFrom(outerBounds.constrainedWithin(workArea)));
  }

  bool adjustingAudioUnitBounds = false;
#endif
  bool isAudioUnit = false;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginWindow)
};
