// MainComponent_Menus.cpp - part of MainComponent (mechanical split, see
// nov8mistral.md) Windows MMCSS for real-time audio thread priority
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbt.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#endif
#include <limits>

#include "AppSettings.h"
#include "CCMappingComponent.h"
#include "FanfareLogoData.h"
#include "HelpLauncher.h"
#include "MainComponent.h"
#include "NoteRangeComponent.h"
#include "RackSlotComponent.h"
#include "SaveHistory.h"
#include "ThemeManager.h"
// Optional personal gig art. The file is deliberately gitignored - public
// checkouts build without it and fall back to the committed OpenRig logo.
#if defined(FANFARE_INCLUDE_LW_LOGO) && FANFARE_INCLUDE_LW_LOGO && __has_include("LastWaltzLogoData.h")
#include "LastWaltzLogoData.h"
#define OPENRIG_HAS_LW_LOGO 1
#else
#define OPENRIG_HAS_LW_LOGO 0
#endif

#include "MainComponentInternal.h"

void MainComponent::showEngineTuningModal() {
  if (configOverlay) {
    configOverlay.reset();
  }
  engineTuningModal = std::make_unique<EngineTuningModal>(
      engineTuningSettings,
      [this](const EngineTuningModal::Settings &s) {
        engineTuningSettings = s;
        hasExplicitPCoresSetting = true;
        saveEngineTuningSettings();
        applyEngineTuningSettings();
      },
      [this] {
        engineTuningModal.reset();
        resized();
      });
  addAndMakeVisible(engineTuningModal.get());
  engineTuningModal->centreWithSize(juce::jmin(getWidth() - 32, 640),
                                    juce::jmin(getHeight() - 32, 560));
}

void MainComponent::showAboutDialog() {
  auto *w = new juce::AlertWindow("About Fanfare", "",
                                  juce::MessageBoxIconType::InfoIcon);

  class AboutCustomComponent : public juce::Component {
  public:
    AboutCustomComponent() {
      infoLabel.setText(
          "Fanfare Live Performance Host  |  v" OPENRIG_VERSION_STRING "\n"
          "The Sovereign Stage Engine for Keyboardists\n\n"
          "Built for one job: getting you through a live set without a single "
          "dropout, stuck note, or fumbled song switch.",
          juce::dontSendNotification);
      infoLabel.setFont(juce::FontOptions(13.5f));
      infoLabel.setJustificationType(juce::Justification::topLeft);
      addAndMakeVisible(infoLabel);

      statementLabel.setText(
          "Design decisions for this app are strictly guided by ",
          juce::dontSendNotification);
      statementLabel.setFont(juce::FontOptions(13.5f));
      statementLabel.setJustificationType(juce::Justification::topLeft);
      addAndMakeVisible(statementLabel);

      linkButton.setButtonText("this philosophy.");
      linkButton.setURL(
          juce::URL("https://youtu.be/WPc-VEqBPHI?si=H_G9lJGNPGONcPLP&t=108"));
      linkButton.setColour(juce::HyperlinkButton::textColourId,
                           ThemeManager::get(Theme::Role::accent));
      linkButton.setFont(juce::FontOptions(13.5f, juce::Font::underlined),
                         false, juce::Justification::topLeft);
      addAndMakeVisible(linkButton);

      footerLabel.setText("No virtual patch cords. No node graphs. Just pure "
                          "stage-tested horsepower.\n"
                          "Poloshirt engine: msfa (Apache 2.0, (c) 2012 Google "
                          "Inc.) as used in Dexed (GPL v3). See NOTICE.md.",
                          juce::dontSendNotification);
      footerLabel.setFont(juce::FontOptions(12.0f, juce::Font::italic));
      footerLabel.setColour(juce::Label::textColourId,
                            ThemeManager::get(Theme::Role::textDim));
      footerLabel.setJustificationType(juce::Justification::topLeft);
      addAndMakeVisible(footerLabel);

      feedbackBtn.setButtonText("Send a feature request...");
      feedbackBtn.setColour(juce::TextButton::buttonColourId,
                            juce::Colours::transparentBlack);
      feedbackBtn.setColour(juce::TextButton::textColourOffId,
                            ThemeManager::get(Theme::Role::accent));
      feedbackBtn.onClick = [] { Fanfare::showFeatureRequestDialog(); };
      addAndMakeVisible(feedbackBtn);

      setSize(470, 200);
    }

    void resized() override {
      auto bounds = getLocalBounds();
      infoLabel.setBounds(bounds.removeFromTop(75));

      auto lineBounds = bounds.removeFromTop(22);
      juce::Font font(juce::FontOptions(13.5f));
      juce::String text =
          "Design decisions for this app are strictly guided by ";

      juce::GlyphArrangement ga1;
      ga1.addLineOfText(font, text, 0.0f, 0.0f);
      int prefixW =
          juce::roundToInt(ga1.getBoundingBox(0, -1, true).getWidth()) + 2;
      statementLabel.setBounds(lineBounds.getX(), lineBounds.getY(), prefixW,
                               lineBounds.getHeight());

      juce::GlyphArrangement ga2;
      ga2.addLineOfText(font, "this philosophy.", 0.0f, 0.0f);
      int linkW =
          juce::roundToInt(ga2.getBoundingBox(0, -1, true).getWidth()) + 10;
      linkButton.setBounds(lineBounds.getX() + prefixW, lineBounds.getY() - 1,
                           linkW, lineBounds.getHeight());

      bounds.removeFromTop(10);
      footerLabel.setBounds(bounds.removeFromTop(34));

      bounds.removeFromTop(8);
      feedbackBtn.setBounds(bounds.removeFromTop(26));
    }

  private:
    juce::Label infoLabel;
    juce::Label statementLabel;
    juce::HyperlinkButton linkButton;
    juce::Label footerLabel;
    juce::TextButton feedbackBtn;
  };

  w->addCustomComponent(new AboutCustomComponent());
  w->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey),
               juce::KeyPress(juce::KeyPress::escapeKey));

  juce::Component::SafePointer<juce::AlertWindow> safeW(w);
  w->enterModalState(true, juce::ModalCallbackFunction::create([safeW](int) {
                       if (safeW != nullptr)
                         delete safeW.getComponent();
                     }));
}

void MainComponent::showQuickStartDialog(bool isFirstRunPrompt) {
  juce::String title = isFirstRunPrompt
                           ? "Welcome to Fanfare! (First-Run Setup)"
                           : "First Steps: Quick-Start Guide";

  juce::String body;
  if (isFirstRunPrompt) {
    body << "It looks like this is your first time running Fanfare on this "
            "computer.\n\n"
         << "Would you like Fanfare to scan your main VST3 folder now?\n"
         << "(" << FanfareConstants::getVst3Directory().getFullPathName()
         << ")\n\n";
  }

  body << "GETTING SOUND IN TWO STEPS:\n\n"
       << "1. Scan for VST3s\n"
       << "   Open Rig -> Scan for plugins (or click 'Scan VST3 Folder Now' "
          "below) so Fanfare registers your installed instruments & effects. "
          "Choose your ASIO audio driver & MIDI keyboard in Rig -> Audio & "
          "MIDI settings.\n\n"
       << "2. Add a VST to a Strip Slot\n"
       << "   On any channel strip (start with Strip 2: Keyboard), click one "
          "of the 3 plugin slots (Slot 1, 2, or 3) to load an instrument, and "
          "click [E] to open its editor window.\n\n"
       << "Tip: Need help on any screen? Click the Help button (or press F1) "
          "to jump straight to that chapter of the User Manual.";

  auto *w =
      new juce::AlertWindow(title, body, juce::MessageBoxIconType::InfoIcon);
  w->addButton("Scan VST3 Folder Now", 1,
               juce::KeyPress(juce::KeyPress::returnKey));
  w->addButton("Audio & MIDI Settings", 2);
  w->addButton("Close", 0, juce::KeyPress(juce::KeyPress::escapeKey));

  juce::Component::SafePointer<juce::AlertWindow> safeW(w);
  juce::Component::SafePointer<MainComponent> safeThis(this);
  w->enterModalState(
      true, juce::ModalCallbackFunction::create([safeW, safeThis](int result) {
        if (safeW != nullptr)
          delete safeW.getComponent();
        if (safeThis == nullptr)
          return;
        if (result == 1) {
          if (safeThis->scanButton.onClick)
            safeThis->scanButton.onClick();
        } else if (result == 2) {
          if (safeThis->audioSettingsBtn.onClick)
            safeThis->audioSettingsBtn.onClick();
        }
      }));
}

