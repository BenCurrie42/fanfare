#pragma once

#include "AssetLoader.h"
#include "BoutiqueLookAndFeel.h"
#include "ChannelStripComponent.h"
#include "ConfigModalOverlay.h"
#include "EngineTuningModal.h"
#include "MidiEffectsComponent.h"
#include "SamplerComponent.h"
#include "Mp3PlayerComponent.h"
#include "FanfareSynthComponent.h"
#include "Synth/Fm/ui/FmSynthComponent.h"
#include "Synth/B3/ui/B3OrganComponent.h"
#include "Synth/EP/ui/EpPianoComponent.h"
#include "PedalboardComponent.h"
#include "MasterWavRecorderModal.h"
#include "ResourceInspectorModal.h"
#include "RigDoctorModal.h"
#include "GigNotepadWindow.h"
#include "SetupMidiTriggers.h"
#include "LoadingOverlay.h"
#include "MissingPluginsToast.h"
#include "SetupBuilderOverlay.h"
#include "Logger.h"
#include "LibraryPanel.h"
#include "MidiLearnBus.h"
#include "MidiMonitorComponent.h"
#include "ControllerProfile.h"
#include "FeedbackClient.h"
#include "NoteRangeComponent.h"
#include "IMidiNoteLearner.h"
#include "LiveMidiMonitorState.h"
#include "StageKeyboardDock.h"
#include "FanfareConstants.h"
#include "FanfareEngine.h"
#include "GlitchTelemetry.h"
#include "RackSlotComponent.h"
#include "RigLibrary.h"
#include "QueueButtonComponent.h"
#include "SceneButtonComponent.h"
#include "RigTransitioner.h"
#include "AnalogVuMeter.h"
#include "ThermalMonitor.h"
#include "UpdateChecker.h"
#include "WlanScanGuard.h"
#include "ToolRail.h"
#include "QueueTilesPanel.h"
#include "SnapshotRailComponent.h"
#include "StartupWelcomeModal.h"
#include "OnboardingModal.h"
#include "PluginManagerOverlay.h"
#include "PluginPickerOverlay.h"
#include "BackupKeyboardMap.h"
#include "Web/OpenRigWebServer.h"
#include "Web/WebHostInterface.h"
#include "Web/StageHotspotController.h"
#include "Web/StageRemoteModalOverlay.h"
#include <JuceHeader.h>
#include <functional>

