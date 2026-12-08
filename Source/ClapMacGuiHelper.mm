/*
  ==============================================================================

   Fanfare - macOS CLAP NSView embedder bridge (Objective-C++)

   Fanfare - GPL-3.0-or-later.

  ==============================================================================
*/

#define JUCE_CORE_INCLUDE_OBJC_HELPERS 1
#include "ClapMacGuiHelper.h"

#if FANFARE_CLAP_HOSTING && JUCE_MAC

#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#include <juce_audio_processors/utilities/juce_NSViewComponentWithParent.h>

namespace FanfareClap
{

std::unique_ptr<juce::Component> createMacClapEmbedder (juce::AudioPluginInstance& instance,
                                                        void*& outNSView)
{
    auto embedder = std::make_unique<juce::NSViewComponentWithParent> (instance);
    outNSView = embedder->getView();
    return embedder;
}

} // namespace FanfareClap

#endif // FANFARE_CLAP_HOSTING && JUCE_MAC
