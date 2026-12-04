#pragma once

#include <JuceHeader.h>
#include "FanfareEngine.h"
#include "RigLibrary.h"
#include "RigBuilder.h"
#include "RigSerializer.h"

namespace Fanfare {

class SetlistPreloaderThread : public juce::Thread {
public:
    SetlistPreloaderThread(FanfareEngine* e)
        : juce::Thread("Setlist Preloader"), engine(e) {}

    ~SetlistPreloaderThread() override {
        if (isThreadRunning()) {
            signalThreadShouldExit();
            requestSignal();
            stopThread(5000);
        }
    }

    // (Re)target the preload. Safe to call any time, even while a build is in
    // flight: the in-flight build is invalidated and the latest target wins
    // once the current build finishes. Never restarts a running thread.
    void preloadSetup(const juce::File& file) {
        if (engine == nullptr) return;
        {
            const juce::ScopedLock sl(targetLock);
            cancelFlag.store(true);          // any in-flight build result is now stale
            pendingTarget = file;
            hasPendingTarget = file.existsAsFile();
        }
        isPreloaded = false;
        isPreloadFailed = false;
        requestSignal();
        if (!isThreadRunning())
            startThread(juce::Thread::Priority::normal);
        triggerChangeCallback();
    }

    // Cancel the current/queued preload. Does not kill the worker thread (the
    // destructor does that), so re-preloading later never races a restart.
    void stopPreloading() {
        {
            const juce::ScopedLock sl(targetLock);
            cancelFlag.store(true);
            hasPendingTarget = false;
            pendingTarget = juce::File{};
            setupFile = juce::File{};
        }
        isPreloaded = false;
        isPreloadFailed = false;
        requestSignal();
        triggerChangeCallback();
    }

    void run() override {
        if (engine != nullptr)
            engine->applyBackgroundThreadTuning();
        while (!threadShouldExit()) {
            juce::File target;
            {
                const juce::ScopedLock sl(targetLock);
                if (hasPendingTarget) {
                    target = pendingTarget;
                    setupFile = target;
                    hasPendingTarget = false;
                    cancelFlag.store(false); // fresh build
                }
            }

            if (target == juce::File{}) {
                targetChanged.wait(100); // idle until a new target arrives
                continue;
            }

            if (engine == nullptr) break;

            isBuilding = true;
            triggerChangeCallback();

            engine->clearPreloadedCache();
            if (threadShouldExit() || cancelFlag.load()) { isBuilding = false; continue; }

            auto loaded = RigSerializer::load(target);
            if (threadShouldExit() || cancelFlag.load()) { isBuilding = false; continue; }
            if (!loaded.ok) {
                isPreloadFailed = true;
                isBuilding = false;
                triggerChangeCallback();
                continue;
            }

            bool isFresh = (bool)loaded.rig.getProperty("freshBuild", false);
            if (isFresh) {
                // Setups marked freshBuild require clean-slate isolation (unloading prior plugins
                // before build), so do not preload in the background while the active song plays.
                isBuilding = false;
                triggerChangeCallback();
                continue;
            }

            // Build with isPreload = true so instances are stored in preloadedPlugins
            auto buildResult = RigBuilder::build(*engine, loaded.rig, nullptr, true,
                [this]() { return threadShouldExit() || cancelFlag.load(); });
            if (threadShouldExit() || cancelFlag.load()) { isBuilding = false; continue; }

            if (!buildResult.ok)
                isPreloadFailed = true;
            else
                isPreloaded = true;
            isBuilding = false;
            triggerChangeCallback();
        }
    }

    bool isPreloading() const { return isBuilding.load(); }
    bool getIsPreloaded() const { return isPreloaded; }
    bool getIsPreloadFailed() const { return isPreloadFailed; }
    juce::File getSetupFile() const {
        const juce::ScopedLock sl(targetLock);
        return setupFile;
    }

