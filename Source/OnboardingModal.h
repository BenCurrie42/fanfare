#pragma once

#include <JuceHeader.h>
#include "AppSettings.h"
#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "ControllerProfile.h"
#include "ControllerTemplateLibrary.h"
#include "FanfareConstants.h"
#include "OnboardingArtData.h"
#include "StarterSetData.h"
#include "RigLibrary.h"
#include "SetlistManager.h"
#include "ThemeManager.h"

namespace Fanfare {

//==============================================================================
// Seeds a 3-song starter setlist on first run using Fanfare's built-in synths
// (HotelBar EP, Doo-B Organ, and Hairspray) so new players can play right away
// without scanning third-party VSTs first.
class StarterSetSeeder {
public:
  static juce::File firstStarterSongFile() {
    return RigLibrary::getSongsDirectory().getChildFile("What'd I Say.json");
  }

  static bool hasStarterSet() {
    auto songsDir = RigLibrary::getSongsDirectory();
    for (const char *name : {"What'd I Say.json",
                             "Whiter Shade of Pale.json",
                             "Jump.json",
                             "Just the Two of Us.json"}) {
      if (songsDir.getChildFile(name).existsAsFile())
        return true;
    }
    return RigLibrary::getSetsDirectory().getChildFile("Demo.set").existsAsFile();
  }

  // Removes only the 4 factory starter songs + Demo.set (never touches
  // user-created songs or setlists).
  static void clearStarterSet() {
    auto songsDir = RigLibrary::getSongsDirectory();
    auto &sl = SetlistManager::getInstance();
    for (const char *name : {"What'd I Say.json",
                             "Whiter Shade of Pale.json",
                             "Jump.json",
                             "Just the Two of Us.json"}) {
      auto f = songsDir.getChildFile(name);
      if (f.existsAsFile()) {
        auto snaps = sl.getSetupsSnapshot();
        for (int i = snaps.size() - 1; i >= 0; --i) {
          if (snaps[i] == f)
            sl.removeSetup(i);
        }
        f.deleteFile();
      }
    }
    auto demoSetFile = RigLibrary::getSetsDirectory().getChildFile("Demo.set");
    if (demoSetFile.existsAsFile())
      demoSetFile.deleteFile();
  }

  static void seedIfNeeded() {
    auto songsDir = RigLibrary::getSongsDirectory();
    songsDir.createDirectory();
    const bool seedSongs =
        songsDir.findChildFiles(juce::File::findFiles, true, "*.json").isEmpty();

    auto appDir = FanfareConstants::getAppDirectory();
    auto stripsDir = appDir.getChildFile("strips");
    auto epDir = appDir.getChildFile("ep-presets");
    auto b3Dir = appDir.getChildFile("b3-presets");

    std::vector<juce::File> seededSongs;
    for (const auto &entry : StarterSetAssets::kFiles) {
      juce::String kind(entry.kind);
      juce::File target;
      if (kind == "song") {
        if (!seedSongs)
          continue;
        target = songsDir.getChildFile(entry.filename);
      } else if (kind == "strip") {
        stripsDir.createDirectory();
        target = stripsDir.getChildFile(entry.filename);
        if (target.existsAsFile())
          continue;
      } else if (kind == "ep") {
        epDir.createDirectory();
        target = epDir.getChildFile(entry.filename);
        if (target.existsAsFile())
          continue;
      } else if (kind == "b3") {
        b3Dir.createDirectory();
        target = b3Dir.getChildFile(entry.filename);
        if (target.existsAsFile())
          continue;
      }

      juce::MemoryInputStream mis(entry.gzipData, entry.gzipSize, false);
      juce::GZIPDecompressorInputStream gz(
          &mis, false, juce::GZIPDecompressorInputStream::gzipFormat);
      juce::MemoryBlock out;
      gz.readIntoMemoryBlock(out);
      if (out.getSize() > 0) {
        target.replaceWithData(out.getData(), out.getSize());
        if (kind == "song")
          seededSongs.push_back(target);
      }
    }

    if (!seededSongs.empty()) {
      auto &sl = SetlistManager::getInstance();
      if (sl.getSetupsSnapshot().isEmpty()) {
        for (const auto &f : seededSongs)
          sl.addSetup(f);
        auto setsDir = RigLibrary::getSetsDirectory();
        setsDir.createDirectory();
        sl.saveSetlist(setsDir.getChildFile("Demo.set"));
      }
    }
  }
};

//==============================================================================
// Lightweight 3-step spotlight tour shown on the live console after onboarding.
class CoachMarkOverlay : public juce::Component, private juce::Timer {
public:
  struct Tip {
    juce::Rectangle<int> targetBounds;
    juce::String title;
    juce::String body;
    juce::Image icon;
  };

