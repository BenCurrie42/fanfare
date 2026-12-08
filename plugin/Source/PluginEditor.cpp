#include "PluginEditor.h"

#include <cmath>

// ---------------------------------------------------------------------------
// Knob
// ---------------------------------------------------------------------------
Knob::Knob(juce::AudioProcessorValueTreeState &state, const juce::String &paramId,
           const juce::String &captionText)
    : caption(captionText) {
  slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
  slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
  slider.setRotaryParameters(juce::MathConstants<float>::pi * 1.2f,
                             juce::MathConstants<float>::pi * 2.8f, true);

  if (auto *param = state.getParameter(paramId)) {
    slider.setTooltip(param->getName(64));
    slider.setDoubleClickReturnValue(
        true, param->convertFrom0to1(param->getDefaultValue()));
    attachment = std::make_unique<
        juce::AudioProcessorValueTreeState::SliderAttachment>(state, paramId,
                                                             slider);
  }
  addAndMakeVisible(slider);
}

void Knob::paint(juce::Graphics &g) {
  g.setColour(EpB3LookAndFeel::dimText());
  g.setFont(EpB3LookAndFeel::uiFont(10.5f));
  g.drawFittedText(caption, getLocalBounds().removeFromBottom(14),
                   juce::Justification::centred, 1);
}

void Knob::resized() {
  slider.setBounds(getLocalBounds().withTrimmedBottom(14));
}

// ---------------------------------------------------------------------------
// Fader (drawbar)
// ---------------------------------------------------------------------------
Fader::Fader(juce::AudioProcessorValueTreeState &state,
             const juce::String &paramId, const juce::String &captionText)
    : caption(captionText) {
  slider.setSliderStyle(juce::Slider::LinearVertical);
  slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
  if (auto *param = state.getParameter(paramId)) {
    slider.setTooltip(param->getName(64));
    attachment =
        std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
            state, paramId, slider);
  }
  addAndMakeVisible(slider);
}

void Fader::paint(juce::Graphics &g) {
  g.setColour(EpB3LookAndFeel::dimText());
  g.setFont(EpB3LookAndFeel::uiFont(9.5f));
  g.drawFittedText(caption, getLocalBounds().removeFromBottom(13),
                   juce::Justification::centred, 1);
}

void Fader::resized() {
  slider.setBounds(getLocalBounds().withTrimmedBottom(13).reduced(4, 0));
}

// ---------------------------------------------------------------------------
// SegmentedSwitch
// ---------------------------------------------------------------------------
SegmentedSwitch::SegmentedSwitch(juce::RangedAudioParameter &param,
                                 juce::StringArray labels)
    : attachment(param, [this](float v) { updateFromParameter(v); }) {
  for (int i = 0; i < labels.size(); ++i) {
    auto button = std::make_unique<juce::TextButton>(labels[i]);
    button->setClickingTogglesState(false);
    button->onClick = [this, i] {
      attachment.setValueAsCompleteGesture((float) i);
    };
    addAndMakeVisible(*button);
    buttons.push_back(std::move(button));
  }
  attachment.sendInitialUpdate();
}

void SegmentedSwitch::updateFromParameter(float value) {
  const int index = juce::roundToInt(value);
  for (int i = 0; i < (int) buttons.size(); ++i)
    buttons[(size_t) i]->setToggleState(i == index,
                                        juce::dontSendNotification);
  if (onValueChange != nullptr)
    onValueChange();
}

void SegmentedSwitch::resized() {
  auto r = getLocalBounds();
  const int n = (int) buttons.size();
  if (n == 0)
    return;
  const int w = r.getWidth() / n;
  for (int i = 0; i < n; ++i)
    buttons[(size_t) i]->setBounds(
        i == n - 1 ? r : r.removeFromLeft(w));
}

// ---------------------------------------------------------------------------
// LampButton
// ---------------------------------------------------------------------------
LampButton::LampButton(juce::AudioProcessorValueTreeState &state,
                       const juce::String &paramId, const juce::String &label) {
  button.setButtonText(label);
  button.setClickingTogglesState(true);
  if (auto *param = state.getParameter(paramId))
    button.setTooltip(param->getName(64));
  attachment =
      std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
          state, paramId, button);
  addAndMakeVisible(button);
}