void MainComponent::showConfigOverlay() {
  // Safe invoker: only call a button's onClick if it has been wired.
  auto invoke = [](juce::Button &b) {
    if (b.onClick)
      b.onClick();
  };

  ConfigModalOverlay::Actions a;
  a.onAudioSettings = [this, invoke] { invoke(audioSettingsBtn); };
  a.onEngineTuning = [this] { showEngineTuningModal(); };
  a.onScanPlugins = [this, invoke] { invoke(scanButton); };
  a.onBusRouting = [this, invoke] { invoke(busRoutingBtn); };
  a.onResetAudio = [this, invoke] { invoke(resetAudioBtn); };
  a.onAbout = [this] { showAboutDialog(); };
  a.onClose = [this] {
    configOverlay.reset();
    resized();
  };
  a.onStressTestToggle = [this] {
    engine.stressTestActive.store(!engine.stressTestActive.load());
  };
  a.isStressTestActive = [this] { return engine.stressTestActive.load(); };
  a.isConfirmOverwriteOnSave = [this] { return confirmOverwriteOnSave; };
  a.onSetConfirmOverwriteOnSave = [this](bool enabled) {
    confirmOverwriteOnSave = enabled;
    saveConfirmOverwritePreference();
  };
  a.getInfo = [this] {
    juce::String s;
    s << "Fanfare v" << OPENRIG_VERSION_STRING
      << "   |   Plugins: " << engine.getNumAvailablePlugins() << "\n";
    int ch = engine.getDefaultMidiChannel();
    s << "Global MIDI: " << (ch == 0 ? juce::String("Omni") : juce::String(ch))
      << "\n";
    int foh = engine.getFohOutputOffset();
    int iem = engine.getIemOutputOffset();
    s << "FOH out: " << (foh + 1) << "+" << (foh + 2) << "   "
      << "IEM out: " << (iem + 1) << "+" << (iem + 2);
    return s;
  };

  configOverlay = std::make_unique<ConfigModalOverlay>(std::move(a));
  addAndMakeVisible(configOverlay.get());
  configOverlay->centreWithSize(
      juce::jmin(getWidth() - 28, configOverlay->getWidth()),
      juce::jmin(getHeight() - 28, configOverlay->getHeight()));
}

void MainComponent::showSetupBuilderOverlay() {
  if (!setupBuilderOverlay) {
    SetupBuilderOverlay::Actions a;
    a.onBuildComplete = [this](const juce::File &file) {
      setupBuilderOverlay.reset();
      resized();
      loadRigFromFile(file);
    };
    a.onClose = [this] {
      setupBuilderOverlay.reset();
      resized();
    };
    setupBuilderOverlay = std::make_unique<SetupBuilderOverlay>(a);
    addAndMakeVisible(setupBuilderOverlay.get());
  }
  setupBuilderOverlay->centreWithSize(
      juce::jmin(getWidth() - 28, setupBuilderOverlay->getWidth()),
      juce::jmin(getHeight() - 28, setupBuilderOverlay->getHeight()));
  setupBuilderOverlay->toFront(true);
}

void MainComponent::showResourceInspectorModal() {
  if (!resourceInspectorOverlay) {
    resourceInspectorOverlay =
        std::make_unique<ResourceInspectorModal>(engine, [this] {
          resourceInspectorOverlay.reset();
          resized();
        });
    addAndMakeVisible(resourceInspectorOverlay.get());
  }
  resourceInspectorOverlay->centreWithSize(juce::jmin(getWidth() - 28, 740),
                                           juce::jmin(getHeight() - 28, 520));
  resourceInspectorOverlay->toFront(true);
}

void MainComponent::showRigDoctorModal(const juce::File &file) {
  juce::File target = file.existsAsFile() ? file : currentRigFile;
  if (!target.existsAsFile() && libraryPanel != nullptr) {
    auto sel = libraryPanel->getSelectedPresetFile();
    if (sel.existsAsFile() && sel.hasFileExtension(".json"))
      target = sel;
  }

  Fanfare::RigDoctorModal::Actions a;
  a.onClose = [this] {
    rigDoctorOverlay.reset();
    if (libraryPanel != nullptr)
      libraryPanel->refreshAll();
    resized();
  };
  a.onLoadSong = [this](const juce::File &repairedFile) {
    if (libraryPanel != nullptr)
      libraryPanel->refreshAll();
    loadRigFromFile(repairedFile);
  };

  rigDoctorOverlay =
      std::make_unique<Fanfare::RigDoctorModal>(engine, target, std::move(a));
  addAndMakeVisible(rigDoctorOverlay.get());
  rigDoctorOverlay->centreWithSize(juce::jmin(getWidth() - 28, 920),
                                   juce::jmin(getHeight() - 28, 620));
  rigDoctorOverlay->toFront(true);
}

void MainComponent::showGigNotepadWindow() {
  if (gigNotepadWindow != nullptr) {
    gigNotepadWindow->toFront(true);
    return;
  }
  gigNotepadWindow = std::make_unique<GigNotepadWindow>(
      engine, [this] { gigNotepadWindow.reset(); });
}

void MainComponent::hideLoadingOverlay() { loadingOverlay.reset(); }

void MainComponent::showScanResultsDialog(
    const FanfareEngine::ScanResults &results) {
  // Display plugin scanner results
#if JUCE_MAC
  juce::String msg = "Plugin Scan Complete!\n\n";
  msg += "Total Available Plugins (VST3 / AU): " +
         juce::String(engine.getNumAvailablePlugins()) + "\n";
  msg += "Newly Added: " + juce::String(results.newPlugins.size()) + "\n";
  if (!results.missingPlugins.empty()) {
    msg += "Removed (no longer on disk): " +
           juce::String(results.missingPlugins.size()) + "\n";
  }
  msg += "\nNext step: Click any Strip Slot (1, 2, or 3) to load a VST3 or AU "
         "instrument!";
#else
  juce::String msg = "VST3 Scan Complete!\n\n";
  msg += "Total Available VST3s: " +
         juce::String(engine.getNumAvailablePlugins()) + "\n";
  msg += "Newly Added: " + juce::String(results.newPlugins.size()) + "\n";
  if (!results.missingPlugins.empty()) {
    msg += "Removed (no longer on disk): " +
           juce::String(results.missingPlugins.size()) + "\n";
  }
  msg += "\nNext step: Click any Strip Slot (1, 2, or 3) to load a VST3 "
         "instrument!";
#endif

  juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                                         "Plugin Scan Results", msg);
}

