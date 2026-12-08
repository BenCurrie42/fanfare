/*
  ==============================================================================

   Fanfare - CLAP binary loading

   Shared by the CLAP scanner (PluginFormat) and the hosted instance: loads a
   .clap (DLL on Windows, bundle on macOS), calls clap_entry->init() exactly
   once per loaded binary, and hands out shared ownership so several instances
   of the same file share one module.

   The CLAP interface headers come from free-audio/clap (MIT).

   Fanfare - GPL-3.0-or-later.

  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

#if FANFARE_CLAP_HOSTING

#include <clap/clap.h>
#include <clap/plugin-features.h>

#include <memory>
#include <vector>

namespace FanfareClap
{

//==============================================================================
/** One loaded .clap binary. */
struct Module
{
    juce::String path;
    void* handle = nullptr;
    const clap_plugin_entry_t* entry = nullptr;

    ~Module();

    const clap_plugin_factory_t* getPluginFactory() const;
};

/** Loads (or reuses) a .clap, calling clap_entry->init() and pairing it with
    deinit() when the last reference goes away. Returns nullptr on failure. */
std::shared_ptr<Module> acquireModule (const juce::String& path);

/** Recursively collects .clap files/folders, never descending into a bundle. */
juce::StringArray collectClapFiles (const juce::File& directory, bool recursive, int depth = 0);

/** Descriptor metadata, extracted without instantiating the plug-in. */
struct DescriptorInfo
{
    juce::String id, name, vendor, version, description;
    juce::StringArray features;
    bool isInstrument = false;
};

/** Enumerates the descriptors exposed by a module (one .clap can hold many). */
juce::Array<DescriptorInfo> enumerateDescriptors (const std::shared_ptr<Module>& module);

/** Stable-ish int id for a CLAP plugin id string (used for
    juce::PluginDescription::uniqueId). */
int clapIdToUniqueId (const juce::String& pluginId);

/** nullptr-safe UTF-8 conversion helper. */
juce::String clapString (const char* text);

} // namespace FanfareClap

#endif // FANFARE_CLAP_HOSTING
