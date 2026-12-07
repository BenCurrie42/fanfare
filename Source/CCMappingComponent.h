#pragma once

#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "ControllerProfile.h"
#include "HelpLauncher.h"
#include "MidiLearnBus.h"
#include "RackSlot.h"
#include "ThemeManager.h"
#include <JuceHeader.h>
#include <cmath>
#include <map>


/**
    Detects parameter value changes on a plugin. Used by Quick Learn to
    auto-bind when the user wiggles a plugin knob.
*/
class ParamChangeDetector : public juce::AudioProcessorListener {
public:
  juce::Component::SafePointer<juce::Component> safeOwner;
  std::function<void(juce::AudioProcessor *, int)> onParameterChanged;

  void audioProcessorParameterChanged(juce::AudioProcessor *processor,
                                      int parameterIndex, float) override {
    juce::MessageManager::callAsync(
        [safe = safeOwner, this, processor, parameterIndex] {
          if (safe != nullptr && onParameterChanged)
            onParameterChanged(processor, parameterIndex);
        });
  }

  void audioProcessorChanged(
      juce::AudioProcessor *,
      const juce::AudioProcessorListener::ChangeDetails &) override {}
};

/**
    CC Assignment Manager.
    Manual CC assignment PLUS arm-then-wiggle Learn (mirrors
   NoteRangeComponent), for both plugin parameters and slot FOH/IEM faders.
   Min/max range editors, duplicate/conflict detection, and a per-slot MIDI
   channel override.

    Lifetime safety: Learn targets bind directly to the stable RackSlot via the
    MidiLearnBus; this component never holds itself into the bus except through
    an owner token and a Component::SafePointer used only for async refresh.
*/
class CCMappingComponent : public juce::Component,
                           public juce::ComboBox::Listener,
                           public juce::Button::Listener,
                           public juce::ListBoxModel,
                           private juce::ChangeListener {
public:
  using LearnBus = Fanfare::MidiLearnBus;

  static int parseOptionalCC(const juce::TextEditor &ed) {
    auto txt = ed.getText().trim();
    if (txt.isEmpty())
      return -1;
    return juce::jlimit(0, 127, txt.getIntValue());
  }

  static juce::String formatOptionalCC(int cc) {
    return (cc >= 0 && cc <= 127) ? juce::String(cc) : juce::String();
  }

  // -1 = any channel, otherwise 1..16.
  int learnChannelFilter() const {
    const int id = learnChSelector.getSelectedId();
    return id > 1 ? id - 1 : -1;
  }

  juce::String ccConflictNote(int cc) const {
    auto existing = slot.getCCMappings();
    auto it = existing.find(cc);
    if (it == existing.end())
      return {};
    const auto &m = it->second;
    auto names = slot.getParameterNames(m.chainIndex);
    juce::String target =
        (m.parameterIndex >= 0 && m.parameterIndex < names.size())
            ? names[m.parameterIndex]
            : juce::String("another control");
    return " Replaced CC" + juce::String(cc) + " (was " + target + ").";
  }

  CCMappingComponent(RackSlot &s, int autoArmLearn = 0) : slot(s) {
    paramDetector.safeOwner = this;
    // --- Fader CC row ---
    addAndMakeVisible(fohLabel);
    Fanfare::styleHelpButton(helpBtn, "#cc-assignments",
                             "Open the CC Assignments & Inverse Drawbar "
                             "section of the User's Manual");
    addAndMakeVisible(helpBtn);
    closeBtn.setButtonText("CLOSE");
    Fanfare::setButtonRole(closeBtn, Fanfare::ButtonRole::Danger);
    closeBtn.setTooltip("Close CC Assignment Manager");
    closeBtn.onClick = [this] {
      disarmQuickLearn();
      LearnBus::getInstance().disarm();
      if (auto *co = findParentComponentOfClass<juce::CallOutBox>()) {
        co->dismiss();
      } else if (auto *dw = findParentComponentOfClass<juce::DialogWindow>()) {
        juce::Component::SafePointer<juce::DialogWindow> safeDw(dw);
        juce::MessageManager::callAsync([safeDw] {
          if (safeDw != nullptr)
            safeDw->userTriedToCloseWindow();
        });
      }
    };
    addAndMakeVisible(closeBtn);
    fohLabel.setText("FOH CC:", juce::dontSendNotification);
    addAndMakeVisible(fohCCEditor);
    fohCCEditor.setText(formatOptionalCC(slot.getFohCC()),
                        juce::dontSendNotification);
    fohCCEditor.setInputRestrictions(3, "0123456789");
    fohCCEditor.onTextChange = [this] {
      slot.setFohCC(parseOptionalCC(fohCCEditor));
    };
    addAndMakeVisible(fohLearnBtn);
    fohLearnBtn.setButtonText("L");
    fohLearnBtn.setClickingTogglesState(false);
    Fanfare::setButtonRole(fohLearnBtn, Fanfare::ButtonRole::Primary);
    fohLearnBtn.setTooltip("Learn FOH fader CC");
    fohLearnBtn.onClick = [this] { armFaderLearn(true); };

    addAndMakeVisible(iemLabel);
    iemLabel.setText("IEM CC:", juce::dontSendNotification);
    addAndMakeVisible(iemCCEditor);
    iemCCEditor.setText(formatOptionalCC(slot.getIemCC()),
                        juce::dontSendNotification);
    iemCCEditor.setInputRestrictions(3, "0123456789");
    iemCCEditor.onTextChange = [this] {
      slot.setIemCC(parseOptionalCC(iemCCEditor));
    };
    addAndMakeVisible(iemLearnBtn);
    iemLearnBtn.setButtonText("L");
    iemLearnBtn.setClickingTogglesState(false);
    Fanfare::setButtonRole(iemLearnBtn, Fanfare::ButtonRole::Primary);
    iemLearnBtn.setTooltip("Learn IEM fader CC");
    iemLearnBtn.onClick = [this] { armFaderLearn(false); };

    addAndMakeVisible(muteLabel);
    muteLabel.setText("Mute:", juce::dontSendNotification);
    muteLabel.setTooltip("Mute toggle CC: press = mute, press again = unmute");
    addAndMakeVisible(muteCCEditor);
    muteCCEditor.setText(formatOptionalCC(slot.getMuteCC()),
                         juce::dontSendNotification);
    muteCCEditor.setInputRestrictions(3, "0123456789");
    muteCCEditor.onTextChange = [this] {
      slot.setMuteCC(parseOptionalCC(muteCCEditor));
    };
    addAndMakeVisible(muteLearnBtn);
    muteLearnBtn.setButtonText("L");
    Fanfare::setButtonRole(muteLearnBtn, Fanfare::ButtonRole::Danger);
    muteLearnBtn.setTooltip(
        "Learn mute toggle CC (press = mute, press again = unmute)");
    muteLearnBtn.onClick = [this] { armMuteLearn(); };

    // --- Instrument swap row ---
    addAndMakeVisible(swapLabel);
    swapLabel.setText("Swap:", juce::dontSendNotification);
    swapLabel.setTooltip("Instrument swap: one CC alternates which of the two "
                         "plugins plays (both stay loaded)");
    addAndMakeVisible(swapACombo);
    swapACombo.setTooltip("First plugin of the swap pair");
    addAndMakeVisible(swapBCombo);
    swapBCombo.setTooltip("Second plugin of the swap pair");
    addAndMakeVisible(swapCCEditor);
    swapCCEditor.setInputRestrictions(3, "0123456789");
    swapCCEditor.setTooltip(
        "CC that toggles the swap (press = B plays, press again = A plays)");
    addAndMakeVisible(swapLearnBtn);
    swapLearnBtn.setButtonText("L");
    Fanfare::setButtonRole(swapLearnBtn, Fanfare::ButtonRole::Primary);
    swapLearnBtn.setTooltip(
        "Learn instrument swap CC (press = B plays, press again = A plays)");
    swapLearnBtn.onClick = [this] { armSwapLearn(); };
    refreshSwapCombos();
    swapACombo.onChange = [this] { applySwapBinding(); };
    swapBCombo.onChange = [this] { applySwapBinding(); };
    swapCCEditor.onTextChange = [this] { applySwapBinding(); };

    // --- MIDI channel override ---
    addAndMakeVisible(chLabel);
    chLabel.setText("MIDI Ch:", juce::dontSendNotification);
    addAndMakeVisible(chSelector);
    chSelector.addItem("Global", 1);
    chSelector.addItem("Omni", 2);
    chSelector.addItem("None (Routed Only)", 3);
    for (int ch = 1; ch <= 16; ++ch)
      chSelector.addItem("Ch " + juce::String(ch), 3 + ch);
    {
      int ov = slot.getMidiChannelOverride();
      int id = (ov == -1) ? 1 : (ov == 0 ? 2 : (ov == -2 ? 3 : 3 + ov));
      chSelector.setSelectedId(id, juce::dontSendNotification);
    }
    chSelector.onChange = [this] {
      int id = chSelector.getSelectedId();
      int ov = (id == 1) ? -1 : (id == 2 ? 0 : (id == 3 ? -2 : id - 3));
      slot.setMidiChannelOverride(ov);
    };

    // --- Learn channel filter ---
    addAndMakeVisible(learnChLabel);
    learnChLabel.setText("Learn Ch:", juce::dontSendNotification);
    learnChLabel.setTooltip("Only capture learn CCs from this MIDI channel.");
    addAndMakeVisible(learnChSelector);
    learnChSelector.addItem("Any", 1);
    for (int ch = 1; ch <= 16; ++ch)
      learnChSelector.addItem("Ch " + juce::String(ch), 1 + ch);
    {
      const int ov = slot.getMidiChannelOverride();
      learnChSelector.setSelectedId(ov >= 1 && ov <= 16 ? 1 + ov : 1,
                                    juce::dontSendNotification);
    }

    // --- Mapping list ---
    addAndMakeVisible(mappingList);
    mappingList.setModel(this);
    mappingList.setColour(juce::ListBox::backgroundColourId,
                          ThemeManager::get(Theme::Role::sunken));
    mappingList.setColour(juce::ListBox::outlineColourId,
                          ThemeManager::get(Theme::Role::border));
    mappingList.setOutlineThickness(1);
    mappingList.setRowHeight(24);

    // --- New mapping controls ---
    addAndMakeVisible(pluginSelector);
    pluginSelector.addItem("Select Plugin...", 0);
    pluginSelector.addListener(this);
    refreshPluginList();

    addAndMakeVisible(paramSelector);
    paramSelector.addItem("Select Parameter...", 0);
    paramSelector.setEnabled(false);

    addAndMakeVisible(minLabel);
    minLabel.setText("Min:", juce::dontSendNotification);
    addAndMakeVisible(minEditor);
    minEditor.setText("0.00");
    minEditor.setInputRestrictions(5, "0123456789.");

    addAndMakeVisible(maxLabel);
    maxLabel.setText("Max:", juce::dontSendNotification);
    addAndMakeVisible(maxEditor);
    maxEditor.setText("1.00");
    maxEditor.setInputRestrictions(5, "0123456789.");

    addAndMakeVisible(ccLabel);
    ccLabel.setText("CC#:", juce::dontSendNotification);
    addAndMakeVisible(ccEditor);
    ccEditor.setInputRestrictions(3, "0123456789");

    addAndMakeVisible(lastCCBtn);
    lastCCBtn.setButtonText("LAST CC");
    Fanfare::setButtonRole(lastCCBtn, Fanfare::ButtonRole::Standard);
    lastCCBtn.setTooltip(
        "Fill in the last CC that was received. Move a knob/fader/pad first, "
        "then press this and MAP.");
    lastCCBtn.onClick = [this] {
      const auto cap = LearnBus::getInstance().lastCapture();
      if (cap.ccNum < 0) {
        statusLabel.setText(
            "No CC seen yet - move a controller knob or press a pad first.",
            juce::dontSendNotification);
        return;
      }
      ccEditor.setText(juce::String(cap.ccNum), true);
      statusLabel.setText("Using last CC" + juce::String(cap.ccNum) + "  (" +
                              (cap.label.isNotEmpty() ? cap.label
                                                      : juce::String("live")) +
                              ")",
                          juce::dontSendNotification);
    };

    addAndMakeVisible(learnBtn);
    learnBtn.setButtonText("LEARN");
    Fanfare::setButtonRole(learnBtn, Fanfare::ButtonRole::Primary);
    learnBtn.setTooltip("Arm learn: wiggle a knob to bind the selected param");
    learnBtn.addListener(this);

    addAndMakeVisible(mapBtn);
    mapBtn.setButtonText("MAP");
    Fanfare::setButtonRole(mapBtn, Fanfare::ButtonRole::Standard);
    mapBtn.addListener(this);

    addAndMakeVisible(invBtn);
    invBtn.setButtonText("INV");
    Fanfare::setButtonRole(invBtn, Fanfare::ButtonRole::Foh);
    invBtn.setTooltip(
        "Invert CC direction (pull-down increases value, for B3 drawbars)");
    invBtn.setClickingTogglesState(true);
    invBtn.addListener(this);

    addAndMakeVisible(togBtn);
    togBtn.setButtonText("TOG");
    Fanfare::setButtonRole(togBtn, Fanfare::ButtonRole::Foh);
    togBtn.setTooltip("Toggle mode: each press flips the parameter between Min "
                      "and Max (press = on, press again = off)");
    togBtn.setClickingTogglesState(true);
    togBtn.addListener(this);

    // --- CC Passthrough controls ---
    addAndMakeVisible(passFromLabel);
    passFromLabel.setText("Pass:", juce::dontSendNotification);
    passFromLabel.setTooltip("CC Passthrough: remap incoming CC to a different "
                             "CC for plugin internal learn");
    addAndMakeVisible(passFromEditor);
    passFromEditor.setInputRestrictions(3, "0123456789");
    passFromEditor.setTooltip("Incoming CC number");

    addAndMakeVisible(passToLabel);
    passToLabel.setText(">", juce::dontSendNotification);
    addAndMakeVisible(passToEditor);
    passToEditor.setInputRestrictions(3, "0123456789");
    passToEditor.setTooltip("Outgoing CC number (what the plugin receives)");

    addAndMakeVisible(passBtn);
    passBtn.setButtonText("PASS");
    Fanfare::setButtonRole(passBtn, Fanfare::ButtonRole::Standard);
    passBtn.setTooltip(
        "Add CC passthrough remap (for plugins with internal MIDI learn)");
    passBtn.addListener(this);

    addAndMakeVisible(ck88PresetBtn);
    {
      const auto profName = Fanfare::ControllerProfile::get().getName().trim();
      ck88PresetBtn.setButtonText(profName.isNotEmpty() ? ("Apply " + profName)
                                                        : "Apply keyboard");
    }
    Fanfare::setButtonRole(ck88PresetBtn, Fanfare::ButtonRole::Standard);
    ck88PresetBtn.setTooltip(
        "Allow every control in your active keyboard profile on this strip "
        "(click). Click 'Pick keyboard...' to choose from 65+ built-in templates.");
    ck88PresetBtn.addListener(this);
    ck88PresetBtn.addMouseListener(this, false);

    addAndMakeVisible(editProfileBtn);
    editProfileBtn.setButtonText("Edit...");
    Fanfare::setButtonRole(editProfileBtn, Fanfare::ButtonRole::Subtle);
    editProfileBtn.setTooltip(
        "Open the two-pane Manufacturer/Keyboard picker and verify or Learn "
        "individual CCs");
    editProfileBtn.onClick = [] { Fanfare::showControllerProfileEditor(); };

    // --- Manufacturer & Keyboard pulldowns + Make a request ---
    addAndMakeVisible(keyboardRowLabel);
    keyboardRowLabel.setText("Keyboard:", juce::dontSendNotification);

    addAndMakeVisible(makerSelector);
    makerSelector.setTextWhenNothingSelected("Manufacturer...");
    {
      const auto makers = Fanfare::ControllerTemplateLibrary::makers();
      for (size_t i = 0; i < makers.size(); ++i)
        makerSelector.addItem(makers[i], (int)(100 + i));
    }
    makerSelector.onChange = [this] { refreshKeyboardSelectorForMaker(); };

    addAndMakeVisible(keyboardSelector);
    keyboardSelector.setTextWhenNothingSelected("Select keyboard...");
    keyboardSelector.onChange = [this] { applySelectedKeyboardTemplate(); };

    addAndMakeVisible(requestTemplateBtn);
    requestTemplateBtn.setButtonText("Make a request...");
    Fanfare::setButtonRole(requestTemplateBtn, Fanfare::ButtonRole::Subtle);
    requestTemplateBtn.setTooltip(
        "Keyboard missing or needs verification? Send a controller request to "
        "the developer.");
    requestTemplateBtn.onClick = [] {
      if (!Fanfare::FeedbackClient::enabled()) {
        juce::AlertWindow::showMessageBoxAsync(
            juce::MessageBoxIconType::InfoIcon, "Feedback unavailable",
            "This build was compiled without the feedback feature.");
        return;
      }
      Fanfare::showControllerSuggestDialog();
    };

    syncKeyboardSelectorsFromProfile();
    Fanfare::ControllerProfile::get().addChangeListener(this);

    // --- Quick Learn ---
    addAndMakeVisible(quickLearnBtn);
    quickLearnBtn.setButtonText("QUICK");
    Fanfare::setButtonRole(quickLearnBtn, Fanfare::ButtonRole::Foh);
    quickLearnBtn.setClickingTogglesState(true);
    quickLearnBtn.setTooltip("Quick Learn: wiggle a CC then wiggle a plugin "
                             "parameter (either order). Binds instantly.");
    quickLearnBtn.onClick = [this] {
      if (quickLearnBtn.getToggleState())
        armQuickLearn();
      else
        disarmQuickLearn();
    };

    // --- Selected-mapping editor row ---
    addAndMakeVisible(selMinLabel);
    selMinLabel.setText("Sel Min:", juce::dontSendNotification);
    addAndMakeVisible(selMinEditor);
    selMinEditor.setInputRestrictions(5, "0123456789.");
    selMinEditor.onTextChange = [this] { applySelectedRange(); };

    addAndMakeVisible(selMaxLabel);
    selMaxLabel.setText("Max:", juce::dontSendNotification);
    addAndMakeVisible(selMaxEditor);
    selMaxEditor.setInputRestrictions(5, "0123456789.");
    selMaxEditor.onTextChange = [this] { applySelectedRange(); };

    addAndMakeVisible(selLearnBtn);
    selLearnBtn.setButtonText("RE-LEARN");
    Fanfare::setButtonRole(selLearnBtn, Fanfare::ButtonRole::Primary);
    selLearnBtn.onClick = [this] { armSelectedRelearn(); };

    addAndMakeVisible(selInvBtn);
    selInvBtn.setButtonText("INV");
    Fanfare::setButtonRole(selInvBtn, Fanfare::ButtonRole::Foh);
    selInvBtn.setTooltip("Toggle invert on selected mapping");
    selInvBtn.setClickingTogglesState(true);
    selInvBtn.onClick = [this] { toggleSelectedInvert(); };

    addAndMakeVisible(selTogBtn);
    selTogBtn.setButtonText("TOG");
    Fanfare::setButtonRole(selTogBtn, Fanfare::ButtonRole::Foh);
    selTogBtn.setTooltip("Toggle latch mode on selected mapping (press = on, "
                         "press again = off)");
    selTogBtn.setClickingTogglesState(true);
    selTogBtn.onClick = [this] { toggleSelectedToggleMode(); };

    addAndMakeVisible(delBtn);
    delBtn.setButtonText("DELETE");
    Fanfare::setButtonRole(delBtn, Fanfare::ButtonRole::Danger);
    delBtn.onClick = [this] { deleteSelected(); };

    const auto lblFont =
        ThemeManager::isStudio()
            ? BoutiqueLookAndFeel::uiFont(12.0f, true)
            : juce::Font(juce::FontOptions("Barlow Condensed", 12.0f,
                                           juce::Font::bold));
    for (auto *lbl : {&fohLabel, &iemLabel, &muteLabel, &swapLabel, &chLabel,
                      &minLabel, &maxLabel, &ccLabel, &passFromLabel,
                      &passToLabel, &selMinLabel, &selMaxLabel,
                      &keyboardRowLabel}) {
      lbl->setFont(lblFont);
      lbl->setColour(juce::Label::textColourId,
                     ThemeManager::get(Theme::Role::engrave));
    }
    fohLabel.setColour(juce::Label::textColourId,
                       ThemeManager::get(Theme::Role::foh));
    iemLabel.setColour(juce::Label::textColourId,
                       ThemeManager::get(Theme::Role::iem));

    addAndMakeVisible(statusLabel);
    statusLabel.setColour(juce::Label::textColourId,
                          ThemeManager::get(Theme::Role::warn));
    statusLabel.setFont(BoutiqueLookAndFeel::uiFont(12.0f));

    updateMappingList();
    mappingList.updateContent();
    setSize(700, 560);

    // Opened via long-press on the strip's MUTE / FOH / IEM button - arm the
    // matching learn right away so the next CC captured binds it.
    if (autoArmLearn == 1)
      armFaderLearn(true);
    else if (autoArmLearn == 2)
      armFaderLearn(false);
    else if (autoArmLearn == 3)
      armMuteLearn();
  }

  ~CCMappingComponent() override {
    Fanfare::ControllerProfile::get().removeChangeListener(this);
    // Disarm any target this dialog left armed.
    disarmQuickLearn();
    LearnBus::getInstance().disarm();
  }

  void refreshPluginList() {
    pluginSelector.clear();
    bool hasPlugins = false;
    for (int i = 0; i < slot.getChainSize(); ++i) {
      auto name = slot.getPluginName(i);
      if (name.isNotEmpty()) {
        pluginSelector.addItem(name, i + 1);
        hasPlugins = true;
      }
    }
    if (!hasPlugins) {
      pluginSelector.setText("No Plugins Loaded");
      pluginSelector.setEnabled(false);
    } else {
      pluginSelector.setText("Select Plugin...");
      pluginSelector.setEnabled(true);
    }
  }

  void updateParamSelector(int chainIndex) {
    paramSelector.clear();
    auto params = slot.getParameterNames(chainIndex);
    if (params.isEmpty()) {
      paramSelector.setText("No Params");
      paramSelector.setEnabled(false);
      return;
    }
    int id = 1;
    for (const auto &p : params)
      paramSelector.addItem(p, id++);
    paramSelector.setText("Select Parameter...");
    paramSelector.setEnabled(true);
  }

  juce::String getParamId(int chainIndex, int paramIndex) const {
    if (auto *plugin = slot.getPluginInstance(chainIndex)) {
      auto &params = plugin->getParameters();
      if (paramIndex >= 0 && paramIndex < (int)params.size())
        if (auto *withId = dynamic_cast<juce::AudioProcessorParameterWithID *>(
                params[paramIndex]))
          return withId->paramID;
    }
    return {};
  }

  void comboBoxChanged(juce::ComboBox *box) override {
    if (box == &pluginSelector) {
      int id = box->getSelectedId();
      if (id > 0)
        updateParamSelector(id - 1);
      else {
        paramSelector.clear();
        paramSelector.setEnabled(false);
      }
    }
  }

  void buttonClicked(juce::Button *b) override {
    if (b == &mapBtn)
      addManualMapping();
    else if (b == &learnBtn)
      armNewParamLearn();
    else if (b == &passBtn)
      addPassthroughMapping();
    else if (b == &ck88PresetBtn)
      applyControllerProfile();
  }

  void mouseDown(const juce::MouseEvent &e) override {
    if (e.eventComponent == &ck88PresetBtn && e.mods.isPopupMenu()) {
      Fanfare::showControllerProfileEditor();
      return;
    }
    juce::Component::mouseDown(e);
  }

  // ---- Learn wiring (uses the MidiLearnBus singleton + LearnTarget) ----
  void armFaderLearn(bool isFoh) {
    RackSlot *s = &slot;
    bool foh = isFoh;
    Fanfare::LearnTarget t;
    t.channelFilter = learnChannelFilter();
    t.isFader = true;
    t.isFohFader = isFoh;

    juce::Component::SafePointer<CCMappingComponent> safe(this);
    std::function<void(int, int)> cb = [s, foh, safe](int cc, int) {
      if (foh) {
        s->setFohCC(cc);
        s->allowCC(cc);
      } else {
        s->setIemCC(cc);
        s->allowCC(cc);
      }
      juce::MessageManager::callAsync([safe, cc] {
        if (safe)
          safe->refreshAfterCapture(cc);
      });
    };
    LearnBus::getInstance().arm(t, cb);
    statusLabel.setText("LEARNING: " + (isFoh ? juce::String("FOH fader")
                                              : juce::String("IEM fader")),
                        juce::dontSendNotification);
  }

  void armMuteLearn() {
    RackSlot *s = &slot;
    Fanfare::LearnTarget t;
    t.channelFilter = learnChannelFilter();
    t.isFader = true;

    juce::Component::SafePointer<CCMappingComponent> safe(this);
    std::function<void(int, int)> cb = [s, safe](int cc, int) {
      s->setMuteCC(cc);
      s->allowCC(cc);
      juce::MessageManager::callAsync([safe, cc] {
        if (safe)
          safe->refreshAfterCapture(cc);
      });
    };
    LearnBus::getInstance().arm(t, cb);
    statusLabel.setText("LEARNING: mute toggle (press = mute, again = unmute)",
                        juce::dontSendNotification);
  }

  // ---- Instrument swap ----
  void refreshSwapCombos() {
    auto fill = [this](juce::ComboBox &box, const juce::String &hint) {
      box.clear(juce::dontSendNotification);
      for (int i = 0; i < juce::jmin(3, slot.getChainSize()); ++i) {
        auto name = slot.getPluginName(i);
        if (name.isNotEmpty())
          box.addItem(name, i + 1);
      }
      box.setTextWhenNothingSelected(hint);
    };
    fill(swapACombo, "Pick A");
    fill(swapBCombo, "Pick B");
    swapACombo.setSelectedId(slot.getSwapA() + 1, juce::dontSendNotification);
    swapBCombo.setSelectedId(slot.getSwapB() + 1, juce::dontSendNotification);
    swapCCEditor.setText(formatOptionalCC(slot.getSwapCC()),
                         juce::dontSendNotification);
  }

  void applySwapBinding() {
    int a = swapACombo.getSelectedId() - 1;
    int b = swapBCombo.getSelectedId() - 1;
    if (a < 0 || b < 0) {
      slot.setSwapPair(-1, a, b); // incomplete - clear any binding
      return;
    }
    if (a == b) {
      statusLabel.setText("Swap: pick two different plugins.",
                          juce::dontSendNotification);
      return;
    }
    int cc = parseOptionalCC(swapCCEditor);
    if (cc < 0) {
      slot.setSwapPair(-1, a, b);
      return;
    }
    slot.setSwapPair(cc, a, b);
    statusLabel.setText("Swap bound: CC" + juce::String(cc) + " toggles " +
                            slot.getPluginName(a) + " / " +
                            slot.getPluginName(b),
                        juce::dontSendNotification);
  }

  void armSwapLearn() {
    int a = swapACombo.getSelectedId() - 1;
    int b = swapBCombo.getSelectedId() - 1;
    if (a < 0 || b < 0 || a == b) {
      statusLabel.setText("Pick two different plugins for the swap first.",
                          juce::dontSendNotification);
      return;
    }
    RackSlot *s = &slot;
    Fanfare::LearnTarget t;
    t.channelFilter = learnChannelFilter();
    t.isFader = true;

    juce::Component::SafePointer<CCMappingComponent> safe(this);
    std::function<void(int, int)> cb = [s, a, b, safe](int cc, int) {
      s->setSwapPair(cc, a, b);
      juce::MessageManager::callAsync([safe, cc] {
        if (safe)
          safe->refreshAfterCapture(cc);
      });
    };
    LearnBus::getInstance().arm(t, cb);
    statusLabel.setText("LEARNING: instrument swap",
                        juce::dontSendNotification);
  }

  void armNewParamLearn() {
    int chainIdx = pluginSelector.getSelectedId() - 1;
    int paramIdx = paramSelector.getSelectedId() - 1;
    if (chainIdx < 0 || paramIdx < 0) {
      statusLabel.setText("Select a plugin and parameter first.",
                          juce::dontSendNotification);
      return;
    }
    float mn = juce::jlimit(0.0f, 1.0f, minEditor.getText().getFloatValue());
    float mx = juce::jlimit(0.0f, 1.0f, maxEditor.getText().getFloatValue());
    armParamLearn(chainIdx, paramIdx, mn, mx, invBtn.getToggleState(),
                  togBtn.getToggleState());
  }

  void armParamLearn(int chainIdx, int paramIdx, float mn, float mx,
                     bool inv = false, bool tog = false) {
    auto names = slot.getParameterNames(chainIdx);
    if (paramIdx < 0 || paramIdx >= names.size()) {
      statusLabel.setText("Selected parameter is no longer available.",
                          juce::dontSendNotification);
      return;
    }
    mn = juce::jlimit(0.0f, 1.0f, mn);
    mx = juce::jlimit(0.0f, 1.0f, mx);
    juce::String paramId = getParamId(chainIdx, paramIdx);
    juce::String pname = names[paramIdx];

    RackSlot *s = &slot;
    Fanfare::LearnTarget t;
    t.channelFilter = learnChannelFilter();
    t.isFader = false;
    t.chainIndex = chainIdx;
    t.paramId = paramId;
    t.parameterIndex = paramIdx;

    juce::Component::SafePointer<CCMappingComponent> safe(this);
    std::function<void(int, int)> cb = [s, chainIdx, paramIdx, paramId, mn, mx,
                                        inv, tog, safe](int cc, int) {
      s->mapCCToParameter(cc, chainIdx, paramId, paramIdx, mn, mx, inv, tog);
      juce::MessageManager::callAsync([safe, cc] {
        if (safe)
          safe->refreshAfterCapture(cc);
      });
    };
    LearnBus::getInstance().arm(t, cb);
    statusLabel.setText("LEARNING: " + slot.getName() + " -> " + pname,
                        juce::dontSendNotification);
  }

  void armSelectedRelearn() {
    int row = mappingList.getSelectedRow();
    if (row < 0 || row >= (int)mappings.size())
      return;
    auto &m = mappings[row];
    if (m.type == MappingItem::Passthrough)
      return;
    armParamLearn(m.mapping.chainIndex, m.mapping.parameterIndex,
                  m.mapping.minValue, m.mapping.maxValue, m.mapping.invert,
                  m.mapping.toggle);
  }

  // ---- Quick Learn ----
  // Wiggle a CC on the controller, then wiggle a plugin parameter (or vice
  // versa). The two captures can arrive in either order; when both are present,
  // the binding is created instantly.
  void armQuickLearn() {
    quickLearn.active = true;
    quickLearn.hasCC = false;
    quickLearn.hasParam = false;
    quickLearn.armedAtMs = (juce::int64)juce::Time::getMillisecondCounter();
    quickLearn.baseline.clear();
    quickLearn.bestDelta = 0.0f;
    quickLearn.bestChain = -1;
    quickLearn.bestParam = -1;
    quickLearn.commitPending = false;

    for (int i = 0; i < slot.getChainSize(); ++i) {
      if (auto *p = slot.getPluginInstance(i)) {
        auto &params = p->getParameters();
        for (int j = 0; j < (int)params.size(); ++j)
          quickLearn.baseline[i * 100000 + j] = params[j]->getValue();
      }
    }

    paramDetector.safeOwner = this;
    paramDetector.onParameterChanged = [this](juce::AudioProcessor *proc,
                                              int paramIdx) {
      if (!quickLearn.active || quickLearn.hasParam)
        return;

      if ((juce::int64)juce::Time::getMillisecondCounter() -
              quickLearn.armedAtMs < 200)
        return;

      int chainIdx = -1;
      for (int i = 0; i < slot.getChainSize(); ++i) {
        if (slot.getPluginInstance(i) == proc) {
          chainIdx = i;
          break;
        }
      }
      if (chainIdx < 0)
        return;
      if (paramIdx < 0 || paramIdx >= (int)proc->getParameters().size())
        return;

      const float now = proc->getParameters()[paramIdx]->getValue();
      auto it = quickLearn.baseline.find(chainIdx * 100000 + paramIdx);
      if (it == quickLearn.baseline.end())
        return;

      const float delta = std::abs(now - it->second);
      if (delta < 0.004f)
        return;

      if (delta > quickLearn.bestDelta) {
        quickLearn.bestDelta = delta;
        quickLearn.bestChain = chainIdx;
        quickLearn.bestParam = paramIdx;
      }

      if (!quickLearn.commitPending) {
        quickLearn.commitPending = true;
        juce::Component::SafePointer<CCMappingComponent> safe(this);
        juce::Timer::callAfterDelay(180, [safe] {
          if (safe != nullptr)
            safe->commitQuickParam();
        });
      }
    };

    for (int i = 0; i < slot.getChainSize(); ++i) {
      if (auto *p = slot.getPluginInstance(i))
        p->addListener(&paramDetector);
    }

    Fanfare::LearnTarget t;
    t.channelFilter = learnChannelFilter();
    t.isFader = false;
    t.label = "QUICK LEARN";
    juce::Component::SafePointer<CCMappingComponent> safe(this);
    std::function<void(int, int)> cb = [safe](int cc, int) {
      juce::MessageManager::callAsync([safe, cc] {
        if (safe)
          safe->onCCWiggled(cc);
      });
    };
    LearnBus::getInstance().arm(t, cb);

    statusLabel.setText(
        "QUICK LEARN: move a plugin knob, then a CC (either order).",
        juce::dontSendNotification);
  }

  void commitQuickParam() {
    quickLearn.commitPending = false;
    if (!quickLearn.active || quickLearn.hasParam)
      return;
    if (quickLearn.bestChain < 0 || quickLearn.bestParam < 0)
      return;
    onParamWiggled(quickLearn.bestChain, quickLearn.bestParam);
  }

  void disarmQuickLearn() {
    if (!quickLearn.active)
      return;
    quickLearn.active = false;
    quickLearn.hasCC = false;
    quickLearn.hasParam = false;
    quickLearnBtn.setToggleState(false, juce::dontSendNotification);
    for (int i = 0; i < slot.getChainSize(); ++i) {
      if (auto *p = slot.getPluginInstance(i))
        p->removeListener(&paramDetector);
    }
    LearnBus::getInstance().disarm();
  }

  void onCCWiggled(int cc) {
    if (!quickLearn.active)
      return;
    // Re-arm for next wiggle if we're still waiting for a param
    if (!quickLearn.hasParam) {
      quickLearn.hasCC = true;
      quickLearn.cc = cc;
      statusLabel.setText("QUICK LEARN: CC" + juce::String(cc) +
                              " captured. Now move a plugin knob.",
                          juce::dontSendNotification);
      // Re-arm the bus to stay in learn mode
      Fanfare::LearnTarget t;
      t.channelFilter = learnChannelFilter();
      t.isFader = false;
      t.label = "QUICK LEARN";
      juce::Component::SafePointer<CCMappingComponent> safe(this);
      std::function<void(int, int)> cb = [safe](int cc2, int) {
        juce::MessageManager::callAsync([safe, cc2] {
          if (safe)
            safe->onCCWiggled(cc2);
        });
      };
      LearnBus::getInstance().arm(t, cb);
      return;
    }

    // Both captured - bind
    completeQuickLearn(cc, quickLearn.chainIndex, quickLearn.paramIndex,
                       quickLearn.paramId);
  }

  void onParamWiggled(int chainIdx, int paramIdx) {
    if (!quickLearn.active)
      return;
    if (paramIdx < 0)
      return;

    juce::String paramId;
    juce::String pname;
    if (auto *plugin = slot.getPluginInstance(chainIdx)) {
      auto &params = plugin->getParameters();
      if (paramIdx < (int)params.size()) {
        pname = params[paramIdx]->getName(64);
        if (auto *withId = dynamic_cast<juce::AudioProcessorParameterWithID *>(
                params[paramIdx]))
          paramId = withId->paramID;
      }
    }

    if (!quickLearn.hasCC) {
      quickLearn.hasParam = true;
      quickLearn.chainIndex = chainIdx;
      quickLearn.paramIndex = paramIdx;
      quickLearn.paramId = paramId;
      quickLearn.paramName = pname;
      statusLabel.setText("QUICK LEARN: " + pname +
                              " captured. Now wiggle a CC.",
                          juce::dontSendNotification);
      return;
    }

    // Both captured - bind
    completeQuickLearn(quickLearn.cc, chainIdx, paramIdx, paramId);
  }

  void completeQuickLearn(int cc, int chainIdx, int paramIdx,
                          const juce::String &paramId) {
    float mn = minEditor.getText().getFloatValue();
    float mx = maxEditor.getText().getFloatValue();
    if (mn < 0.0f || mn > 1.0f)
      mn = 0.0f;
    if (mx < 0.0f || mx > 1.0f)
      mx = 1.0f;
    bool inv = invBtn.getToggleState();
    bool tog = togBtn.getToggleState();
    const juce::String conflict = ccConflictNote(cc);
    slot.mapCCToParameter(cc, chainIdx, paramId, paramIdx, mn, mx, inv, tog);

    disarmQuickLearn();
    updateMappingList();
    mappingList.updateContent();
    auto paramNames = slot.getParameterNames(chainIdx);
    const juce::String boundParamName =
        (paramIdx >= 0 && paramIdx < paramNames.size()) ? paramNames[paramIdx]
                                                        : "Unknown";
    statusLabel.setText("QUICK LEARN bound: CC" + juce::String(cc) + " -> " +
                            slot.getPluginName(chainIdx) + " :" +
                            boundParamName + (inv ? " [INV]" : "") +
                            (tog ? " [TOG]" : "") + conflict,
                        juce::dontSendNotification);
  }

  void toggleSelectedInvert() {
    int row = mappingList.getSelectedRow();
    if (row < 0 || row >= (int)mappings.size())
      return;
    auto &m = mappings[row];
    if (m.type == MappingItem::Passthrough)
      return;
    bool newState = selInvBtn.getToggleState();
    slot.setCCInvert(m.cc, newState);
    m.mapping.invert = newState;
    mappingList.repaintRow(row);
    statusLabel.setText("CC" + juce::String(m.cc) +
                            (newState ? " inverted." : " normal."),
                        juce::dontSendNotification);
  }

  void toggleSelectedToggleMode() {
    int row = mappingList.getSelectedRow();
    if (row < 0 || row >= (int)mappings.size())
      return;
    auto &m = mappings[row];
    if (m.type == MappingItem::Passthrough)
      return;
    bool newState = selTogBtn.getToggleState();
    slot.setCCToggle(m.cc, newState);
    m.mapping.toggle = newState;
    mappingList.repaintRow(row);
    statusLabel.setText("CC" + juce::String(m.cc) +
                            (newState ? " toggle mode." : " direct mode."),
                        juce::dontSendNotification);
  }

  // ListBoxModel
  int getNumRows() override { return (int)mappings.size(); }

  void paintListBoxItem(int rowNumber, juce::Graphics &g, int width, int height,
                        bool rowIsSelected) override {
    if (rowNumber < 0 || rowNumber >= (int)mappings.size())
      return;
    auto &m = mappings[rowNumber];
    g.setColour(rowIsSelected
                    ? ThemeManager::get(Theme::Role::accent).withAlpha(0.18f)
                    : ((rowNumber % 2 == 0)
                           ? ThemeManager::get(Theme::Role::sunken)
                           : ThemeManager::get(Theme::Role::panelAlt)));
    g.fillRect(0, 0, width, height - 1);

    g.setColour(ThemeManager::get(Theme::Role::text));
    g.setFont(BoutiqueLookAndFeel::monoFont(12.0f));

    const auto ccDesc = Fanfare::ControllerProfile::get().describeCC(m.cc);

    if (m.type == MappingItem::Passthrough) {
      juce::String text = ccDesc + "  ->  CC" +
                          juce::String(m.outgoingCC).paddedLeft('0', 3) +
                          "  [PASSTHRU]";
      g.setColour(ThemeManager::get(Theme::Role::foh));
      g.drawText(text, 8, 0, width - 12, height,
                 juce::Justification::centredLeft, true);
    } else {
      juce::String pluginName = slot.getPluginName(m.mapping.chainIndex);
      auto params = slot.getParameterNames(m.mapping.chainIndex);
      juce::String paramName = (m.mapping.parameterIndex >= 0 &&
                                m.mapping.parameterIndex < params.size())
                                   ? params[m.mapping.parameterIndex]
                                   : "Unknown";
      juce::String text = ccDesc + "   " + pluginName + " : " + paramName +
                          "  [" + juce::String(m.mapping.minValue, 2) + "-" +
                          juce::String(m.mapping.maxValue, 2) + "]" +
                          (m.mapping.invert ? " [INV]" : "") +
                          (m.mapping.toggle ? " [TOG]" : "");
      g.drawText(text, 8, 0, width - 12, height,
                 juce::Justification::centredLeft, true);
    }
  }

  void selectedRowsChanged(int lastRowSelected) override {
    bool hasSel =
        (lastRowSelected >= 0 && lastRowSelected < (int)mappings.size());
    selMinEditor.setEnabled(hasSel);
    selMaxEditor.setEnabled(hasSel);
    selLearnBtn.setEnabled(hasSel);
    delBtn.setEnabled(hasSel);
    selInvBtn.setEnabled(hasSel);
    selTogBtn.setEnabled(hasSel);
    if (hasSel) {
      auto &m = mappings[lastRowSelected];
      if (m.type == MappingItem::Passthrough) {
        selMinEditor.setEnabled(false);
        selMaxEditor.setEnabled(false);
        selLearnBtn.setEnabled(false);
        selInvBtn.setEnabled(false);
        selTogBtn.setEnabled(false);
        selMinEditor.setText("--", juce::dontSendNotification);
        selMaxEditor.setText("--", juce::dontSendNotification);
        selInvBtn.setToggleState(false, juce::dontSendNotification);
        selTogBtn.setToggleState(false, juce::dontSendNotification);
      } else {
        selMinEditor.setText(juce::String(m.mapping.minValue, 2),
                             juce::dontSendNotification);
        selMaxEditor.setText(juce::String(m.mapping.maxValue, 2),
                             juce::dontSendNotification);
        selInvBtn.setToggleState(m.mapping.invert, juce::dontSendNotification);
        selTogBtn.setToggleState(m.mapping.toggle, juce::dontSendNotification);
      }
    }
  }

  void addManualMapping() {
    const auto ccTxt = ccEditor.getText().trim();
    int cc = ccTxt.isEmpty() ? -1 : ccTxt.getIntValue();
    int chainIdx = pluginSelector.getSelectedId() - 1;
    int paramIdx = paramSelector.getSelectedId() - 1;
    auto params = (chainIdx >= 0) ? slot.getParameterNames(chainIdx)
                                  : juce::StringArray{};
    if (cc < 0 || cc > 127 || chainIdx < 0 || paramIdx < 0 ||
        paramIdx >= params.size()) {
      statusLabel.setText("Select plugin, parameter, and a valid CC (0-127).",
                          juce::dontSendNotification);
      return;
    }
    float mn = juce::jlimit(0.0f, 1.0f, minEditor.getText().getFloatValue());
    float mx = juce::jlimit(0.0f, 1.0f, maxEditor.getText().getFloatValue());
    bool inv = invBtn.getToggleState();
    bool tog = togBtn.getToggleState();
    juce::String paramId = getParamId(chainIdx, paramIdx);
    const juce::String conflict = ccConflictNote(cc);
    slot.mapCCToParameter(cc, chainIdx, paramId, paramIdx, mn, mx, inv, tog);
    updateMappingList();
    mappingList.updateContent();
    ccEditor.setText("");
    invBtn.setToggleState(false, juce::dontSendNotification);
    togBtn.setToggleState(false, juce::dontSendNotification);
    statusLabel.setText("Mapped CC" + juce::String(cc) + (inv ? " [INV]" : "") +
                            (tog ? " [TOG]" : "") + "." + conflict,
                        juce::dontSendNotification);
  }

  void addPassthroughMapping() {
    const auto inTxt = passFromEditor.getText().trim();
    const auto outTxt = passToEditor.getText().trim();
    int inCC = inTxt.isEmpty() ? -1 : inTxt.getIntValue();
    int outCC = outTxt.isEmpty() ? -1 : outTxt.getIntValue();
    if (inCC < 0 || inCC > 127 || outCC < 0 || outCC > 127) {
      statusLabel.setText("Enter valid CC numbers (0-127) for passthrough.",
                          juce::dontSendNotification);
      return;
    }
    slot.addCCPassthrough(inCC, outCC);
    updateMappingList();
    mappingList.updateContent();
    passFromEditor.setText("");
    passToEditor.setText("");
    statusLabel.setText("Passthrough: CC" + juce::String(inCC) + " > CC" +
                            juce::String(outCC) + ".",
                        juce::dontSendNotification);
  }

  void applyControllerProfile() {
    auto &prof = Fanfare::ControllerProfile::get();
    auto ccs = prof.assignedCCs();
    if (ccs.empty()) {
      Fanfare::showControllerProfileEditor();
      return;
    }
    for (int cc : ccs)
      slot.allowCC(cc);
    const auto profName = prof.getName();
    const juce::String label =
        profName.isNotEmpty() ? profName : "Controller profile";
    statusLabel.setText(label + ": allowed " + juce::String((int)ccs.size()) +
                            " controls on this strip (right-click Profile or "
                            "press Edit to customize).",
                        juce::dontSendNotification);
  }

  void deleteSelected() {
    int row = mappingList.getSelectedRow();
    if (row < 0 || row >= (int)mappings.size())
      return;
    auto &m = mappings[row];
    int cc = m.cc;
    if (m.type == MappingItem::Passthrough)
      slot.removeCCPassthrough(cc);
    else
      slot.unmapCC(cc);
    updateMappingList();
    mappingList.updateContent();
    statusLabel.setText("Removed CC" + juce::String(cc),
                        juce::dontSendNotification);
  }

  void applySelectedRange() {
    int row = mappingList.getSelectedRow();
    if (row < 0 || row >= (int)mappings.size())
      return;
    auto &m = mappings[row];
    if (m.type == MappingItem::Passthrough)
      return;
    float mn = juce::jlimit(0.0f, 1.0f, selMinEditor.getText().getFloatValue());
    float mx = juce::jlimit(0.0f, 1.0f, selMaxEditor.getText().getFloatValue());
    // Re-map with existing identity but updated range.
    slot.mapCCToParameter(m.cc, m.mapping.chainIndex, m.mapping.paramId,
                          m.mapping.parameterIndex, mn, mx, m.mapping.invert,
                          m.mapping.toggle);
    m.mapping.minValue = mn;
    m.mapping.maxValue = mx;
    mappingList.repaintRow(row);
  }

  void updateMappingList() {
    mappings.clear();
    // Parameter mappings
    auto map = slot.getCCMappings();
    for (const auto &pair : map) {
      MappingItem item;
      item.type = MappingItem::Parameter;
      item.cc = pair.first;
      item.mapping = pair.second;
      mappings.push_back(item);
    }
    // Passthrough mappings
    auto ptMap = slot.getCCPassthroughMap();
    for (const auto &pair : ptMap) {
      MappingItem item;
      item.type = MappingItem::Passthrough;
      item.cc = pair.first;
      item.outgoingCC = pair.second;
      mappings.push_back(item);
    }
  }

  // Live refresh after a capture lands (called via SafePointer from the bus
  // binding, on the message thread). Reports any conflict the captured CC now
  // has with this slot's fader CCs.
  void refreshAfterCapture(int boundCC) {
    updateMappingList();
    mappingList.updateContent();
    fohCCEditor.setText(formatOptionalCC(slot.getFohCC()),
                        juce::dontSendNotification);
    iemCCEditor.setText(formatOptionalCC(slot.getIemCC()),
                        juce::dontSendNotification);
    muteCCEditor.setText(formatOptionalCC(slot.getMuteCC()),
                         juce::dontSendNotification);
    swapCCEditor.setText(formatOptionalCC(slot.getSwapCC()),
                         juce::dontSendNotification);

    juce::String msg = "Learned CC" + juce::String(boundCC) + ".";
    bool hasParam = slot.getCCMappings().count(boundCC) > 0;
    if (boundCC == slot.getFohCC() && boundCC >= 0)
      msg += "  WARNING: also controls FOH fader.";
    else if (boundCC == slot.getIemCC() && boundCC >= 0)
      msg += "  WARNING: also controls IEM fader.";
    else if (hasParam)
      msg += "  Bound to parameter.";
    statusLabel.setText(msg, juce::dontSendNotification);
  }

  void paint(juce::Graphics &g) override {
    const bool inCallOut =
        (findParentComponentOfClass<juce::CallOutBox>() != nullptr);
    Fanfare::ModalFrame::paintOverlayScrimAndPanel(
        g, getLocalBounds(), getLocalBounds(),
        "CC ASSIGNMENT MANAGER // " + slot.getName().toUpperCase(), 40,
        !inCallOut);
  }

  void resized() override {
    auto r = getLocalBounds().reduced(12);
    closeBtn.setBounds(getWidth() - 78, 8, 64, 24);
    helpBtn.setBounds(getWidth() - 150, 8, 64, 24);
    r.removeFromTop(38);

    const int rowH = 26;
    const int gap = 8;
    const int lblW = 52, edW = 48, sBtnW = 50, lBtnW = 78;

    for (auto *l : {&fohLabel, &iemLabel, &muteLabel, &swapLabel, &minLabel,
                    &maxLabel, &selMinLabel, &selMaxLabel, &chLabel, &ccLabel,
                    &passFromLabel, &passToLabel})
      l->setJustificationType(juce::Justification::centredRight);

    // ---- Row A: bus CCs - four balanced cells (FOH / IEM / MUTE / MIDI Ch)
    // ----
    {
      auto row = r.removeFromTop(rowH);
      int cw = (row.getWidth() - 3 * gap) / 4;
      auto cell = row.removeFromLeft(cw);
      row.removeFromLeft(gap);
      fohLabel.setBounds(cell.removeFromLeft(lblW));
      cell.removeFromLeft(4);
      fohCCEditor.setBounds(cell.removeFromLeft(edW));
      cell.removeFromLeft(4);
      fohLearnBtn.setBounds(cell.removeFromLeft(30).reduced(0, 1));

      cell = row.removeFromLeft(cw);
      row.removeFromLeft(gap);
      iemLabel.setBounds(cell.removeFromLeft(lblW));
      cell.removeFromLeft(4);
      iemCCEditor.setBounds(cell.removeFromLeft(edW));
      cell.removeFromLeft(4);
      iemLearnBtn.setBounds(cell.removeFromLeft(30).reduced(0, 1));

      cell = row.removeFromLeft(cw);
      row.removeFromLeft(gap);
      muteLabel.setBounds(cell.removeFromLeft(lblW - 6));
      cell.removeFromLeft(4);
      muteCCEditor.setBounds(cell.removeFromLeft(edW));
      cell.removeFromLeft(4);
      muteLearnBtn.setBounds(cell.removeFromLeft(30).reduced(0, 1));

      chLabel.setBounds(row.removeFromLeft(lblW + 4));
      row.removeFromLeft(4);
      chSelector.setBounds(row);
    }

    r.removeFromTop(8);

    // ---- Mapping list ----
    auto listArea =
        r.removeFromTop(r.getHeight() - 8 - 6 * rowH - 6 * gap - 22);
    mappingList.setBounds(listArea);

    r.removeFromTop(gap);

    // ---- Row B: selected mapping - fields left, Delete docked right ----
    {
      auto row = r.removeFromTop(rowH);
      selMinLabel.setBounds(row.removeFromLeft(lblW + 6));
      row.removeFromLeft(4);
      selMinEditor.setBounds(row.removeFromLeft(edW));
      row.removeFromLeft(gap);
      selMaxLabel.setBounds(row.removeFromLeft(34));
      row.removeFromLeft(4);
      selMaxEditor.setBounds(row.removeFromLeft(edW));
      row.removeFromLeft(gap + 4);
      selLearnBtn.setBounds(row.removeFromLeft(lBtnW).reduced(0, 1));
      row.removeFromLeft(6);
      selInvBtn.setBounds(row.removeFromLeft(40).reduced(0, 1));
      row.removeFromLeft(6);
      selTogBtn.setBounds(row.removeFromLeft(40).reduced(0, 1));
      delBtn.setBounds(row.removeFromRight(72).reduced(0, 1));
    }

    r.removeFromTop(gap);

    // ---- Row C1: new mapping - plugin and parameter selectors (full width) ----
    {
      auto row = r.removeFromTop(rowH);
      const int plugW = juce::jmax(220, row.getWidth() * 44 / 100);
      pluginSelector.setBounds(row.removeFromLeft(plugW));
      row.removeFromLeft(6);
      paramSelector.setBounds(row);
    }

    r.removeFromTop(gap);

    // ---- Row C2: new mapping - CC, min, max; actions right ----
    {
      auto row = r.removeFromTop(rowH);
      learnBtn.setBounds(row.removeFromRight(62).reduced(0, 1));
      row.removeFromRight(5);
      mapBtn.setBounds(row.removeFromRight(50).reduced(0, 1));
      row.removeFromRight(5);
      invBtn.setBounds(row.removeFromRight(38).reduced(0, 1));
      row.removeFromRight(5);
      togBtn.setBounds(row.removeFromRight(38).reduced(0, 1));
      row.removeFromRight(6);

      ccLabel.setBounds(row.removeFromLeft(32));
      row.removeFromLeft(3);
      ccEditor.setBounds(row.removeFromLeft(40));
      row.removeFromLeft(4);
      lastCCBtn.setBounds(row.removeFromLeft(66).reduced(0, 1));
      row.removeFromLeft(6);
      minLabel.setBounds(row.removeFromLeft(32));
      row.removeFromLeft(3);
      minEditor.setBounds(row.removeFromLeft(44));
      row.removeFromLeft(6);
      maxLabel.setBounds(row.removeFromLeft(32));
      row.removeFromLeft(3);
      maxEditor.setBounds(row.removeFromLeft(44));
    }

    r.removeFromTop(gap);

    // ---- Row D: passthrough + controller profile + Quick Learn ----
    {
      auto row = r.removeFromTop(rowH);
      quickLearnBtn.setBounds(row.removeFromRight(60).reduced(0, 1));
      row.removeFromRight(6);
      editProfileBtn.setBounds(row.removeFromRight(62).reduced(0, 1));
      row.removeFromRight(4);
      ck88PresetBtn.setBounds(row.removeFromRight(128).reduced(0, 1));
      row.removeFromRight(10);
      passBtn.setBounds(row.removeFromRight(sBtnW).reduced(0, 1));

      passFromLabel.setBounds(row.removeFromLeft(42));
      row.removeFromLeft(4);
      passFromEditor.setBounds(row.removeFromLeft(48));
      row.removeFromLeft(4);
      passToLabel.setBounds(row.removeFromLeft(18));
      row.removeFromLeft(4);
      passToEditor.setBounds(row.removeFromLeft(48));

      if (row.getWidth() > 60) {
        row.removeFromLeft(10);
        learnChLabel.setBounds(row.removeFromLeft(48));
        row.removeFromLeft(3);
        learnChSelector.setBounds(row.removeFromLeft(70));
      } else {
        learnChLabel.setBounds({});
        learnChSelector.setBounds({});
      }
    }

    r.removeFromTop(gap);

    // ---- Row D2: Manufacturer + Keyboard pulldowns + Make a request ----
    {
      auto row = r.removeFromTop(rowH);
      keyboardRowLabel.setBounds(row.removeFromLeft(66));
      row.removeFromLeft(4);
      requestTemplateBtn.setBounds(row.removeFromRight(128).reduced(0, 1));
      row.removeFromRight(6);
      const int makerW = juce::jmax(140, row.getWidth() * 38 / 100);
      makerSelector.setBounds(row.removeFromLeft(makerW));
      row.removeFromLeft(6);
      keyboardSelector.setBounds(row);
    }

    r.removeFromTop(gap);

    // ---- Row E: instrument swap - label left, two combos, CC, learn ----
    {
      auto row = r.removeFromTop(rowH);
      swapLabel.setBounds(row.removeFromLeft(42));
      row.removeFromLeft(4);
      swapLearnBtn.setBounds(row.removeFromRight(32).reduced(0, 1));
      row.removeFromRight(5);
      swapCCEditor.setBounds(row.removeFromRight(46));
      row.removeFromRight(6);
      auto combos = row;
      swapBCombo.setBounds(combos.removeFromRight(combos.getWidth() / 2 - 3));
      combos.removeFromRight(6);
      swapACombo.setBounds(combos);
    }

    r.removeFromTop(4);
    statusLabel.setBounds(r);
  }

private:
  RackSlot &slot;

  juce::Label fohLabel, iemLabel, muteLabel, swapLabel, minLabel, maxLabel,
      selMinLabel, selMaxLabel, chLabel, ccLabel, statusLabel, passFromLabel,
      passToLabel, learnChLabel, keyboardRowLabel;
  juce::TextEditor fohCCEditor, iemCCEditor, muteCCEditor, swapCCEditor,
      minEditor, maxEditor, selMinEditor, selMaxEditor, ccEditor,
      passFromEditor, passToEditor;
  juce::ComboBox pluginSelector, paramSelector, chSelector, swapACombo,
      swapBCombo, learnChSelector, makerSelector, keyboardSelector;
  juce::TextButton fohLearnBtn, iemLearnBtn, muteLearnBtn, swapLearnBtn,
      learnBtn, mapBtn, selLearnBtn, delBtn, passBtn, ck88PresetBtn,
      editProfileBtn, requestTemplateBtn, invBtn, togBtn, selInvBtn, selTogBtn,
      quickLearnBtn, lastCCBtn, helpBtn, closeBtn;
  juce::ListBox mappingList;

  struct MappingItem {
    enum Type { Parameter, Passthrough };
    Type type = Parameter;
    int cc;                      // incoming CC (both types)
    int outgoingCC = -1;         // for Passthrough only
    RackSlot::CCMapping mapping; // for Parameter only
  };
  std::vector<MappingItem> mappings;

  ParamChangeDetector paramDetector;

  struct QuickLearnState {
    bool active = false;
    bool hasCC = false;
    int cc = -1;
    bool hasParam = false;
    int chainIndex = -1;
    int paramIndex = -1;
    juce::String paramId;
    juce::String paramName;
    juce::int64 armedAtMs = 0;
    std::map<int, float> baseline;
    float bestDelta = 0.0f;
    int bestChain = -1;
    int bestParam = -1;
    bool commitPending = false;
  } quickLearn;

  void changeListenerCallback(juce::ChangeBroadcaster *source) override {
    if (source == &Fanfare::ControllerProfile::get()) {
      syncKeyboardSelectorsFromProfile();
      updateMappingList();
      mappingList.updateContent();
    }
  }

  void syncKeyboardSelectorsFromProfile() {
    const auto profName = Fanfare::ControllerProfile::get().getName().trim();
    ck88PresetBtn.setButtonText(profName.isNotEmpty() ? ("Apply " + profName)
                                                      : "Apply keyboard");
    const auto makers = Fanfare::ControllerTemplateLibrary::makers();
    const auto &all = Fanfare::ControllerTemplateLibrary::all();
    for (size_t mi = 0; mi < makers.size(); ++mi) {
      auto indices = Fanfare::ControllerTemplateLibrary::indicesForMaker(makers[mi]);
      for (size_t ki = 0; ki < indices.size(); ++ki) {
        if (all[indices[ki]].fullName().equalsIgnoreCase(profName)) {
          makerSelector.setSelectedId((int)(100 + mi), juce::dontSendNotification);
          populateKeyboardSelector(makers[mi], (int)ki);
          return;
        }
      }
    }
  }

  void populateKeyboardSelector(const juce::String &maker, int selectRow = -1) {
    keyboardSelector.clear(juce::dontSendNotification);
    filteredTemplateIndices =
        Fanfare::ControllerTemplateLibrary::indicesForMaker(maker);
    const auto &all = Fanfare::ControllerTemplateLibrary::all();
    for (size_t i = 0; i < filteredTemplateIndices.size(); ++i) {
      const auto &t = all[filteredTemplateIndices[i]];
      keyboardSelector.addItem(t.modelAndModeDisplay(), (int)(200 + i));
    }
    if (selectRow >= 0 && selectRow < (int)filteredTemplateIndices.size())
      keyboardSelector.setSelectedId(200 + selectRow, juce::dontSendNotification);
    else
      keyboardSelector.setTextWhenNothingSelected("Select keyboard...");
  }

  void refreshKeyboardSelectorForMaker() {
    const int id = makerSelector.getSelectedId();
    if (id < 100)
      return;
    const auto makers = Fanfare::ControllerTemplateLibrary::makers();
    const size_t mi = (size_t)(id - 100);
    if (mi >= makers.size())
      return;
    populateKeyboardSelector(makers[mi], -1);
  }

  void applySelectedKeyboardTemplate() {
    const int id = keyboardSelector.getSelectedId();
    if (id < 200)
      return;
    const size_t ki = (size_t)(id - 200);
    if (ki >= filteredTemplateIndices.size())
      return;
    const auto &t =
        Fanfare::ControllerTemplateLibrary::all()[filteredTemplateIndices[ki]];
    std::vector<Fanfare::ControllerControl> ctrls;
    ctrls.reserve(t.controls.size());
    for (const auto &c : t.controls)
      ctrls.push_back({c.name, c.cc});

    auto &prof = Fanfare::ControllerProfile::get();
    if (t.hasDrawbarRow) {
      const juce::String rowName =
          t.drawbarRowName.isNotEmpty() ? t.drawbarRowName : t.fullName();
      prof.setProfile(t.fullName(), ctrls, t.drawbars9, rowName);
    } else {
      prof.setProfile(t.fullName(), ctrls);
      prof.clearDrawbarRow();
    }
    prof.save();
    for (const auto &c : ctrls) {
      if (c.cc >= 0 && c.cc <= 127)
        slot.allowCC(c.cc);
    }
    updateMappingList();
    mappingList.updateContent();
    statusLabel.setText(
        "Loaded " + t.fullName() + " (" + juce::String((int)ctrls.size()) +
            " controls allowed on this strip)" +
            (t.verified ? "." : " [unverified - press Edit... to verify]."),
        juce::dontSendNotification);
  }

  std::vector<size_t> filteredTemplateIndices;

  // Detect duplicate/conflict for a candidate binding label. Returns a
  // human-readable warning suffix (possibly empty).
  juce::String findConflict(const juce::String &label) const {
    (void)label;
    // Conflict is detected at bind time against the slot's current mappings;
    // since the CC is unknown until capture, we can't pre-check precisely.
    // We surface a gentle reminder instead.
    return "  (wiggle a knob now)";
  }

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CCMappingComponent)
};

