#pragma once

#include <JuceHeader.h>
#include <atomic>
#include <thread>

#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "FanfareConstants.h"
#include "ThemeManager.h"
#include "Version.h"

// FeedbackClient - one-way "talk to the developer" pipe for the optional
// controller-suggestion (CC Manager template picker) and feature-request
// (About screen) boxes. Posts small JSON messages to a Google Apps Script
// webhook that appends them to the developer's review sheet.
//
// Privacy contract (docs/privacy.html): the message carries ONLY the type,
// the text the user typed, the app version, and a random per-install GUID.
// Nothing is sent unless the user presses Send; failures spool locally and
// retry on a later submit/startup, never nagging.
//
// Endpoint discipline: the webhook URL is NOT baked in. The app resolves it
// from docs/feedback-endpoint.json on GitHub Pages, so the endpoint can be
// rotated or disabled ("enabled": false) without shipping a new binary.
//
// The shared secret lives in Source/FeedbackSecret_local.h (gitignored,
// same __has_include pattern as LastWaltzLogoData.h). It filters lazy
// scripts only - it ships inside the binary, so it is extractable by
// design; the sheet-side rate limit + no-read-path are the real defenses.
// Builds without the local file compile with feedback disabled.

#if __has_include("FeedbackSecret_local.h")
  #include "FeedbackSecret_local.h"
  #ifndef FANFARE_FEEDBACK_SECRET
    #define FANFARE_FEEDBACK_SECRET ""
  #endif
  #define FANFARE_FEEDBACK_ENABLED 1
#else
  #define FANFARE_FEEDBACK_SECRET ""
  #define FANFARE_FEEDBACK_ENABLED 0
#endif

namespace Fanfare {

class FeedbackClient {
public:
  static bool enabled() { return FANFARE_FEEDBACK_ENABLED != 0; }

  // Called during app teardown so in-flight detached flush threads bail out
  // before touching MessageManager or starting new HTTP requests.
  static void shutdown() {
    shuttingDownFlag().store(true, std::memory_order_release);
  }

  // Queue a submission and flush the outbox on a background thread.
  // onDone is called on the message thread: (sent, statusText).
  static void submit(const juce::String &type, const juce::String &maker,
                     const juce::String &model, const juce::String &note,
                     std::function<void(bool, juce::String)> onDone = nullptr) {
    if (!enabled()) {
      if (onDone)
        juce::MessageManager::callAsync([onDone] {
          onDone(false, juce::String("Feedback is disabled in this build."));
        });
      return;
    }
    addToSpool(type, maker, model, note);
    if (shuttingDownFlag().load(std::memory_order_acquire))
      return;
    std::thread([onDone]() mutable {
      const bool ok = flushOutbox();
      if (onDone && !shuttingDownFlag().load(std::memory_order_acquire))
        juce::MessageManager::callAsync([onDone, ok] {
          onDone(ok, ok ? juce::String("Sent. Thank you!")
                        : juce::String("Saved offline - it will send "
                                       "automatically next time Fanfare is "
                                       "online."));
        });
    }).detach();
  }

  // Called once at startup: retry anything spooled while offline.
  static void flushOutboxAsync() {
    if (!enabled() || shuttingDownFlag().load(std::memory_order_acquire))
      return;
    if (!outboxFile().existsAsFile())
      return;
    std::thread([] { flushOutbox(); }).detach();
  }

private:
  static juce::File outboxFile() {
    return FanfareConstants::getAppDirectory()
        .getChildFile("settings").getChildFile("feedback_outbox.json");
  }
  static juce::File guidFile() {
    return FanfareConstants::getAppDirectory()
        .getChildFile("settings").getChildFile("feedback_guid.txt");
  }

  static juce::String endpointPointerUrl() {
    return "https://openrig-host.github.io/fanfare/feedback-endpoint.json";
  }

