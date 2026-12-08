#pragma once

#include <JuceHeader.h>

#include <functional>
#include <memory>
#include <vector>

#include "EpB3LookAndFeel.h"
#include "PluginProcessor.h"

// ---------------------------------------------------------------------------
// Small widgets
// ---------------------------------------------------------------------------

/** Rotary knob with a caption underneath, bound to one APVTS parameter. */
class Knob : public juce::Component {
public:
  Knob(juce::AudioProcessorValueTreeState &state, const juce::String &paramId,
       const juce::String &caption);

  void paint(juce::Graphics &g) override;
  void resized() override;

private:
  juce::Slider slider;
  juce::String caption;
  std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>
      attachment;
};

/** Vertical fader with a caption underneath, bound to one APVTS parameter. */
class Fader : public juce::Component {
public:
  Fader(juce::AudioProcessorValueTreeState &state, const juce::String &paramId,
        const juce::String &caption);

  void paint(juce::Graphics &g) override;
  void resized() override;

private:
  juce::Slider slider;
  juce::String caption;
  std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>
      attachment;
};

/** Row of mutually exclusive buttons bound to a choice parameter. */
class SegmentedSwitch : public juce::Component {
public:
  SegmentedSwitch(juce::RangedAudioParameter &param, juce::StringArray labels);

  void resized() override;

  /** Called on the message thread whenever the bound parameter changes. */
  std::function<void()> onValueChange;

private:
  void updateFromParameter(float value);

  std::vector<std::unique_ptr<juce::TextButton>> buttons;
  juce::ParameterAttachment attachment;
};

/** Toggle button bound to a bool parameter. */
class LampButton : public juce::Component {
public:
  LampButton(juce::AudioProcessorValueTreeState &state,
             const juce::String &paramId, const juce::String &label);

  void resized() override;

private:
  juce::TextButton button;
  std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>
      attachment;
};

// ---------------------------------------------------------------------------
// Pages
// ---------------------------------------------------------------------------

class EPPage : public juce::Component {
public:
  explicit EPPage(FanfareEPB3AudioProcessor &);
  void paint(juce::Graphics &g) override;
  void resized() override;

private:
  FanfareEPB3AudioProcessor &proc;
  std::unique_ptr<SegmentedSwitch> modelSwitch;
  std::vector<std::unique_ptr<Knob>> knobs;
};

class OrganPage : public juce::Component {
public:
  explicit OrganPage(FanfareEPB3AudioProcessor &);
  void paint(juce::Graphics &g) override;
  void resized() override;

private:
  FanfareEPB3AudioProcessor &proc;
  std::vector<std::unique_ptr<Fader>> drawbars;
  std::vector<std::unique_ptr<Knob>> knobs;
  std::unique_ptr<SegmentedSwitch> leslieSpeed;
  std::unique_ptr<juce::ComboBox> scannerBox;
  std::unique_ptr<juce::ComboBox> cabBox;
  std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>
      scannerAttachment, cabAttachment;
  std::vector<std::unique_ptr<LampButton>> toggles;
};

// ---------------------------------------------------------------------------
// Editor
// ---------------------------------------------------------------------------

class FanfareEPB3AudioProcessorEditor : public juce::AudioProcessorEditor {
public:
  explicit FanfareEPB3AudioProcessorEditor(FanfareEPB3AudioProcessor &);
  ~FanfareEPB3AudioProcessorEditor() override;

  void paint(juce::Graphics &g) override;
  void resized() override;

private:
  void updateInstrumentView();
  void rebuildPresetList();

  FanfareEPB3AudioProcessor &proc;
  EpB3LookAndFeel lookAndFeel;

  std::unique_ptr<SegmentedSwitch> instrumentSwitch;
  juce::ComboBox presetBox;
  juce::Label presetLabel;

  EPPage epPage;
  OrganPage organPage;

  juce::TooltipWindow tooltips{this, 700};
};
