/*
  ==============================================================================

   Fanfare - macOS CLAP NSView embedder bridge (Objective-C++)

   Fanfare - GPL-3.0-or-later.

  ==============================================================================
*/

#include "ClapMacGuiHelper.h"

#if FANFARE_CLAP_HOSTING && JUCE_MAC

#import <Cocoa/Cocoa.h>

namespace FanfareClap
{

std::unique_ptr<juce::Component> createMacClapEmbedder (juce::AudioPluginInstance& instance,
                                                        void*& outNSView)
{
    juce::ignoreUnused (instance);
    auto embedder = std::make_unique<juce::NSViewComponent>();
    auto* view = [[[NSView alloc] initWithFrame: NSMakeRect (0, 0, 1, 1)] autorelease];
    embedder->setView (view);
    outNSView = view;
    return embedder;
}

} // namespace FanfareClap

#endif // FANFARE_CLAP_HOSTING && JUCE_MAC
