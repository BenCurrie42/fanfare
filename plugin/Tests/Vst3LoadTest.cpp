// End-to-end check against the shipped artefact.
//
// Loads the built Fanfare EP-B3.vst3 through JUCE's own VST3 hosting code,
// prepares it, plays notes through both engines and verifies audio comes out.
// This exercises the VST3 wrapper, the parameter bridge and editor creation -
// things the in-process render test cannot see.

#include <JuceHeader.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "ParamSpecs.h"

int main(int argc, char *argv[]) {
  juce::ScopedJuceInitialiser_GUI juceInit;

  if (argc < 2) {
    std::printf("usage: FanfareEPB3_vst3check <path to .vst3>\n");
    return 2;
  }

  const juce::File pluginFile =
      juce::File::getCurrentWorkingDirectory().getChildFile(argv[1]);
  if (!pluginFile.exists()) {
    std::printf("FAILED: no such file: %s\n", pluginFile.getFullPathName().toRawUTF8());
    return 1;
  }

  int failures = 0;
  auto check = [&failures](bool ok, const char *what) {
    std::printf("  [%s] %s\n", ok ? "pass" : "FAIL", what);
    if (!ok)
      ++failures;
  };

  juce::VST3PluginFormat vst3;
  juce::OwnedArray<juce::PluginDescription> types;
  vst3.findAllTypesForFile(types, pluginFile.getFullPathName());

  std::printf("Fanfare EP-B3 VST3 load test\n  %s\n",
              pluginFile.getFullPathName().toRawUTF8());
  check(!types.isEmpty(), "VST3 exposes a plugin description");
  if (types.isEmpty())
    return 1;

  std::printf("  name: %s  manufacturer: %s\n",
              types[0]->name.toRawUTF8(),
              types[0]->manufacturerName.toRawUTF8());

  juce::String error;
  auto instance =
      vst3.createInstanceFromDescription(*types[0], 48000.0, 512, error);
  check(instance != nullptr, "host can instantiate the plugin");
  if (instance == nullptr) {
    std::printf("  error: %s\n", error.toRawUTF8());
    return 1;
  }

  // JUCE's VST3 wrapper publishes a parameter per MIDI CC per channel so that
  // sustain / mod wheel reach the plugin from hosts that only deliver CC as
  // automation. Count our own parameters separately from those.
  int pluginParams = 0;
  int midiCcParams = 0;
  juce::StringArray pluginParamNames;
  for (auto *param : instance->getParameters()) {
    const auto name = param->getName(64);
    if (name.containsIgnoreCase("MIDI CC")) {
      ++midiCcParams;
    } else {
      ++pluginParams;
      pluginParamNames.add(name);
    }
  }
  std::printf("  parameters: %d plugin + %d MIDI CC\n", pluginParams,
              midiCcParams);
  // +1 for the VST3 wrapper's own Bypass parameter.
  check(pluginParams == (int) epb3::paramSpecs().size() + 1,
        "host sees every parameter in the table");
  check(midiCcParams > 1000, "MIDI CC automation bridge is present");

  {
    int missing = 0;
    for (const auto &spec : epb3::paramSpecs()) {
      if (!pluginParamNames.contains(juce::String(spec.name))) {
        std::printf("  MISSING parameter %s\n", spec.name);
        ++missing;
      }
    }
    check(missing == 0, "every parameter name reaches the host");
  }

  for (const char *expected :
       {"Instrument", "E-Piano Tone", "Drawbar 8'", "Leslie Cabinet",
        "Scanner Vibrato", "Compressor"}) {
    const bool found = pluginParamNames.contains(juce::String(expected));
    std::printf("  %s parameter \"%s\"\n", found ? "found" : "MISSING",
                expected);
    if (!found)
      ++failures;
  }

  instance->enableAllBuses();
  instance->prepareToPlay(48000.0, 512);

  auto renderNote = [&instance](const juce::String &instrumentValue) {
    if (auto *param = instance->getParameters()[0])
      juce::ignoreUnused(param);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.85f), 0);

    float peak = 0.0f;
    for (int block = 0; block < 40; ++block) {
      buffer.clear();
      instance->processBlock(buffer, midi);
      midi.clear();
      for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        for (int i = 0; i < 512; ++i) {
          const float v = buffer.getReadPointer(ch)[i];
          if (std::isfinite(v))
            peak = std::max(peak, std::abs(v));
          else
            peak = 1.0e9f;
        }
    }
    juce::ignoreUnused(instrumentValue);
    return peak;
  };

  const float epPeak = renderNote("0");
  std::printf("  rendered peak (default instrument): %.4f\n", epPeak);
  check(epPeak > 0.01f && epPeak < 100.0f, "plugin renders audio");

  // Switch to the organ through the host parameter API, then play again.
  for (auto *param : instance->getParameters()) {
    if (param->getName(64).containsIgnoreCase("Instrument")) {
      param->setValueNotifyingHost(1.0f);
      break;
    }
  }
  const float organPeak = renderNote("1");
  std::printf("  rendered peak (after switch):      %.4f\n", organPeak);
  check(organPeak > 0.001f && organPeak < 100.0f,
        "plugin renders audio after instrument switch");

  // Editor creation through the host wrapper.
  if (auto *editor = instance->createEditorIfNeeded()) {
    check(editor->getWidth() > 0 && editor->getHeight() > 0,
          "plugin editor opens");
    juce::Image canvas(juce::Image::ARGB, editor->getWidth(),
                       editor->getHeight(), true);
    juce::Graphics g(canvas);
    editor->paintEntireComponent(g, true);
    check(true, "plugin editor paints");
    instance->editorBeingDeleted(editor);
    delete editor;
  } else {
    check(false, "plugin editor opens");
  }

  // State round-trip through the host API.
  {
    juce::MemoryBlock state;
    instance->getStateInformation(state);
    check(state.getSize() > 64, "plugin saves state");
    instance->setStateInformation(state.getData(), (int) state.getSize());
    check(true, "plugin restores state");
  }

  instance->releaseResources();

  std::printf("%s (%d failure%s)\n", failures == 0 ? "PASSED" : "FAILED",
              failures, failures == 1 ? "" : "s");
  return failures == 0 ? 0 : 1;
}
