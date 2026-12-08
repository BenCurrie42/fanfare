#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <memory>
#include <vector>

namespace Fanfare {

//==============================================================================
// OutOfProcessPluginScanner
//
// Probes third-party plugin binaries (VST3, VST2, CLAP, LV2, AU) inside a
// short-lived child process launched with `--scan-plugin <requestJsonFile>`.
//
// If a plugin hangs, aborts, or segfaults during discovery, only the worker
// process dies; the parent process kills it on timeout (or detects the crash)
// and quarantines the offending plugin without disrupting the live host.
//==============================================================================
class OutOfProcessPluginScanner {
public:
    static constexpr const char* kWorkerFlag = "--scan-plugin";
    static constexpr int kDefaultTimeoutMs = 15000;
    static constexpr int kPollIntervalMs = 25;

    enum class Outcome {
        Ok,
        Crashed,
        TimedOut,
        Cancelled,
        LaunchFailed
    };

    struct ScanResult {
        Outcome outcome = Outcome::LaunchFailed;
        std::vector<juce::PluginDescription> descriptions;
        juce::String errorMessage;
        int exitCode = -1;
    };

    // Parent-side: launch a worker process to probe one plugin identifier.
    // `workerExecutable` defaults to the current running executable.
    static ScanResult scanIdentifier(
        const juce::String& formatName,
        const juce::String& identifier,
        int timeoutMs = kDefaultTimeoutMs,
        const std::shared_ptr<std::atomic<bool>>& alive = nullptr,
        const juce::File& workerExecutable = juce::File());

    // Worker-side helpers (called from Main.cpp / selftest.cpp).
    static bool isWorkerCommandLine(const juce::String& commandLine);
    static int runWorkerFromCommandLine(const juce::String& commandLine);
    static int runWorkerForRequestFile(const juce::File& requestFile);

    // Serialization helpers (exposed for unit tests).
    static bool writeDescriptionsXml(const juce::File& outFile,
                                     const juce::OwnedArray<juce::PluginDescription>& descs);
    static bool readDescriptionsXml(const juce::File& inFile,
                                    std::vector<juce::PluginDescription>& outDescs);
};

} // namespace Fanfare