void MainComponent::showLoadingOverlay(const juce::String &title,
                                       const juce::String &message) {
  if (!loadingOverlay)
    loadingOverlay = std::make_unique<LoadingOverlay>();
  loadingOverlay->resetProgress();
  loadingOverlay->setTitle(title);
  loadingOverlay->setMessage(message);
  loadingOverlay->setBounds(getLocalBounds());
  addAndMakeVisible(loadingOverlay.get());
  loadingOverlay->toFront(true);
}

void MainComponent::setLoadingMessage(const juce::String &message) {
  if (loadingOverlay)
    loadingOverlay->setMessage(message);
}

void MainComponent::showMissingPluginsWarning(
    const std::vector<Fanfare::RigBuilder::FailedEntry> &failed) {
  std::vector<MissingPluginInfo> missing;
  for (const auto &fe : failed) {
    MissingPluginInfo info;
    info.name = fe.pluginVar.getProperty("name", "").toString();
    info.path = fe.pluginVar.getProperty("path", "").toString();
    info.reason = fe.reason;
    if (info.name.isEmpty() && info.path.isNotEmpty()) {
      info.name = juce::File(info.path).getFileNameWithoutExtension();
    }
    if (info.name.isEmpty())
      info.name = "Unknown Plugin";

    if (fe.key.startsWith("S:")) {
      int slotIdx = fe.key.fromFirstOccurrenceOf("S:", false, false)
                        .upToFirstOccurrenceOf(":", false, false)
                        .getIntValue();
      juce::String slotName;
      if (slotIdx >= 0 && slotIdx < (int)engine.getSlots().size()) {
        if (auto *s = engine.getSlot(slotIdx))
          slotName = s->getName();
      }
      if (slotName.isNotEmpty() && !slotName.startsWithIgnoreCase("Slot "))
        info.location = slotName + " (Strip " + juce::String(slotIdx + 1) + ")";
      else
        info.location = "Strip " + juce::String(slotIdx + 1);
    } else if (fe.key.startsWith("A:")) {
      int auxIdx = fe.key.fromFirstOccurrenceOf("A:", false, false)
                       .upToFirstOccurrenceOf(":", false, false)
                       .getIntValue();
      info.location = (auxIdx == 0 ? "Aux 1 Return" : "Aux 2 Return");
    } else if (fe.key.startsWith("F:")) {
      info.location = "Master FOH";
    } else if (fe.key.startsWith("I:")) {
      info.location = "Master IEM";
    } else {
      info.location = fe.key;
    }
    missing.push_back(info);
  }

  if (!missing.empty()) {
    juce::File diagFile = currentRigFile;
    missingPluginsToast = std::make_unique<MissingPluginsToast>(
        missing, [this]() { missingPluginsToast.reset(); },
        [this, diagFile]() { showRigDoctorModal(diagFile); });
    addAndMakeVisible(missingPluginsToast.get());
    updateMissingPluginsToastBounds();
    missingPluginsToast->toFront(true);

    juce::String logMsg = "Setup loaded with " +
                          juce::String((int)missing.size()) +
                          " plugin issue(s): ";
    for (size_t i = 0; i < missing.size(); ++i) {
      if (i > 0)
        logMsg += ", ";
      logMsg += missing[i].name + " [" + missing[i].location + "]";
      if (missing[i].reason.isNotEmpty())
        logMsg += " (" + missing[i].reason + ")";
    }
    LOG_WARN(logMsg);
  }
}

void MainComponent::updateMissingPluginsToastBounds() {
  if (missingPluginsToast) {
    int w = juce::jmin(520, getWidth() - 40);
    int h = missingPluginsToast->getDesiredHeight();
    int x = (getWidth() - w) / 2;
    int y = 76;
    missingPluginsToast->setBounds(x, y, w, h);
  }
}

bool MainComponent::keyPressed(const juce::KeyPress &key,
                               juce::Component *originatingComponent) {
  if (key == juce::KeyPress::escapeKey) {
    auto closeTopOverlay = [this]() -> bool {
      if (pluginPickerOverlay) { pluginPickerOverlay.reset(); return true; }
      if (pluginManagerOverlay) { pluginManagerOverlay.reset(); return true; }
      if (welcomeOverlay) { welcomeOverlay.reset(); return true; }
      if (stageRemoteOverlay) { stageRemoteOverlay.reset(); return true; }
      if (rigDoctorOverlay) { rigDoctorOverlay.reset(); return true; }
      if (engineTuningModal) { engineTuningModal.reset(); return true; }
      if (resourceInspectorOverlay) { resourceInspectorOverlay.reset(); return true; }
      if (setupBuilderOverlay) { setupBuilderOverlay.reset(); return true; }
      if (configOverlay) { configOverlay.reset(); return true; }
      if (mp3Overlay) { mp3Overlay.reset(); return true; }
      if (samplerOverlay) {
        samplerOverlayOpen.store(false, std::memory_order_release);
        samplerOverlay.reset();
        return true;
      }
      if (midiEffectsOverlay) { midiEffectsOverlay.reset(); return true; }
      if (channelStripOverlay) { channelStripOverlay.reset(); return true; }
      if (fmOverlay) { fmOverlay.reset(); return true; }
      if (b3Overlay) { b3Overlay.reset(); return true; }
      if (synthOverlay) { synthOverlay.reset(); return true; }
      return false;
    };
    if (closeTopOverlay()) {
      resized();
      return true;
    }
    if (focusedStripIndex >= 0) {
      setFocusedStrip(-1);
      return true;
    }
  }

  if (dynamic_cast<juce::TextEditor *>(originatingComponent) != nullptr)
    return false;

  if (key == juce::KeyPress::spaceKey) {
    auto &sm = Fanfare::SetlistManager::getInstance();
    if (sm.hasNext()) {
      auto setups = sm.getSetupsSnapshot();
      int idx = sm.getActiveIndex() + 1;
      if (idx >= 0 && idx < setups.size())
        loadRigFromFile(setups[idx], idx);
    }
    return true;
  } else if (key.getModifiers().isCommandDown() &&
             (key.getKeyCode() == 'N' || key.getKeyCode() == 'n')) {
    showGigNotepadWindow();
    return true;
  } else if (key.getModifiers().isCommandDown() &&
             key.getModifiers().isShiftDown() &&
             (key.getKeyCode() == 'S' || key.getKeyCode() == 's')) {
    saveSongAs();
    return true;
  } else if (key.getModifiers().isCommandDown() &&
             (key.getKeyCode() == 'S' || key.getKeyCode() == 's')) {
    saveCurrentSong();
    return true;
  } else if (key.getModifiers().isCommandDown() &&
             (key.getKeyCode() == 'O' || key.getKeyCode() == 'o')) {
    if (loadBtn.onClick)
      loadBtn.onClick();
    return true;
  } else if (key.getModifiers().isCommandDown() &&
             (key.getKeyCode() == 'L' || key.getKeyCode() == 'l')) {
    setLiveMode(!liveMode);
    return true;
  } else if (key.getKeyCode() == juce::KeyPress::F1Key) {
    Fanfare::openHelpManual("#main-mixer");
    return true;
  } else if (!key.getModifiers().isCommandDown() &&
             !key.getModifiers().isAltDown() &&
             (key.isKeyCode('P') || key.isKeyCode('p'))) {
    engine.triggerPanic();
    return true;
  } else if (!key.getModifiers().isCommandDown() &&
             !key.getModifiers().isAltDown()) {
    // Keys 1-9 recall snapshots in the current setup. The TextEditor guard at the
    // top of this handler keeps digits typed into search/rename fields safe.
    const int digit = key.getKeyCode() - '0';
    if (digit >= 1 && digit <= 9 && digit <= engine.getNumScenes()) {
      recallSnapshot(digit - 1);
      return true;
    }
    if (ThemeManager::isStudio() && rackSlotComponents.size() > 0) {
      if (key == juce::KeyPress::leftKey || key == juce::KeyPress::rightKey) {
        const int dir = (key == juce::KeyPress::rightKey) ? 1 : -1;
        int cur = focusedStripIndex;
        if (cur < 0)
          cur = (dir > 0) ? 1 : 0;
        else {
          // Display order: 1..N-1, then 0
          juce::Array<int> order;
          for (int i = 1; i < rackSlotComponents.size(); ++i)
            if (rackSlotComponents[i]->isVisible() && !rackSlotComponents[i]->isUnusedEmptyStrip())
              order.add(i);
          order.add(0);
          int pos = order.indexOf(cur);
          if (pos >= 0 && order.size() > 0)
            cur = order[(pos + dir + order.size()) % order.size()];
        }
        setFocusedStrip(cur);
        return true;
      }
      if (focusedStripIndex >= 0 && focusedStripIndex < rackSlotComponents.size()) {
        auto *fc = rackSlotComponents[focusedStripIndex];
        if (key == juce::KeyPress::upKey || key == juce::KeyPress::downKey) {
          int lyr = fc->getSelectedLayer() + ((key == juce::KeyPress::downKey) ? 1 : -1);
          fc->setSelectedLayer((lyr + 3) % 3);
          return true;
        }
        if (key.isKeyCode('E') || key.isKeyCode('e')) {
          if (fc->onOpenEditor)
            fc->onOpenEditor(fc->getSelectedLayer());
          return true;
        }
        if (key.isKeyCode('M') || key.isKeyCode('m')) {
          if (auto *sl = engine.getSlot(focusedStripIndex)) {
            sl->setBypass(!sl->isBypassed());
            fc->repaint();
          }
          return true;
        }
        // Solo mirrors mute: S on the focused strip, press again to release.
        if (key.isKeyCode('S') || key.isKeyCode('s')) {
          if (auto *sl = engine.getSlot(focusedStripIndex)) {
            sl->setSoloed(!sl->isSoloed());
            fc->repaint();
          }
          return true;
        }
      }
    }
  }
  return false;
}

