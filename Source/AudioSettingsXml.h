#pragma once

#include <JuceHeader.h>

namespace Fanfare {

// Corrections applied to the saved audio_settings.xml (a JUCE DEVICESETUP
// element) before AudioDeviceManager opens the device it describes.
struct AudioSettingsXml {
  // CoreAudio lists many USB interfaces (e.g. a Roland FP-30X) as separate
  // input and output devices. When both are selected, JUCE joins them and runs
  // the audio callback only from the input side, so an input that never
  // delivers audio silences the whole app. An input with no active channels
  // feeds nothing to the engine, so dropping it loses nothing. With no saved
  // channel list JUCE falls back to the input channel count Fanfare requests
  // when it initialises the device manager, which is zero, so that case has
  // no active channels either. Other device types open a single device and
  // are left alone.
  static void dropInputDeviceWithoutChannels(juce::XmlElement &xml) {
    if (xml.getStringAttribute("deviceType") != "CoreAudio" ||
        xml.getStringAttribute("audioInputDeviceName").isEmpty())
      return;
    juce::BigInteger inputChannels;
    inputChannels.parseString(xml.getStringAttribute("audioDeviceInChans", "0"), 2);
    if (inputChannels.isZero())
      xml.removeAttribute("audioInputDeviceName");
  }
};

} // namespace Fanfare
