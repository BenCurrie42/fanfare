/*
  ==============================================================================

   Fanfare - CLAP binary loading (implementation)

   Fanfare - GPL-3.0-or-later.

  ==============================================================================
*/

#include "ClapHostModule.h"

#if FANFARE_CLAP_HOSTING

#if JUCE_WINDOWS
 #include <windows.h>
#else
 #include <dlfcn.h>
 #if JUCE_MAC
  #include <CoreFoundation/CoreFoundation.h>
  #include <cstring>
 #endif
#endif

namespace FanfareClap
{

namespace
{
void closeLibrary (void* handle)
{
   #if JUCE_WINDOWS
    ::FreeLibrary ((HMODULE) handle);
   #else
    ::dlclose (handle);
   #endif
}
} // namespace

//==============================================================================
Module::~Module()
{
    if (entry != nullptr && entry->deinit != nullptr)
        entry->deinit();

    if (handle != nullptr)
    {
        closeLibrary (handle);
        handle = nullptr;
    }
}

const clap_plugin_factory_t* Module::getPluginFactory() const
{
    if (entry == nullptr || entry->get_factory == nullptr)
        return nullptr;

    const auto* factory = entry->get_factory (CLAP_PLUGIN_FACTORY_ID);

    if (factory == nullptr)
        return nullptr;

    return static_cast<const clap_plugin_factory_t*> (factory);
}

//==============================================================================
namespace
{
struct ModuleCache
{
    juce::CriticalSection lock;
    std::vector<std::pair<juce::String, std::weak_ptr<Module>>> entries;

    std::shared_ptr<Module> acquire (const juce::String& path)
    {
        const juce::ScopedLock sl (lock);

        for (auto it = entries.begin(); it != entries.end();)
        {
            if (it->second.expired())
                it = entries.erase (it);
            else if (it->first == path)
                return it->second.lock();
            else
                ++it;
        }

        auto loaded = std::make_shared<Module>();
        loaded->path = path;

       #if JUCE_WINDOWS
        loaded->handle = (void*) ::LoadLibraryExW (path.toWideCharPointer(), nullptr, 0);

        if (loaded->handle != nullptr)
            loaded->entry = (const clap_plugin_entry_t*) ::GetProcAddress ((HMODULE) loaded->handle,
                                                                           "clap_entry");
       #elif JUCE_MAC
        juce::String dlopenPath = path;
        if (juce::File (path).isDirectory())
        {
            const auto utf8 = path.toRawUTF8();
            if (auto* bundleUrl = CFURLCreateFromFileSystemRepresentation (
                    kCFAllocatorDefault,
                    reinterpret_cast<const UInt8*> (utf8),
                    (CFIndex) std::strlen (utf8),
                    true))
            {
                if (auto* bundle = CFBundleCreate (kCFAllocatorDefault, bundleUrl))
                {
                    if (auto* execUrl = CFBundleCopyExecutableURL (bundle))
                    {
                        char execBuf[4096] = {};
                        if (CFURLGetFileSystemRepresentation (execUrl, true,
                                                              reinterpret_cast<UInt8*> (execBuf),
                                                              (CFIndex) sizeof (execBuf)))
                            dlopenPath = juce::String::fromUTF8 (execBuf);
                        CFRelease (execUrl);
                    }
                    CFRelease (bundle);
                }
                CFRelease (bundleUrl);
            }
        }

        loaded->handle = ::dlopen (dlopenPath.toRawUTF8(), RTLD_LOCAL | RTLD_NOW);

        if (loaded->handle != nullptr)
            loaded->entry = (const clap_plugin_entry_t*) ::dlsym (loaded->handle, "clap_entry");
       #else
        loaded->handle = ::dlopen (path.toRawUTF8(), RTLD_LOCAL | RTLD_NOW);

        if (loaded->handle != nullptr)
            loaded->entry = (const clap_plugin_entry_t*) ::dlsym (loaded->handle, "clap_entry");
       #endif

        if (loaded->handle == nullptr || loaded->entry == nullptr)
            return nullptr;

        if (! clap_version_is_compatible (loaded->entry->clap_version)
            || loaded->entry->init == nullptr
            || loaded->entry->get_factory == nullptr)
        {
            loaded->entry = nullptr;
            closeLibrary (loaded->handle);
            loaded->handle = nullptr;
            return nullptr;
        }

        if (! loaded->entry->init (path.toRawUTF8()))
        {
            loaded->entry = nullptr;
            closeLibrary (loaded->handle);
            loaded->handle = nullptr;
            return nullptr;
        }

        if (loaded->getPluginFactory() == nullptr)
            return nullptr;

        entries.emplace_back (path, loaded);
        return loaded;
    }
};

ModuleCache& getModuleCache()
{
    static ModuleCache cache;
    return cache;
}
} // namespace

std::shared_ptr<Module> acquireModule (const juce::String& path)
{
    return getModuleCache().acquire (path);
}

//==============================================================================
juce::StringArray collectClapFiles (const juce::File& directory, bool recursive, int depth)
{
    juce::StringArray results;

    if (! directory.isDirectory() || depth > 16)
        return results;

    for (const auto& entry : juce::RangedDirectoryIterator (directory, false, "*",
                                                            juce::File::findFilesAndDirectories))
    {
        const auto file = entry.getFile();
        const auto name = file.getFileName();
        const bool looksLikeClap = name.endsWithIgnoreCase (".clap");

        if (looksLikeClap && (file.isDirectory() || file.existsAsFile()))
        {
            results.add (file.getFullPathName());
            continue; // never descend into a .clap bundle
        }

        if (recursive && file.isDirectory() && ! name.endsWithIgnoreCase (".app"))
            results.addArray (collectClapFiles (file, true, depth + 1));
    }

    return results;
}

//==============================================================================
juce::String clapString (const char* text)
{
    return text != nullptr ? juce::String::fromUTF8 (text) : juce::String();
}

int clapIdToUniqueId (const juce::String& pluginId)
{
    auto id = (int) pluginId.hashCode();

    if (id == 0)
        id = 1;

    return id;
}

juce::Array<DescriptorInfo> enumerateDescriptors (const std::shared_ptr<Module>& module)
{
    juce::Array<DescriptorInfo> results;

    if (module == nullptr)
        return results;

    const auto* factory = module->getPluginFactory();

    if (factory == nullptr || factory->get_plugin_count == nullptr
        || factory->get_plugin_descriptor == nullptr)
        return results;

    const auto count = factory->get_plugin_count (factory);

    for (uint32_t i = 0; i < count; ++i)
    {
        const auto* descriptor = factory->get_plugin_descriptor (factory, i);

        if (descriptor == nullptr || descriptor->id == nullptr || descriptor->name == nullptr)
            continue;

        DescriptorInfo info;
        info.id = clapString (descriptor->id);
        info.name = clapString (descriptor->name);
        info.vendor = clapString (descriptor->vendor);
        info.version = clapString (descriptor->version);
        info.description = clapString (descriptor->description);

        for (const char* const* feature = descriptor->features;
             feature != nullptr && *feature != nullptr; ++feature)
        {
            const juce::String text (*feature);
            info.features.add (text);

            if (text == CLAP_PLUGIN_FEATURE_INSTRUMENT || text == CLAP_PLUGIN_FEATURE_SYNTHESIZER)
                info.isInstrument = true;
        }

        results.add (info);
    }

    return results;
}

} // namespace FanfareClap

#endif // FANFARE_CLAP_HOSTING
