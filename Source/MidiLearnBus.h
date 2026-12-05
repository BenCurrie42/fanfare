#pragma once

#include <JuceHeader.h>
#include <functional>
#include <atomic>
#include <array>

namespace Fanfare {

class MidiLearnBus {
public:
    // Superset of all learn-target metadata used across the codebase.
    struct Target {
        // For display in the MIDI monitor banner
        juce::String label;
        juce::String targetId;

        // Metadata used by CCMappingComponent for fader vs param distinction
        bool isFader = false;
        int slotIndex = -1;
        bool isFohFader = false;
        int chainIndex = -1;
        juce::String paramId;
        int parameterIndex = -1;

        // Optional learn filter: -1 = accept any MIDI channel, 1..16 = only that
        // channel. Stops a CC from another controller/zone binding by accident.
        int channelFilter = -1;

        // Optional per-target callback (alternative to Component-owner pattern)
        std::function<void(int cc)> onBind;

        int minimumValue = 0;
    };

    struct Capture {
        int ccNum = -1;
        int ccValue = -1;
        juce::int64 timestamp = 0;
        juce::String label;
    };

    static MidiLearnBus& getInstance() {
        static MidiLearnBus instance;
        return instance;
    }

    // Arm with a Target + Component owner (for SafePointer lifetime tracking).
    void arm(Target target, juce::Component* owner,
             std::function<void(int cc, int channel)> onCapture = {}) {
        juce::SpinLock::ScopedLockType lock(learnLock);
        currentTarget = std::move(target);
        currentOwner = owner;
        legacyCallback = std::move(onCapture);
        isArmedFlag.store(true);
    }

    // Arm with a Target + callback (older pattern used by some call sites).
    void arm(Target target, std::function<void(int cc, int channel)> cb) {
        juce::SpinLock::ScopedLockType lock(learnLock);
        currentTarget = std::move(target);
        currentOwner = nullptr;
        legacyCallback = std::move(cb);
        isArmedFlag.store(true);
    }

    void disarm() {
        juce::SpinLock::ScopedLockType lock(learnLock);
        disarmInternal();
    }

    void disarmIfOwner(juce::Component* owner) {
        juce::SpinLock::ScopedLockType lock(learnLock);
        if (currentOwner == owner)
            disarmInternal();
    }

    bool isArmed() const {
        return isArmedFlag.load();
    }

    bool isArmedForOwner(const juce::Component* owner) const {
        juce::SpinLock::ScopedLockType lock(learnLock);
        return isArmedFlag.load() && currentOwner == owner;
    }

    // Track the gesture before Learn handles it, even if the binding changes
    // asynchronously between the press and release.
    static constexpr int kTransportPressValue = 65;
    bool trackTransportPress(int cc, int value, int channel) noexcept {
        auto& held = transportCcHeld[static_cast<size_t>(channel - 1)][static_cast<size_t>(cc)];
        if (value >= kTransportPressValue)
            return !held.exchange(true, std::memory_order_relaxed);
        if (value <= 48)
            held.store(false, std::memory_order_relaxed);
        return false;
    }

    juce::String armedLabel() const {
        juce::SpinLock::ScopedLockType lock(learnLock);
        if (!isArmedFlag.load())
            return {};
        return currentTarget.label;
    }

    Capture lastCapture() const {
        const juce::int64 seenTs = lastSeenTimestamp.load(std::memory_order_relaxed);
        const int seenCC = lastSeenCC.load(std::memory_order_relaxed);
        const int seenVal = lastSeenVal.load(std::memory_order_relaxed);
        juce::SpinLock::ScopedLockType lock(learnLock);
        if (seenCC >= 0 && seenTs >= lastCap.timestamp) {
            return { seenCC, seenVal, seenTs, {} };
        }
        return lastCap;
    }

    bool handleMidiCC(int ccNum, int ccVal, int channel) {
        // Lock-free, allocation-free update so LAST CC always reflects the most
        // recently moved hardware control even when learn is not armed.
        lastSeenCC.store(ccNum, std::memory_order_relaxed);
        lastSeenVal.store(ccVal, std::memory_order_relaxed);
        lastSeenTimestamp.store(juce::Time::getCurrentTime().toMilliseconds(),
                                std::memory_order_relaxed);

        if (!isArmedFlag.load())
            return false;

        juce::SpinLock::ScopedLockType lock(learnLock);
        if (!isArmedFlag.load())
            return false;

        if (ccVal < currentTarget.minimumValue
            || (currentTarget.channelFilter > 0 && channel != currentTarget.channelFilter))
            return false;

        lastCap = { ccNum, ccVal, juce::Time::getCurrentTime().toMilliseconds(),
                    currentTarget.label };
        auto bindCopy = currentTarget.onBind;
        auto legacyCopy = legacyCallback;
        disarmInternal();

        if (bindCopy) {
            juce::MessageManager::callAsync([bindCopy, ccNum]() {
                bindCopy(ccNum);
            });
        } else if (legacyCopy) {
            juce::MessageManager::callAsync([legacyCopy, ccNum, channel]() {
                legacyCopy(ccNum, channel);
            });
        }
        return true;
    }

private:
    MidiLearnBus() = default;
    ~MidiLearnBus() = default;

    void disarmInternal() {
        isArmedFlag.store(false);
        currentTarget = {};
        currentOwner = nullptr;
        legacyCallback = nullptr;
    }

    mutable juce::SpinLock learnLock;
    Target currentTarget;
    std::array<std::array<std::atomic<bool>, 128>, 16> transportCcHeld{};
    juce::Component* currentOwner = nullptr;
    std::function<void(int cc, int channel)> legacyCallback;
    std::atomic<bool> isArmedFlag{false};
    std::atomic<int> lastSeenCC{-1};
    std::atomic<int> lastSeenVal{0};
    std::atomic<juce::int64> lastSeenTimestamp{0};
    Capture lastCap;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MidiLearnBus)
};

// Backward-compatible alias
using LearnTarget = MidiLearnBus::Target;

} // namespace Fanfare