void LampButton::resized() { button.setBounds(getLocalBounds()); }

// ---------------------------------------------------------------------------
// EP page
// ---------------------------------------------------------------------------
EPPage::EPPage(FanfareEPB3AudioProcessor &p) : proc(p) {
  auto &state = proc.getApvts();

  if (auto *param = state.getParameter("ep_mode")) {
    modelSwitch = std::make_unique<SegmentedSwitch>(
        *param, juce::StringArray{"RHODES", "WURLI"});
    addAndMakeVisible(*modelSwitch);
  }

  struct Def {
    const char *id;
    const char *caption;
  };
  static const Def defs[] = {
      {"ep_volume", "VOLUME"},     {"ep_tone", "TONE"},
      {"ep_bark", "BARK"},         {"ep_drive", "AMP DRIVE"},
      {"ep_decay", "DECAY"},       {"ep_velCurve", "VELOCITY"},
      {"ep_width", "WIDTH"},       {"ep_tremRate", "TREM RATE"},
      {"ep_tremDepth", "TREM DEPTH"}, {"ep_phaser", "PHASER"},
      {"ep_chorus", "CHORUS"},     {"ep_leslie", "LESLIE"},
      {"ep_delay", "DELAY"},       {"ep_room", "ROOM"},
  };

  for (const auto &def : defs) {
    auto knob = std::make_unique<Knob>(state, def.id, def.caption);
    addAndMakeVisible(*knob);
    knobs.push_back(std::move(knob));
  }
}

void EPPage::paint(juce::Graphics &g) {
  g.setColour(EpB3LookAndFeel::dimText());
  g.setFont(EpB3LookAndFeel::uiFont(10.5f));
  g.drawText("MODEL", 24, 8, 180, 14, juce::Justification::centredLeft);
}

void EPPage::resized() {
  auto bounds = getLocalBounds();

  if (modelSwitch != nullptr)
    modelSwitch->setBounds(24, 24, 190, 26);

  const int cols = 7;
  const int cellW = (bounds.getWidth() - 48) / cols;
  const int cellH = 112;
  const int top = 74;

  for (int i = 0; i < (int) knobs.size(); ++i) {
    const int col = i % cols;
    const int row = i / cols;
    knobs[(size_t) i]->setBounds(24 + col * cellW, top + row * (cellH + 8),
                                 cellW, cellH);
  }
}

// ---------------------------------------------------------------------------
// Organ page
// ---------------------------------------------------------------------------
OrganPage::OrganPage(FanfareEPB3AudioProcessor &p) : proc(p) {
  auto &state = proc.getApvts();

  // Drawbars, left-to-right in the standard 16' .. 1' order.
  static const char *const captions[9] = {"16'", "5 1/3'", "8'",    "4'",
                                          "2 2/3'", "2'",  "1 3/5'",
                                          "1 1/3'", "1'"};
  for (int i = 0; i < 9; ++i) {
    auto fader = std::make_unique<Fader>(
        state, "b3_drawbar" + juce::String(i + 1), captions[i]);
    addAndMakeVisible(*fader);
    drawbars.push_back(std::move(fader));
  }

  if (auto *param = state.getParameter("b3_leslieMode")) {
    leslieSpeed = std::make_unique<SegmentedSwitch>(
        *param, juce::StringArray{"SLOW", "BRAKE", "FAST"});
    addAndMakeVisible(*leslieSpeed);
  }

  scannerBox = std::make_unique<juce::ComboBox>();
  scannerBox->addItemList(
      juce::StringArray{"V1", "V2", "V3", "C1", "C2", "C3", "Off"}, 1);
  addAndMakeVisible(*scannerBox);
  scannerAttachment = std::make_unique<
      juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
      state, "b3_scannerMode", *scannerBox);

  cabBox = std::make_unique<juce::ComboBox>();
  cabBox->addItemList(juce::StringArray{"122 Closed", "122 Open", "147 Closed",
                                        "147 Open", "760 Closed", "760 Open"},
                      1);
  addAndMakeVisible(*cabBox);
  cabAttachment = std::make_unique<
      juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
      state, "b3_leslieCab", *cabBox);

  struct Def {
    const char *id;
    const char *caption;
  };
  static const Def defs[] = {
      {"b3_drive", "DRIVE"},        {"b3_tone", "TONE"},
      {"b3_swell", "SWELL"},        {"b3_volume", "VOLUME"},
      {"b3_click", "KEY CLICK"},    {"b3_leakage", "LEAKAGE"},
      {"b3_leslieWarmth", "L WARMTH"}, {"b3_leslieChorus", "L CHORUS"},
      {"b3_micSpread", "MIC SPREAD"},  {"b3_eqLow", "EQ LOW"},
      {"b3_eqMid", "EQ MID"},       {"b3_eqHigh", "EQ HIGH"},
      {"b3_comp", "COMP"},          {"b3_roomMix", "CAB / ROOM"},
      {"b3_reverbMix", "REVERB"},   {"b3_delayMix", "DELAY"},
      {"b3_scannerDepth", "SCAN DEPTH"},
  };
  for (const auto &def : defs) {
    auto knob = std::make_unique<Knob>(state, def.id, def.caption);
    addAndMakeVisible(*knob);
    knobs.push_back(std::move(knob));
  }

  struct ToggleDef {
    const char *id;
    const char *label;
  };
  static const ToggleDef toggleDefs[] = {
      {"b3_percOn", "PERC"},       {"b3_percSoft", "SOFT"},
      {"b3_percFast", "FAST"},     {"b3_percThird", "THIRD"},
      {"b3_leslieBypass", "L BYPASS"}, {"b3_octaveUp", "OCTAVE UP"},
      {"b3_invertDrawbars", "INVERT"},
  };
  for (const auto &def : toggleDefs) {
    auto toggle = std::make_unique<LampButton>(state, def.id, def.label);
    addAndMakeVisible(*toggle);
    toggles.push_back(std::move(toggle));
  }
}