void MainComponent::showWebRemoteDialog() {
  if (stageRemoteOverlay != nullptr) {
    stageRemoteOverlay.reset();
    return;
  }
  if (hotspotController == nullptr) {
    hotspotController = std::make_unique<OpenRig::StageHotspotController>();
  }
  const int port = webServer ? webServer->getPort()
                           : Fanfare::AppSettings::getInstance().getWebRemotePort();
  const juce::String token =
      webServer ? webServer->getSessionToken() : juce::String();
  const auto scope = webServer
      ? webServer->getBindScope()
      : OpenRig::WebServer::bindScopeFromString(
            Fanfare::AppSettings::getInstance().getWebRemoteBindScope());
  const bool running = webServer && webServer->isRunning();
  const juce::String bindErr = webServer ? webServer->getLastBindError() : juce::String();
  stageRemoteOverlay = std::make_unique<OpenRig::StageRemoteModalOverlay>(
      *hotspotController, port, token, scope, running, bindErr,
      [this, port](OpenRig::WebServer::BindScope newScope, juce::String& outErr) -> bool {
        Fanfare::AppSettings::getInstance().setWebRemoteBindScope(
            OpenRig::WebServer::bindScopeToString(newScope));
        if (!webServer)
          return false;
        const bool ok = webServer->startServer(port, newScope);
        outErr = webServer->getLastBindError();
        return ok;
      });
  stageRemoteOverlay->onClose = [this]() {
    stageRemoteOverlay.reset();
    repaint();
  };
  addAndMakeVisible(*stageRemoteOverlay);
  stageRemoteOverlay->setBounds(getLocalBounds());
  stageRemoteOverlay->toFront(true);
}

//==============================================================================
// Studio shell (Nov 2026): menu bar, tool rail + context sidebar, scene menu.
// Header controls that moved into menus / the rail stay alive (their onClick
// handlers are reused below), they are just no longer laid out.
//==============================================================================
namespace {
enum MenuIds {
  miNewSong = 1,
  miLoadSong,
  miSaveSong,
  miSaveSongAs,
  miBuildSong,
  miLoadMap,
  miSaveMap,
  miQuit,
  miViewContextBase = 100, // + ToolRail context index
  miCompact = 120,
  miCleanSlate,
  miLiveMode,
  miShowToolRail,
  miShowSceneBar,
  miShowStatusBar,
  miWidthBase = 130, // + preset index
  miThemeBase = 150, // + theme index
  miAudio = 200,
  miBus,
  miEngine,
  miControllerProfile,
  miPluginManager,
  miScan,
  miResetAudio,
  miSettings,
  miNotepad = 300,
  miInspector,
  miRigDoctor,
  miRemote,
  miIemClick,
  miBackupKeyboard,
  miPcIgnore,
  miPcSwitch,
  miPcForward,
  miManual = 400,
  miWelcome,
  miQuickStart,
  miUpdate,
  miAbout
};
constexpr int kStripWidthPresets[] = {96, 124, 160, 220};
const char *const kStripWidthNames[] = {"Narrow", "Normal", "Wide",
                                        "Extra wide"};

juce::PopupMenu::Item menuItem(int id, const juce::String &text,
                               const juce::String &shortcut = {},
                               bool ticked = false, bool enabled = true) {
  juce::PopupMenu::Item it(text);
  it.setID(id);
  it.setTicked(ticked);
  it.setEnabled(enabled);
  it.shortcutKeyDescription = shortcut;
  return it;
}
} // namespace

void MainComponent::showSceneMenu() {
  juce::PopupMenu m;
  m.addSectionHeader("Top Setlist Bar");
  m.addItem(1, "Add Song Slot");
  if (sceneSetupFilePaths.size() > 4)
    m.addItem(2, "Trim Empty Trailing Slots");
  m.addSeparator();
  m.addItem(3, "Save Setlist File (.json)...");
  m.addItem(4, "Load Setlist File (.json)...");
  juce::Component::SafePointer<MainComponent> safeThis(this);
  m.showMenuAsync(
      juce::PopupMenu::Options().withTargetComponent(&sceneMenuBtn),
      [safeThis](int r) {
        if (safeThis == nullptr)
          return;
        if (r == 1) {
          safeThis->sceneSetupFilePaths.add("");
          safeThis->saveButtonMappings();
          safeThis->refreshSceneButtons();
        } else if (r == 2) {
          while (safeThis->sceneSetupFilePaths.size() > 4 &&
                 safeThis->sceneSetupFilePaths[safeThis->sceneSetupFilePaths.size() - 1].isEmpty()) {
            safeThis->sceneSetupFilePaths.remove(safeThis->sceneSetupFilePaths.size() - 1);
          }
          safeThis->saveButtonMappings();
          safeThis->syncSetlistFromTopBar();
          safeThis->refreshSceneButtons();
          safeThis->updatePreloadStatus();
        } else if (r == 3) {
          safeThis->fileChooser = std::make_unique<juce::FileChooser>(
              "Save Top-Bar Setlist...", Fanfare::RigLibrary::getSetsDirectory(), "*.json");
          safeThis->fileChooser->launchAsync(
              juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
              [safeThis](const juce::FileChooser &fc) {
                if (safeThis == nullptr) return;
                auto f = fc.getResult();
                if (f != juce::File()) {
                  if (f.getFileExtension() != ".json")
                    f = f.withFileExtension(".json");
                  safeThis->syncSetlistFromTopBar();
                  Fanfare::SetlistManager::getInstance().saveSetlist(f);
                }
              });
        } else if (r == 4) {
          safeThis->fileChooser = std::make_unique<juce::FileChooser>(
              "Load Setlist into Top Bar...", Fanfare::RigLibrary::getSetsDirectory(), "*.json");
          safeThis->fileChooser->launchAsync(
              juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
              [safeThis](const juce::FileChooser &fc) {
                if (safeThis == nullptr) return;
                auto f = fc.getResult();
                if (f.existsAsFile() && Fanfare::SetlistManager::getInstance().loadSetlist(f)) {
                  auto loaded = Fanfare::SetlistManager::getInstance().getSetupsSnapshot();
                  safeThis->sceneSetupFilePaths.clear();
                  for (const auto &sf : loaded)
                    safeThis->sceneSetupFilePaths.add(sf.getFullPathName());
                  safeThis->saveButtonMappings();
                  safeThis->refreshSceneButtons();
                  safeThis->updatePreloadStatus();
                }
              });
        }
      });
}

