#pragma once

#include <JuceHeader.h>
#include "BoutiqueLookAndFeel.h"
#include "CCMappingComponent.h"
#include "Logger.h"
#include "MidiLearnBus.h"
#include "RackSlot.h"
#include "Theme.h"
#include <array>
#include <memory>

namespace Fanfare {

// Slim, collapsible top utility bar hosted inside PluginWindow above a VST3/AU
// editor. Starts collapsed (16 px) to save space; expands (24 px) to provide
// temporary Pass All CC (auto-restores on window close) and CC Map shortcut.
class PluginEditorWithCcBar : public juce::Component,
                              private juce::Timer {
public:
  static constexpr int kCollapsedHeight = 16;
  static constexpr int kExpandedHeight = 24;

  PluginEditorWithCcBar(juce::Component *editor,
                        juce::AudioPluginInstance *pi,
                        RackSlot *rackSlot,
                        int chainIdx,
                        const juce::String &stripTitle = {})
      : hostedEditor(editor),
        pluginInstance(pi),
        slot(rackSlot),
        chainIndex(chainIdx),
        stripName(stripTitle) {
    juce::ignoreUnused(pluginInstance, chainIndex);

    collapseBtn.setButtonText("> CC");
    collapseBtn.setTooltip("Expand/collapse VST CC Pass-Through & CC Map bar");
    collapseBtn.onClick = [this] { setExpanded(!expanded); };
    addAndMakeVisible(collapseBtn);

    passAllToggle.setButtonText("Pass All CC");
    passAllToggle.setTooltip(
        "Fanfare deliberately filters out CCs by default (except CC 1 Mod Wheel and CC 64 Sustain) "
        "to prevent accidental changes. Toggle Pass All CC on so this VST can see incoming CCs "
        "for its own MIDI Learn; when you turn it off or close this window, Pass All CC switches "
        "back off while automatically keeping any CCs you moved allowed on this strip.");
    passAllToggle.setToggleState(false, juce::dontSendNotification);
    passAllToggle.onClick = [this] {
      setPassAllEnabled(passAllToggle.getToggleState());
    };
    addChildComponent(passAllToggle);

    ccMapBtn.setButtonText("CC Map");
    ccMapBtn.setTooltip("Open this strip's full CC Assignment dialog");
    ccMapBtn.onClick = [this] {
      if (slot != nullptr)
        showCCMappingWindow(this, *slot, 0, stripName);
    };
    addChildComponent(ccMapBtn);

    statusLabel.setFont(BoutiqueLookAndFeel::uiFont(11.0f));
    statusLabel.setColour(juce::Label::textColourId,
                          ThemeManager::get(Theme::Role::textDim));
    statusLabel.setJustificationType(juce::Justification::centredLeft);
    statusLabel.setMinimumHorizontalScale(0.75f);
    setStatus("CC 1 & 64 pass by default; enable Pass All CC for VST MIDI learn", false);
    addChildComponent(statusLabel);

    if (hostedEditor != nullptr) {
      addAndMakeVisible(hostedEditor.get());
      setSize(juce::jmax(220, hostedEditor->getWidth()),
              hostedEditor->getHeight() + currentBarHeight());
    } else {
      setSize(420, currentBarHeight() + 120);
    }
  }

  ~PluginEditorWithCcBar() override {
    teardownEditor();
  }

  juce::Component *getHostedEditor() const noexcept {
    return hostedEditor.get();
  }

  void teardownEditor() {
    stopTimer();
    if (passAllActive)
      setPassAllEnabled(false);
    if (hostedEditor != nullptr) {
      removeChildComponent(hostedEditor.get());
      FanfareLog::safeExecutePluginCall([this]() {
        hostedEditor.reset();
      }, "PluginEditor destructor");
    }
    pluginInstance = nullptr;
    slot = nullptr;
  }

  void paint(juce::Graphics &g) override {
    auto bar = getLocalBounds().removeFromTop(currentBarHeight());
    g.setColour(ThemeManager::get(Theme::Role::panel));
    g.fillRect(bar);
    g.setColour(ThemeManager::get(Theme::Role::border));
    g.fillRect(bar.getX(), bar.getBottom() - 1, bar.getWidth(), 1);

    if (!expanded) {
      g.setFont(BoutiqueLookAndFeel::uiFont(10.0f));
      g.setColour(passAllActive ? ThemeManager::get(Theme::Role::accent)
                                : ThemeManager::get(Theme::Role::textFaint));
      g.drawText(passAllActive ? "PASS ALL CC ON (auto-off on close)"
                               : "CC Pass-Through / CC Map",
                 bar.withTrimmedLeft(56).withTrimmedRight(6),
                 juce::Justification::centredLeft, true);
    }
  }

  void resized() override {
    auto area = getLocalBounds();
    auto bar = area.removeFromTop(currentBarHeight());

    if (!expanded) {
      collapseBtn.setBounds(bar.removeFromLeft(50).reduced(3, 1));
    } else {
      auto row = bar.reduced(4, 2);
      collapseBtn.setBounds(row.removeFromLeft(44));
      row.removeFromLeft(4);
      passAllToggle.setBounds(row.removeFromLeft(94));
      row.removeFromLeft(4);
      ccMapBtn.setBounds(row.removeFromLeft(58));
      row.removeFromLeft(8);
      statusLabel.setBounds(row);
    }

    if (hostedEditor != nullptr)
    {
      syncingChildBounds = true;
      hostedEditor->setBounds(area);
      syncingChildBounds = false;
    }
  }

  void childBoundsChanged(juce::Component *child) override {
    if (syncingChildBounds || child == nullptr || child != hostedEditor.get())
      return;
    const int targetW = juce::jmax(220, child->getWidth());
    const int targetH = child->getHeight() + currentBarHeight();
    if (targetW == getWidth() && targetH == getHeight())
      return;
    syncingChildBounds = true;
    setSize(targetW, targetH);
    if (auto *dw = findParentComponentOfClass<juce::DocumentWindow>())
      dw->setContentComponentSize(targetW, targetH);
    syncingChildBounds = false;
  }

private:
  int currentBarHeight() const noexcept {
    return expanded ? kExpandedHeight : kCollapsedHeight;
  }

  void setExpanded(bool shouldExpand) {
    if (expanded == shouldExpand)
      return;
    const int oldH = currentBarHeight();
    expanded = shouldExpand;
    const int newH = currentBarHeight();
    const int delta = newH - oldH;

    collapseBtn.setButtonText(expanded ? "v CC" : "> CC");
    passAllToggle.setVisible(expanded);
    ccMapBtn.setVisible(expanded);
    statusLabel.setVisible(expanded);

    if (auto *top = getTopLevelComponent()) {
      top->setSize(top->getWidth(), top->getHeight() + delta);
    } else {
      setSize(getWidth(), getHeight() + delta);
    }
    resized();
    repaint();
  }

  void setPassAllEnabled(bool enable) {
    if (slot == nullptr)
      return;
    if (enable) {
      if (!passAllActive) {
        for (int cc = 0; cc < 128; ++cc)
          savedAllowedCCs[(size_t)cc] = slot->isCCAllowed(cc);
        hasSavedAllowedCCs = true;
        touchedDuringPassAll.fill(false);
        lastSeenRxTs = MidiLearnBus::getInstance().lastCapture().timestamp;
      }
      passAllActive = true;
      slot->setPassAllCCsDirect(true);
      setStatus("Pass All CC ON — CCs you move will stay allowed when closed", true);
      startTimerHz(20);
    } else {
      passAllActive = false;
      stopTimer();
      slot->setPassAllCCsDirect(false);
      if (hasSavedAllowedCCs) {
        for (int cc = 0; cc < 128; ++cc) {
          if (savedAllowedCCs[(size_t)cc] || touchedDuringPassAll[(size_t)cc])
            slot->allowCC(cc);
          else
            slot->blockCC(cc);
        }
        hasSavedAllowedCCs = false;
      } else {
        slot->setDefaultCCs();
        for (int cc = 0; cc < 128; ++cc) {
          if (touchedDuringPassAll[(size_t)cc])
            slot->allowCC(cc);
        }
      }
      for (const auto &kv : slot->getCCMappings())
        slot->allowCC(kv.first);
      int keptCount = 0;
      for (int cc = 0; cc < 128; ++cc)
        if (touchedDuringPassAll[(size_t)cc])
          ++keptCount;
      touchedDuringPassAll.fill(false);
      passAllToggle.setToggleState(false, juce::dontSendNotification);
      setStatus(keptCount > 0
                    ? ("CC filter restored (kept " + juce::String(keptCount) + " moved CC(s) allowed)")
                    : "CC filter restored (CC 1, CC 64 + mapped CCs)",
                false);
    }
    repaint();
  }

  void setStatus(const juce::String &text, bool accent) {
    statusLabel.setText(text, juce::dontSendNotification);
    statusLabel.setColour(
        juce::Label::textColourId,
        accent ? ThemeManager::get(Theme::Role::accent)
               : ThemeManager::get(Theme::Role::textDim));
  }

  void timerCallback() override {
    if (!passAllActive)
      return;
    auto cap = MidiLearnBus::getInstance().lastCapture();
    if (cap.ccNum >= 0 && cap.ccNum < 128 && cap.timestamp != lastSeenRxTs) {
      lastSeenRxTs = cap.timestamp;
      touchedDuringPassAll[(size_t)cap.ccNum] = true;
      setStatus("Pass All CC ON  |  RX CC " + juce::String(cap.ccNum) +
                    " = " + juce::String(cap.ccValue) + " (will stay allowed)",
                true);
    }
  }

  std::unique_ptr<juce::Component> hostedEditor;
  juce::AudioPluginInstance *pluginInstance = nullptr;
  RackSlot *slot = nullptr;
  int chainIndex = 0;
  juce::String stripName;

  bool expanded = false;
  bool passAllActive = false;
  bool syncingChildBounds = false;
  bool hasSavedAllowedCCs = false;
  std::array<bool, 128> savedAllowedCCs{};
  std::array<bool, 128> touchedDuringPassAll{};
  juce::int64 lastSeenRxTs = 0;

  juce::TextButton collapseBtn, ccMapBtn;
  juce::ToggleButton passAllToggle;
  juce::Label statusLabel;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginEditorWithCcBar)
};

} // namespace Fanfare