  CoachMarkOverlay(std::vector<Tip> tipsIn, std::function<void()> onDoneIn)
      : tips(std::move(tipsIn)), onDone(std::move(onDoneIn)) {
    setInterceptsMouseClicks(true, true);
    nextBtn.setButtonText("Next");
    setButtonRole(nextBtn, ButtonRole::Primary);
    nextBtn.onClick = [this] { advance(); };
    addAndMakeVisible(nextBtn);

    skipBtn.setButtonText("Dismiss");
    setButtonRole(skipBtn, ButtonRole::Subtle);
    skipBtn.onClick = [this] { finish(); };
    addAndMakeVisible(skipBtn);
    syncButtons();
    startTimerHz(30);
  }

  ~CoachMarkOverlay() override { stopTimer(); }

  void timerCallback() override {
    pulsePhase += 0.14f;
    repaint();
  }

  void paint(juce::Graphics &g) override {
    g.fillAll(juce::Colours::black.withAlpha(0.55f));
    if (step < 0 || step >= (int)tips.size())
      return;
    const auto &tip = tips[(size_t)step];
    const auto &t = ThemeManager::getInstance().active();

    if (!tip.targetBounds.isEmpty()) {
      const float pulse = 0.5f + 0.5f * std::sin(pulsePhase);
      const juce::Colour glowYellow(0xFFFFD23F);
      const auto spot = tip.targetBounds.expanded(5).toFloat();

      // Soft outer yellow glow halo
      for (int ring = 3; ring >= 1; --ring) {
        const float exp = (float)ring * (3.0f + 2.0f * pulse);
        g.setColour(glowYellow.withAlpha((0.10f + 0.08f * pulse) / (float)ring));
        g.drawRoundedRectangle(spot.expanded(exp), 8.0f, 3.0f);
      }

      // Inner warm highlight + crisp pulsing yellow border
      g.setColour(glowYellow.withAlpha(0.14f + 0.12f * pulse));
      g.fillRoundedRectangle(spot, 6.0f);
      g.setColour(glowYellow.withAlpha(0.80f + 0.20f * pulse));
      g.drawRoundedRectangle(spot, 6.0f, 2.5f);

      // Connector line from card to target
      const auto cb = cardBounds().toFloat();
      const auto fromPt = cb.getConstrainedPoint(spot.getCentre());
      const auto toPt = spot.getConstrainedPoint(cb.getCentre());
      g.setColour(glowYellow.withAlpha(0.85f));
      g.drawLine(fromPt.x, fromPt.y, toPt.x, toPt.y, 2.0f);
      g.fillEllipse(toPt.x - 4.0f, toPt.y - 4.0f, 8.0f, 8.0f);
    }

    const auto card = cardBounds().toFloat();
    g.setColour(t.panel);
    g.fillRoundedRectangle(card, 10.0f);
    g.setColour(t.border);
    g.drawRoundedRectangle(card, 10.0f, 1.0f);

    auto inner = cardBounds().reduced(16);
    if (tip.icon.isValid()) {
      auto logoArea = inner.removeFromLeft(68).withSizeKeepingCentre(60, 60);
      g.drawImage(tip.icon, logoArea.toFloat(),
                  juce::RectanglePlacement::centred |
                      juce::RectanglePlacement::onlyReduceInSize);
      inner.removeFromLeft(12);
    }
    g.setColour(t.accent);
    g.setFont(BoutiqueLookAndFeel::uiFont(11.5f, true));
    g.drawText("TIP " + juce::String(step + 1) + " OF " +
                   juce::String((int)tips.size()),
               inner.removeFromTop(16), juce::Justification::centredLeft);

    inner.removeFromTop(4);
    g.setColour(t.text);
    g.setFont(BoutiqueLookAndFeel::uiFont(15.0f, true));
    g.drawText(tip.title, inner.removeFromTop(22),
               juce::Justification::centredLeft);

    inner.removeFromTop(6);
    g.setColour(t.textDim);
    g.setFont(BoutiqueLookAndFeel::uiFont(13.0f));
    g.drawFittedText(tip.body, inner.removeFromTop(64),
                     juce::Justification::topLeft, 4);
  }