void MainComponent::confirmAndQuit() {
  juce::AlertWindow::showAsync(
      juce::MessageBoxOptions()
          .withIconType(juce::MessageBoxIconType::QuestionIcon)
          .withTitle("Quit Fanfare")
          .withMessage("Quit Fanfare? All plugins will be unloaded.")
          .withButton("Quit")
          .withButton("Cancel"),
      [](int result) {
        if (result == 1)
          juce::JUCEApplication::quit();
      });
}

juce::StringArray MainComponent::getMenuBarNames() {
  return {"File", "View", "Rig", "Tools", "Help"};
}

juce::PopupMenu MainComponent::getMenuForIndex(int topLevelMenuIndex,
                                               const juce::String &) {
  juce::PopupMenu m;
  switch (topLevelMenuIndex) {
  case 0: // File
    m.addItem(menuItem(miNewSong, "New song"));
    m.addItem(menuItem(miLoadSong, "Load song...", "Ctrl+O"));
    m.addItem(menuItem(miSaveSong, "Save song", "Ctrl+S"));
    m.addItem(menuItem(miSaveSongAs, "Save song as...", "Ctrl+Shift+S"));
    m.addItem(menuItem(miBuildSong, "Build song from strips..."));
    m.addItem(menuItem(miRigDoctor, "Diagnose & repair song (Rig Doctor)..."));
    m.addSeparator();
    m.addItem(menuItem(miLoadMap, "Load queue map..."));
    m.addItem(menuItem(miSaveMap, "Save queue map..."));
    m.addSeparator();
    m.addItem(menuItem(miQuit, "Quit Fanfare..."));
    break;
  case 1: { // View
    for (int i = 0; i < Fanfare::ToolRail::kNumContexts; ++i)
      m.addItem(menuItem(miViewContextBase + i,
                         LibraryPanel::contextTitle((LibraryPanel::Context)i),
                         {}, sidebarContext == i));
    m.addSeparator();
    m.addItem(menuItem(miCompact, "Stage compact (collapse muted strips)", {},
                       autoCollapseToggle.getToggleState()));
    m.addItem(menuItem(miLiveMode, "Live mode (hide tool rail + sidebar)",
                       "Ctrl+L", liveMode));
    m.addItem(menuItem(miShowToolRail, "Show tool rail", {},
                       showToolRail && !liveMode));
    m.addItem(menuItem(miShowSceneBar, "Show scene bar", {}, showSceneBar));
    m.addItem(menuItem(miShowStatusBar, "Show status bar", {}, showStatusBar));
    m.addItem(menuItem(miCleanSlate, "Clean slate for this song", {},
                       freshBuildToggle.getToggleState()));
    juce::PopupMenu widths;
    for (int i = 0; i < 4; ++i)
      widths.addItem(menuItem(
          miWidthBase + i, kStripWidthNames[i], {},
          std::abs(preferredExpandedWidth - kStripWidthPresets[i]) < 8));
    m.addSubMenu("Strip width", widths);
    juce::PopupMenu themes;
    auto names = ThemeManager::getInstance().getThemeNames();
    for (int i = 0; i < names.size(); ++i)
      themes.addItem(
          menuItem(miThemeBase + i, names[i], {},
                   ThemeManager::getInstance().getCurrentIndex() == i));
    m.addSubMenu("Theme", themes);
    break;
  }
  case 2: // Rig
    m.addItem(menuItem(miAudio, "Audio & MIDI settings..."));
    m.addItem(menuItem(miBus, "Bus routing..."));
    m.addItem(menuItem(miControllerProfile, "Controller profile..."));
    m.addItem(menuItem(miEngine, "Engine & CPU tuning..."));
    m.addSeparator();
    m.addItem(menuItem(miPluginManager, "Plugin manager..."));
    m.addItem(menuItem(miScan, "Scan for plugins"));
    m.addItem(menuItem(miResetAudio, "Reset audio driver"));
    m.addSeparator();
    m.addItem(menuItem(miSettings, "All settings..."));
    break;
  case 3: // Tools
    m.addItem(menuItem(miNotepad, "Gig notepad", "Ctrl+N"));
    m.addItem(menuItem(miInspector, "Resource inspector"));
    m.addItem(menuItem(miRigDoctor, "Rig doctor (diagnose & repair)..."));
    m.addItem(menuItem(miRemote, "Tablet remote..."));
    m.addItem(menuItem(miIemClick, "IEM click / count-in...", {},
                       engine.getClickTrack().isEnabled()));
    m.addItem(menuItem(miBackupKeyboard, "Backup keyboard remap...", {},
                       Fanfare::BackupKeyboardMap::getInstance().isEnabled()));
    {
      juce::PopupMenu pcMenu;
      const int pcMode = engine.getProgramChangeMode();
      pcMenu.addItem(menuItem(miPcIgnore, "Ignore All Program Changes (Safe)", {},
                              pcMode == FanfareEngine::PcIgnoreAll));
      pcMenu.addItem(menuItem(miPcSwitch, "Switch Songs & Scenes (Triggers)", {},
                              pcMode == FanfareEngine::PcSwitchRig));
      pcMenu.addItem(menuItem(miPcForward, "Forward to Plugins (Patch Change)", {},
                              pcMode == FanfareEngine::PcForwardToPlugins));
      m.addSubMenu("Program change filter", pcMenu);
    }
    m.addItem(menuItem(miViewContextBase + Fanfare::ToolRail::Midi,
                       "MIDI monitor", {},
                       sidebarContext == Fanfare::ToolRail::Midi));
    m.addSeparator();
    m.addItem(menuItem(miSettings, "Settings..."));
    break;
  case 4: // Help
    m.addItem(menuItem(miManual, "User manual", "F1"));
    m.addItem(menuItem(miWelcome, "Welcome screen..."));
    m.addItem(menuItem(miQuickStart, "Quick start..."));
    if (latestReleaseUrl.isNotEmpty())
      m.addItem(menuItem(miUpdate, "Get the new release..."));
    m.addSeparator();
    m.addItem(menuItem(miAbout, "About Fanfare"));
    break;
  default:
    break;
  }
  return m;
}

void MainComponent::setLiveMode(bool on) {
  if (liveMode == on)
    return;
  liveMode = on;
  if (on) {
    setSidebarContext(-1);
    autoCollapseToggle.setToggleState(true, juce::dontSendNotification);
    updateStripCollapseStates();
  }
  resized();
  repaint();
  menuItemsChanged();
}

