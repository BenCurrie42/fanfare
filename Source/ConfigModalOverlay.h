#pragma once

#include <JuceHeader.h>
#include <functional>

class ConfigModalOverlay : public juce::Component {
public:
  struct Actions {
    std::function<void()> onAudioSettings;
    std::function<void()> onEngineTuning;
    std::function<void()> onScanPlugins;
    std::function<void()> onBusRouting;
    std::function<void()> onResetAudio;
    std::function<void()> onAbout;
    std::function<void()> onClose;
    std::function<juce::String()> getInfo;
    std::function<void()> onStressTestToggle;
    std::function<bool()> isStressTestActive;
    std::function<bool()> isConfirmOverwriteOnSave;
    std::function<void(bool)> onSetConfirmOverwriteOnSave;
    std::function<bool()> isReopenLastSongOnStartup;
    std::function<void(bool)> onSetReopenLastSongOnStartup;
  };

  explicit ConfigModalOverlay(Actions a);
  void refreshInfo();
  void updateStressTestButtonState();
  void paint(juce::Graphics &g) override;
  void resized() override;
  void lookAndFeelChanged() override;

private:
  void addSettingButton(juce::TextButton &b, const juce::String &text);
  void clicked(std::function<void()> &cb);

  Actions actions;
  juce::Label titleLabel;
  juce::Label infoLabel;
  juce::Label themeLabel{"themeLabel", "THEME"};
  juce::ComboBox themeCombo;
  juce::Label uiScaleLabel{"uiScaleLabel", "UI SCALE"};
  juce::ComboBox uiScaleCombo;
  juce::Label fontSizeLabel{"fontSizeLabel", "TEXT SIZE"};
  juce::ComboBox fontSizeCombo;
  juce::Label textColorLabel{"textColorLabel", "TEXT COLOR"};
  juce::ComboBox textColorCombo;
  juce::TextButton textColorCustomBtn{"..."};
  juce::TextButton audioSettingsBtn, engineTuningBtn, scanPluginsBtn, busRoutingBtn,
      resetAudioBtn, aboutBtn, stressTestBtn;
  juce::ToggleButton confirmOverwriteToggle{"CONFIRM OVERWRITE ON SAVE"};
  juce::ToggleButton reopenLastSongToggle{"REOPEN LAST SONG ON STARTUP"};
  juce::TextButton closeBtn{"X"};
  juce::TextButton helpBtn{"Help"};

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ConfigModalOverlay)
};
