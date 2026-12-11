#pragma once

#include <JuceHeader.h>

namespace Fanfare {

// Corrections applied to the saved audio_settings.xml (a JUCE DEVICESETUP
// element) before AudioDeviceManager opens the device it describes.
struct AudioSettingsXml {
  // A saved input device with no active channels feeds nothing to the engine,
  // but when it is a separate device from the output (CoreAudio lists many USB
  // interfaces, e.g. a Roland FP-30X, as one input and one output device),
  // JUCE joins the two and runs the audio callback only from the input side.
  // If that input never delivers audio, the whole app is silent. With no saved
  // channel list JUCE falls back to the input channel count Fanfare requests
  // when it initialises the device manager, which is zero, so that case has
  // no active channels either.
  static void dropInputDeviceWithoutChannels(juce::XmlElement &xml) {
    if (xml.getStringAttribute("audioInputDeviceName").isEmpty())
      return;
    juce::BigInteger inputChannels;
    inputChannels.parseString(xml.getStringAttribute("audioDeviceInChans", "0"), 2);
    if (inputChannels.isZero())
      xml.removeAttribute("audioInputDeviceName");
  }
};

} // namespace Fanfare