void MainComponent::loadPanelVisibility() {
  auto &s = Fanfare::AppSettings::getInstance();
  showToolRail = s.getBool("uiShowToolRail", true);
  showSceneBar = s.getBool("uiShowSceneBar", true);
  showStatusBar = s.getBool("uiShowStatusBar", true);
}

void MainComponent::savePanelVisibility() {
  auto &s = Fanfare::AppSettings::getInstance();
  s.setBool("uiShowToolRail", showToolRail);
  s.setBool("uiShowSceneBar", showSceneBar);
  s.setBool("uiShowStatusBar", showStatusBar);
}

void MainComponent::applyPanelVisibility() {
  savePanelVisibility();
  resized();
  repaint();
  menuItemsChanged();
}

void MainComponent::menuItemSelected(int id, int) {
  auto click = [](juce::Button &b) {
    if (b.onClick)
      b.onClick();
  };
  if (id >= miViewContextBase &&
      id < miViewContextBase + Fanfare::ToolRail::kNumContexts) {
    const int targetCtx = id - miViewContextBase;
    setSidebarContext(sidebarContext == targetCtx ? -1 : targetCtx);
    return;
  }
  if (id >= miWidthBase && id < miWidthBase + 4) {
    stripWidthSlider.setValue(kStripWidthPresets[id - miWidthBase],
                              juce::sendNotificationSync);
    return;
  }
  if (id >= miThemeBase && id < miThemeBase + 32) {
    ThemeManager::getInstance().setCurrentByIndex(id - miThemeBase);
    return;
  }
  switch (id) {
  case miNewSong:
    resetToNewSong();
    break;
  case miLoadSong:
    click(loadBtn);
    break;
  case miSaveSong:
    saveCurrentSong();
    break;
  case miSaveSongAs:
    saveSongAs();
    break;
  case miBuildSong:
    click(setupBuilderBtn);
    break;
  case miLoadMap:
    click(loadSetBtn);
    break;
  case miSaveMap:
    click(saveSetBtn);
    break;
  case miQuit:
    confirmAndQuit();
    break;
  case miCompact:
    autoCollapseToggle.setToggleState(!autoCollapseToggle.getToggleState(),
                                      juce::dontSendNotification);
    click(autoCollapseToggle);
    break;
  case miCleanSlate:
    freshBuildToggle.setToggleState(!freshBuildToggle.getToggleState(),
                                    juce::dontSendNotification);
    click(freshBuildToggle);
    break;
  case miLiveMode:
    setLiveMode(!liveMode);
    break;
  case miShowToolRail:
    showToolRail = !showToolRail;
    applyPanelVisibility();
    break;
  case miShowSceneBar:
    showSceneBar = !showSceneBar;
    applyPanelVisibility();
    break;
  case miShowStatusBar:
    showStatusBar = !showStatusBar;
    applyPanelVisibility();
    break;
  case miAudio:
    click(audioSettingsBtn);
    break;
  case miBus:
    click(busRoutingBtn);
    break;
  case miControllerProfile:
    Fanfare::showControllerProfileEditor();
    break;
  case miEngine:
    showEngineTuningModal();
    break;
  case miPluginManager:
    showPluginManagerOverlay();
    break;
  case miScan:
    click(scanButton);
    break;
  case miResetAudio:
    click(resetAudioBtn);
    break;
  case miSettings:
    showConfigOverlay();
    break;
  case miNotepad:
    showGigNotepadWindow();
    break;
  case miInspector:
    showResourceInspectorModal();
    break;
  case miRigDoctor:
    showRigDoctorModal();
    break;
  case miRemote:
    showWebRemoteDialog();
    break;
  case miIemClick:
    showClickPopover();
    break;
  case miBackupKeyboard:
    showBackupKeyboardDialog();
    break;
  case miPcIgnore:
    engine.setProgramChangeMode(FanfareEngine::PcIgnoreAll);
    saveProgramChangeModePreference();
    break;
  case miPcSwitch:
    engine.setProgramChangeMode(FanfareEngine::PcSwitchRig);
    saveProgramChangeModePreference();
    break;
  case miPcForward:
    engine.setProgramChangeMode(FanfareEngine::PcForwardToPlugins);
    saveProgramChangeModePreference();
    break;
  case miManual:
    Fanfare::openHelpManual("#main-mixer");
    break;
  case miWelcome:
    showWelcomeModal();
    break;
  case miQuickStart:
    showQuickStartDialog(false);
    break;
  case miUpdate:
    click(updateBadgeBtn);
    break;
  case miAbout:
    showAboutDialog();
    break;
  default:
    break;
  }
}

void MainComponent::showWelcomeModal() {
  Fanfare::StartupWelcomeModal::Actions a;
  a.onNewSong = [this] { resetToNewSong(); };
  a.onOpenSong = [this] {
    if (loadBtn.onClick)
      loadBtn.onClick();
  };
  a.onBuildSong = [this] {
    if (setupBuilderBtn.onClick)
      setupBuilderBtn.onClick();
  };
  a.onScanPlugins = [this] {
    if (scanButton.onClick)
      scanButton.onClick();
  };
  a.onLoadRecentSong = [this](const juce::File &file) {
    loadRigFromFile(file);
  };
  a.onOpenSettings = [this] { showConfigOverlay(); };
  a.onClose = [this] {
    welcomeOverlay.reset();
    resized();
    repaint();
  };

  welcomeOverlay = std::make_unique<Fanfare::StartupWelcomeModal>(
      std::move(a), engine.getNumAvailablePlugins());
  addAndMakeVisible(welcomeOverlay.get());
  welcomeOverlay->setBounds(getLocalBounds());
  welcomeOverlay->toFront(true);
}

void MainComponent::showPluginManagerOverlay() {
  pluginPickerOverlay.reset();
  pluginManagerOverlay = std::make_unique<Fanfare::PluginManagerOverlay>(
      engine,
      [this] {
        if (scanButton.onClick)
          scanButton.onClick();
      },
      [this] {
        pluginManagerOverlay.reset();
        resized();
        repaint();
      });
  addAndMakeVisible(pluginManagerOverlay.get());
  pluginManagerOverlay->setBounds(getLocalBounds());
  pluginManagerOverlay->toFront(true);
}

