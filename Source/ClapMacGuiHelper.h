/*
  ==============================================================================

   Fanfare - macOS CLAP NSView embedder bridge

   Isolates Objective-C++ (juce_NSViewComponentWithParent.h) in a .mm
   translation unit so ClapPluginInstance*.cpp stay pure C++ on macOS.

   Fanfare - GPL-3.0-or-later.

  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

#if FANFARE_CLAP_HOSTING && JUCE_MAC

#include <memory>

namespace FanfareClap
{

/** Creates an NSView-backed host component for embedding a CLAP Cocoa GUI.
    On success, outNSView receives the underlying NSView* to pass in clap_window_t::cocoa. */
std::unique_ptr<juce::Component> createMacClapEmbedder (juce::AudioPluginInstance& instance,
                                                        void*& outNSView);

} // namespace FanfareClap

#endif // FANFARE_CLAP_HOSTING && JUCE_MAC
