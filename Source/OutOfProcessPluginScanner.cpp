#include "OutOfProcessPluginScanner.h"
#include "FanfareConstants.h"

#if FANFARE_CLAP_HOSTING
#include "ClapPluginFormat.h"
#endif

namespace Fanfare {

namespace {

juce::String extractRequestPathFromCommandLine(const juce::String& commandLine) {
    juce::StringArray tokens;
    tokens.addTokens(commandLine, true);
    for (int i = 0; i < tokens.size(); ++i) {
        const juce::String tok = tokens[i].unquoted().trim();
        if (tok == OutOfProcessPluginScanner::kWorkerFlag && i + 1 < tokens.size())
            return tokens[i + 1].unquoted().trim();
    }
    return {};
}

void registerScannerFormats(juce::AudioPluginFormatManager& fm) {
#if JUCE_PLUGINHOST_VST3
    fm.addFormat(new juce::VST3PluginFormat());
#endif
#if JUCE_PLUGINHOST_AU && JUCE_MAC
    fm.addFormat(new juce::AudioUnitPluginFormat());
#endif
#if JUCE_PLUGINHOST_LV2
    fm.addFormat(new juce::LV2PluginFormat());
#endif
#if JUCE_PLUGINHOST_VST
    fm.addFormat(new juce::VSTPluginFormat());
#endif
#if FANFARE_CLAP_HOSTING
    fm.addFormat(new FanfareClap::PluginFormat());
#endif
}

juce::AudioPluginFormat* findFormat(juce::AudioPluginFormatManager& fm,
                                    const juce::String& formatName) {
    for (int i = 0; i < fm.getNumFormats(); ++i) {
        if (auto* f = fm.getFormat(i)) {
            if (f->getName().equalsIgnoreCase(formatName))
                return f;
        }
    }
    return nullptr;
}

} // namespace

bool OutOfProcessPluginScanner::isWorkerCommandLine(const juce::String& commandLine) {
    return extractRequestPathFromCommandLine(commandLine).isNotEmpty();
}

bool OutOfProcessPluginScanner::writeDescriptionsXml(
    const juce::File& outFile,
    const juce::OwnedArray<juce::PluginDescription>& descs) {
    juce::XmlElement root("PluginDescriptions");
    for (const auto* d : descs) {
        if (d == nullptr)
            continue;
        if (auto xml = d->createXml())
            root.addChildElement(xml.release());
    }

    if (!outFile.getParentDirectory().exists())
        outFile.getParentDirectory().createDirectory();

    const juce::String text = root.toString();
    juce::File tmpFile = outFile.withFileExtension("tmp");
    if (tmpFile.replaceWithText(text))
        return tmpFile.moveFileTo(outFile);
    return outFile.replaceWithText(text);
}

bool OutOfProcessPluginScanner::readDescriptionsXml(
    const juce::File& inFile,
    std::vector<juce::PluginDescription>& outDescs) {
    outDescs.clear();
    if (!inFile.existsAsFile())
        return false;

    auto root = juce::XmlDocument::parse(inFile);
    if (!root || !root->hasTagName("PluginDescriptions"))
        return false;

    for (auto* child : root->getChildIterator()) {
        juce::PluginDescription desc;
        if (desc.loadFromXml(*child))
            outDescs.push_back(std::move(desc));
    }
    return true;
}

int OutOfProcessPluginScanner::runWorkerFromCommandLine(const juce::String& commandLine) {
    const juce::String reqPath = extractRequestPathFromCommandLine(commandLine);
    if (reqPath.isEmpty())
        return 2;
    return runWorkerForRequestFile(juce::File(reqPath));
}

int OutOfProcessPluginScanner::runWorkerForRequestFile(const juce::File& requestFile) {
    if (!requestFile.existsAsFile())
        return 2;

    const juce::var parsed = juce::JSON::parse(requestFile);
    if (!parsed.isObject())
        return 2;

    const juce::String formatName = parsed.getProperty("format", "").toString().trim();
    const juce::String identifier = parsed.getProperty("identifier", "").toString().trim();
    const juce::String outputPath = parsed.getProperty("outputFile", "").toString().trim();
    const int testSleepMs = (int)parsed.getProperty("testSleepMs", 0);
    const bool testCrash = (bool)parsed.getProperty("testCrash", false);

    if (testSleepMs > 0)
        juce::Thread::sleep(testSleepMs);
    if (testCrash)
        return 139;

    if (formatName.isEmpty() || identifier.isEmpty() || outputPath.isEmpty())
        return 2;

    juce::AudioPluginFormatManager fm;
    registerScannerFormats(fm);

    juce::AudioPluginFormat* format = findFormat(fm, formatName);
    if (format == nullptr)
        return 3;

    juce::OwnedArray<juce::PluginDescription> descriptions;
    format->findAllTypesForFile(descriptions, identifier);

    // VST2 shell binaries (e.g. Waves) use "<path>#<uniqueId>"; if the full
    // identifier returns nothing, probe the underlying file path.
    const auto parts = FanfareConstants::splitPluginIdentifier(identifier);
    if (descriptions.isEmpty() && parts.id.isNotEmpty())
        format->findAllTypesForFile(descriptions, parts.file);

    const juce::File outFile(outputPath);
    if (!writeDescriptionsXml(outFile, descriptions))
        return 4;

    return 0;
}

OutOfProcessPluginScanner::ScanResult OutOfProcessPluginScanner::scanIdentifier(
    const juce::String& formatName,
    const juce::String& identifier,
    int timeoutMs,
    const std::shared_ptr<std::atomic<bool>>& alive,
    const juce::File& workerExecutable) {
    ScanResult result;

    const juce::File exe = (workerExecutable != juce::File())
                               ? workerExecutable
                               : juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    if (!exe.existsAsFile()) {
        result.outcome = Outcome::LaunchFailed;
        result.errorMessage = "Scanner executable not found";
        return result;
    }

    const juce::File tempDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                   .getChildFile("fanfare_scan_ipc");
    if (!tempDir.exists())
        tempDir.createDirectory();

    const juce::String nonce = juce::Uuid().toString();
    const juce::File reqFile = tempDir.getChildFile("req_" + nonce + ".json");
    const juce::File outFile = tempDir.getChildFile("out_" + nonce + ".xml");

    auto cleanup = [&]() {
        if (reqFile.existsAsFile())
            reqFile.deleteFile();
        if (outFile.existsAsFile())
            outFile.deleteFile();
    };

    auto* reqObj = new juce::DynamicObject();
    reqObj->setProperty("format", formatName);
    reqObj->setProperty("identifier", identifier);
    reqObj->setProperty("outputFile", outFile.getFullPathName());
    if (!reqFile.replaceWithText(juce::JSON::toString(juce::var(reqObj)))) {
        cleanup();
        result.outcome = Outcome::LaunchFailed;
        result.errorMessage = "Failed to write scanner request file";
        return result;
    }

    juce::StringArray args;
    args.add(exe.getFullPathName());
    args.add(kWorkerFlag);
    args.add(reqFile.getFullPathName());

    juce::ChildProcess child;
    if (!child.start(args, 0)) {
        cleanup();
        result.outcome = Outcome::LaunchFailed;
        result.errorMessage = "Failed to spawn scanner worker process";
        return result;
    }

    const int safeTimeout = juce::jmax(500, timeoutMs);
    int elapsedMs = 0;
    while (child.isRunning()) {
        if (alive && !alive->load(std::memory_order_acquire)) {
            child.kill();
            cleanup();
            result.outcome = Outcome::Cancelled;
            result.errorMessage = "Scan cancelled";
            return result;
        }
        if (elapsedMs >= safeTimeout) {
            child.kill();
            cleanup();
            result.outcome = Outcome::TimedOut;
            result.errorMessage = "Plugin scan timed out after " +
                                  juce::String(safeTimeout / 1000) + "s";
            return result;
        }
        juce::Thread::sleep(kPollIntervalMs);
        elapsedMs += kPollIntervalMs;
    }

    result.exitCode = (int)child.getExitCode();

    if (outFile.existsAsFile() && readDescriptionsXml(outFile, result.descriptions)) {
        cleanup();
        result.outcome = Outcome::Ok;
        return result;
    }

    cleanup();
    result.outcome = Outcome::Crashed;
    result.errorMessage = "Scanner worker exited with code " + juce::String(result.exitCode);
    return result;
}

} // namespace Fanfare