void MainComponent::showClickPopover() {
  struct ClickPopoverComp : public juce::Component, private juce::Timer {
    Fanfare::IemClickTrack &clk;
    juce::Label titleLbl{"", "IEM-ONLY CLICK / COUNT-IN"};
    juce::Label bpmLbl{"", "BPM"};
    juce::Slider bpmSlider;
    juce::TextButton tapBtn{"TAP"};
    juce::Label sigLbl{"", "TIME SIG"};
    juce::ComboBox sigCombo;
    juce::Label modeLbl{"", "MODE"};
    juce::ComboBox modeCombo;
    juce::Label lvlLbl{"", "IEM LEVEL"};
    juce::Slider lvlSlider;
    juce::Label midiLbl{"", "MIDI"};
    juce::Label midiBindingLbl{"", "Not set"};
    juce::TextButton midiLearnBtn{"Learn"};
    juce::TextButton midiClearBtn{"Clear"};
    juce::TextButton startStopBtn{"START CLICK"};
    bool learningMidi = false;
    double lastTapMs = 0.0;

    explicit ClickPopoverComp(Fanfare::IemClickTrack &c) : clk(c) {
      titleLbl.setFont(BoutiqueLookAndFeel::condensedFont(13.0f, 0.06f));
      titleLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::iem));
      addAndMakeVisible(titleLbl);

      bpmLbl.setFont(BoutiqueLookAndFeel::condensedFont(11.0f, 0.04f));
      addAndMakeVisible(bpmLbl);
      bpmSlider.setRange(40.0, 240.0, 1.0);
      bpmSlider.setValue(clk.getBpm(), juce::dontSendNotification);
      bpmSlider.setSliderStyle(juce::Slider::LinearHorizontal);
      bpmSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 48, 22);
      bpmSlider.onValueChange = [this] { clk.setBpm((float)bpmSlider.getValue()); };
      addAndMakeVisible(bpmSlider);

      Fanfare::setButtonRole(tapBtn, Fanfare::ButtonRole::Standard);
      tapBtn.onClick = [this] {
        const double nowMs = juce::Time::getMillisecondCounterHiRes();
        if (lastTapMs > 0.0) {
          const double dt = nowMs - lastTapMs;
          if (dt >= 250.0 && dt <= 1800.0) {
            const float tapped = (float)juce::jlimit(40.0, 240.0, 60000.0 / dt);
            bpmSlider.setValue(std::round(tapped), juce::sendNotificationSync);
          }
        }
        lastTapMs = nowMs;
      };
      addAndMakeVisible(tapBtn);

      sigLbl.setFont(BoutiqueLookAndFeel::condensedFont(11.0f, 0.04f));
      addAndMakeVisible(sigLbl);
      sigCombo.addItem("4/4", 4);
      sigCombo.addItem("3/4", 3);
      sigCombo.addItem("6/8", 6);
      sigCombo.addItem("2/4", 2);
      sigCombo.setSelectedId(clk.getBeatsPerBar(), juce::dontSendNotification);
      sigCombo.onChange = [this] { clk.setBeatsPerBar(sigCombo.getSelectedId()); };
      addAndMakeVisible(sigCombo);

      modeLbl.setFont(BoutiqueLookAndFeel::condensedFont(11.0f, 0.04f));
      addAndMakeVisible(modeLbl);
      modeCombo.addItem("Continuous", 1);
      modeCombo.addItem("1-Bar Count-In", 2);
      modeCombo.addItem("2-Bar Count-In", 3);
      modeCombo.setSelectedId(clk.getMode() + 1, juce::dontSendNotification);
      modeCombo.onChange = [this] { clk.setMode(modeCombo.getSelectedId() - 1); };
      addAndMakeVisible(modeCombo);

      lvlLbl.setFont(BoutiqueLookAndFeel::condensedFont(11.0f, 0.04f));
      addAndMakeVisible(lvlLbl);
      lvlSlider.setRange(0.0, 1.0, 0.01);
      lvlSlider.setValue(clk.getLevel(), juce::dontSendNotification);
      lvlSlider.setSliderStyle(juce::Slider::LinearHorizontal);
      lvlSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 48, 22);
      lvlSlider.onValueChange = [this] { clk.setLevel((float)lvlSlider.getValue()); };
      addAndMakeVisible(lvlSlider);

      midiLbl.setFont(BoutiqueLookAndFeel::condensedFont(11.0f, 0.04f));
      addAndMakeVisible(midiLbl);
      midiBindingLbl.setFont(BoutiqueLookAndFeel::monoFont(11.0f));
      midiBindingLbl.setColour(juce::Label::textColourId,
                               ThemeManager::get(Theme::Role::textDim));
      addAndMakeVisible(midiBindingLbl);

      Fanfare::setButtonRole(midiLearnBtn, Fanfare::ButtonRole::Standard);
      midiLearnBtn.setTooltip("Learn a MIDI CC to toggle IEM Click Start/Stop");
      midiLearnBtn.onClick = [this] {
        if (learningMidi) {
          Fanfare::MidiLearnBus::getInstance().disarmIfOwner(this);
          learningMidi = false;
          syncMidiBinding();
          return;
        }
        learningMidi = true;
        midiLearnBtn.setButtonText("Move CC...");
        Fanfare::setButtonRole(midiLearnBtn, Fanfare::ButtonRole::Primary);
        juce::Component::SafePointer<ClickPopoverComp> safeThis(this);
        Fanfare::MidiLearnBus::Target target;
        target.label = "IEM Click Start/Stop";
        target.targetId = SetupMidiTriggers::kClickToggleKey;
        target.onBind = [safeThis](int cc) {
          if (safeThis == nullptr)
            return;
          SetupMidiTrigger t;
          t.isProgramChange = false;
          t.number = cc;
          t.channel = 0; // omni
          SetupMidiTriggers::getInstance().setTrigger(
              SetupMidiTriggers::kClickToggleKey, t);
          safeThis->learningMidi = false;
          safeThis->syncMidiBinding();
        };
        Fanfare::MidiLearnBus::getInstance().arm(std::move(target), this);
      };
      addAndMakeVisible(midiLearnBtn);

      Fanfare::setButtonRole(midiClearBtn, Fanfare::ButtonRole::Subtle);
      midiClearBtn.onClick = [this] {
        Fanfare::MidiLearnBus::getInstance().disarmIfOwner(this);
        learningMidi = false;
        SetupMidiTriggers::getInstance().clearTrigger(
            SetupMidiTriggers::kClickToggleKey);
        syncMidiBinding();
      };
      addAndMakeVisible(midiClearBtn);
      syncMidiBinding();

      syncButton();
      startStopBtn.onClick = [this] {
        clk.setEnabled(!clk.isEnabled());
        syncButton();
      };
      addAndMakeVisible(startStopBtn);
      startTimerHz(10);
      setSize(320, 248);
    }

    ~ClickPopoverComp() override {
      stopTimer();
      Fanfare::MidiLearnBus::getInstance().disarmIfOwner(this);
    }

    void timerCallback() override { syncButton(); }

    void syncMidiBinding() {
      const auto t = SetupMidiTriggers::getInstance().getTrigger(
          SetupMidiTriggers::kClickToggleKey);
      const bool bound = (t.number >= 0);
      midiBindingLbl.setText(bound ? t.toString() : "Not set",
                             juce::dontSendNotification);
      midiClearBtn.setEnabled(bound);
      if (!learningMidi) {
        midiLearnBtn.setButtonText("Learn");
        Fanfare::setButtonRole(midiLearnBtn, Fanfare::ButtonRole::Standard);
      }
    }

    void syncButton() {
      const bool on = clk.isEnabled();
      startStopBtn.setButtonText(on ? "STOP CLICK" : "START CLICK");
      Fanfare::setButtonRole(startStopBtn, on ? Fanfare::ButtonRole::Danger
                                              : Fanfare::ButtonRole::Iem);
    }

    void resized() override {
      auto r = getLocalBounds().reduced(12);
      titleLbl.setBounds(r.removeFromTop(22));
      r.removeFromTop(6);
      auto r1 = r.removeFromTop(26);
      bpmLbl.setBounds(r1.removeFromLeft(56));
      tapBtn.setBounds(r1.removeFromRight(46).reduced(0, 1));
      r1.removeFromRight(4);
      bpmSlider.setBounds(r1);
      r.removeFromTop(6);
      auto r2 = r.removeFromTop(26);
      sigLbl.setBounds(r2.removeFromLeft(56));
      sigCombo.setBounds(r2.removeFromLeft(72));
      r2.removeFromLeft(8);
      modeLbl.setBounds(r2.removeFromLeft(40));
      modeCombo.setBounds(r2);
      r.removeFromTop(6);
      auto r3 = r.removeFromTop(26);
      lvlLbl.setBounds(r3.removeFromLeft(56));
      lvlSlider.setBounds(r3);
      r.removeFromTop(6);
      auto r4 = r.removeFromTop(26);
      midiLbl.setBounds(r4.removeFromLeft(56));
      midiClearBtn.setBounds(r4.removeFromRight(48).reduced(0, 1));
      r4.removeFromRight(4);
      midiLearnBtn.setBounds(r4.removeFromRight(76).reduced(0, 1));
      r4.removeFromRight(4);
      midiBindingLbl.setBounds(r4);
      r.removeFromTop(10);
      startStopBtn.setBounds(r.removeFromTop(30));
    }
  };

  auto *comp = new ClickPopoverComp(engine.getClickTrack());
  juce::CallOutBox::launchAsynchronously(
      std::unique_ptr<juce::Component>(comp),
      clickBtn.isVisible() ? clickBtn.getScreenBounds() : getScreenBounds().removeFromTop(36),
      this);
}