  static juce::String makeGuid() {
    auto f = guidFile();
    if (f.existsAsFile()) {
      const juce::String g = f.loadFileAsString().trim();
      if (g.isNotEmpty())
        return g;
    }
    const juce::String g = juce::Uuid().toString();
    f.getParentDirectory().createDirectory();
    f.replaceWithText(g);
    return g;
  }

  static std::atomic<bool> &shuttingDownFlag() {
    static std::atomic<bool> flag{false};
    return flag;
  }

  static juce::CriticalSection &spoolLock() {
    static juce::CriticalSection cs;
    return cs;
  }

  static juce::CriticalSection &flushLock() {
    static juce::CriticalSection cs;
    return cs;
  }

  static juce::Array<juce::var> readSpool() {
    const juce::ScopedLock sl(spoolLock());
    juce::Array<juce::var> out;
    auto f = outboxFile();
    if (f.existsAsFile()) {
      if (auto parsed = juce::JSON::parse(f.loadFileAsString());
          parsed.isArray())
        out = *parsed.getArray();
    }
    return out;
  }

  static void writeSpool(const juce::Array<juce::var> &spool) {
    const juce::ScopedLock sl(spoolLock());
    auto f = outboxFile();
    f.getParentDirectory().createDirectory();
    f.replaceWithText(juce::JSON::toString(juce::var(spool)));
  }

  static void addToSpool(const juce::String &type, const juce::String &maker,
                         const juce::String &model, const juce::String &note) {
    const juce::ScopedLock sl(spoolLock());
    auto spool = readSpoolUnlocked();
    auto *obj = new juce::DynamicObject();
    obj->setProperty("type", type);
    obj->setProperty("appVersion", (const char *) OPENRIG_VERSION_STRING);
    obj->setProperty("maker", maker);
    obj->setProperty("model", model);
    obj->setProperty("note", note);
    obj->setProperty("clientGuid", makeGuid());
    spool.add(juce::var(obj));
    writeSpoolUnlocked(spool);
  }

  static juce::Array<juce::var> readSpoolUnlocked() {
    juce::Array<juce::var> out;
    auto f = outboxFile();
    if (f.existsAsFile())
      if (auto parsed = juce::JSON::parse(f.loadFileAsString());
          parsed.isArray())
        out = *parsed.getArray();
    return out;
  }

  static void writeSpoolUnlocked(const juce::Array<juce::var> &spool) {
    auto f = outboxFile();
    f.getParentDirectory().createDirectory();
    f.replaceWithText(juce::JSON::toString(juce::var(spool)));
  }

  // Resolves the live webhook from the GitHub Pages pointer. Empty result =
  // feedback currently disabled upstream.
  static juce::String resolveEndpoint() {
    try {
      juce::URL url(endpointPointerUrl());
      const std::unique_ptr<juce::InputStream> in(url.createInputStream(
          juce::URL::InputStreamOptions(
              juce::URL::ParameterHandling::inAddress)
              .withConnectionTimeoutMs(15000)));
      if (in == nullptr)
        return {};
      auto parsed = juce::JSON::parse(in->readEntireStreamAsString());
      if (auto *o = parsed.getDynamicObject()) {
        if (!(bool) o->getProperty("enabled"))
          return {};
        return o->getProperty("endpoint").toString().trim();
      }
    } catch (...) {
    }
    return {};
  }