  void resized() override {
    auto b = cardBounds().reduced(16);
    auto bottom = b.removeFromBottom(28);
    nextBtn.setBounds(bottom.removeFromRight(96));
    bottom.removeFromRight(8);
    skipBtn.setBounds(bottom.removeFromRight(80));
  }

  void mouseDown(const juce::MouseEvent &e) override {
    if (!cardBounds().contains(e.getPosition()))
      advance();
  }

private:
  juce::Rectangle<int> cardBounds() const {
    const bool hasIcon =
        (step >= 0 && step < (int)tips.size() && tips[(size_t)step].icon.isValid());
    const int w = hasIcon ? 420 : 340;
    const int h = hasIcon ? 182 : 166;
    if (step < 0 || step >= (int)tips.size() ||
        tips[(size_t)step].targetBounds.isEmpty())
      return getLocalBounds().withSizeKeepingCentre(w, h);

    const auto target = tips[(size_t)step].targetBounds;
    int x = target.getRight() + 16;
    if (x + w > getWidth() - 16)
      x = juce::jmax(16, target.getX() - w - 16);
    if (x + w > getWidth() - 16)
      x = juce::jlimit(16, juce::jmax(16, getWidth() - w - 16),
                       target.getCentreX() - w / 2);
    const int y = juce::jlimit(
        16, juce::jmax(16, getHeight() - h - 16), target.getY());
    return {x, y, w, h};
  }

  void syncButtons() {
    const bool last = (step + 1 >= (int)tips.size());
    nextBtn.setButtonText(last ? "Got it" : "Next tip");
    resized();
    repaint();
  }

  void advance() {
    if (step + 1 < (int)tips.size()) {
      ++step;
      syncButtons();
    } else {
      finish();
    }
  }

  void finish() {
    auto cb = std::move(onDone);
    if (cb)
      cb();
  }

  std::vector<Tip> tips;
  std::function<void()> onDone;
  int step = 0;
  float pulsePhase = 0.0f;
  juce::TextButton nextBtn, skipBtn;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(CoachMarkOverlay)
};

//==============================================================================
// Two-panel First-Run Onboarding Wizard:
//   Left 1/3: Impressionistic stage artwork per step
//   Right 2/3: Audio/MIDI/Keyboard setup, optional VST scan, 3-song starter set
class OnboardingModal : public juce::Component {
public:
  struct Actions {
    std::function<void()> onScanPlugins;
    std::function<void(const juce::File &starterSong, bool showTour)> onFinish;
    std::function<void()> onSkip;
  };