class CCMappingDialogWindow final : public juce::DialogWindow {
public:
  CCMappingDialogWindow(CCMappingComponent *content, const juce::String &title)
      : juce::DialogWindow(title, ThemeManager::get(Theme::Role::panel), true,
                           true) {
    setUsingNativeTitleBar(true);
    setContentOwned(content, true);
    setResizable(true, false);
    setResizeLimits(620, 460, 2000, 1600);
    centreWithSize(getWidth(), getHeight());
  }

  void closeButtonPressed() override {
    if (deleting)
      return;
    deleting = true;
    juce::MessageManager::callAsync([this] { delete this; });
  }

  bool escapeKeyPressed() override {
    closeButtonPressed();
    return true;
  }

private:
  bool deleting = false;
};

inline void showCCMappingWindow(juce::Component * /*parent*/, RackSlot &slot,
                                int autoArmLearn = 0,
                                const juce::String &stripName = {}) {
  auto *cc = new CCMappingComponent(slot, autoArmLearn);
  cc->setSize(700, 590);
  auto *d = new CCMappingDialogWindow(
      cc, stripName.isNotEmpty() ? ("CC Assignment - " + stripName)
                                 : juce::String("CC Assignment"));
  d->setVisible(true);
  d->toFront(true);
  juce::Component::SafePointer<CCMappingDialogWindow> safeD(d);
  juce::Timer::callAfterDelay(60, [safeD]() {
    if (safeD != nullptr) {
      safeD->toFront(true);
      safeD->grabKeyboardFocus();
    }
  });
}