  // Sends every spooled submission; stops at the first failure (network,
  // disabled upstream) so the rest stay queued. Returns true when the
  // outbox is empty afterwards.
  static bool flushOutbox() {
    const juce::ScopedLock fl(flushLock());
    if (shuttingDownFlag().load(std::memory_order_acquire))
      return false;
    juce::Array<juce::var> spool = readSpool();
    if (spool.isEmpty())
      return true;
    const juce::String endpoint = resolveEndpoint();
    if (endpoint.isEmpty() ||
        shuttingDownFlag().load(std::memory_order_acquire))
      return false;

    bool allSent = true;
    const int maxAttempts = spool.size();
    for (int attempt = 0; attempt < maxAttempts; ++attempt) {
      if (shuttingDownFlag().load(std::memory_order_acquire)) {
        allSent = false;
        break;
      }
      spool = readSpool();
      if (spool.isEmpty())
        return true;
      auto *entryObj = spool.getReference(0).getDynamicObject();
      if (entryObj == nullptr) { // corrupt head: drop it, keep going
        removeFirst();
        continue;
      }
      juce::DynamicObject::Ptr payloadObj(entryObj->clone().release());
      payloadObj->setProperty("sig", (const char *) FANFARE_FEEDBACK_SECRET);
      const juce::String payload =
          juce::JSON::toString(juce::var(payloadObj.get()));

      bool sent = false;
      try {
        // Google Apps Script responds to doPost with 302 -> script.googleusercontent.com/macros/echo.
        // JUCE's Windows WinINet backend replays POST on 302 instead of switching to GET, which
        // causes Google's echo endpoint to return 405 Method Not Allowed. Follow 301/302/303
        // manually as a GET so both Windows and macOS receive the {"ok":true} JSON response.
        juce::StringPairArray respHeaders;
        int statusCode = 0;
        juce::URL url(endpoint);
        std::unique_ptr<juce::InputStream> in(url.withPOSTData(payload)
            .createInputStream(juce::URL::InputStreamOptions(
                juce::URL::ParameterHandling::inPostData)
                .withExtraHeaders("Content-Type: application/json\r\n")
                .withConnectionTimeoutMs(15000)
                .withNumRedirectsToFollow(0)
                .withResponseHeaders(&respHeaders)
                .withStatusCode(&statusCode)));
        if (statusCode == 301 || statusCode == 302 || statusCode == 303) {
          juce::String loc;
          for (const auto &k : respHeaders.getAllKeys()) {
            if (k.equalsIgnoreCase("Location")) {
              loc = respHeaders.getValue(k, {}).trim();
              break;
            }
          }
          if (loc.isNotEmpty()) {
            in.reset();
            in = juce::URL(loc).createInputStream(
                juce::URL::InputStreamOptions(
                    juce::URL::ParameterHandling::inAddress)
                    .withConnectionTimeoutMs(15000)
                    .withNumRedirectsToFollow(5));
          }
        }
        if (in != nullptr) {
          auto res = juce::JSON::parse(in->readEntireStreamAsString());
          if (auto *ro = res.getDynamicObject())
            sent = (bool) ro->getProperty("ok");
        }
      } catch (...) {
        sent = false;
      }
      if (!sent) {
        allSent = false;
        break;
      }
      removeFirst();
    }
    return allSent && readSpool().isEmpty();
  }

  static void removeFirst() {
    const juce::ScopedLock sl(spoolLock());
    auto spool = readSpoolUnlocked();
    if (!spool.isEmpty())
      spool.remove(0);
    writeSpoolUnlocked(spool);
  }
};

} // namespace Fanfare

#if FANFARE_FEEDBACK_ENABLED
  #include "FeedbackDialogs.h"
#else
namespace Fanfare {
// Public dialog entry points exist even in builds without the secret so
// call sites stay identical; they explain instead of sending.
inline void showControllerSuggestDialog(std::function<void()> onClose = nullptr) {
  juce::AlertWindow::showMessageBoxAsync(
      juce::MessageBoxIconType::InfoIcon, "Feedback unavailable",
      "This build of Fanfare was compiled without the feedback feature "
      "enabled. Controller suggestions are always welcome on the project's "
      "GitHub Discussions page.");
  if (onClose)
    onClose();
}
inline void showFeatureRequestDialog(std::function<void()> onClose = nullptr) {
  juce::AlertWindow::showMessageBoxAsync(
      juce::MessageBoxIconType::InfoIcon, "Feedback unavailable",
      "This build of Fanfare was compiled without the feedback feature "
      "enabled. Feature requests are always welcome on the project's "
      "GitHub Discussions page.");
  if (onClose)
    onClose();
}
} // namespace Fanfare
#endif
