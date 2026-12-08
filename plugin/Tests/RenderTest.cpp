// Headless smoke test for Fanfare EP-B3.
//
// Drives the real AudioProcessor offline with MIDI and asserts that both
// engines actually produce sound, that nothing goes non-finite, and that state
// round-trips. Run it after touching the DSP headers: it catches the class of
// silent breakage that a UI-only check would miss.

#include <JuceHeader.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "PluginProcessor.h"

namespace {

struct Stats {
  float peak = 0.0f;
  double rms = 0.0;
  int nonFinite = 0;
};

Stats render(FanfareEPB3AudioProcessor &proc, int note, int blocks,
             int blockSize) {
  Stats stats;
  juce::AudioBuffer<float> buffer(2, blockSize);
  juce::MidiBuffer midi;
  midi.addEvent(juce::MidiMessage::noteOn(1, note, 0.85f), 0);

  double energy = 0.0;
  long long count = 0;

  for (int block = 0; block < blocks; ++block) {
    buffer.clear();
    proc.processBlock(buffer, midi);
    midi.clear();

    for (int ch = 0; ch < buffer.getNumChannels(); ++ch) {
      const float *data = buffer.getReadPointer(ch);
      for (int i = 0; i < blockSize; ++i) {
        const float v = data[i];
        if (!std::isfinite(v))
          ++stats.nonFinite;
        stats.peak = std::max(stats.peak, std::abs(v));
        energy += (double) v * (double) v;
        ++count;
      }
    }
  }

  stats.rms = count > 0 ? std::sqrt(energy / (double) count) : 0.0;
  return stats;
}

void selectInstrument(FanfareEPB3AudioProcessor &proc, int instrument) {
  auto *param = proc.getApvts().getParameter("instrument");
  param->setValueNotifyingHost(instrument == 0 ? 0.0f : 1.0f);
}

}  // namespace

int main() {
  juce::ScopedJuceInitialiser_GUI juceInit;

  int failures = 0;
  auto check = [&failures](bool ok, const char *what) {
    std::printf("  [%s] %s\n", ok ? "pass" : "FAIL", what);
    if (!ok)
      ++failures;
  };

  constexpr double sampleRate = 48000.0;
  constexpr int blockSize = 512;

  FanfareEPB3AudioProcessor proc;
  proc.setRateAndBufferSizeDetails(sampleRate, blockSize);
  proc.prepareToPlay(sampleRate, blockSize);

  std::printf("Fanfare EP-B3 render test @ %.0f Hz\n", sampleRate);

  // --- Default instrument: electric piano ---
  selectInstrument(proc, 0);
  proc.prepareToPlay(sampleRate, blockSize);
  const auto ep = render(proc, 60, 40, blockSize);
  std::printf("  E-Piano: peak %.4f rms %.4f\n", ep.peak, ep.rms);
  check(ep.peak > 0.01f, "electric piano produces audio");
  check(ep.nonFinite == 0, "electric piano output is finite");

  // --- Organ ---
  selectInstrument(proc, 1);
  proc.prepareToPlay(sampleRate, blockSize);
  const auto organ = render(proc, 36, 40, blockSize);
  std::printf("  Organ:   peak %.4f rms %.4f\n", organ.peak, organ.rms);
  check(organ.peak > 0.01f, "organ produces audio");
  check(organ.nonFinite == 0, "organ output is finite");

  // --- Organ idle noise floor ---
  // The tonewheel model includes generator leakage, so the organ is never
  // digital-silent. Measure that floor so the switching test below compares
  // against it instead of against zero.
  float organIdle = 0.0f;
  {
    selectInstrument(proc, 1);
    proc.reset();
    juce::AudioBuffer<float> buffer(2, blockSize);
    juce::MidiBuffer midi;
    for (int block = 0; block < 100; ++block) {
      buffer.clear();
      proc.processBlock(buffer, midi);
      if (block >= 80)
        organIdle = std::max(organIdle, buffer.getMagnitude(0, blockSize));
    }
    std::printf("  organ idle peak %.5f (leakage floor)\n", organIdle);
    check(organIdle < 0.05f, "organ idle floor stays low");
  }

  // --- Instrument switch must kill notes, not leave them ringing ---
  selectInstrument(proc, 0);
  proc.reset();
  {
    juce::AudioBuffer<float> buffer(2, blockSize);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 72, 0.9f), 0);
    buffer.clear();
    proc.processBlock(buffer, midi);
    selectInstrument(proc, 1);
    midi.clear();
    buffer.clear();
    proc.processBlock(buffer, midi);
    // Now silence from the organ: no notes were struck for it.
    float tail = 0.0f;
    for (int block = 0; block < 34; ++block) {
      buffer.clear();
      proc.processBlock(buffer, midi);
      if (block > 20)
        tail = std::max(tail, buffer.getMagnitude(0, blockSize));
    }
    std::printf("  switched tail peak %.5f\n", tail);
    check(tail < organIdle * 1.5f + 0.01f,
          "held E-Piano note does not bleed into the organ");
  }

  // --- State round-trip ---
  {
    auto *tone = proc.getApvts().getParameter("ep_tone");
    tone->setValueNotifyingHost(0.123f);

    juce::MemoryBlock state;
    proc.getStateInformation(state);

    tone->setValueNotifyingHost(0.900f);
    proc.setStateInformation(state.getData(), (int) state.getSize());

    const float restored =
        proc.getApvts().getRawParameterValue("ep_tone")->load();
    std::printf("  state round-trip tone %.4f\n", restored);
    check(std::abs(restored - 0.123f) < 0.002f, "state round-trip");
  }

  // --- Factory preset recall reaches host parameters ---
  {
    proc.loadFactoryPreset(0, 4);  // "Leslie Lounge"
    const float leslie =
        proc.getApvts().getRawParameterValue("ep_leslie")->load();
    std::printf("  preset 'Leslie Lounge' ep_leslie %.3f\n", leslie);
    check(leslie > 0.5f, "factory preset pushes values into parameters");
  }

  // --- Editor can be created, laid out and painted ---
  {
    std::unique_ptr<juce::AudioProcessorEditor> editor(
        proc.createEditorIfNeeded());
    check(editor != nullptr, "editor instantiates");
    if (editor != nullptr) {
      editor->setSize(1060, 560);
      juce::Image canvas(juce::Image::ARGB, editor->getWidth(),
                         editor->getHeight(), true);
      juce::Graphics g(canvas);
      editor->paintEntireComponent(g, true);
      check(editor->getWidth() == 1060 && editor->getHeight() == 560,
            "editor lays out at its design size");
    }
  }

  std::printf("%s (%d failure%s)\n", failures == 0 ? "PASSED" : "FAILED",
              failures, failures == 1 ? "" : "s");
  return failures == 0 ? 0 : 1;
}