  OnboardingModal(juce::AudioDeviceManager &dm, Actions acts)
      : actions(std::move(acts)),
        deviceSelector(dm, 0, FanfareConstants::kDefaultInputChannels, 0,
                       FanfareConstants::kDefaultOutputChannels, true, false,
                       true, false) {
    setWantsKeyboardFocus(true);

    stepImages[0] = juce::ImageFileFormat::loadFrom(
        OnboardingArt::onboardStep1RigBytes,
        OnboardingArt::onboardStep1RigSize);
    stepImages[1] = juce::ImageFileFormat::loadFrom(
        OnboardingArt::onboardStep2SynthsBytes,
        OnboardingArt::onboardStep2SynthsSize);
    stepImages[2] = juce::ImageFileFormat::loadFrom(
        OnboardingArt::onboardStep3StageBytes,
        OnboardingArt::onboardStep3StageSize);

    // Step 1 controls (wrapped in a Viewport so AudioDeviceSelectorComponent
    // never overflows over the keyboard picker or footer)
    deviceViewport.setViewedComponent(&deviceSelector, false);
    deviceViewport.setScrollBarsShown(true, false);
    addChildComponent(deviceViewport);
    kbLabel.setText("Your keyboard (optional):", juce::dontSendNotification);
    kbLabel.setFont(BoutiqueLookAndFeel::uiFont(12.5f, true));
    addChildComponent(kbLabel);

    makerBox.setTextWhenNothingSelected("Manufacturer...");
    const auto makers = ControllerTemplateLibrary::makers();
    for (size_t i = 0; i < makers.size(); ++i)
      makerBox.addItem(makers[i], (int)(100 + i));
    makerBox.onChange = [this] { refreshModelBox(); };
    addChildComponent(makerBox);

    modelBox.setTextWhenNothingSelected("Keyboard / Model...");
    modelBox.onChange = [this] { applySelectedKeyboard(); };
    addChildComponent(modelBox);

    // Step 2 controls
#if JUCE_MAC
    scanBtn.setButtonText("Scan VST3 / AU plug-ins now...");
#else
    scanBtn.setButtonText("Scan VST3 plug-ins now...");
#endif
    setButtonRole(scanBtn, ButtonRole::Primary);
    scanBtn.onClick = [this] {
      AppSettings::getInstance().setBool("onboardingCompleted", true);
      if (actions.onScanPlugins)
        actions.onScanPlugins();
    };
    addChildComponent(scanBtn);

    useBuiltInBtn.setButtonText("Skip - use built-in instruments");
    setButtonRole(useBuiltInBtn, ButtonRole::Standard);
    useBuiltInBtn.onClick = [this] { setStep(2); };
    addChildComponent(useBuiltInBtn);

    // Step 3 controls
    includeDemoSetToggle.setButtonText("Load this demo setlist (remove anytime via Help -> Clear starter set)");
    includeDemoSetToggle.setToggleState(true, juce::dontSendNotification);
    addChildComponent(includeDemoSetToggle);

    tourToggle.setButtonText("Show a quick tour of the console after closing");
    tourToggle.setToggleState(true, juce::dontSendNotification);
    addChildComponent(tourToggle);

    // Footer navigation
    skipBtn.setButtonText("Skip the welcome");
    setButtonRole(skipBtn, ButtonRole::Subtle);
    skipBtn.onClick = [this] {
      AppSettings::getInstance().setBool("onboardingCompleted", true);
      if (actions.onSkip)
        actions.onSkip();
    };
    addAndMakeVisible(skipBtn);

    backBtn.setButtonText("Back");
    setButtonRole(backBtn, ButtonRole::Subtle);
    backBtn.onClick = [this] {
      if (step > 0)
        setStep(step - 1);
    };
    addAndMakeVisible(backBtn);

    nextBtn.setButtonText("Next");
    setButtonRole(nextBtn, ButtonRole::Primary);
    nextBtn.onClick = [this] {
      if (step < 2) {
        setStep(step + 1);
      } else {
        AppSettings::getInstance().setBool("onboardingCompleted", true);
        juce::File firstSong;
        if (includeDemoSetToggle.getToggleState()) {
          StarterSetSeeder::seedIfNeeded();
          firstSong = StarterSetSeeder::firstStarterSongFile();
        }
        if (actions.onFinish)
          actions.onFinish(firstSong, tourToggle.getToggleState());
      }
    };
    addAndMakeVisible(nextBtn);

    setStep(0);
  }

