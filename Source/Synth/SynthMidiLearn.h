#pragma once

#include <JuceHeader.h>
#include "../MidiLearnBus.h"
#include "../RackSlot.h"
#include <functional>
#include <vector>

namespace Fanfare {

// Reusable MIDI Learn binder for built-in synth UIs (BLEEP-216, HotelBar EP,
// CoplanDX FM, B3 Organ). Supports BOTH right-click context menu on any
// control AND an optional header "MIDI LEARN" toggle mode (click LEARN ->
// click any knob/fader/button -> move hardware CC).
class SynthMidiLearnHelper : private juce::MouseListener {
public:
  SynthMidiLearnHelper(juce::Component &ownerComp,
                       RackSlot &rackSlot,
                       const juce::String &synthPrefix,
                       std::function<int(const juce::String &)> getCcFn,
                       std::function<void(const juce::String &, int)> setCcFn,
                       std::function<void(const juce::String &)> statusFn = {})
      : owner(ownerComp),
        slot(rackSlot),
        prefix(synthPrefix),
        getCc(std::move(getCcFn)),
        setCc(std::move(setCcFn)),
        onStatus(std::move(statusFn)) {}

  ~SynthMidiLearnHelper() override {
    for (auto &b : bindings) {
      if (b.comp != nullptr)
        b.comp->removeMouseListener(this);
    }
    MidiLearnBus::getInstance().disarmIfOwner(&owner);
  }

  void bind(juce::Component &c, const juce::String &paramId,
            const juce::String &label) {
    Binding b;
    b.comp = &c;
    b.paramId = paramId;
    b.label = label;
    bindings.push_back(b);
    c.addMouseListener(this, false);
  }

  void setLearnMode(bool active) {
    learnMode = active;
    if (!active && armedParamId.isNotEmpty()) {
      MidiLearnBus::getInstance().disarmIfOwner(&owner);
      armedParamId.clear();
    }
    if (onStatus) {
      onStatus(active ? "MIDI LEARN: Click any control to bind..." : "");
    }
  }

  bool isLearnMode() const noexcept { return learnMode; }
  const juce::String &getArmedParamId() const noexcept { return armedParamId; }

  void armControl(const juce::String &paramId, const juce::String &label) {
    MidiLearnBus::Target t;
    t.label = prefix + ": " + label;
    t.targetId = prefix.toLowerCase() + "." + paramId;
    const int chOv = slot.getMidiChannelOverride();
    if (chOv >= 1 && chOv <= 16)
      t.channelFilter = chOv;

    juce::Component::SafePointer<juce::Component> safeOwner(&owner);
    t.onBind = [this, safeOwner, paramId, label](int cc) {
      if (safeOwner == nullptr)
        return;
      if (setCc)
        setCc(paramId, cc);
      slot.allowCC(cc);
      armedParamId.clear();
      learnMode = false;
      if (onStatus)
        onStatus("Bound CC " + juce::String(cc) + " -> " + label + " (saved with preset, strip & song)");
    };
    armedParamId = paramId;
    MidiLearnBus::getInstance().arm(std::move(t), &owner);
    if (onStatus)
      onStatus("MIDI LEARN: Move hardware CC for " + label + "...");
  }

private:
  struct Binding {
    juce::Component::SafePointer<juce::Component> comp;
    juce::String paramId;
    juce::String label;
  };

  void mouseDown(const juce::MouseEvent &e) override {
    const Binding *hit = nullptr;
    for (const auto &b : bindings) {
      if (b.comp == e.eventComponent) {
        hit = &b;
        break;
      }
    }
    if (!hit)
      return;

    if (learnMode && !e.mods.isPopupMenu()) {
      armControl(hit->paramId, hit->label);
      return;
    }

    if (!e.mods.isPopupMenu())
      return;

    const int curCc = getCc ? getCc(hit->paramId) : -1;
    const bool armedHere =
        MidiLearnBus::getInstance().isArmed() && armedParamId == hit->paramId;

    juce::PopupMenu menu;
    juce::String learnText =
        armedHere ? "Cancel MIDI Learn"
                  : (curCc >= 0 ? ("Re-learn MIDI CC (CC " + juce::String(curCc) + ")...")
                                : ("MIDI Learn: " + hit->label + "..."));
    menu.addItem(1, learnText);
    menu.addItem(2, "Clear MIDI CC" + (curCc >= 0 ? (" (CC " + juce::String(curCc) + ")") : ""),
                 curCc >= 0);
    menu.addSeparator();
    menu.addItem(99, "Saved with synth preset, strip & song", false);

    const juce::String pid = hit->paramId;
    const juce::String lbl = hit->label;
    juce::Component::SafePointer<juce::Component> safeOwner(&owner);
    menu.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(e.eventComponent),
        [this, safeOwner, pid, lbl, armedHere](int res) {
          if (safeOwner == nullptr)
            return;
          if (res == 1) {
            if (armedHere) {
              MidiLearnBus::getInstance().disarmIfOwner(&owner);
              armedParamId.clear();
              if (onStatus)
                onStatus("");
            } else {
              armControl(pid, lbl);
            }
          } else if (res == 2) {
            if (setCc)
              setCc(pid, -1);
            if (onStatus)
              onStatus("Cleared MIDI CC for " + lbl);
          }
        });
  }

  juce::Component &owner;
  RackSlot &slot;
  juce::String prefix;
  std::function<int(const juce::String &)> getCc;
  std::function<void(const juce::String &, int)> setCc;
  std::function<void(const juce::String &)> onStatus;
  std::vector<Binding> bindings;
  bool learnMode = false;
  juce::String armedParamId;
};

} // namespace Fanfare