void OrganPage::paint(juce::Graphics &g) {
  g.setColour(EpB3LookAndFeel::dimText());
  g.setFont(EpB3LookAndFeel::uiFont(10.5f));
  g.drawText("DRAWBARS", 24, 10, 200, 14, juce::Justification::centredLeft);
  g.drawText("SCANNER", 24, 300, 140, 14, juce::Justification::centredLeft);
  g.drawText("LESLIE CABINET", 186, 300, 160, 14,
             juce::Justification::centredLeft);
  g.drawText("ROTOR", 24, 346, 140, 14, juce::Justification::centredLeft);
}

void OrganPage::resized() {
  const int dbTop = 28;
  const int dbW = 430;
  const int dbH = 262;
  const int cellW = dbW / 9;
  for (int i = 0; i < (int) drawbars.size(); ++i)
    drawbars[(size_t) i]->setBounds(24 + i * cellW, dbTop, cellW, dbH);

  scannerBox->setBounds(24, 316, 140, 26);
  cabBox->setBounds(186, 316, 170, 26);
  if (leslieSpeed != nullptr)
    leslieSpeed->setBounds(24, 362, 260, 26);

  const int toggleW = 104;
  for (int i = 0; i < 4; ++i)
    toggles[(size_t) i]->setBounds(24 + i * (toggleW + 4), 402, toggleW, 26);
  for (int i = 4; i < (int) toggles.size(); ++i)
    toggles[(size_t) i]->setBounds(
        24 + (i - 4) * (toggleW + 4), 434, toggleW, 26);

  const int cols = 6;
  const int cellKnobW = 94;
  const int cellKnobH = 108;
  const int left = 490;
  for (int i = 0; i < (int) knobs.size(); ++i) {
    const int col = i % cols;
    const int row = i / cols;
    knobs[(size_t) i]->setBounds(left + col * cellKnobW, 20 + row * cellKnobH,
                                 cellKnobW, cellKnobH);
  }
}

