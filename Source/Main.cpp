#include "AppSettings.h"
#include "FanfareSplashScreen.h"
#include "MainComponent.h"
#include "OutOfProcessPluginScanner.h"
#include "Version.h"
#include <JuceHeader.h>
#include <chrono>
#include <cstdlib>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#include <Windows.h>
#include <dwmapi.h>
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dwmapi.lib")
#else
#include <csignal>
#if JUCE_MAC
#include <IOKit/pwr_mgt/IOPMLib.h>
#endif
#endif

class FanfareApplication : public juce::JUCEApplication {
public:
  FanfareApplication() {}

  const juce::String getApplicationName() override { return "Fanfare"; }
  const juce::String getApplicationVersion() override { return OPENRIG_VERSION_STRING; }
  bool moreThanOneInstanceAllowed() override {
    return Fanfare::OutOfProcessPluginScanner::isWorkerCommandLine(getCommandLineParameters());
  }

  void initialise(const juce::String &commandLine) override {
    if (Fanfare::OutOfProcessPluginScanner::isWorkerCommandLine(commandLine)) {
      const int exitCode =
          Fanfare::OutOfProcessPluginScanner::runWorkerFromCommandLine(commandLine);
      setApplicationReturnValue(exitCode);
      std::_Exit(exitCode);
    }

#ifdef _WIN32
    timeBeginPeriod(1);
#else
    // Prevent SIGPIPE from killing the host if a Tablet HUD client disconnects mid-frame
    std::signal(SIGPIPE, SIG_IGN);
#if JUCE_MAC
    // Prevent macOS idle sleep & App Nap timer coalescing during live audio sessions
    if (IOPMAssertionCreateWithName(
            kIOPMAssertionTypePreventUserIdleDisplaySleep,
            kIOPMAssertionLevelOn,
            CFSTR("Fanfare Live Audio Performance"),
            &macPowerAssertionId) == kIOReturnSuccess) {
      hasMacPowerAssertion = true;
    }
#endif
#endif

    juce::SystemStats::setApplicationCrashHandler(FanfareLog::crashHandler);
#if defined(_WIN32) || defined(__APPLE__)
    FanfareLog::setupCrashHandlers();
#endif

    ThemeManager::getInstance().loadFromSettings();
    splashScreen = std::make_unique<Fanfare::FanfareSplashScreen>();
    splashScreen->setStage(0.16f, "Initializing stage engine...");

    mainWindow.reset(new MainWindow(getApplicationName() + " v" + getApplicationVersion() +
                                    "  [Build: " + juce::String(__DATE__) + " " + juce::String(__TIME__) + "]"));

    if (splashScreen) {
      splashScreen->onFinished = [this] {
        splashScreen.reset();
        if (mainWindow != nullptr) {
          if (auto *mc = dynamic_cast<MainComponent *>(mainWindow->getContentComponent()))
            mc->onStartupSplashFinished();
        }
      };
      splashScreen->finishAndDismiss();
    } else if (mainWindow != nullptr) {
      if (auto *mc = dynamic_cast<MainComponent *>(mainWindow->getContentComponent()))
        mc->onStartupSplashFinished();
    }

    appInitialised = true;
  }

  void shutdown() override {
    if (!appInitialised)
      return;

#ifdef _WIN32
    // Start the watchdog BEFORE teardown so a wedged plugin cannot hold the
    // process in RAM indefinitely.
    std::thread([] {
      std::this_thread::sleep_for(std::chrono::seconds(6));
      TerminateProcess(GetCurrentProcess(), 0);
    }).detach();
#endif

    LOG_INFO("Fanfare shutting down cleanly. Flushing log...");
    FanfareLog::flushLog();
    splashScreen = nullptr;
    if (mainWindow != nullptr) {
      mainWindow->setVisible(false);
      mainWindow->removeFromDesktop();
    }
    mainWindow = nullptr;
    // Clear cached SVG Drawables BEFORE JUCE tears down CoreTextTypeface static registry
    // (prevents static-destruction-order SIGABRT / "Fanfare Quit Unexpectedly" on macOS exit).
    AssetLoader::getInstance().clearCache();
    SaveHistory::waitForPendingSnapshots(2500);

#ifdef _WIN32
    timeEndPeriod(1);
#elif JUCE_MAC
    if (hasMacPowerAssertion) {
      IOPMAssertionRelease(macPowerAssertionId);
      hasMacPowerAssertion = false;
    }
#endif
  }

  void systemRequestedQuit() override { quit(); }
  void anotherInstanceStarted(const juce::String &commandLine) override {
    juce::ignoreUnused(commandLine);
    if (mainWindow != nullptr) {
      mainWindow->setVisible(true);
      mainWindow->toFront(true);
    }
  }

