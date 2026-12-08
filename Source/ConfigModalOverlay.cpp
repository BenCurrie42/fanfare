#include "ConfigModalOverlay.h"
#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "HelpLauncher.h"
#include "ThemeManager.h"
#include "Version.h"

ConfigModalOverlay::ConfigModalOverlay(Actions a) : actions(std::move(a)) {
  // Title is drawn as an engraved header in ModalFrame::paintOverlayScrimAndPanel
  titleLabel.setVisible(false);

  infoLabel.setColour(juce::Label::backgroundColourId, juce::Colours::transparentBlack);
  infoLabel.setFont(BoutiqueLookAndFeel::monoFont(11.5f, true));
  infoLabel.setJustificationType(juce::Justification::centredLeft);
  addAndMakeVisible(infoLabel);

  themeLabel.setFont(BoutiqueLookAndFeel::condensedFont(12.0f, 0.08f));
  themeLabel.setJustificationType(juce::Justification::centredLeft);
  addAndMakeVisible(themeLabel);

  themeCombo.addItemList(ThemeManager::getInstance().getThemeNames(), 1);
  themeCombo.setSelectedItemIndex(ThemeManager::getInstance().getCurrentIndex(),
                                  juce::dontSendNotification);
  themeCombo.onChange = [this] {
    ThemeManager::getInstance().setCurrentByIndex(themeCombo.getSelectedItemIndex());
    lookAndFeelChanged();
    themeCombo.sendLookAndFeelChange();
    repaint();
  };
  addAndMakeVisible(themeCombo);

  uiScaleLabel.setFont(BoutiqueLookAndFeel::condensedFont(12.0f, 0.08f));
  uiScaleLabel.setJustificationType(juce::Justification::centredLeft);
  addAndMakeVisible(uiScaleLabel);
  uiScaleCombo.addItem("100% (Default)", 100);
  uiScaleCombo.addItem("115%", 115);
  uiScaleCombo.addItem("125% (32\" QHD/4K)", 125);
  uiScaleCombo.addItem("140%", 140);
  uiScaleCombo.addItem("150%", 150);
  uiScaleCombo.addItem("165%", 165);
  uiScaleCombo.addItem("175% (Max)", 175);
  uiScaleCombo.setSelectedId(juce::roundToInt(ThemeManager::getInstance().getUiScale() * 100.0f),
                             juce::dontSendNotification);
  if (uiScaleCombo.getSelectedId() == 0)
    uiScaleCombo.setSelectedId(100, juce::dontSendNotification);
  uiScaleCombo.onChange = [this] {
    const int pct = uiScaleCombo.getSelectedId();
    if (pct > 0)
      ThemeManager::getInstance().setUiScale((float)pct / 100.0f);
  };
  addAndMakeVisible(uiScaleCombo);

  fontSizeLabel.setFont(BoutiqueLookAndFeel::condensedFont(12.0f, 0.08f));
  fontSizeLabel.setJustificationType(juce::Justification::centredLeft);
  addAndMakeVisible(fontSizeLabel);
  fontSizeCombo.addItem("Normal (100%)", 100);
  fontSizeCombo.addItem("Large (+12%)", 112);
  fontSizeCombo.addItem("XL (+22%)", 122);
  fontSizeCombo.addItem("XXL (+35%)", 135);
  fontSizeCombo.addItem("Huge (+50%)", 150);
  fontSizeCombo.addItem("Max (+60%)", 160);
  fontSizeCombo.setSelectedId(juce::roundToInt(ThemeManager::getInstance().getFontScale() * 100.0f),
                              juce::dontSendNotification);
  if (fontSizeCombo.getSelectedId() == 0)
    fontSizeCombo.setSelectedId(100, juce::dontSendNotification);
  fontSizeCombo.onChange = [this] {
    const int pct = fontSizeCombo.getSelectedId();
    if (pct > 0)
      ThemeManager::getInstance().setFontScale((float)pct / 100.0f);
  };
  addAndMakeVisible(fontSizeCombo);

  textColorLabel.setFont(BoutiqueLookAndFeel::condensedFont(12.0f, 0.08f));
  textColorLabel.setJustificationType(juce::Justification::centredLeft);
  addAndMakeVisible(textColorLabel);
  textColorCombo.addItem("Theme Default", 1);
  textColorCombo.addItem("Crisp White", 2);
  textColorCombo.addItem("Warm Cream", 3);
  textColorCombo.addItem("Stage Amber", 4);
  textColorCombo.addItem("Mint Green", 5);
  textColorCombo.addItem("Ice Blue", 6);
  textColorCombo.addItem("Custom Color...", 7);
  {
    const auto cur = ThemeManager::getInstance().getTextColorOverride();
    int sel = 1;
    if (cur == 0xFFFFFFFFu) sel = 2;
    else if (cur == 0xFFFFF3D6u) sel = 3;
    else if (cur == 0xFFFFB03Bu) sel = 4;
    else if (cur == 0xFF7BF0B8u) sel = 5;
    else if (cur == 0xFF8FD8FFu) sel = 6;
    else if (cur != 0u) sel = 7;
    textColorCombo.setSelectedId(sel, juce::dontSendNotification);
  }
  auto pickCustomTextColor = [this] {
    auto cs = std::make_unique<juce::ColourSelector>(
        juce::ColourSelector::showColourAtTop | juce::ColourSelector::showSliders |
        juce::ColourSelector::showColourspace);
    cs->setSize(300, 320);
    const auto cur = ThemeManager::getInstance().getTextColorOverride();
    cs->setCurrentColour(cur != 0u ? juce::Colour(cur) : ThemeManager::get(Theme::Role::text));
    class TextColourListener : public juce::ChangeListener {
    public:
      void changeListenerCallback(juce::ChangeBroadcaster *src) override {
        if (auto *sel = dynamic_cast<juce::ColourSelector *>(src))
          ThemeManager::getInstance().setTextColorOverride(sel->getCurrentColour().getARGB());
      }
    };
    auto *listener = new TextColourListener();
    cs->addChangeListener(listener);
    // Attach lifetime to the selector via Component::getProperties or CallOutBox
    struct Holder : public juce::Component {
      std::unique_ptr<juce::ColourSelector> sel;
      std::unique_ptr<TextColourListener> lis;
      Holder(std::unique_ptr<juce::ColourSelector> s, std::unique_ptr<TextColourListener> l)
          : sel(std::move(s)), lis(std::move(l)) {
        addAndMakeVisible(sel.get());
        setSize(sel->getWidth(), sel->getHeight());
      }
      void resized() override { sel->setBounds(getLocalBounds()); }
      ~Holder() override { sel->removeChangeListener(lis.get()); }
    };
    auto holder = std::make_unique<Holder>(std::move(cs), std::unique_ptr<TextColourListener>(listener));
    juce::CallOutBox::launchAsynchronously(std::move(holder), textColorCustomBtn.getScreenBounds(), nullptr);
  };
  textColorCombo.onChange = [this, pickCustomTextColor] {
    const int id = textColorCombo.getSelectedId();
    if (id == 1)      ThemeManager::getInstance().setTextColorOverride(0u);
    else if (id == 2) ThemeManager::getInstance().setTextColorOverride(0xFFFFFFFFu);
    else if (id == 3) ThemeManager::getInstance().setTextColorOverride(0xFFFFF3D6u);
    else if (id == 4) ThemeManager::getInstance().setTextColorOverride(0xFFFFB03Bu);
    else if (id == 5) ThemeManager::getInstance().setTextColorOverride(0xFF7BF0B8u);
    else if (id == 6) ThemeManager::getInstance().setTextColorOverride(0xFF8FD8FFu);
    else if (id == 7) pickCustomTextColor();
  };
  addAndMakeVisible(textColorCombo);
  Fanfare::setButtonRole(textColorCustomBtn, Fanfare::ButtonRole::Standard);
  textColorCustomBtn.setTooltip("Pick a custom UI text color");
  textColorCustomBtn.onClick = pickCustomTextColor;
  addAndMakeVisible(textColorCustomBtn);

  lookAndFeelChanged();

  addSettingButton(audioSettingsBtn, "AUDIO & MIDI SETTINGS");
  Fanfare::setButtonRole(audioSettingsBtn, Fanfare::ButtonRole::Primary);
  audioSettingsBtn.setTooltip("Low-latency audio driver configuration, buffer size & sample rates.");
  audioSettingsBtn.onClick = [this] { clicked(actions.onAudioSettings); };

  addSettingButton(engineTuningBtn, "ENGINE & CPU TUNING");
  engineTuningBtn.setTooltip("CPU core affinity, CPU 0 sheltering, Windows power throttling & parallel DSP processing.");
  engineTuningBtn.onClick = [this] { clicked(actions.onEngineTuning); };

  addSettingButton(scanPluginsBtn, "SCAN FOR PLUGINS");
  Fanfare::setButtonRole(scanPluginsBtn, Fanfare::ButtonRole::Primary);
  scanPluginsBtn.setTooltip("Scans system VST3 directories to register installed instruments & effects.");
  scanPluginsBtn.onClick = [this] { clicked(actions.onScanPlugins); };

  addSettingButton(busRoutingBtn, "BUS ROUTING");
  busRoutingBtn.setTooltip("Configure FOH (Front of House) and IEM (In-Ear Monitor) output channel offsets.");
  busRoutingBtn.onClick = [this] { clicked(actions.onBusRouting); };

  addSettingButton(resetAudioBtn, "RESET AUDIO DRIVER");
  Fanfare::setButtonRole(resetAudioBtn, Fanfare::ButtonRole::Danger);
  resetAudioBtn.setTooltip("Re-initializes audio driver threads and clears sample-rate locks mid-gig.");
  resetAudioBtn.onClick = [this] { clicked(actions.onResetAudio); };

  addSettingButton(stressTestBtn, "RUN STRESS TEST");
  stressTestBtn.setTooltip("Simulates rapid scene switching and max CPU load to guarantee your rig won't crash mid-solo.");
  stressTestBtn.onClick = [this] {
    clicked(actions.onStressTestToggle);
    updateStressTestButtonState();
  };

  addSettingButton(aboutBtn, "ABOUT FANFARE (v" OPENRIG_VERSION_STRING ")");
  aboutBtn.setTooltip("Fanfare Stage Engine philosophy, version & stage credits.");
  aboutBtn.onClick = [this] { clicked(actions.onAbout); };

  confirmOverwriteToggle.setTooltip(
      "Ask for confirmation before overwriting an existing song file with Save (Ctrl+S).");
  confirmOverwriteToggle.setToggleState(
      actions.isConfirmOverwriteOnSave ? actions.isConfirmOverwriteOnSave() : true,
      juce::dontSendNotification);
  confirmOverwriteToggle.onClick = [this] {
    if (actions.onSetConfirmOverwriteOnSave)
      actions.onSetConfirmOverwriteOnSave(confirmOverwriteToggle.getToggleState());
  };
  addAndMakeVisible(confirmOverwriteToggle);

  reopenLastSongToggle.setTooltip(
      "ON (default): Fanfare opens the song you had loaded last time it ran, so you are "
      "gig-ready straight away.\\n\\n"
      "OFF: Fanfare starts with an empty rig. Useful when you rebuild your strips between "
      "shows, or when the last song is a heavy one you do not want loading on startup.");
  reopenLastSongToggle.setToggleState(
      actions.isReopenLastSongOnStartup ? actions.isReopenLastSongOnStartup() : true,
      juce::dontSendNotification);
  reopenLastSongToggle.onClick = [this] {
    if (actions.onSetReopenLastSongOnStartup)
      actions.onSetReopenLastSongOnStartup(reopenLastSongToggle.getToggleState());
  };
  addAndMakeVisible(reopenLastSongToggle);

  closeBtn.setButtonText("CLOSE");
  Fanfare::setButtonRole(closeBtn, Fanfare::ButtonRole::Subtle);
  closeBtn.onClick = [this] {
    if (actions.onClose)
      actions.onClose();
  };
  addAndMakeVisible(closeBtn);

  Fanfare::styleHelpButton(helpBtn, "#settings", "Open the Configuration & Settings section of the User's Manual");
  addAndMakeVisible(helpBtn);

  refreshInfo();
  updateStressTestButtonState();
  setSize(396, 614);
}