// ---------------------------------------------------------------------------
// Editor
// ---------------------------------------------------------------------------
FanfareEPB3AudioProcessorEditor::FanfareEPB3AudioProcessorEditor(
    FanfareEPB3AudioProcessor &p)
    : juce::AudioProcessorEditor(&p), proc(p), epPage(p), organPage(p) {
  setLookAndFeel(&lookAndFeel);

  if (auto *param = proc.getApvts().getParameter("instrument")) {
    instrumentSwitch = std::make_unique<SegmentedSwitch>(
        *param, juce::StringArray{"E-PIANO", "ORGAN"});
    instrumentSwitch->onValueChange = [this] {
      updateInstrumentView();
    };
    addAndMakeVisible(*instrumentSwitch);
  }

  presetLabel.setText("PRESET", juce::dontSendNotification);
  presetLabel.setJustificationType(juce::Justification::centredLeft);
  presetLabel.setColour(juce::Label::textColourId, EpB3LookAndFeel::dimText());
  presetLabel.setFont(EpB3LookAndFeel::uiFont(10.5f));
  addAndMakeVisible(presetLabel);

  addAndMakeVisible(presetBox);
  presetBox.onChange = [this] {
    const int index = presetBox.getSelectedItemIndex();
    if (index >= 0)
      proc.loadFactoryPreset(proc.getActiveInstrument(), index);
  };

  addChildComponent(epPage);
  addChildComponent(organPage);

  updateInstrumentView();
  setSize(1060, 560);
  setResizable(false, false);
}

FanfareEPB3AudioProcessorEditor::~FanfareEPB3AudioProcessorEditor() {
  setLookAndFeel(nullptr);
}

void FanfareEPB3AudioProcessorEditor::updateInstrumentView() {
  const int instrument = proc.getActiveInstrument();
  epPage.setVisible(instrument == 0);
  organPage.setVisible(instrument == 1);
  rebuildPresetList();
  resized();
}

void FanfareEPB3AudioProcessorEditor::rebuildPresetList() {
  const int instrument = proc.getActiveInstrument();
  const auto names = proc.getFactoryPresetNames(instrument);

  presetBox.clear(juce::dontSendNotification);
  presetBox.addItemList(names, 1);

  const juce::String current = proc.getLoadedPresetName(instrument);
  const int index = names.indexOf(current);
  if (index >= 0)
    presetBox.setSelectedItemIndex(index, juce::dontSendNotification);
  else if (names.size() > 0)
    presetBox.setSelectedItemIndex(0, juce::dontSendNotification);
}

void FanfareEPB3AudioProcessorEditor::paint(juce::Graphics &g) {
  g.fillAll(EpB3LookAndFeel::background());

  auto header = getLocalBounds().removeFromTop(62);
  g.setColour(EpB3LookAndFeel::panel());
  g.fillRect(header);
  g.setColour(EpB3LookAndFeel::accent().withAlpha(0.55f));
  g.fillRect(header.removeFromBottom(1));

  g.setColour(EpB3LookAndFeel::text());
  g.setFont(EpB3LookAndFeel::uiFont(20.0f));
  g.drawText("FANFARE", 24, 12, 200, 24, juce::Justification::centredLeft);

  g.setColour(EpB3LookAndFeel::accent());
  g.setFont(EpB3LookAndFeel::uiFont(20.0f));
  g.drawText("EP-B3", 140, 12, 100, 24, juce::Justification::centredLeft);

  g.setColour(EpB3LookAndFeel::dimText());
  g.setFont(EpB3LookAndFeel::uiFont(10.0f));
  g.drawText("ELECTRIC PIANO / TONEWHEEL ORGAN", 24, 36, 300, 14,
             juce::Justification::centredLeft);

  // Page plate
  auto body = getLocalBounds().withTrimmedTop(62).reduced(12);
  g.setColour(EpB3LookAndFeel::panel());
  g.fillRoundedRectangle(body.toFloat(), 4.0f);
  g.setColour(EpB3LookAndFeel::background().withAlpha(0.9f));
  g.drawRoundedRectangle(body.toFloat(), 4.0f, 1.0f);
}

void FanfareEPB3AudioProcessorEditor::resized() {
  auto header = getLocalBounds().removeFromTop(62);

  if (instrumentSwitch != nullptr)
    instrumentSwitch->setBounds(300, 18, 220, 26);

  auto presetArea = header.removeFromRight(360).reduced(12, 4);
  presetLabel.setBounds(presetArea.removeFromTop(12));
  presetBox.setBounds(presetArea.removeFromTop(28));

  auto body = getLocalBounds().withTrimmedTop(62).reduced(12);
  epPage.setBounds(body);
  organPage.setBounds(body);
}