    std::function<void()> onStateChanged;

private:
    void requestSignal() { targetChanged.signal(); }
    void triggerChangeCallback() {
        if (onStateChanged) {
            juce::WeakReference<SetlistPreloaderThread> safe(this);
            juce::MessageManager::getInstance()->callAsync([safe]() {
                if (safe.get() != nullptr && safe->onStateChanged)
                    safe->onStateChanged();
            });
        }
    }

    FanfareEngine* engine;
    mutable juce::CriticalSection targetLock;
    juce::File pendingTarget;
    bool hasPendingTarget = false;
    juce::File setupFile;
    juce::WaitableEvent targetChanged;
    std::atomic<bool> cancelFlag{false};
    std::atomic<bool> isBuilding{false};
    std::atomic<bool> isPreloaded{false};
    std::atomic<bool> isPreloadFailed{false};

    JUCE_DECLARE_WEAK_REFERENCEABLE(SetlistPreloaderThread)
};

class SetlistManager : public juce::ChangeBroadcaster {
public:
    static SetlistManager& getInstance() {
        static SetlistManager instance;
        return instance;
    }

    void setEngine(FanfareEngine* newEngine) {
        if (preloaderThread)
            preloaderThread->stopPreloading(); // cancel any in-flight build first
        engine = newEngine;
        preloaderThread = std::make_unique<SetlistPreloaderThread>(engine);
        preloaderThread->onStateChanged = [this]() {
            sendChangeMessage();
        };
    }

    bool isPreloading() const {
        return preloaderThread ? preloaderThread->isPreloading() : false;
    }
    bool isPreloaded() const {
        return preloaderThread ? preloaderThread->getIsPreloaded() : false;
    }
    bool isPreloadFailed() const {
        return preloaderThread ? preloaderThread->getIsPreloadFailed() : false;
    }
    juce::String getPreloadSetupName() const {
        return preloaderThread ? preloaderThread->getSetupFile().getFileNameWithoutExtension() : "";
    }

    // Ensure background preloading never races an active rig load, and discard
    // any cached preload if the user is loading a different file than what was
    // preloaded.
    void prepareForRigLoad(const juce::File& targetFile) {
        if (!preloaderThread)
            return;
        const bool exactMatchReady =
            !preloaderThread->isPreloading() &&
            preloaderThread->getIsPreloaded() &&
            targetFile != juce::File{} &&
            preloaderThread->getSetupFile() == targetFile;
        if (!exactMatchReady) {
            preloaderThread->stopPreloading();
            if (engine != nullptr)
                engine->clearPreloadedCache();
        }
    }

    const juce::Array<juce::File>& getSetups() const { return setups; }
    juce::Array<juce::File> getSetupsSnapshot() const {
        const juce::ScopedLock sl(setupsLock);
        return setups;
    }
    int getActiveIndex() const {
        const juce::ScopedLock sl(setupsLock);
        return activeIndex;
    }

    void addSetup(const juce::File& file) {
        if (file.existsAsFile()) {
            {
                const juce::ScopedLock sl(setupsLock);
                setups.add(file);
            }
            sendChangeMessage();
            triggerPreloadOfNext();
        }
    }

    void removeSetup(int index) {
        bool changed = false;
        {
            const juce::ScopedLock sl(setupsLock);
            if (index >= 0 && index < setups.size()) {
                setups.remove(index);
                if (index < activeIndex)
                    --activeIndex;
                if (activeIndex >= setups.size())
                    activeIndex = setups.size() - 1;
                changed = true;
            }
        }
        if (changed) {
            sendChangeMessage();
            triggerPreloadOfNext();
        }
    }

    void clearSetlist() {
        {
            const juce::ScopedLock sl(setupsLock);
            setups.clear();
            activeIndex = -1;
            currentSetlistFile = juce::File{};
        }
        if (engine != nullptr)
            engine->clearPreloadedCache();
        sendChangeMessage();
    }

