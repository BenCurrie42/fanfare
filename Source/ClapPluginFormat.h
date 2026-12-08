/*
  ==============================================================================

   Fanfare - CLAP plug-in hosting

   FanfareClap::PluginFormat is a juce::AudioPluginFormat that hosts CLAP
   ("CLever Audio Plug-in") binaries, and FanfareClap::PluginInstance is the
   matching juce::AudioPluginInstance. Both are registered on
   FanfareEngine::formatManager exactly like the JUCE built-in VST3 / LV2 / AU
   formats, so rack slots, MIDI learn, parameter mapping, the plugin manager and
   the rig serializer all work with CLAP plugins without special cases.

   The CLAP interface headers are taken from free-audio/clap (MIT) and fetched
   at configure time by CMake into FANFARE_CLAP_INCLUDE_DIR.

   Hosting support implemented here:
     - discovery: dlopen/bundle load, clap_entry init/deinit, plugin factory
       enumeration (several plugins per binary), "<path>#<pluginId>" identifiers
     - audio: clap.audio-ports, in-place where the plug-in allows it
     - notes: clap.note-ports, MIDI dialect (clap_event_midi) or CLAP dialect
       (clap_event_note) depending on what the plug-in advertises
     - params: clap.params exposed as juce::HostedAudioProcessorParameter, so
       Fanfare's MIDI learn / parameter mapping picks them up
     - state: clap.state into the base64 blob used by RigSerializer
     - GUI: clap.gui embedded via juce::HWNDComponent / juce::NSViewComponent
     - threading: [main-thread] work is bounced to the JUCE message thread via
       request_callback / AsyncUpdater, and clap.thread-check reports honestly

   Fanfare - GPL-3.0-or-later.

  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

#if FANFARE_CLAP_HOSTING

namespace FanfareClap
{

class PluginInstance;

//==============================================================================
/** juce::AudioPluginFormat implementation for CLAP binaries. */
class PluginFormat final : public juce::AudioPluginFormat
{
public:
    PluginFormat() = default;
    ~PluginFormat() override = default;

    juce::String getName() const override { return "CLAP"; }

    void findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>& results,
                              const juce::String& fileOrIdentifier) override;

    bool fileMightContainThisPluginType (const juce::String& fileOrIdentifier) override;

    juce::String getNameOfPluginFromIdentifier (const juce::String& fileOrIdentifier) override;

    bool pluginNeedsRescanning (const juce::PluginDescription& description) override;

    bool doesPluginStillExist (const juce::PluginDescription& description) override;

    bool canScanForPlugins() const override { return true; }

    bool isTrivialToScan() const override { return false; }

    juce::StringArray searchPathsForPlugins (const juce::FileSearchPath& directoriesToSearch,
                                             bool recursive,
                                             bool allowPluginsWhichRequireAsynchronousInstantiation) override;

    juce::FileSearchPath getDefaultLocationsToSearch() override;

    bool requiresUnblockedMessageThreadDuringCreation (const juce::PluginDescription&) const override
    {
        return false;
    }

protected:
    void createPluginInstance (const juce::PluginDescription& description,
                               double initialSampleRate,
                               int initialBufferSize,
                               PluginCreationCallback callback) override;
};

} // namespace FanfareClap

#endif // FANFARE_CLAP_HOSTING