//==============================================================================
/*
    This component lives inside our window, and this is where you should put all
    your controls and content.
*/
class MainComponent : public juce::Component,
                      public juce::DragAndDropContainer,
                      public juce::MidiInputCallback,
                      public juce::AudioIODeviceCallback,
                      public juce::ChangeListener,
                      public juce::Timer,
                      public juce::KeyListener,
                      public juce::MenuBarModel,
                      public OpenRig::IWebHost {
public:
  //==============================================================================
  MainComponent();
  ~MainComponent() override;

  void timerCallback() override;
  bool keyPressed (const juce::KeyPress& key, juce::Component* originatingComponent) override;

  // --- MenuBarModel (File / View / Rig / Tools / Help) ---
  juce::StringArray getMenuBarNames() override;
  juce::PopupMenu getMenuForIndex(int topLevelMenuIndex, const juce::String& menuName) override;
  void menuItemSelected(int menuItemID, int topLevelMenuIndex) override;

  // --- AudioIODeviceCallback ---
  void audioDeviceIOCallbackWithContext(
      const float *const *inputChannelData, int numInputChannels,
      float *const *outputChannelData, int numOutputChannels, int numSamples,
      const juce::AudioIODeviceCallbackContext &context) override;
  void audioDeviceAboutToStart(juce::AudioIODevice *device) override;
  void audioDeviceStopped() override;

  //==============================================================================
  void paint(juce::Graphics &) override;
  void resized() override;
  void mouseDown(const juce::MouseEvent &e) override;

  void updateSetupButtonLabels();

  void saveAudioSettings();
  void loadAudioSettings();
  void resetAudioDevice();
  void setAuxLogoImage(const juce::Image &loaded, bool animate);
  void chooseAuxLogoImage();
  void resetAuxLogoImage();
  void loadAuxLogoPreference();
  void saveAuxLogoPreference() const;
  void showAboutDialog();
  void showQuickStartDialog(bool isFirstRunPrompt = false);
  void showWelcomeModal();
  void showOnboardingModal();
  void showOnboardingTour();
  void showPluginManagerOverlay();
  void onStartupSplashFinished();
  bool liveMode = false;
  void setLiveMode(bool on);
  bool showToolRail = true;
  bool showSceneBar = true;
  bool showStatusBar = true;
  bool showStageKeyboard = true;
  void setStageKeyboardVisible(bool visible);
  void loadPanelVisibility();
  void savePanelVisibility();
  void applyPanelVisibility();
  bool reopenLastSongOnStartup();
  void rememberLastSong(const juce::File &file);
  void resetToNewSong();
  bool saveRigToFile(const juce::File &targetFile);
  void saveCurrentSong();
  void saveSongAs();
  void saveConfirmOverwritePreference() const;
  void saveProgramChangeModePreference() const;
  void toggleIemClickTrack() {
    setIemClickTrackEnabled(!engine.getClickTrack().isEnabled());
  }

  void setIemClickTrackEnabled(bool enabled) {
    auto &clk = engine.getClickTrack();
    clk.setEnabled(enabled);
    syncClickButton();
  }

  void showClickPopover();
  void showMidiFeedbackDialog();
  void showPrePerformanceChecklist(bool fromLiveMode = false);
  void showBackupKeyboardDialog();
  void showConfigOverlay();
  void setActiveMidiNoteLearner(juce::Component* learner) {
    activeMidiNoteLearner = learner;
    hasMidiNoteLearner.store(learner != nullptr, std::memory_order_release);
  }
  void openNoteRangeOverlay(RackSlot *slot, int slotIndex, int initialSocket = -1);
  void closeNoteRangeOverlay();
  double getCpuUsage() override { return deviceManager.getCpuUsage() * 100.0; }
  int getAudioUnderruns() const override { return glitchTelemetry.getTotalUnderruns(); }
  bool isThermalWarningActive() const override { return thermalMonitor.isWarningActive(); }
  int getCpuTemperatureCelsius() const override { return thermalMonitor.getTemperatureCelsius(); }
  juce::String getThermalBadgeText() const override { return thermalMonitor.getSnapshot().badgeText; }
  void loadRigFromFile(const juce::File &file, int targetSetlistIndex = -1) override;
  void updateStripCollapseStates();
  void refreshThemeDependentStyles();
  void recallSnapshot(int sceneIdx) override;
  void refreshSnapshotRail();

private:
  //==============================================================================
  juce::AudioDeviceManager deviceManager;
  FanfareEngine engine;
  BoutiqueLookAndFeel boutiqueLookAndFeel;
  juce::TooltipWindow tooltipWindow{this};

  juce::ImageButton aboutBtn;
  juce::ImageButton settingsGearBtn;
  juce::TextButton scanButton{"SCAN FOR PLUGINS"};
  juce::TextButton audioSettingsBtn{"AUDIO SETTINGS"};
  juce::TextButton busRoutingBtn{"BUS ROUTING"};
  juce::TextButton saveBtn{"SAVE SONG"};
  juce::TextButton loadBtn{"LOAD SONG"};
  juce::TextButton gigNotepadBtn{"NOTEPAD"};
  juce::TextButton webRemoteBtn{"REMOTE"};
  juce::TextButton quickStartBtn{"?"};
  juce::TextButton mainHelpBtn{"Help"};
  juce::TextButton updateBadgeBtn{"UPDATE"};
  struct ClickTrackButton : juce::TextButton {
    ClickTrackButton() : TextButton("CLICK") {}
    std::function<void()> onOpenSettings;

    void mouseDown(const juce::MouseEvent &event) override {
      settingsPress = event.mods.isPopupMenu() || event.mods.isShiftDown();
      if (!settingsPress)
        TextButton::mouseDown(event);
    }

    void mouseDrag(const juce::MouseEvent &event) override {
      if (!settingsPress)
        TextButton::mouseDrag(event);
    }

    void mouseUp(const juce::MouseEvent &event) override {
      if (!settingsPress) {
        TextButton::mouseUp(event);
        return;
      }
      settingsPress = false;
      if (getLocalBounds().contains(event.getPosition()) && onOpenSettings)
        onOpenSettings();
    }

  private:
    bool settingsPress = false;
  } clickBtn;
  void syncClickButton();
  juce::String latestReleaseUrl;
  juce::TextButton prevSetlistBtn{"<<"};
  juce::TextButton nextSetlistBtn{">>"};
  juce::TextButton panicBtn{"PANIC"};
  juce::TextButton resetAudioBtn{"RESET AUDIO"};
  juce::TextButton exitBtn{"EXIT"};
  struct RackViewport : public juce::Viewport {
    std::function<void(const juce::Rectangle<int> &)> onVisibleAreaChanged;
    void visibleAreaChanged(const juce::Rectangle<int> &r) override {
      juce::Viewport::visibleAreaChanged(r);
      if (onVisibleAreaChanged)
        onVisibleAreaChanged(r);
    }
  };
  struct RackScrollListener : public juce::ScrollBar::Listener {
    MainComponent *owner = nullptr;
    void scrollBarMoved(juce::ScrollBar *, double newRangeStart) override {
      if (owner != nullptr)
        owner->setRackScrollX((int)std::round(newRangeStart));
    }
  } rackScrollListener;
  void setRackScrollX(int newX);
  void scrollRackBy(int deltaPx);
  void ensureStripVisibleInRack(RackSlotComponent *target);
  void setFocusedStrip(int slotIdx);
  int focusedStripIndex = -1;

  struct StripRulerBar : public juce::Component {
    MainComponent *owner = nullptr;
    void paint(juce::Graphics &g) override;
    void mouseDown(const juce::MouseEvent &e) override;
  } stripRulerBar;

  juce::Component rackStripContainer;
  RackViewport rackViewport;
  juce::ScrollBar rackHScrollBar{false};
  juce::TextButton rackScrollLeftBtn{"<"};
  juce::TextButton rackScrollRightBtn{">"};
  juce::OwnedArray<RackSlotComponent> rackSlotComponents;
  juce::OwnedArray<RackSlotComponent> auxReturnComponents;

  // Overlays & Windows
  std::unique_ptr<ChannelStripComponent> channelStripOverlay;
  std::unique_ptr<MidiEffectsComponent> midiEffectsOverlay;
  std::unique_ptr<NoteRangeComponent> noteRangeOverlay;
  std::unique_ptr<SamplerComponent> samplerOverlay;
  std::unique_ptr<Mp3PlayerComponent> mp3Overlay;
  std::unique_ptr<FanfareSynthComponent> synthOverlay;
  std::unique_ptr<FmSynthComponent> fmOverlay;
  std::unique_ptr<B3OrganComponent> b3Overlay;
  std::unique_ptr<EpPianoComponent> epOverlay;
  std::unique_ptr<Fanfare::PedalboardComponent> pedalboardOverlay;
  std::unique_ptr<MasterWavRecorderModal> wavRecorderOverlay;
  std::unique_ptr<LoadingOverlay> loadingOverlay;
  std::unique_ptr<MissingPluginsToast> missingPluginsToast;
  std::unique_ptr<ConfigModalOverlay> configOverlay;
  std::unique_ptr<EngineTuningModal> engineTuningModal;
  EngineTuningModal::Settings engineTuningSettings;
  bool hasExplicitPCoresSetting = false;

  void suppressGlitchDetectionForMs(int durationMs) noexcept;
  void showEngineTuningModal();
  void applyEngineTuningSettings();
  void loadEngineTuningSettings();
  void saveEngineTuningSettings();

  // USB Audio & MIDI Hotplug / Auto-Recovery state
  juce::String desiredAudioDeviceType;
  juce::AudioDeviceManager::AudioDeviceSetup desiredAudioSetup;
  bool hasDesiredAudioSetup = false;
  bool inAudioRecoveryMode = false;
  bool isSyncingMidiInputs = false;
  bool isRecoveringAudioDevice = false;
  juce::int64 lastAudioRecoveryAttemptMs = 0;
  int audioRecoveryAttemptCount = 0;
  // Millisecond counter when the current device session started; 0 before the first.
  std::atomic<juce::int64> audioDeviceStartMs{0};
  // Set when a CoreAudio device never called back and its input device has no
  // active channels: reopen it without that input device.
  bool shouldRecoverWithoutInputDevice = false;
  // Session start time already reported as silent, so the warning is logged once.
  juce::int64 silentAudioStartReportedMs = 0;
  juce::StringArray activeMidiInputIds;
  juce::String activeMidiSummary{"None"};
  juce::StringArray lastEnumeratedMidiIds;
  std::map<juce::String, int> midiOpenFailCounts;
  std::map<juce::String, juce::int64> midiOpenRetryAfterMs;
  juce::int64 lastTopologyUnquarantineMs = 0;
  juce::int64 suppressHotplugChangeBroadcastUntilMs = 0;
  int lastWinMmMidiInCount = -1;
  std::atomic<bool> usbTopologyDirty{true};
  void startUsbDeviceWatcher();
  void stopUsbDeviceWatcher();
#ifdef _WIN32
  void *usbNotifyHwnd = nullptr;
  void *usbNotifyHandle = nullptr;
#elif JUCE_MAC
  juce::MidiDeviceListConnection midiHotplugConnection;
#endif
  juce::Component::SafePointer<juce::Component> activeAudioSelector;

  void stripLegacyDirectSoundDeviceType();
  void captureDesiredAudioSetup();
  void syncHotplugMidiInputs(bool isInitialSetup = false);
  void refreshSlotMidiDeviceRouting();
  void checkAndRecoverAudioDevice();
  std::unique_ptr<LibraryPanel> libraryPanel;
  std::unique_ptr<SetupBuilderOverlay> setupBuilderOverlay;
  std::unique_ptr<ResourceInspectorModal> resourceInspectorOverlay;
  std::unique_ptr<Fanfare::RigDoctorModal> rigDoctorOverlay;
  std::unique_ptr<GigNotepadWindow> gigNotepadWindow;
  std::unique_ptr<OpenRig::WebServer> webServer;
  std::unique_ptr<OpenRig::StageHotspotController> hotspotController;
  std::unique_ptr<OpenRig::StageRemoteModalOverlay> stageRemoteOverlay;
  struct WebMp3Listener : Mp3PlayerProcessor::Listener {
    MainComponent &owner;
    explicit WebMp3Listener(MainComponent &o) : owner(o) {}
    void mp3PlayStarted() override { notify(); }
    void mp3TrackChanged() override { notify(); }
    void mp3PlaylistChanged() override { notify(); }
    void mp3BanksChanged() override { notify(); }
    void notify() {
      if (owner.webServer)
        owner.webServer->notifyMp3Changed();
    }
  };
  WebMp3Listener webMp3Listener{*this};

  void showResourceInspectorModal();
  void showRigDoctorModal(const juce::File &file = {});
  void showGigNotepadWindow();
  void showWebRemoteDialog();
  
  int currentSetupIndex = 0;

  // Async rig transitions (Pillar B); CC-learn uses the MidiLearnBus singleton
  std::unique_ptr<Fanfare::RigTransitioner> transitioner;

  // Stage Queue buttons - each links to a JSON rig file
  static constexpr int numSetupButtons = FanfareConstants::kNumSetupButtons;
  juce::OwnedArray<Fanfare::QueueButtonComponent> queueButtons;
  juce::String setupFilePaths[numSetupButtons];
  juce::TextButton saveSetBtn{"SAVE SET"};
  juce::TextButton loadSetBtn{"LOAD SET"};
  juce::TextButton setupBuilderBtn{"BUILD SONG"};

  // Scene (Preset) management buttons
  juce::TextButton addSceneBtn{"+ SCENE"};
  juce::TextButton saveSceneBtn{"SAVE SCENE"};
  juce::TextButton renameSceneBtn{"RENAME"};
  juce::TextButton deleteSceneBtn{"DELETE"};
  juce::OwnedArray<Fanfare::SceneButtonComponent> sceneButtons;
  juce::StringArray sceneSetupFilePaths;
  void refreshSceneButtons();
  void syncSetlistFromTopBar();
  void assignSongToTopBarSlot(int slotIdx);
  void recallScene(int sceneIdx);
  void showSnapshotContextMenu(int idx, juce::Component* target);
  void promptRenameSnapshot(int idx);
  void promptLearnSnapshotMidi(int idx);
  void showSetupBuilderOverlay();

  // Collapsible library sidebar
  juce::TextButton toggleLibraryBtn{"<<"};

  void assignJsonToButton(int buttonIndex);
  void loadRigFile(int index);
  void loadSetFile(const juce::File &file);
  void saveButtonMappings();
  void loadButtonMappings();
  void saveSetToFile();
  void loadSetFromFile();
  void applySetlistFromFile(const juce::File &file);
  void showScanResultsDialog(const FanfareEngine::ScanResults &results);
  void showMasterPluginMenu(bool isFoh, int chainIndex);
  void openMasterPluginEditor(bool isFoh, int chainIndex);
  void updatePreloadStatus();
  void showSlotMidiOutDialog(int slotIdx, int chainIdx);

  // --- Setup Helpers (extracted from constructor) ---
  void setupSlotComponents();
  void setupHeaderButtons();
  void setupSetupButtons();
  void setupMasterSection();

  // --- Loading overlay helpers ---
  void showLoadingOverlay(const juce::String &title, const juce::String &message);
  void setLoadingMessage(const juce::String &message);
  void hideLoadingOverlay();
  void showMissingPluginsWarning(const std::vector<Fanfare::RigBuilder::FailedEntry>& failed);
  void updateMissingPluginsToastBounds();

  // Begin an async (non-freezing) rig load from a file.
  void loadRigAsync(const juce::File &file, int buttonIndexForHighlight = -1, int targetSetlistIndex = -1);

  // Plugin window management
  void openExternalPluginEditor(juce::AudioPluginInstance* plugin, const juce::String& title);
  void closePluginWindowForInstance(juce::AudioPluginInstance* instance);
  void openPedalboardOverlay(int slotIndex, int chainIndex);
  void closePluginWindowsForSlot(RackSlot* slot);
  void closeOrphanedPluginWindows();
  void closeAllPluginWindows();

  // Windows managed by MainComponent to prevent shutdown crashes
  juce::OwnedArray<juce::DocumentWindow> activePluginWindows;
  std::atomic<int> openPluginWindowCount{0};

  // FileChooser must outlive async callbacks
  std::unique_ptr<juce::FileChooser> fileChooser;

  // Master bus sliders
  juce::Slider masterFohSlider;
  juce::Slider masterIemSlider;
  juce::Label fohLabel{"fohLabel", "FOH"};
  juce::Label iemLabel{"iemLabel", "IEM"};
  juce::TextButton fohFxBtns[3], fohEditGuiBtns[3];
  juce::TextButton iemFxBtns[3], iemEditGuiBtns[3];
  AnalogVuMeter masterVuMeterL{"FOH L"};
  AnalogVuMeter masterVuMeterR{"FOH R"};
  juce::TextButton masterRecBtn{"REC"};
  juce::TextButton masterWavBtn{"WAV"};
  void openMasterWavRecorderModal();
  float masterFohL = 0.0f, masterFohR = 0.0f;
  float masterIemL = 0.0f, masterIemR = 0.0f;

  // CPU/RAM/latency/underrun/thermal monitors
  juce::Label cpuLabel{"cpuLabel", "CPU: 0%"};
  juce::Label ramLabel{"ramLabel", "RAM: 0%"};
  juce::Label latencyLabel{"latencyLabel", "LAT: --"};
  juce::Label xrunsLabel{"xrunsLabel", "XRUNS: 0"};
  juce::Label thermalLabel{"thermalLabel", "THERMAL"};
  ThermalMonitor thermalMonitor;
  UpdateChecker updateChecker;
  Fanfare::GlitchTelemetry glitchTelemetry;
  juce::int64 lastJitterReportMs = 0;
  void reportAudioJitter();
  // Preallocated so the audio thread never touches the heap for incoming MIDI.
  juce::MidiBuffer incomingMidiScratch;
  juce::int64 midiProbeUntilMs = 0;
  void reassertProcessShelter();
  void logAudioGlitch(double actualMs, double expectedMs, double cbDurationMs);
  void logAudioNanSpike(int channel, int sampleIndex, float badVal);
  void flushGlitchLog();

  juce::Label setupNameLabel{"setupNameLabel", "No song loaded"};
  juce::File currentRigFile;
  bool confirmOverwriteOnSave = true;
  juce::ToggleButton freshBuildToggle{"CLEAN SLATE"};
  juce::ToggleButton autoCollapseToggle{"STAGE COMPACT"};
  juce::Label stripWidthLabel{"wLabel", "STRIP WIDTH"};
  juce::Slider stripWidthSlider;
  int preferredExpandedWidth = 120;
  int dragBaseExpandedWidth = 120;
  bool stripWidthSavePending = false;
  int stripWidthSaveTicks = 0;
  void savePreferredStripWidth() const;
  static constexpr int kMinExpandedWidth = 85;
  static constexpr int kMaxExpandedWidth = 260;
  juce::ImageComponent logoComponent;
  juce::Image logoImage;
  juce::ImageComponent lastWaltzLogoComponent;
  juce::Image lastWaltzLogoImage;
  juce::String auxLogoUserPath; // empty = embedded Last Waltz art
  juce::Label clockLabel{"clockLabel", ""};
  juce::Label preloadStatusLabel{"preloadStatusLabel", ""};
  // Next-up capsule (top bar center) mirrors preloadStatusLabel; click = load next song
  juce::Label nextUpLabel{"nextUpLabel", ""};
  // Audio device / sample rate / buffer readout in the status bar
  juce::Label audioDeviceLabel{"audioDeviceLabel", ""};
  juce::Rectangle<int> headerBounds;
  juce::Rectangle<int> stageHeaderBounds;
  juce::Rectangle<int> controlBarBounds;
  juce::Rectangle<int> queueRowBounds;
  juce::Rectangle<int> sceneRowBounds;
  juce::Rectangle<int> telemetryWellBounds;
  juce::Rectangle<int> midiWellBounds;
  juce::Rectangle<int> statusBarBounds;

  // ===== Studio shell (Nov 2026): menu bar + tool rail + context sidebar =====
  std::unique_ptr<juce::MenuBarComponent> menuBar;
  std::unique_ptr<Fanfare::StartupWelcomeModal> welcomeOverlay;
  std::unique_ptr<Fanfare::OnboardingModal> onboardingOverlay;
  std::unique_ptr<Fanfare::CoachMarkOverlay> coachMarkOverlay;
  std::unique_ptr<Fanfare::PluginManagerOverlay> pluginManagerOverlay;
  std::unique_ptr<Fanfare::PluginPickerOverlay> pluginPickerOverlay;
  Fanfare::ToolRail toolRail;
  Fanfare::QueueTilesPanel queueTilesPanel;
  Fanfare::SnapshotRailComponent snapshotRail;
  juce::TextButton sceneMenuBtn{"..."};
  juce::TextButton sceneOverflowBtn{">>"}; // lists scenes hidden by a narrow scene row
  juce::Array<int> hiddenSceneIndices;     // filled by resized()
  int sidebarContext = 0; // ToolRail context index, -1 = sidebar closed
  void setupStudioShell();
  void setSidebarContext(int ctx);
  void onToolRail(int tool);
  void showSceneMenu();
  void confirmAndQuit();
  juce::Rectangle<int> masterColumnBounds;
  juce::ComboBox schemeSelector;

  static constexpr int kMaxMidiInputDevices = 31;
  juce::MidiMessageCollector midiCollector;
  std::array<juce::MidiMessageCollector, kMaxMidiInputDevices> deviceMidiCollectors;
  std::array<juce::MidiBuffer, kMaxMidiInputDevices> perDeviceMidiScratch;
  juce::SpinLock midiDeviceMapLock;
  std::array<juce::String, kMaxMidiInputDevices> registeredMidiDeviceIds;
  std::array<juce::String, kMaxMidiInputDevices> registeredMidiDeviceNames;
  std::atomic<int> registeredMidiDeviceCount{0};

  int lookupMidiDeviceIndex(const juce::String &identifier) const {
    if (identifier.isEmpty())
      return -1;
    const juce::SpinLock::ScopedLockType lock(midiDeviceMapLock);
    const int count = registeredMidiDeviceCount.load(std::memory_order_relaxed);
    for (int i = 0; i < count; ++i) {
      if (registeredMidiDeviceIds[(size_t)i] == identifier)
        return i;
    }
    return -1;
  }

  void queuePlayableMidi(juce::MidiInput *source, const juce::MidiMessage &msg) {
    liveMidiMonitor.handleMessage(msg);
    midiCollector.addMessageToQueue(msg);
    if (source != nullptr) {
      const int devIdx = lookupMidiDeviceIndex(source->getIdentifier());
      if (devIdx >= 0 && devIdx < kMaxMidiInputDevices)
        deviceMidiCollectors[(size_t)devIdx].addMessageToQueue(msg);
    }
  }

  // CPU-0 shelter mask (constructor excludes the interrupt-dump core). Some
  // ASIO drivers re-expand the process affinity during init, so the message
  // thread re-applies it once a second - see reassertProcessShelter.
  std::atomic<uintptr_t> processShelterMask{0};
  std::atomic<uintptr_t> dspThreadAffinityMask{0};
#ifdef _WIN32
  // Windows MMCSS audio thread priority: attempted once per audio thread
  // (device restarts create new threads — MMCSS may succeed on a retry even
  // if it failed for an earlier thread). Tracks the thread id, not a bool.
  DWORD mmcssThreadId = 0;
  std::atomic<int> rtMmcssStatus{0};
  std::atomic<juce::uint32> rtMmcssErrorCode{0};
  HMODULE avrtModule = nullptr;
  typedef HANDLE(WINAPI * PAvSetMmThreadCharacteristicsA)(LPCSTR, LPDWORD);
  PAvSetMmThreadCharacteristicsA avSetMmThreadFn = nullptr;
  GUID previousPowerSchemeGuid{};
  bool previousPowerSchemeSaved = false;
  bool powerPlanForcedHigh = false;
  void configureWindowsPerformanceMode();
  void restoreWindowsPowerMode();
  Fanfare::WlanScanGuard wlanScanGuard;
#endif
  juce::Label midiMonitorLabel{"midiMonitor", "MIDI: --"};
  Fanfare::LiveMidiMonitorState liveMidiMonitor;
  std::unique_ptr<Fanfare::StageKeyboardDock> stageKeyboardDock;
  juce::TextButton stageKeysBtn{"KEYS"};
  juce::TextButton midiMonitorToggle{"MIDI MON"};
  std::unique_ptr<MidiMonitorComponent> midiMonitorPanel;
  bool midiMonitorVisible = false;
  // Last-MIDI-event summary for midiMonitorLabel: written by the MIDI thread
  // in handleIncomingMidiMessage, drained by timerCallback on the message
  // thread (no cross-thread UI calls).
  juce::SpinLock midiStatusLock;
  juce::String midiStatusText;
  double lastMidiClockMs = 0.0;
  double smoothedClockPulseMs = 0.0;
  void noteMidiStatus(const juce::MidiMessage &msg);
  juce::String takeMidiStatusText() {
    const juce::SpinLock::ScopedLockType sl(midiStatusLock);
    return midiStatusText;
  }
  // Song-load outcome shown in the preload status segment with a short hold;
  // updatePreloadStatus honours it so the automatic preload text can't wipe
  // the message the instant it is set.
  juce::String heldSongStatus;
  juce::Time songStatusHoldUntil;
  void showSongStatus(const juce::String &text) {
    heldSongStatus = text;
    songStatusHoldUntil = juce::Time::getCurrentTime() + juce::RelativeTime::seconds(5.0);
    preloadStatusLabel.setVisible(true);
    preloadStatusLabel.setText(text, juce::dontSendNotification);
  }

  void changeListenerCallback(juce::ChangeBroadcaster *source) override;

  void handleIncomingMidiMessage(juce::MidiInput *source,
                                 const juce::MidiMessage &incomingMsg) override {
    // Skip SysEx messages - they can cause issues and we don't need them
    if (incomingMsg.isSysEx())
      return;

    // MIDI Clock In (24 PPQN) -> lock Host PlayHead, Arps, and Click BPM
    if (engine.isMidiClockInEnabled()) {
      if (incomingMsg.isMidiClock()) {
        const double nowMs = juce::Time::getMillisecondCounterHiRes();
        if (lastMidiClockMs > 0.0) {
          const double dt = nowMs - lastMidiClockMs;
          if (dt >= 5.0 && dt <= 200.0) {
            smoothedClockPulseMs = (smoothedClockPulseMs <= 0.0)
                ? dt
                : (smoothedClockPulseMs * 0.85 + dt * 0.15);
            const double bpm = juce::jlimit(30.0, 260.0, 60000.0 / (smoothedClockPulseMs * 24.0));
            engine.setMasterBpm(bpm);
          }
        }
        lastMidiClockMs = nowMs;
        return;
      }
      if (incomingMsg.isMidiStart() || incomingMsg.isMidiContinue()) {
        engine.setPlayHeadPlaying(true);
        return;
      }
      if (incomingMsg.isMidiStop()) {
        engine.setPlayHeadPlaying(false);
        return;
      }
    }

    const juce::MidiMessage msg =
        Fanfare::BackupKeyboardMap::getInstance().remapIncoming(incomingMsg);

    // Status-bar readout of the last playable event (see noteMidiStatus).
    noteMidiStatus(msg);

    // Feed detailed monitor panel before any early returns so learned/triggered
    // events (and [CAPTURED] CC learn states) are always visible in the monitor.
    if (midiMonitorPanel) {
      midiMonitorPanel->addMidiMessage(msg);
    }

    auto ccEdge = SetupMidiTriggers::CcEdge::none;
    if (msg.isController())
      ccEdge = SetupMidiTriggers::getInstance().trackCcEdge(
          msg.getControllerNumber(), msg.getControllerValue(), msg.getChannel());

    // Intercept for Library MIDI Trigger Learning
    if (libraryPanel != nullptr && libraryPanel->isLearning()) {
      if (msg.isProgramChange()) {
        SetupMidiTrigger t;
        t.isProgramChange = true;
        t.number = msg.getProgramChangeNumber();
        t.channel = msg.getChannel();
        juce::Component::SafePointer<MainComponent> safeThis(this);
        juce::MessageManager::callAsync([safeThis, t]() {
          if (safeThis != nullptr && safeThis->libraryPanel != nullptr)
            safeThis->libraryPanel->assignLearnedTrigger(t);
        });
        return;
      }
      if (msg.isController() && msg.getControllerValue() > 64) {
        SetupMidiTrigger t;
        t.isProgramChange = false;
        t.number = msg.getControllerNumber();
        t.channel = msg.getChannel();
        juce::Component::SafePointer<MainComponent> safeThis(this);
        juce::MessageManager::callAsync([safeThis, t]() {
          if (safeThis != nullptr && safeThis->libraryPanel != nullptr)
            safeThis->libraryPanel->assignLearnedTrigger(t);
        });
        return;
      }
    }

    // Scene MIDI trigger learn - intercept next PC if armed
    const int armedScene = sceneMidiLearnArmed.load(std::memory_order_acquire);
    if (msg.isProgramChange() && armedScene >= 0) {
      int learnedPC = msg.getProgramChangeNumber();
      int learnedCh = msg.getChannel();
      sceneMidiLearnArmed.store(-1, std::memory_order_release);
      juce::Component::SafePointer<MainComponent> safeThis(this);
      juce::MessageManager::callAsync([safeThis, armedScene, learnedPC, learnedCh]() {
        if (safeThis == nullptr) return;
        safeThis->engine.setSceneMidiTrigger(armedScene, learnedPC, learnedCh);
        safeThis->sceneMidiLearnArmed.store(-1, std::memory_order_release);
        if (safeThis->sceneLearnAlert != nullptr) {
          safeThis->sceneLearnAlert->exitModalState(0);
          safeThis->sceneLearnAlert = nullptr;
        }
        safeThis->refreshSnapshotRail();
      });
      return;
    }

    // CC Learn takes precedence over live setup triggers so wiggling an already-bound
    // controller knob while armed learns the CC instead of switching songs.
    if (msg.isController()) {
      int ccNum = msg.getControllerNumber();
      int ccVal = msg.getControllerValue();
      int channel = msg.getChannel();

      if (Fanfare::MidiLearnBus::getInstance().handleMidiCC(ccNum, ccVal, channel)) {
        return; // Intercepted by learn mode
      }
    }

    // Program Change handling (Ignore All / Switch Songs & Scenes / Forward to Plugins)
    if (msg.isProgramChange()) {
      const int pcMode = engine.getProgramChangeMode();
      if (pcMode == FanfareEngine::PcIgnoreAll)
        return;
      if (pcMode == FanfareEngine::PcForwardToPlugins) {
        queuePlayableMidi(source, msg);
        return;
      }

      int pgNum = msg.getProgramChangeNumber();
      int channel = msg.getChannel();
      juce::String setupFile = SetupMidiTriggers::getInstance().findSetupForTrigger(true, pgNum, channel);
      if (setupFile.isNotEmpty()) {
        juce::Component::SafePointer<MainComponent> safeThis(this);
        if (setupFile == SetupMidiTriggers::kClickToggleKey) {
          juce::MessageManager::callAsync([safeThis]() {
            if (safeThis != nullptr)
              safeThis->toggleIemClickTrack();
          });
        } else if (setupFile == SetupMidiTriggers::kPdfNextPageKey) {
          juce::MessageManager::callAsync([safeThis]() {
            if (safeThis != nullptr && safeThis->gigNotepadWindow != nullptr)
              safeThis->gigNotepadWindow->nextPdfPage();
          });
        } else if (setupFile == SetupMidiTriggers::kPdfPrevPageKey) {
          juce::MessageManager::callAsync([safeThis]() {
            if (safeThis != nullptr && safeThis->gigNotepadWindow != nullptr)
              safeThis->gigNotepadWindow->prevPdfPage();
          });
        } else {
          juce::MessageManager::callAsync([safeThis, setupFile]() {
            if (safeThis != nullptr)
              safeThis->loadRigFromFile(Fanfare::RigLibrary::getSongsDirectory().getChildFile(setupFile));
          });
        }
        return;
      }

      // Check if any snapshot has this PC assigned as a trigger
      int sceneByTrigger = engine.findSceneForProgram(pgNum, channel);
      if (sceneByTrigger >= 0) {
        juce::Component::SafePointer<MainComponent> safeThis(this);
        juce::MessageManager::callAsync([safeThis, sceneByTrigger]() {
          if (safeThis == nullptr) return;
          safeThis->recallSnapshot(sceneByTrigger);
        });
        return;
      }

      // Otherwise use the PC number to select the snapshot index inside the current setup
      juce::Component::SafePointer<MainComponent> safeThis(this);
      juce::MessageManager::callAsync([safeThis, pgNum]() {
        if (safeThis == nullptr) return;
        if (pgNum >= 0 && pgNum < safeThis->engine.getNumScenes())
          safeThis->recallSnapshot(pgNum);
      });
      return;
    } else if (msg.isController()) {
      int ccNum = msg.getControllerNumber();
      int channel = msg.getChannel();
      int value = msg.getControllerValue();
      auto &triggers = SetupMidiTriggers::getInstance();
      auto clickTrigger = triggers.getTrigger(SetupMidiTriggers::kClickToggleKey);
      if (!clickTrigger.isProgramChange && clickTrigger.number == ccNum &&
          (clickTrigger.channel == 0 || clickTrigger.channel == channel)) {
        const bool isPress = ccEdge == SetupMidiTriggers::CcEdge::press;
        const bool isRelease = ccEdge == SetupMidiTriggers::CcEdge::release;
        const bool follow = clickTrigger.followCcValue;
        if (isPress || (follow && isRelease)) {
          juce::Component::SafePointer<MainComponent> safeThis(this);
          juce::MessageManager::callAsync([safeThis, follow, isPress]() {
            if (safeThis == nullptr)
              return;
            if (follow)
              safeThis->setIemClickTrackEnabled(isPress);
            else
              safeThis->toggleIemClickTrack();
          });
        }
        if (follow || value >= SetupMidiTriggers::kCcPressValue)
          return;
      }
      const auto setupFile = triggers.findSetupForTrigger(false, ccNum, channel);
      if (auto binding = SetupMidiTriggers::parseBackingTrigger(setupFile)) {
        if (binding->slotIndex < engine.getNumSlots() &&
            engine.getSlot(binding->slotIndex)->getMp3Player().hasBackingTrackForMidi()) {
          if (ccEdge == SetupMidiTriggers::CcEdge::press) {
            juce::Component::SafePointer<MainComponent> safeThis(this);
            juce::MessageManager::callAsync([safeThis, binding = *binding]() {
              if (safeThis == nullptr)
                return;
              auto &player = safeThis->engine.getSlot(binding.slotIndex)->getMp3Player();
              if (!player.hasBackingTrackForMidi() || player.isBackingTrackFadePending())
                return;
              if (binding.action == SetupMidiTriggers::BackingAction::fadeStop)
                player.stopWithFadeOut();
              else
                player.togglePlayPause();
            });
          }
          return;
        }
      } else if (value > 64 && setupFile.isNotEmpty() &&
                 setupFile != SetupMidiTriggers::kClickToggleKey) {
        juce::Component::SafePointer<MainComponent> safeThis(this);
        if (setupFile == SetupMidiTriggers::kPdfNextPageKey) {
          juce::MessageManager::callAsync([safeThis]() {
            if (safeThis != nullptr && safeThis->gigNotepadWindow != nullptr)
              safeThis->gigNotepadWindow->nextPdfPage();
          });
        } else if (setupFile == SetupMidiTriggers::kPdfPrevPageKey) {
          juce::MessageManager::callAsync([safeThis]() {
            if (safeThis != nullptr && safeThis->gigNotepadWindow != nullptr)
              safeThis->gigNotepadWindow->prevPdfPage();
          });
        } else {
          juce::MessageManager::callAsync([safeThis, setupFile]() {
            if (safeThis != nullptr)
              safeThis->loadRigFromFile(Fanfare::RigLibrary::getSongsDirectory().getChildFile(setupFile));
          });
        }
        return;
      }
    }

    if (msg.isNoteOn() && msg.getVelocity() > 0 && msg.getChannel() == 10) {
      int note = msg.getNoteNumber();
      if (note >= 36 && note < 36 + numSetupButtons) {
        int setupIdx = note - 36;
        juce::Component::SafePointer<MainComponent> safeThis(this);
        juce::MessageManager::callAsync([safeThis, setupIdx]() {
          if (safeThis != nullptr)
            safeThis->loadRigFile(setupIdx);
        });
      }
    }

    queuePlayableMidi(source, msg);

    // Route note-on to active sampler overlay for learning
    if (msg.isNoteOn() && samplerOverlayOpen.load(std::memory_order_acquire)) {
      int noteNum = msg.getNoteNumber();
      juce::Component::SafePointer<MainComponent> safeThis(this);
      juce::MessageManager::callAsync([safeThis, noteNum]() {
        if (safeThis != nullptr && safeThis->samplerOverlay != nullptr)
          safeThis->samplerOverlay->handleMidiNote(noteNum);
      });
    }

    // Route note-on to any active learner (NoteRangeComponent or per-plugin config).
    // Guarded by atomic flag so normal playing never allocates an async message.
    if (msg.isNoteOn() && msg.getVelocity() > 0 && hasMidiNoteLearner.load(std::memory_order_acquire)) {
      int noteNum = msg.getNoteNumber();
      juce::Component::SafePointer<MainComponent> safeThis(this);
      juce::MessageManager::callAsync([safeThis, noteNum]() {
        if (safeThis == nullptr) return;
        if (safeThis->activeMidiNoteLearner != nullptr) {
          if (auto* l = dynamic_cast<IMidiNoteLearner*>(safeThis->activeMidiNoteLearner.getComponent()))
            l->handleMidiNote(noteNum);
        } else {
          safeThis->hasMidiNoteLearner.store(false, std::memory_order_release);
        }
      });
    }
  }

  // Active MIDI note learner. Can be a NoteRangeComponent, PluginStackConfigComp,
  // or any Component implementing IMidiNoteLearner. Held as a generic SafePointer
  // because the CallOutBox owns/deletes the component and may dismiss at any time.
  juce::Component::SafePointer<juce::Component> activeMidiNoteLearner;
  std::atomic<bool> hasMidiNoteLearner{false};
  std::atomic<bool> samplerOverlayOpen{false};

  // Scene MIDI trigger learn state
  std::atomic<int> sceneMidiLearnArmed{-1};  // scene index being learned, -1 = not armed
  juce::Component::SafePointer<juce::AlertWindow> sceneLearnAlert;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};