void ConfigModalOverlay::updateStressTestButtonState() {
  const bool running = (actions.isStressTestActive && actions.isStressTestActive());
  stressTestBtn.setToggleState(running, juce::dontSendNotification);
  if (running) {
    stressTestBtn.setButtonText("STOP STRESS TEST");
    Fanfare::setButtonRole(stressTestBtn, Fanfare::ButtonRole::Mute);
  } else {
    stressTestBtn.setButtonText("RUN STRESS TEST");
    Fanfare::setButtonRole(stressTestBtn, Fanfare::ButtonRole::Standard);
  }
}

void ConfigModalOverlay::refreshInfo() {
  if (actions.getInfo)
    infoLabel.setText(actions.getInfo(), juce::dontSendNotification);
}

void ConfigModalOverlay::paint(juce::Graphics &g) {
  Fanfare::ModalFrame::paintOverlayScrimAndPanel(
      g, getLocalBounds(), getLocalBounds(), "CONFIGURATION", 38);

  if (!infoLabel.getBounds().isEmpty()) {
    Fanfare::ModalFrame::paintRecessedWell(g, infoLabel.getBounds().toFloat().expanded(2.0f, 1.0f), 2.5f);
  }
}

void ConfigModalOverlay::resized() {
  auto full = getLocalBounds();
  auto top = full.removeFromTop(38).reduced(10, 6);
  closeBtn.setBounds(top.removeFromRight(52));
  top.removeFromRight(4);
  helpBtn.setBounds(top.removeFromRight(68));

  auto area = full.reduced(14, 10);
  infoLabel.setBounds(area.removeFromTop(62).reduced(6, 2));
  area.removeFromTop(8);

  auto themeRow = area.removeFromTop(26);
  themeLabel.setBounds(themeRow.removeFromLeft(84));
  themeCombo.setBounds(themeRow);
  area.removeFromTop(6);

  auto scaleRow = area.removeFromTop(26);
  uiScaleLabel.setBounds(scaleRow.removeFromLeft(84));
  uiScaleCombo.setBounds(scaleRow);
  area.removeFromTop(6);

  auto fontRow = area.removeFromTop(26);
  fontSizeLabel.setBounds(fontRow.removeFromLeft(84));
  fontSizeCombo.setBounds(fontRow);
  area.removeFromTop(6);

  auto colRow = area.removeFromTop(26);
  textColorLabel.setBounds(colRow.removeFromLeft(84));
  textColorCustomBtn.setBounds(colRow.removeFromRight(30));
  colRow.removeFromRight(4);
  textColorCombo.setBounds(colRow);
  area.removeFromTop(8);

  const int rowH = 34;
  audioSettingsBtn.setBounds(area.removeFromTop(rowH).reduced(0, 2));
  engineTuningBtn.setBounds(area.removeFromTop(rowH).reduced(0, 2));
  scanPluginsBtn.setBounds(area.removeFromTop(rowH).reduced(0, 2));
  busRoutingBtn.setBounds(area.removeFromTop(rowH).reduced(0, 2));
  resetAudioBtn.setBounds(area.removeFromTop(rowH).reduced(0, 2));
  stressTestBtn.setBounds(area.removeFromTop(rowH).reduced(0, 2));
  aboutBtn.setBounds(area.removeFromTop(rowH).reduced(0, 2));
  area.removeFromTop(4);
  confirmOverwriteToggle.setBounds(area.removeFromTop(26));
  reopenLastSongToggle.setBounds(area.removeFromTop(26));
}

void ConfigModalOverlay::addSettingButton(juce::TextButton &b, const juce::String &text) {
  b.setButtonText(text);
  Fanfare::setButtonRole(b, Fanfare::ButtonRole::Standard);
  addAndMakeVisible(b);
}

void ConfigModalOverlay::lookAndFeelChanged() {
  const auto& t = ThemeManager::getInstance().active();
  infoLabel.setColour(juce::Label::textColourId, t.dark ? t.textDim : t.text);
  themeLabel.setColour(juce::Label::textColourId, t.engrave);
  uiScaleLabel.setColour(juce::Label::textColourId, t.engrave);
  fontSizeLabel.setColour(juce::Label::textColourId, t.engrave);
  textColorLabel.setColour(juce::Label::textColourId, t.engrave);
}

void ConfigModalOverlay::clicked(std::function<void()> &cb) {
  if (cb)
    cb();
  refreshInfo();
}
