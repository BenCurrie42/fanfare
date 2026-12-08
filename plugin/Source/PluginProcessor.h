#pragma once

#include <JuceHeader.h>

#include <atomic>
#include <functional>
#include <limits>
#include <vector>

#include "ParamSpecs.h"
#include "Synth/B3/B3OrganProcessor.h"
#include "Synth/EP/EpPianoProcessor.h"

// Fanfare EP-B3
//
// A thin host wrapper around the two instrument engines that already ship in
// Fanfare: EpPianoProcessor (Rhodes / Wurlitzer) and B3OrganProcessor
// (tonewheels -> scanner -> AO-28 preamp -> Leslie 122 -> master FX).
//
// The engines are used unmodified; this class only supplies what the app's
// RackSlot used to supply: parameter plumbing, MIDI routing, gain, panic and
// state.
class FanfareEPB3AudioProcessor : public juce::AudioProcessor {
public:
  FanfareEPB3AudioProcessor();
  ~FanfareEPB3AudioProcessor() override;

  // --- AudioProcessor -------------------------------------------------------
  void prepareToPlay(double sampleRate, int samplesPerBlock) override;
  void releaseResources() override;
  void reset() override;
  void processBlock(juce::AudioBuffer<float> &, juce::MidiBuffer &) override;

  juce::AudioProcessorEditor *createEditor() override;
  bool hasEditor() const override { return true; }

  const juce::String getName() const override { return "Fanfare EP-B3"; }
  bool acceptsMidi() const override { return true; }
  bool producesMidi() const override { return false; }
  bool isMidiEffect() const override { return false; }
  double getTailLengthSeconds() const override { return 8.0; }

  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override {}
  const juce::String getProgramName(int) override { return {}; }
  void changeProgramName(int, const juce::String &) override {}

  void getStateInformation(juce::MemoryBlock &destData) override;
  void setStateInformation(const void *data, int sizeInBytes) override;

  // --- Used by the editor ---------------------------------------------------
  juce::AudioProcessorValueTreeState &getApvts() { return apvts; }
  EpPianoProcessor &getElectricPiano() { return ep; }
  B3OrganProcessor &getOrgan() { return organ; }

  /** 0 = E-Piano, 1 = Organ. */
  int getActiveInstrument() const {
    return (int) apvts.getRawParameterValue("instrument")->load();
  }

  /** Factory registrations, in catalog order. Load with loadFactoryPreset(). */
  juce::StringArray getFactoryPresetNames(int instrument) const;
  void loadFactoryPreset(int instrument, int factoryIndex);
  juce::String getLoadedPresetName(int instrument) const;

private:
  struct Binding {
    juce::RangedAudioParameter *param = nullptr;
    std::atomic<float> *raw = nullptr;
    const epb3::ParamSpec *spec = nullptr;
    std::function<void(float)> apply;
    float last = std::numeric_limits<float>::quiet_NaN();
  };

  void bindParameters();
  void syncParameters();
  void invalidateParameterCache();
  void switchInstrument(int instrument);
  void pushEngineStateToParameters(int instrument);

  EpPianoProcessor ep;
  B3OrganProcessor organ;
  juce::AudioProcessorValueTreeState apvts;

  std::vector<Binding> bindings;
  int activeInstrument = -1;
  double currentSampleRate = 44100.0;
  int currentBlockSize = 512;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FanfareEPB3AudioProcessor)
};
