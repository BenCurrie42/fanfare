#pragma once

#include <JuceHeader.h>
#include "BoutiqueLookAndFeel.h"
#include "FanfareEngine.h"
#include "OnLoadMidiAction.h"
#include "ThemeManager.h"
#include <vector>

namespace Fanfare {

class OnLoadMidiDialog : public juce::Component,
                         private juce::ListBoxModel {
public:
  OnLoadMidiDialog(FanfareEngine &eng, int sceneIdx = -1)
      : engine(eng), sceneIndex(sceneIdx) {
    const auto &t = ThemeManager::getInstance().active();

    juce::String targetName = (sceneIndex >= 0)
        ? ("SCENE: " + engine.getSceneName(sceneIndex))
        : "CURRENT SONG";
    titleLbl.setText("ON-LOAD MIDI OUT  —  " + targetName, juce::dontSendNotification);
    titleLbl.setFont(BoutiqueLookAndFeel::condensedFont(14.0f, 0.08f));
    titleLbl.setColour(juce::Label::textColourId, t.text);
    addAndMakeVisible(titleLbl);

    subLbl.setText("Sent automatically to external MIDI devices when this " +
                       juce::String(sceneIndex >= 0 ? "scene" : "song") + " loads.",
                   juce::dontSendNotification);
    subLbl.setFont(BoutiqueLookAndFeel::uiFont(11.5f));
    subLbl.setColour(juce::Label::textColourId, t.textDim);
    addAndMakeVisible(subLbl);

    actions = (sceneIndex >= 0) ? engine.getSceneOnLoadMidi(sceneIndex)
                                : engine.getSongOnLoadMidi();

    listBox.setModel(this);
    listBox.setRowHeight(30);
    listBox.setColour(juce::ListBox::backgroundColourId, t.sunken);
    listBox.setColour(juce::ListBox::outlineColourId, t.border);
    listBox.setOutlineThickness(1);
    addAndMakeVisible(listBox);

    // Output device selector
    const auto devs = juce::MidiOutput::getAvailableDevices();
    for (int i = 0; i < devs.size(); ++i) {
      deviceNames.add(devs[i].name);
      deviceIds.add(devs[i].identifier);
      deviceCombo.addItem(devs[i].name, i + 1);
    }
    if (devs.isEmpty())
      deviceCombo.addItem("(No MIDI Outputs Found)", 1);
    deviceCombo.setSelectedId(1, juce::dontSendNotification);
    addAndMakeVisible(deviceCombo);

    typeCombo.addItem("Program Change", 1);
    typeCombo.addItem("Control Change", 2);
    typeCombo.addItem("SysEx", 3);
    typeCombo.setSelectedId(1, juce::dontSendNotification);
    typeCombo.onChange = [this] { updateInputVisibility(); };
    addAndMakeVisible(typeCombo);

    for (int ch = 1; ch <= 16; ++ch)
      chCombo.addItem("Ch " + juce::String(ch), ch);
    chCombo.setSelectedId(1, juce::dontSendNotification);
    addAndMakeVisible(chCombo);

    d1Editor.setText("0", juce::dontSendNotification);
    d1Editor.setInputRestrictions(3, "0123456789");
    d1Editor.setTooltip("Program Change (0-127) or CC Number (0-127)");
    addAndMakeVisible(d1Editor);

    d2Editor.setText("127", juce::dontSendNotification);
    d2Editor.setInputRestrictions(3, "0123456789");
    d2Editor.setTooltip("CC Value (0-127)");
    addAndMakeVisible(d2Editor);

    sysexEditor.setTextToShowWhenEmpty("F0 43 10 4C 00 00 7E 00 F7", t.textFaint);
    sysexEditor.setTooltip("Hex bytes (with or without F0/F7 framing)");
    addAndMakeVisible(sysexEditor);

    addBtn.setButtonText("+ Add");
    setButtonRole(addBtn, ButtonRole::Primary);
    addBtn.onClick = [this] { addAction(); };
    addAndMakeVisible(addBtn);

    testSelBtn.setButtonText("Test Selected");
    setButtonRole(testSelBtn, ButtonRole::Standard);
    testSelBtn.onClick = [this] {
      const int row = listBox.getSelectedRow();
      if (row >= 0 && row < (int)actions.size())
        engine.fireOnLoadMidiActions({actions[(size_t)row]});
    };
    addAndMakeVisible(testSelBtn);

    testAllBtn.setButtonText("Test All");
    setButtonRole(testAllBtn, ButtonRole::Standard);
    testAllBtn.onClick = [this] { engine.fireOnLoadMidiActions(actions); };
    addAndMakeVisible(testAllBtn);

    removeBtn.setButtonText("Remove");
    setButtonRole(removeBtn, ButtonRole::Danger);
    removeBtn.onClick = [this] {
      const int row = listBox.getSelectedRow();
      if (row >= 0 && row < (int)actions.size()) {
        actions.erase(actions.begin() + row);
        saveActions();
        listBox.updateContent();
      }
    };
    addAndMakeVisible(removeBtn);

    closeBtn.setButtonText("Done");
    setButtonRole(closeBtn, ButtonRole::Primary);
    closeBtn.onClick = [this] {
      if (auto *dw = findParentComponentOfClass<juce::DialogWindow>())
        dw->exitModalState(0);
    };
    addAndMakeVisible(closeBtn);

    updateInputVisibility();
    setSize(640, 420);
  }

  void paint(juce::Graphics &g) override {
    g.fillAll(ThemeManager::getInstance().active().panel);
  }

  void resized() override {
    auto b = getLocalBounds().reduced(14);
    titleLbl.setBounds(b.removeFromTop(20));
    subLbl.setBounds(b.removeFromTop(18));
    b.removeFromTop(8);

    auto bottom = b.removeFromBottom(30);
    testSelBtn.setBounds(bottom.removeFromLeft(110).reduced(2, 0));
    testAllBtn.setBounds(bottom.removeFromLeft(88).reduced(2, 0));
    removeBtn.setBounds(bottom.removeFromLeft(84).reduced(2, 0));
    closeBtn.setBounds(bottom.removeFromRight(84).reduced(2, 0));
    b.removeFromBottom(8);

    auto addRow = b.removeFromBottom(28);
    deviceCombo.setBounds(addRow.removeFromLeft(170).reduced(2, 0));
    typeCombo.setBounds(addRow.removeFromLeft(130).reduced(2, 0));
    addBtn.setBounds(addRow.removeFromRight(68).reduced(2, 0));
    const int tId = typeCombo.getSelectedId();
    if (tId == 3) {
      sysexEditor.setBounds(addRow.reduced(2, 0));
    } else {
      chCombo.setBounds(addRow.removeFromLeft(70).reduced(2, 0));
      d1Editor.setBounds(addRow.removeFromLeft(60).reduced(2, 0));
      if (tId == 2)
        d2Editor.setBounds(addRow.removeFromLeft(60).reduced(2, 0));
    }
    b.removeFromBottom(8);

    listBox.setBounds(b);
  }

  int getNumRows() override { return (int)actions.size(); }

  void paintListBoxItem(int row, juce::Graphics &g, int w, int h, bool selected) override {
    if (row < 0 || row >= (int)actions.size()) return;
    const auto &t = ThemeManager::getInstance().active();
    if (selected) {
      g.setColour(t.accent.withAlpha(0.18f));
      g.fillRect(0, 0, w, h);
    }
    g.setColour(t.text);
    g.setFont(BoutiqueLookAndFeel::monoFont(11.5f, false));
    g.drawFittedText(actions[(size_t)row].summary(), 10, 0, w - 20, h,
                     juce::Justification::centredLeft, 1, 0.85f);
    g.setColour(t.hairline.withAlpha(0.4f));
    g.drawHorizontalLine(h - 1, 6.0f, (float)(w - 6));
  }

private:
  void updateInputVisibility() {
    const int tId = typeCombo.getSelectedId();
    chCombo.setVisible(tId != 3);
    d1Editor.setVisible(tId != 3);
    d2Editor.setVisible(tId == 2);
    sysexEditor.setVisible(tId == 3);
    resized();
  }

  void addAction() {
    if (deviceIds.isEmpty())
      return;
    const int dIdx = juce::jlimit(0, deviceIds.size() - 1, deviceCombo.getSelectedId() - 1);
    OnLoadMidiAction act;
    act.deviceName = deviceNames[dIdx];
    act.deviceId = deviceIds[dIdx];
    const int tId = typeCombo.getSelectedId();
    act.type = (tId == 2) ? OnLoadMidiAction::Type::ControlChange
                          : (tId == 3 ? OnLoadMidiAction::Type::SysEx
                                      : OnLoadMidiAction::Type::ProgramChange);
    act.channel = juce::jlimit(1, 16, chCombo.getSelectedId());
    act.data1 = juce::jlimit(0, 127, d1Editor.getText().getIntValue());
    act.data2 = juce::jlimit(0, 127, d2Editor.getText().getIntValue());
    act.sysexHex = sysexEditor.getText().trim();

    bool valid = false;
    (void)act.toMidiMessage(valid);
    if (!valid)
      return;

    actions.push_back(std::move(act));
    saveActions();
    listBox.updateContent();
    listBox.selectRow((int)actions.size() - 1);
  }

  void saveActions() {
    if (sceneIndex >= 0)
      engine.setSceneOnLoadMidi(sceneIndex, actions);
    else
      engine.setSongOnLoadMidi(actions);
  }

  FanfareEngine &engine;
  int sceneIndex = -1;
  std::vector<OnLoadMidiAction> actions;

  juce::Label titleLbl, subLbl;
  juce::ListBox listBox;
  juce::StringArray deviceNames, deviceIds;
  juce::ComboBox deviceCombo, typeCombo, chCombo;
  juce::TextEditor d1Editor, d2Editor, sysexEditor;
  juce::TextButton addBtn, testSelBtn, testAllBtn, removeBtn, closeBtn;
};

inline void showOnLoadMidiDialog(juce::Component *parent, FanfareEngine &engine,
                                 int sceneIndex = -1) {
  juce::DialogWindow::LaunchOptions opts;
  opts.dialogTitle = (sceneIndex >= 0) ? "Scene On-Load MIDI Out" : "Song On-Load MIDI Out";
  opts.content.setOwned(new OnLoadMidiDialog(engine, sceneIndex));
  opts.componentToCentreAround = parent;
  opts.escapeKeyTriggersCloseButton = true;
  opts.useNativeTitleBar = true;
  opts.resizable = false;
  opts.launchAsync();
}

} // namespace Fanfare