  void paint(juce::Graphics &g) override {
    const auto &t = ThemeManager::getInstance().active();
    g.fillAll(juce::Colours::black.withAlpha(0.65f));

    const auto card = cardBounds();
    g.setColour(t.panel);
    g.fillRoundedRectangle(card.toFloat(), 12.0f);

    // Left 1/3 artwork panel
    auto leftPane = card.withWidth(card.getWidth() / 3);
    {
      juce::Graphics::ScopedSaveState ss(g);
      juce::Path clip;
      clip.addRoundedRectangle((float)leftPane.getX(), (float)leftPane.getY(),
                               (float)leftPane.getWidth() + 12.0f,
                               (float)leftPane.getHeight(), 12.0f);
      g.reduceClipRegion(clip);
      const auto &img = stepImages[(size_t)juce::jlimit(0, 2, step)];
      if (img.isValid()) {
        g.drawImage(img, leftPane.toFloat(),
                    juce::RectanglePlacement::centred |
                        juce::RectanglePlacement::fillDestination);
      } else {
        g.fillAll(t.sunken);
      }
      juce::ColourGradient scrim(
          juce::Colours::black.withAlpha(0.10f), (float)leftPane.getX(),
          (float)leftPane.getY(),
          t.panel.withAlpha(0.95f), (float)leftPane.getX(),
          (float)leftPane.getBottom(), false);
      g.setGradientFill(scrim);
      g.fillRect(leftPane);

      // Step dots at bottom-left of artwork
      const int dotY = leftPane.getBottom() - 26;
      int dotX = leftPane.getX() + 22;
      for (int i = 0; i < 3; ++i) {
        g.setColour(i == step ? t.accent : t.textFaint.withAlpha(0.55f));
        g.fillEllipse((float)dotX, (float)dotY, i == step ? 18.0f : 7.0f, 7.0f);
        dotX += (i == step ? 24 : 13);
      }
    }

    // Right 2/3 content header + copy
    auto right = card.withLeft(leftPane.getRight()).reduced(26, 22);
    g.setColour(t.accent);
    g.setFont(BoutiqueLookAndFeel::uiFont(11.5f, true));
    g.drawText("STEP " + juce::String(step + 1) + " OF 3",
               right.removeFromTop(16), juce::Justification::centredLeft);

    right.removeFromTop(4);
    g.setColour(t.text);
    g.setFont(BoutiqueLookAndFeel::uiFont(21.0f, true));
    const char *titles[3] = {
        "Connect your audio & MIDI",
        "Use built-in synths or scan VST3s",
        "Play right away with 3 starter songs"};
    g.drawText(titles[step], right.removeFromTop(28),
               juce::Justification::centredLeft);

    right.removeFromTop(6);
    g.setColour(t.textDim);
    g.setFont(BoutiqueLookAndFeel::uiFont(13.0f));
    const char *subtitles[3] = {
        "Pick your audio interface (ASIO/CoreAudio) and enable your MIDI "
        "controller below. Optionally select your keyboard so knobs and B3 "
        "drawbars map automatically.",
        "You don't need third-party plugins to play - you can use Fanfare's "
        "built-in instruments (Doo-B Organ, HotelBar EP, Poloshirt FM, "
        "Hairspray) to get started, or scan your VST3 folder now.",
        "This is a simple setlist to show how it works using Fanfare's "
        "built-in instruments (optional):"};
    g.drawFittedText(subtitles[step], right.removeFromTop(54),
                     juce::Justification::topLeft, 3);

    if (step == 2) {
      right.removeFromTop(8);
      struct DemoRow { const char *song; const char *inst; };
      static constexpr DemoRow kDemos[] = {
          {"01  What'd I Say",
           "HotelBar Electric Piano (Wurlitzer)"},
          {"02  Whiter Shade of Pale",
           "Doo-B Organ (91-Tonewheel B3 + Drawbars ready)"},
          {"03  Jump",
           "Hairspray Analog (1984 Brass)"},
          {"04  Just the Two of Us",
           "HotelBar Electric Piano (Suitcase Rhodes)"}};
      for (const auto &d : kDemos) {
        auto box = right.removeFromTop(44);
        g.setColour(t.sunken);
        g.fillRoundedRectangle(box.toFloat(), 6.0f);
        g.setColour(t.border);
        g.drawRoundedRectangle(box.toFloat(), 6.0f, 1.0f);
        auto bi = box.reduced(12, 7);
        g.setColour(t.text);
        g.setFont(BoutiqueLookAndFeel::uiFont(13.5f, true));
        g.drawText(d.song, bi.removeFromTop(18),
                   juce::Justification::centredLeft);
        g.setColour(t.accent);
        g.setFont(BoutiqueLookAndFeel::uiFont(12.0f));
        g.drawText(d.inst, bi.removeFromTop(18),
                   juce::Justification::centredLeft);
        right.removeFromTop(8);
      }
    }

    g.setColour(t.border);
    g.drawRoundedRectangle(card.toFloat(), 12.0f, 1.0f);
  }