    void moveSetupUp(int index) {
        bool changed = false;
        {
            const juce::ScopedLock sl(setupsLock);
            if (index > 0 && index < setups.size()) {
                setups.swap(index, index - 1);
                if (activeIndex == index)
                    activeIndex = index - 1;
                else if (activeIndex == index - 1)
                    activeIndex = index;
                changed = true;
            }
        }
        if (changed) {
            sendChangeMessage();
            triggerPreloadOfNext();
        }
    }

    void moveSetupDown(int index) {
        bool changed = false;
        {
            const juce::ScopedLock sl(setupsLock);
            if (index >= 0 && index < setups.size() - 1) {
                setups.swap(index, index + 1);
                if (activeIndex == index)
                    activeIndex = index + 1;
                else if (activeIndex == index + 1)
                    activeIndex = index;
                changed = true;
            }
        }
        if (changed) {
            sendChangeMessage();
            triggerPreloadOfNext();
        }
    }

    void setActiveIndex(int index) {
        bool changed = false;
        {
            const juce::ScopedLock sl(setupsLock);
            if (index >= 0 && index < setups.size()) {
                activeIndex = index;
                changed = true;
            }
        }
        if (changed) {
            sendChangeMessage();
            triggerPreloadOfNext();
        }
    }

    juce::File getActiveFile() const {
        const juce::ScopedLock sl(setupsLock);
        if (activeIndex >= 0 && activeIndex < setups.size())
            return setups[activeIndex];
        return {};
    }

    bool hasNext() const {
        const juce::ScopedLock sl(setupsLock);
        return activeIndex >= 0 && activeIndex < setups.size() - 1;
    }

    bool hasPrev() const {
        const juce::ScopedLock sl(setupsLock);
        return activeIndex > 0 && activeIndex < setups.size();
    }

    juce::File getNextFile() const {
        return getNextPreloadTarget();
    }

    juce::File getPrevFile() const {
        const juce::ScopedLock sl(setupsLock);
        if (activeIndex > 0 && activeIndex < setups.size())
            return setups[activeIndex - 1];
        return {};
    }

    juce::File getNextPreloadTarget() const {
        const juce::ScopedLock sl(setupsLock);
        const int n = setups.size();
        if (n == 0)
            return {};
        if (activeIndex < 0) {
            for (int i = 0; i < n; ++i) {
                if (setups[i].existsAsFile())
                    return setups[i];
            }
            return {};
        }
        // Scan forward (wrapping) for the next slot that has a real setup file,
        // skipping empty slots. Wraps to CORE (slot 0) naturally if needed.
        for (int offset = 1; offset < n; ++offset) {
            const int idx = (activeIndex + offset) % n;
            if (setups[idx].existsAsFile())
                return setups[idx];
        }
        return {};
    }

    void syncTopBarSlots(const juce::StringArray& paths, const juce::File& activeFile) {
        juce::Array<juce::File> nextSetups;
        nextSetups.ensureStorageAllocated(paths.size());
        for (const auto& p : paths)
            nextSetups.add(p.isNotEmpty() ? juce::File(p) : juce::File{});

        bool listChanged = false;
        {
            const juce::ScopedLock sl(setupsLock);
            if (setups.size() != nextSetups.size()) {
                listChanged = true;
            } else {
                for (int i = 0; i < setups.size(); ++i) {
                    if (setups[i] != nextSetups[i]) {
                        listChanged = true;
                        break;
                    }
                }
            }
            if (listChanged)
                setups = std::move(nextSetups);

            int resolvedActive = -1;
            if (activeFile.existsAsFile()) {
                for (int i = 0; i < setups.size(); ++i) {
                    if (setups[i] == activeFile) {
                        resolvedActive = i;
                        break;
                    }
                }
            }
            if (resolvedActive != activeIndex) {
                activeIndex = resolvedActive;
                listChanged = true;
            }
        }
        if (listChanged) {
            sendChangeMessage();
            triggerPreloadOfNext();
        }
    }