  class MainWindow : public juce::DocumentWindow {
  public:
    MainWindow(juce::String name)
        : DocumentWindow(
              name,
              juce::Desktop::getInstance().getDefaultLookAndFeel().findColour(
                  juce::ResizableWindow::backgroundColourId),
              DocumentWindow::allButtons) {
      setUsingNativeTitleBar(true);
      setIcon(Fanfare::getAppIconImage());
      setContentOwned(new MainComponent(), true);

#if JUCE_IOS || JUCE_ANDROID
      setFullScreen(true);
#else
      setResizable(true, true);
      setResizeLimits(760, 520, 16384, 16384);

      const auto *display =
          juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();
      const juce::Rectangle<int> workArea =
          display != nullptr ? display->userArea : getParentMonitorArea();

      const int maxClientW = juce::jmax(760, workArea.getWidth() - 16);
      const int maxClientH = juce::jmax(520, workArea.getHeight() - 48);
      int initW = juce::jmin(getWidth(), maxClientW);
      int initH = juce::jmin(getHeight(), maxClientH);

      bool restoredSavedBounds = false;
      bool wantMaximised = false;
      {
        const auto v = Fanfare::AppSettings::getInstance().getSnapshot();
        if (v.isObject()) {
          if (v.hasProperty("windowMaximised"))
            wantMaximised = (bool)v["windowMaximised"];
          juce::String savedBounds =
              v.getProperty("windowBounds", "").toString().trim();
          if (savedBounds.isNotEmpty()) {
            auto r = juce::Rectangle<int>::fromString(savedBounds);
            if (r.getWidth() >= 760 && r.getHeight() >= 520) {
              setBoundsConstrained(r);
              restoredSavedBounds = true;
            }
          }
        }
      }

      if (!restoredSavedBounds) {
        centreWithSize(initW, initH);
        setTopLeftPosition(getX(),
                           juce::jmax(workArea.getY() + 34, getY() + 14));
      }
#endif

      setVisible(true);
      if (auto *peer = getPeer())
        peer->setIcon(Fanfare::getAppIconImage());

#ifdef _WIN32
      applyDarkWindowFrame();
#endif

#if !(JUCE_IOS || JUCE_ANDROID)
      if (wantMaximised) {
        setFullScreen(true);
      } else {
        clampNativeFrameToWorkArea();
        juce::Component::SafePointer<MainWindow> safeThis(this);
        juce::MessageManager::callAsync([safeThis]() {
          if (safeThis != nullptr && !safeThis->isFullScreen())
            safeThis->clampNativeFrameToWorkArea();
        });
      }
#endif
    }

    ~MainWindow() override { saveWindowBoundsToSettings(); }

    void closeButtonPressed() override {
      saveWindowBoundsToSettings();
      JUCEApplication::getInstance()->systemRequestedQuit();
    }

    void applyDarkWindowFrame() {
#ifdef _WIN32
      if (auto *peer = getPeer()) {
        if (HWND hwnd = static_cast<HWND>(peer->getNativeHandle())) {
          const BOOL dark = TRUE;
          DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/,
                                &dark, sizeof(dark));
          const COLORREF border = RGB(0x15, 0x16, 0x18);
          DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &border,
                                sizeof(border));
          const COLORREF caption = RGB(0x15, 0x16, 0x18);
          DwmSetWindowAttribute(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &caption,
                                sizeof(caption));
        }
      }
#endif
    }

    void clampNativeFrameToWorkArea() {
#ifdef _WIN32
      if (auto *peer = getPeer()) {
        HWND hwnd = static_cast<HWND>(peer->getNativeHandle());
        if (hwnd != nullptr && !IsIconic(hwnd) && !IsZoomed(hwnd)) {
          HMONITOR hMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
          MONITORINFO mi{};
          mi.cbSize = sizeof(mi);
          RECT wr{};
          if (GetMonitorInfo(hMon, &mi) && GetWindowRect(hwnd, &wr)) {
            const int workW = mi.rcWork.right - mi.rcWork.left;
            const int workH = mi.rcWork.bottom - mi.rcWork.top;
            int winW = wr.right - wr.left;
            int winH = wr.bottom - wr.top;
            int winX = wr.left;
            int winY = wr.top;

            if (winW > workW) winW = workW;
            if (winH > workH) winH = workH;
            if (winX + winW > mi.rcWork.right) winX = mi.rcWork.right - winW;
            if (winX < mi.rcWork.left) winX = mi.rcWork.left;
            if (winY + winH > mi.rcWork.bottom) winY = mi.rcWork.bottom - winH;
            if (winY < mi.rcWork.top) winY = mi.rcWork.top;

            if (winX != wr.left || winY != wr.top ||
                winW != (wr.right - wr.left) || winH != (wr.bottom - wr.top)) {
              SetWindowPos(hwnd, nullptr, winX, winY, winW, winH,
                           SWP_NOZORDER | SWP_NOACTIVATE);
            }
          }
        }
      }
#endif
    }

    void saveWindowBoundsToSettings() const {
#if !(JUCE_IOS || JUCE_ANDROID)
      Fanfare::AppSettings::getInstance().update([this](juce::DynamicObject &obj) {
        const bool maximised = isFullScreen();
        obj.setProperty("windowMaximised", maximised);
        if (!maximised && !isMinimised() && getWidth() >= 760 &&
            getHeight() >= 520) {
          obj.setProperty("windowBounds", getBounds().toString());
        }
      });
#endif
    }

  private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainWindow)
  };

private:
  bool appInitialised = false;
  std::unique_ptr<Fanfare::FanfareSplashScreen> splashScreen;
  std::unique_ptr<MainWindow> mainWindow;
#if JUCE_MAC
  IOPMAssertionID macPowerAssertionId = 0;
  bool hasMacPowerAssertion = false;
#endif
};

#ifdef _WIN32
static void runDispatchLoopSEH() {
  __try {
    juce::MessageManager::getInstance()->runDispatchLoop();
  } __except (EXCEPTION_EXECUTE_HANDLER) {
  }
}

static juce::JUCEApplicationBase *juce_CreateApplication() {
  return new FanfareApplication();
}

extern "C" int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
  juce::JUCEApplicationBase::createInstance = &juce_CreateApplication;

  juce::ScopedJuceInitialiser_GUI libraryInitialiser;
  auto app = std::unique_ptr<juce::JUCEApplicationBase>(
      juce::JUCEApplicationBase::createInstance());
  jassert(app != nullptr);

  if (!app->initialiseApp())
    return app->shutdownApp();

  while (!juce::MessageManager::getInstance()->hasStopMessageBeenSent())
    runDispatchLoopSEH();

  return app->shutdownApp();
}
#else
START_JUCE_APPLICATION(FanfareApplication)
#endif