  void resized() override {
    const auto card = cardBounds();
    const int leftW = card.getWidth() / 3;
    auto right = card.withLeft(card.getX() + leftW).reduced(26, 22);

    auto footer = right.removeFromBottom(32);
    skipBtn.setBounds(footer.removeFromLeft(134));
    nextBtn.setBounds(footer.removeFromRight(120));
    footer.removeFromRight(8);
    backBtn.setBounds(footer.removeFromRight(76));

    // Skip header + subtitle region
    right.removeFromTop(114);
    right.removeFromBottom(12);

    if (step == 0) {
      auto kbRow = right.removeFromBottom(28);
      kbLabel.setBounds(kbRow.removeFromLeft(152));
      kbRow.removeFromLeft(6);
      makerBox.setBounds(kbRow.removeFromLeft(kbRow.getWidth() / 2 - 4));
      kbRow.removeFromLeft(8);
      modelBox.setBounds(kbRow);
      right.removeFromBottom(12);
      deviceViewport.setBounds(right);
      const int innerW = juce::jmax(300, right.getWidth() - 14);
      deviceSelector.setSize(innerW, juce::jmax(340, right.getHeight()));
    } else if (step == 1) {
      auto area = right.withSizeKeepingCentre(300, 86);
      scanBtn.setBounds(area.removeFromTop(36));
      area.removeFromTop(14);
      useBuiltInBtn.setBounds(area.removeFromTop(36));
    } else if (step == 2) {
      tourToggle.setBounds(right.removeFromBottom(26));
      right.removeFromBottom(4);
      includeDemoSetToggle.setBounds(right.removeFromBottom(26));
    }
  }

  bool keyPressed(const juce::KeyPress &key) override {
    if (key == juce::KeyPress::escapeKey) {
      AppSettings::getInstance().setBool("onboardingCompleted", true);
      if (actions.onSkip)
        actions.onSkip();
      return true;
    }
    return false;
  }

private:
  juce::Rectangle<int> cardBounds() const {
    return getLocalBounds().withSizeKeepingCentre(
        juce::jmin(900, getWidth() - 40),
        juce::jmin(620, getHeight() - 36));
  }

  void setStep(int s) {
    step = juce::jlimit(0, 2, s);
    deviceViewport.setVisible(step == 0);
    kbLabel.setVisible(step == 0);
    makerBox.setVisible(step == 0);
    modelBox.setVisible(step == 0);
    scanBtn.setVisible(step == 1);
    useBuiltInBtn.setVisible(step == 1);
    tourToggle.setVisible(step == 2);
    includeDemoSetToggle.setVisible(step == 2);
    backBtn.setEnabled(step > 0);
    nextBtn.setButtonText(step == 2 ? "Start Playing" : "Next");
    resized();
    repaint();
  }

  void refreshModelBox() {
    modelBox.clear(juce::dontSendNotification);
    const int id = makerBox.getSelectedId();
    if (id < 100)
      return;
    const auto makers = ControllerTemplateLibrary::makers();
    const size_t mi = (size_t)(id - 100);
    if (mi >= makers.size())
      return;
    filteredIndices = ControllerTemplateLibrary::indicesForMaker(makers[mi]);
    const auto &all = ControllerTemplateLibrary::all();
    for (size_t i = 0; i < filteredIndices.size(); ++i)
      modelBox.addItem(all[filteredIndices[i]].modelAndModeDisplay(),
                       (int)(200 + i));
  }

  void applySelectedKeyboard() {
    const int id = modelBox.getSelectedId();
    if (id < 200)
      return;
    const size_t ki = (size_t)(id - 200);
    if (ki >= filteredIndices.size())
      return;
    const auto &t = ControllerTemplateLibrary::all()[filteredIndices[ki]];
    std::vector<ControllerControl> ctrls;
    ctrls.reserve(t.controls.size());
    for (const auto &c : t.controls)
      ctrls.push_back({c.name, c.cc});
    auto &prof = ControllerProfile::get();
    if (t.hasDrawbarRow)
      prof.setProfile(t.fullName(), ctrls, t.drawbars9,
                      t.drawbarRowName.isNotEmpty() ? t.drawbarRowName
                                                    : t.fullName());
    else {
      prof.setProfile(t.fullName(), ctrls);
      prof.clearDrawbarRow();
    }
    prof.save();
  }

  Actions actions;
  int step = 0;
  std::array<juce::Image, 3> stepImages;
  std::vector<size_t> filteredIndices;
  juce::AudioDeviceSelectorComponent deviceSelector;
  juce::Viewport deviceViewport;
  juce::Label kbLabel;
  juce::ComboBox makerBox, modelBox;
  juce::TextButton scanBtn, useBuiltInBtn;
  juce::ToggleButton includeDemoSetToggle, tourToggle;
  juce::TextButton skipBtn, backBtn, nextBtn;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OnboardingModal)
};

} // namespace Fanfare
