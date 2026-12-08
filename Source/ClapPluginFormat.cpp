/*
  ==============================================================================

   Fanfare - CLAP plugin format (discovery + instantiation)

   Identifiers use the "<path>#<clap plugin id>" form so several plugins inside
   one .clap binary stay distinguishable, mirroring how VST2 shell binaries are
   addressed.

   Fanfare - GPL-3.0-or-later.

  ==============================================================================
*/

#include "ClapPluginFormat.h"

#if FANFARE_CLAP_HOSTING

#include "ClapHostModule.h"
#include "ClapPluginInstance.h"
#include "FanfareConstants.h"

namespace FanfareClap
{

namespace
{
/** Splits "<path>#<id>" without touching the file system. */
void splitIdentifier (const juce::String& identifier, juce::String& path, juce::String& pluginId)
{
    const auto parts = FanfareConstants::splitPluginIdentifier (identifier);
    path = parts.file;
    pluginId = parts.id;
}
} // namespace

//==============================================================================
void PluginFormat::findAllTypesForFile (juce::OwnedArray<juce::PluginDescription>& results,
                                        const juce::String& fileOrIdentifier)
{
    juce::String path, requestedId;
    splitIdentifier (fileOrIdentifier, path, requestedId);

    const juce::File file (path);

    if (path.isEmpty() || ! file.exists())
        return;

    auto module = acquireModule (file.getFullPathName());

    if (module == nullptr)
        return;

    const auto descriptors = enumerateDescriptors (module);

    for (const auto& info : descriptors)
    {
        if (requestedId.isNotEmpty() && requestedId != info.id)
            continue;

        juce::String error;
        auto instance = createClapInstance (file.getFullPathName(), info.id, 44100.0, 512, error);

        juce::PluginDescription description;
        description.pluginFormatName = "CLAP";
        description.fileOrIdentifier = file.getFullPathName() + "#" + info.id;
        description.name = info.name.isNotEmpty() ? info.name : info.id;
        description.descriptiveName = description.name;
        description.manufacturerName = info.vendor;
        description.version = info.version;
        description.uniqueId = clapIdToUniqueId (info.id);
        description.deprecatedUid = description.uniqueId;
        description.isInstrument = info.isInstrument;
        description.category = info.isInstrument ? "Instrument" : "Fx";
        description.lastFileModTime = file.getLastModificationTime();
        description.lastInfoUpdateTime = juce::Time::getCurrentTime();

        if (instance != nullptr)
            instance->fillInPluginDescription (description);

        results.add (new juce::PluginDescription (description));
    }
}

bool PluginFormat::fileMightContainThisPluginType (const juce::String& fileOrIdentifier)
{
    return FanfareConstants::isClapPluginFile (fileOrIdentifier);
}

juce::String PluginFormat::getNameOfPluginFromIdentifier (const juce::String& fileOrIdentifier)
{
    juce::String path, pluginId;
    splitIdentifier (fileOrIdentifier, path, pluginId);

    if (pluginId.isEmpty())
        return juce::File (path).getFileNameWithoutExtension();

    return pluginId.fromLastOccurrenceOf (".", false, false).isNotEmpty()
               ? pluginId.fromLastOccurrenceOf (".", false, false)
               : pluginId;
}

bool PluginFormat::pluginNeedsRescanning (const juce::PluginDescription& description)
{
    const juce::String path = FanfareConstants::pluginFileFromIdentifier (description.fileOrIdentifier);

    if (path.isEmpty())
        return false;

    const juce::File file (path);

    if (! file.exists())
        return false;

    return description.lastFileModTime != file.getLastModificationTime();
}

bool PluginFormat::doesPluginStillExist (const juce::PluginDescription& description)
{
    return FanfareConstants::pluginExistsOnDisk (description.fileOrIdentifier);
}

juce::StringArray PluginFormat::searchPathsForPlugins (
    const juce::FileSearchPath& directoriesToSearch,
    bool recursive,
    bool allowPluginsWhichRequireAsynchronousInstantiation)
{
    juce::ignoreUnused (allowPluginsWhichRequireAsynchronousInstantiation);

    juce::StringArray identifiers;

    for (int i = 0; i < directoriesToSearch.getNumPaths(); ++i)
    {
        const juce::File directory (directoriesToSearch[i]);

        if (! directory.isDirectory())
            continue;

        for (const auto& filePath : collectClapFiles (directory, recursive))
        {
            juce::OwnedArray<juce::PluginDescription> descriptions;
            findAllTypesForFile (descriptions, filePath);

            for (const auto* description : descriptions)
                identifiers.addIfNotAlreadyThere (description->fileOrIdentifier);
        }
    }

    return identifiers;
}

juce::FileSearchPath PluginFormat::getDefaultLocationsToSearch()
{
    juce::FileSearchPath path;

    for (const auto& directory : FanfareConstants::getClapSearchDirectories())
        path.addIfNotAlreadyThere (directory);

    return path;
}

void PluginFormat::createPluginInstance (const juce::PluginDescription& description,
                                         double initialSampleRate,
                                         int initialBufferSize,
                                         PluginCreationCallback callback)
{
    juce::String path, pluginId;
    splitIdentifier (description.fileOrIdentifier, path, pluginId);

    if (pluginId.isEmpty())
    {
        // A bare path was stored (older rig / hand-written entry): take the
        // first plugin in the binary.
        auto module = acquireModule (path);
        const auto descriptors = enumerateDescriptors (module);

        if (! descriptors.isEmpty())
            pluginId = descriptors.getFirst().id;
    }

    if (path.isEmpty() || pluginId.isEmpty())
    {
        callback (nullptr, "CLAP plugin identifier is incomplete: " + description.fileOrIdentifier);
        return;
    }

    juce::String error;
    auto instance = createClapInstance (path, pluginId, initialSampleRate, initialBufferSize, error);

    callback (std::move (instance), error);
}

} // namespace FanfareClap

#endif // FANFARE_CLAP_HOSTING
