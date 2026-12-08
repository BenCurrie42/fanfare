#pragma once

#include <JuceHeader.h>
#include <map>
#include <mutex>
#include <vector>

namespace Fanfare {

//==============================================================================
// PluginQuarantine — Dead-Man's-Pedal crash-on-load detector.
//
// Before instantiating or preparing a third-party plugin, the host acquires a
// ScopedLoadPedal. That writes the plugin's path and display name to a small
// JSON breadcrumb file on disk. When the load finishes cleanly, the pedal
// removes that entry (and deletes the file once no loads are in flight).
//
// If the plugin crashes the process mid-load, the breadcrumb survives on disk.
// On the next startup, consumeCrashedLoadPedals() reads the surviving entries,
// deletes the stale file, and hands them back so FanfareEngine can quarantine
// and disable those plugins in known_plugins.json before any rig loads them.
//==============================================================================
class PluginQuarantine {
public:
    struct CrashedPluginRecord {
        juce::String path;
        juce::String name;
        juce::String reason;
        juce::int64 timestampMs = 0;
    };

    static constexpr const char* kPedalFileName = "loading_plugin_pedal.json";
    static constexpr const char* kReasonCrashedLoading = "Crashed while loading";
    static constexpr const char* kReasonCrashedScanning = "Crashed during scan";
    static constexpr const char* kReasonTimedOutScanning = "Timed out during scan";

    static PluginQuarantine& getInstance() {
        static PluginQuarantine instance;
        return instance;
    }

    // Override storage directory (used by headless selftests so they never
    // touch the user's real %APPDATA%/Fanfare/loading_plugin_pedal.json).
    void setStorageDirectoryForTesting(const juce::File& dir) {
        std::lock_guard<std::mutex> lk(mutex);
        overrideDir = dir;
        activeLoads.clear();
    }

    void clearTestingDirectory() {
        std::lock_guard<std::mutex> lk(mutex);
        overrideDir = juce::File();
        activeLoads.clear();
    }

    juce::File getPedalFile() const {
        std::lock_guard<std::mutex> lk(mutex);
        return getPedalFileLocked();
    }

    // Call once at startup before any plugin loads begin.
    // Returns any plugins that were mid-load when the previous process died,
    // and removes the stale pedal file.
    std::vector<CrashedPluginRecord> consumeCrashedLoadPedals() {
        std::vector<CrashedPluginRecord> crashed;
        std::lock_guard<std::mutex> lk(mutex);
        const juce::File pedalFile = getPedalFileLocked();
        if (!pedalFile.existsAsFile())
            return crashed;

        const juce::var parsed = juce::JSON::parse(pedalFile);
        if (auto* arr = parsed.getArray()) {
            for (const auto& item : *arr) {
                const juce::String p = item.getProperty("path", "").toString().trim();
                if (p.isEmpty())
                    continue;
                CrashedPluginRecord rec;
                rec.path = p;
                rec.name = item.getProperty("name", "").toString().trim();
                rec.reason = item.getProperty("reason", kReasonCrashedLoading).toString().trim();
                if (rec.reason.isEmpty())
                    rec.reason = kReasonCrashedLoading;
                rec.timestampMs = (juce::int64)item.getProperty("timestampMs", (juce::int64)0);
                crashed.push_back(std::move(rec));
            }
        }

        pedalFile.deleteFile();
        return crashed;
    }

    void beginLoad(const juce::String& pluginPath, const juce::String& pluginName) {
        if (pluginPath.trim().isEmpty())
            return;
        std::lock_guard<std::mutex> lk(mutex);
        const juce::String key = normalizeKey(pluginPath);
        auto& entry = activeLoads[key];
        if (entry.refCount == 0) {
            entry.path = pluginPath;
            entry.name = pluginName;
            entry.timestampMs = juce::Time::currentTimeMillis();
        }
        ++entry.refCount;
        flushPedalFileLocked();
    }

    void endLoad(const juce::String& pluginPath) {
        if (pluginPath.trim().isEmpty())
            return;
        std::lock_guard<std::mutex> lk(mutex);
        const juce::String key = normalizeKey(pluginPath);
        auto it = activeLoads.find(key);
        if (it == activeLoads.end())
            return;
        if (--it->second.refCount <= 0)
            activeLoads.erase(it);
        flushPedalFileLocked();
    }

    class ScopedLoadPedal {
    public:
        ScopedLoadPedal(const juce::String& pluginPath, const juce::String& pluginName)
            : path(pluginPath) {
            if (path.trim().isNotEmpty())
                PluginQuarantine::getInstance().beginLoad(path, pluginName);
        }

        ~ScopedLoadPedal() {
            if (path.trim().isNotEmpty())
                PluginQuarantine::getInstance().endLoad(path);
        }

        ScopedLoadPedal(const ScopedLoadPedal&) = delete;
        ScopedLoadPedal& operator=(const ScopedLoadPedal&) = delete;

    private:
        juce::String path;
    };

private:
    struct ActiveEntry {
        juce::String path;
        juce::String name;
        juce::int64 timestampMs = 0;
        int refCount = 0;
    };

    static juce::String normalizeKey(const juce::String& raw) {
        juce::String s = raw.trim().replaceCharacter('\\', '/');
#if JUCE_WINDOWS
        s = s.toLowerCase();
#endif
        return s;
    }

    juce::File getPedalFileLocked() const {
        if (overrideDir != juce::File())
            return overrideDir.getChildFile(kPedalFileName);
        return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
            .getChildFile("Fanfare")
            .getChildFile(kPedalFileName);
    }

    void flushPedalFileLocked() const {
        const juce::File pedalFile = getPedalFileLocked();
        if (activeLoads.empty()) {
            if (pedalFile.existsAsFile())
                pedalFile.deleteFile();
            return;
        }

        if (!pedalFile.getParentDirectory().exists())
            pedalFile.getParentDirectory().createDirectory();

        juce::Array<juce::var> entries;
        for (const auto& kv : activeLoads) {
            auto* obj = new juce::DynamicObject();
            obj->setProperty("path", kv.second.path);
            obj->setProperty("name", kv.second.name);
            obj->setProperty("reason", kReasonCrashedLoading);
            obj->setProperty("timestampMs", kv.second.timestampMs);
            entries.add(juce::var(obj));
        }

        const juce::String payload = juce::JSON::toString(juce::var(entries), true);
        juce::File tmpFile = pedalFile.withFileExtension("tmp");
        if (tmpFile.replaceWithText(payload)) {
            tmpFile.moveFileTo(pedalFile);
        } else {
            pedalFile.replaceWithText(payload);
        }
    }

    mutable std::mutex mutex;
    juce::File overrideDir;
    std::map<juce::String, ActiveEntry> activeLoads;
};

} // namespace Fanfare