    void setSlotSetup(int index, const juce::File& file) {
        if (index < 0) return;
        {
            const juce::ScopedLock sl(setupsLock);
            while (setups.size() <= index) {
                setups.add(juce::File{});
            }
            setups.set(index, file);
        }
        sendChangeMessage();
        triggerPreloadOfNext();
    }

    bool saveSetlist(const juce::File& file) {
        const auto setupsSnap = getSetupsSnapshot();
        const int activeSnap = getActiveIndex();

        juce::DynamicObject::Ptr obj = new juce::DynamicObject();
        juce::Array<juce::var> pathsArr;
        auto songsDir = RigLibrary::getSongsDirectory();
        for (const auto& f : setupsSnap) {
            // Store paths relative to the songs directory so setlists are
            // portable. For in-dir files this is a bare filename; for files
            // elsewhere it is a ../ or absolute path, both resolvable on reload.
            pathsArr.add(f.getRelativePathFrom(songsDir));
        }
        obj->setProperty("setups", pathsArr);
        obj->setProperty("activeIndex", activeSnap);

        file.getParentDirectory().createDirectory();
        // Stage through a temp sibling and rename so a crash mid-save can't
        // leave a truncated setlist (same pattern as RigSerializer::save;
        // moveFileTo uses MOVEFILE_REPLACE_EXISTING on Windows).
        juce::File temp = file.getSiblingFile(
            file.getFileName() + "." + juce::Uuid().toString().substring(0, 8) + ".tmp");
        if (!temp.replaceWithText(juce::JSON::toString(juce::var(obj.get()))))
            return false;
        if (!temp.moveFileTo(file)) {
            temp.deleteFile();
            return false;
        }
        currentSetlistFile = file;
        return true;
    }

    bool loadSetlist(const juce::File& file) {
        if (!file.existsAsFile())
            return false;

        auto parsed = juce::JSON::parse(file);
        if (auto* obj = parsed.getDynamicObject()) {
            {
                const juce::ScopedLock sl(setupsLock);
                setups.clear();
                if (auto* arr = obj->getProperty("setups").getArray()) {
                    for (int i = 0; i < arr->size(); ++i) {
                        juce::String name = arr->getReference(i).toString();
                        juce::File setupFile = RigLibrary::getSongsDirectory().getChildFile(name);
                        if (setupFile.existsAsFile()) {
                            setups.add(setupFile);
                        } else {
                            setups.add(juce::File(name));
                        }
                    }
                }
                activeIndex = obj->getProperty("activeIndex");
                if (activeIndex >= setups.size())
                    activeIndex = setups.size() - 1;
                currentSetlistFile = file;
            }
            sendChangeMessage();
            triggerPreloadOfNext();
            return true;
        }
        return false;
    }

    juce::File getCurrentSetlistFile() const { return currentSetlistFile; }

    void triggerPreloadOfNext() {
        if (engine == nullptr || preloaderThread == nullptr)
            return;

        juce::File nextFile = getNextPreloadTarget();
        if (nextFile.existsAsFile()) {
            preloaderThread->preloadSetup(nextFile);
        } else {
            preloaderThread->stopPreloading();
            engine->clearPreloadedCache();
            sendChangeMessage();
        }
    }

private:
    SetlistManager() {
        preloaderThread = std::make_unique<SetlistPreloaderThread>(nullptr);
        preloaderThread->onStateChanged = [this]() {
            sendChangeMessage();
        };
    }
    ~SetlistManager() override {
        if (preloaderThread)
            preloaderThread->stopPreloading();
    }

    FanfareEngine* engine = nullptr;
    std::unique_ptr<SetlistPreloaderThread> preloaderThread;
    mutable juce::CriticalSection setupsLock;
    juce::Array<juce::File> setups;
    int activeIndex = -1;
    juce::File currentSetlistFile;

    JUCE_DECLARE_NON_COPYABLE(SetlistManager)
};

} // namespace Fanfare
