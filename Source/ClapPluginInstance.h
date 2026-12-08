/*
  ==============================================================================

   Fanfare - CLAP plug-in instance

   A juce::AudioPluginInstance that drives a clap_plugin_t: audio ports, note
   ports, parameters, state, GUI and the threading contract.

   Fanfare - GPL-3.0-or-later.

  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

#if FANFARE_CLAP_HOSTING

#include "ClapHostModule.h"

#include <memory>

namespace FanfareClap
{

class PluginInstance;

/** Creates a live instance of one plug-in inside a .clap binary.
    Returns nullptr and fills errorMessage on failure. */
std::unique_ptr<juce::AudioPluginInstance> createClapInstance (const juce::String& filePath,
                                                              const juce::String& pluginId,
                                                              double sampleRate,
                                                              int blockSize,
                                                              juce::String& errorMessage);

} // namespace FanfareClap

#endif // FANFARE_CLAP_HOSTING