void MainComponent::showBackupKeyboardDialog() {
  struct BackupKbComp : public juce::Component {
    Fanfare::BackupKeyboardMap &bkm = Fanfare::BackupKeyboardMap::getInstance();
    juce::Label titleLbl{"", "BACKUP KEYBOARD QUICK REMAP"};
    juce::Label subLbl{"", "Global MIDI input transform (no song edits needed)"};
    juce::ToggleButton enableToggle{"ENABLE BACKUP KEYBOARD REMAP"};
    juce::Label chLbl{"", "CHANNEL"};
    juce::ComboBox chCombo;
    juce::Label trLbl{"", "TRANSPOSE"};
    juce::Slider trSlider;
    juce::TextButton octDownBtn{"-12"};
    juce::TextButton octZeroBtn{"0"};
    juce::TextButton octUpBtn{"+12"};
    juce::ToggleButton invSustToggle{"INVERT SUSTAIN PEDAL (CC 64: Yamaha <-> Roland)"};
    juce::Label ccLbl{"", "REMAP CC"};
    juce::ComboBox srcCcCombo;
    juce::Label arrowLbl{"", "->"};
    juce::ComboBox dstCcCombo;

    BackupKbComp() {
      titleLbl.setFont(BoutiqueLookAndFeel::condensedFont(13.0f, 0.06f));
      titleLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::accent));
      addAndMakeVisible(titleLbl);

      subLbl.setFont(juce::FontOptions(11.5f));
      subLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textDim));
      addAndMakeVisible(subLbl);

      enableToggle.setToggleState(bkm.isEnabled(), juce::dontSendNotification);
      enableToggle.onClick = [this] { bkm.setEnabled(enableToggle.getToggleState()); };
      addAndMakeVisible(enableToggle);

      chLbl.setFont(BoutiqueLookAndFeel::condensedFont(11.0f, 0.04f));
      addAndMakeVisible(chLbl);
      chCombo.addItem("Pass-through (keep incoming)", 1);
      for (int c = 1; c <= 16; ++c)
        chCombo.addItem("Force All -> Ch " + juce::String(c), c + 1);
      chCombo.setSelectedId(bkm.getForceChannel() + 1, juce::dontSendNotification);
      chCombo.onChange = [this] { bkm.setForceChannel(chCombo.getSelectedId() - 1); };
      addAndMakeVisible(chCombo);

      trLbl.setFont(BoutiqueLookAndFeel::condensedFont(11.0f, 0.04f));
      addAndMakeVisible(trLbl);
      trSlider.setRange(-24.0, 24.0, 1.0);
      trSlider.setValue(bkm.getTransposeSemis(), juce::dontSendNotification);
      trSlider.setSliderStyle(juce::Slider::LinearHorizontal);
      trSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 40, 22);
      trSlider.onValueChange = [this] {
        bkm.setTransposeSemis(juce::roundToInt(trSlider.getValue()));
      };
      addAndMakeVisible(trSlider);

      for (auto *b : {&octDownBtn, &octZeroBtn, &octUpBtn}) {
        Fanfare::setButtonRole(*b, Fanfare::ButtonRole::Standard);
        addAndMakeVisible(*b);
      }
      octDownBtn.onClick = [this] { trSlider.setValue(-12, juce::sendNotificationSync); };
      octZeroBtn.onClick = [this] { trSlider.setValue(0, juce::sendNotificationSync); };
      octUpBtn.onClick = [this] { trSlider.setValue(12, juce::sendNotificationSync); };

      invSustToggle.setToggleState(bkm.isInvertSustain(), juce::dontSendNotification);
      invSustToggle.onClick = [this] { bkm.setInvertSustain(invSustToggle.getToggleState()); };
      addAndMakeVisible(invSustToggle);

      ccLbl.setFont(BoutiqueLookAndFeel::condensedFont(11.0f, 0.04f));
      addAndMakeVisible(ccLbl);
      srcCcCombo.addItem("Off", 1);
      for (int cc = 0; cc < 128; ++cc)
        srcCcCombo.addItem("CC " + juce::String(cc), cc + 2);
      srcCcCombo.setSelectedId(bkm.getRemapSrcCC() < 0 ? 1 : (bkm.getRemapSrcCC() + 2),
                               juce::dontSendNotification);
      srcCcCombo.onChange = [this] {
        const int id = srcCcCombo.getSelectedId();
        bkm.setRemapSrcCC(id <= 1 ? -1 : (id - 2));
      };
      addAndMakeVisible(srcCcCombo);

      arrowLbl.setJustificationType(juce::Justification::centred);
      addAndMakeVisible(arrowLbl);

      for (int cc = 0; cc < 128; ++cc)
        dstCcCombo.addItem("CC " + juce::String(cc), cc + 1);
      dstCcCombo.setSelectedId(bkm.getRemapDstCC() + 1, juce::dontSendNotification);
      dstCcCombo.onChange = [this] { bkm.setRemapDstCC(dstCcCombo.getSelectedId() - 1); };
      addAndMakeVisible(dstCcCombo);

      setSize(390, 246);
    }

    void resized() override {
      auto r = getLocalBounds().reduced(14);
      titleLbl.setBounds(r.removeFromTop(20));
      subLbl.setBounds(r.removeFromTop(18));
      r.removeFromTop(6);
      enableToggle.setBounds(r.removeFromTop(26));
      r.removeFromTop(6);
      auto rCh = r.removeFromTop(26);
      chLbl.setBounds(rCh.removeFromLeft(74));
      chCombo.setBounds(rCh);
      r.removeFromTop(6);
      auto rTr = r.removeFromTop(26);
      trLbl.setBounds(rTr.removeFromLeft(74));
      octUpBtn.setBounds(rTr.removeFromRight(34).reduced(1));
      octZeroBtn.setBounds(rTr.removeFromRight(28).reduced(1));
      octDownBtn.setBounds(rTr.removeFromRight(34).reduced(1));
      rTr.removeFromRight(4);
      trSlider.setBounds(rTr);
      r.removeFromTop(6);
      invSustToggle.setBounds(r.removeFromTop(26));
      r.removeFromTop(6);
      auto rCc = r.removeFromTop(26);
      ccLbl.setBounds(rCc.removeFromLeft(74));
      srcCcCombo.setBounds(rCc.removeFromLeft(110));
      arrowLbl.setBounds(rCc.removeFromLeft(26));
      dstCcCombo.setBounds(rCc);
    }
  };

  auto *comp = new BackupKbComp();
  juce::CallOutBox::launchAsynchronously(
      std::unique_ptr<juce::Component>(comp),
      getScreenBounds().removeFromTop(36).withWidth(260),
      this);
}
