#pragma once
#include <JuceHeader.h>
#include "FanfareConstants.h"
#include <array>
#include <atomic>
#include <optional>

struct SetupMidiTrigger {
    bool isProgramChange = true;
    int number = -1; // CC number or PC number
    int channel = 0; // 0 = omni
    bool followCcValue = false; // Click binding only
    
    juce::String toString() const {
        if (number == -1) return "";
        return (isProgramChange ? "PC " : "CC ") + juce::String(number);
    }
};

class SetupMidiTriggers {
public:
    static constexpr const char* kClickToggleKey = "__fanfare_click_toggle__";
    static constexpr const char* kPdfNextPageKey = "__fanfare_pdf_next_page__";
    static constexpr const char* kPdfPrevPageKey = "__fanfare_pdf_prev_page__";
    static constexpr int kCcPressValue = 64;
    static constexpr int kCcReleaseValue = 48;
    enum class CcEdge { none, press, release };

    enum class BackingAction { playPause, fadeStop };
    struct BackingTrigger {
        int slotIndex;
        BackingAction action;
    };

    static juce::String backingTriggerKey(int slotIndex, BackingAction action) {
        return juce::String(action == BackingAction::playPause ? kBackingPlayPausePrefix
                                                              : kBackingFadeStopPrefix) + juce::String(slotIndex);
    }

    static std::optional<BackingTrigger> parseBackingTrigger(const juce::String& key) {
        for (auto action : {BackingAction::playPause, BackingAction::fadeStop}) {
            const juce::String prefix = action == BackingAction::playPause ? kBackingPlayPausePrefix
                                                                          : kBackingFadeStopPrefix;
            if (!key.startsWith(prefix))
                continue;
            const auto suffix = key.substring(prefix.length());
            const auto slotIndex = suffix.getIntValue();
            // Slot 0 is reserved for Monitor In. Strip 1 starts at slot 1.
            if (suffix.containsOnly("0123456789") && slotIndex > 0 &&
                slotIndex < FanfareConstants::kNumSlots)
                return BackingTrigger{slotIndex, action};
        }
        return std::nullopt;
    }

    static SetupMidiTriggers& getInstance() {
        static SetupMidiTriggers instance;
        return instance;
    }
    
    void load() {
        auto file = FanfareConstants::getAppDirectory().getChildFile("setup_midi_triggers.json");
        if (file.existsAsFile()) {
            auto varObj = juce::JSON::parse(file);
            if (auto* obj = varObj.getDynamicObject()) {
                juce::SpinLock::ScopedLockType sl(triggerLock);
                triggers.clear();
                for (const auto& prop : obj->getProperties()) {
                    auto name = prop.name.toString();
                    auto* triggerObj = prop.value.getDynamicObject();
                    if (triggerObj) {
                        SetupMidiTrigger t;
                        t.isProgramChange = (bool)triggerObj->getProperty("isProgramChange");
                        t.number = (int)triggerObj->getProperty("number");
                        t.channel = (int)triggerObj->getProperty("channel");
                        t.followCcValue = (bool)triggerObj->getProperty("followCcValue");
                        triggers.set(name, t);
                    }
                }
            }
        }
    }
    
    void save() {
        auto file = FanfareConstants::getAppDirectory().getChildFile("setup_midi_triggers.json");
        file.getParentDirectory().createDirectory();
        
        auto* obj = new juce::DynamicObject();
        {
            juce::SpinLock::ScopedLockType sl(triggerLock);
            for (auto it = triggers.begin(); it != triggers.end(); ++it) {
                auto* triggerObj = new juce::DynamicObject();
                triggerObj->setProperty("isProgramChange", it.getValue().isProgramChange);
                triggerObj->setProperty("number", it.getValue().number);
                triggerObj->setProperty("channel", it.getValue().channel);
                if (it.getKey() == kClickToggleKey)
                    triggerObj->setProperty("followCcValue", it.getValue().followCcValue);
                obj->setProperty(it.getKey(), triggerObj);
            }
        }
        
        juce::File tempFile = file.getSiblingFile(
            file.getFileName() + "." + juce::Uuid().toString().substring(0, 8) + ".tmp");
        tempFile.deleteFile();
        {
            juce::FileOutputStream stream(tempFile);
            if (!stream.openedOk())
                return;
            juce::JSON::writeToStream(stream, juce::var(obj));
            stream.flush();
            if (stream.getStatus().failed()) {
                tempFile.deleteFile();
                return;
            }
        }
        if (!tempFile.moveFileTo(file))
            tempFile.deleteFile();
    }
    
    bool setTrigger(const juce::String& setupName, SetupMidiTrigger trigger,
                    bool replaceConflictingBindings = true) {
        {
            juce::SpinLock::ScopedLockType sl(triggerLock);
            // Clear this trigger if bound elsewhere to avoid duplicates
            if (trigger.number != -1) {
                juce::StringArray keysToRemove;
                for (auto it = triggers.begin(); it != triggers.end(); ++it) {
                    if (it.getKey() != setupName &&
                        it.getValue().isProgramChange == trigger.isProgramChange &&
                        it.getValue().number == trigger.number && 
                        (trigger.channel == 0 || it.getValue().channel == 0 || it.getValue().channel == trigger.channel)) {
                        if (!replaceConflictingBindings)
                            return false;
                        keysToRemove.add(it.getKey());
                    }
                }
                for (const auto& k : keysToRemove) {
                    triggers.remove(k);
                }
            }
            triggers.set(setupName, trigger);
        }
        save();
        return true;
    }
    
    void clearTrigger(const juce::String& setupName) {
        {
            juce::SpinLock::ScopedLockType sl(triggerLock);
            triggers.remove(setupName);
        }
        save();
    }
    
    SetupMidiTrigger getTrigger(const juce::String& setupName) {
        juce::SpinLock::ScopedLockType sl(triggerLock);
        if (triggers.contains(setupName)) {
            return triggers.getReference(setupName);
        }
        SetupMidiTrigger t;
        t.number = -1;
        return t;
    }
    
    juce::String findSetupForTrigger(bool isPC, int number, int channel) const {
        juce::SpinLock::ScopedLockType sl(triggerLock);
        for (auto it = triggers.begin(); it != triggers.end(); ++it) {
            if (it.getValue().isProgramChange == isPC && 
                it.getValue().number == number && 
                (it.getValue().channel == 0 || it.getValue().channel == channel)) {
                return it.getKey();
            }
        }
        return {};
    }

    // Track CCs even during MIDI Learn, so the gesture used to bind a control
    // doesn't also fire a transport action. The lower release threshold avoids chatter
    // around halfway when the control is a fader.
    CcEdge trackCcEdge(int number, int value, int channel) noexcept {
        auto& held = ccHeld[static_cast<size_t>(channel - 1)][static_cast<size_t>(number)];
        if (value >= kCcPressValue)
            return held.exchange(true, std::memory_order_relaxed) ? CcEdge::none : CcEdge::press;
        if (value <= kCcReleaseValue)
            return held.exchange(false, std::memory_order_relaxed) ? CcEdge::release : CcEdge::none;
        return CcEdge::none;
    }

private:
    static constexpr const char* kBackingPlayPausePrefix = "__fanfare_backing_play_pause__";
    static constexpr const char* kBackingFadeStopPrefix = "__fanfare_backing_fade_stop__";

    SetupMidiTriggers() {
        load();
    }
    
    mutable juce::SpinLock triggerLock;
    std::array<std::array<std::atomic<bool>, 128>, 16> ccHeld{};
    juce::HashMap<juce::String, SetupMidiTrigger> triggers;
};
