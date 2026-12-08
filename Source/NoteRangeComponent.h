#pragma once

#include <JuceHeader.h>
#include "RackSlot.h"
#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "HelpLauncher.h"
#include "LiveMidiMonitorState.h"
#include "PianoKeyGeometry.h"
#include "ThemeManager.h"
#include "IMidiNoteLearner.h"

/**
 * NoteRangeComponent: Displays 4 independent note ranges, one for each instrument
 * rack socket (Socket 1..4).
 *
 * Each socket features:
 *  - Instrument name and enable/mute toggle
 *  - Contiguous 128-key (C-1..G9) piano keyboard with octave guide markers
 *  - Draggable range handles with color-coded active highlights
 *  - Individual MIDI Note Learn with arming and reset controls
 *  - Automatic synchronization of the overarching strip note filter
 *
 * A strip-wide TRANSPOSE bar (same setting as the MIDI FX dialog transpose)
 * sits under the four sockets.
 */
class NoteRangeComponent : public juce::Component,
                           public juce::Timer,
                           public IMidiNoteLearner {
public:
  static constexpr int kNumSockets = RackSlot::kMaxChainSlots;

  explicit NoteRangeComponent(RackSlot &s,
                              std::function<void()> closeCb = {},
                              const Fanfare::LiveMidiMonitorState *liveMon = nullptr,
                              int initialSocket = -1)
      : slot(s),
        onClose(std::move(closeCb)),
        liveMonitor(liveMon) {
    // Determine default active socket for learn (caller override, else first occupied socket)
    activeSocket = (initialSocket >= 0 && initialSocket < kNumSockets) ? initialSocket : 0;
    if (initialSocket < 0 || initialSocket >= kNumSockets) {
      for (int i = 0; i < kNumSockets; ++i) {
        if (slot.isChainSlotSynth(i) || slot.isChainSlotFm(i) ||
            slot.isChainSlotB3(i) || slot.isChainSlotEp(i) ||
            slot.isChainSlotMidiOut(i) ||
            (slot.getPluginInstance(i) != nullptr)) {
          activeSocket = i;
          break;
        }
      }
    }

    // Read initial socket ranges and setup per-socket controls
    for (int i = 0; i < kNumSockets; ++i) {
      const auto &cs = slot.getChainSlotSettings(i);
      lowNote[i] = juce::jlimit(0, 127, cs.lowNote.load());
      highNote[i] = juce::jlimit(0, 127, cs.highNote.load());
      if (highNote[i] < lowNote[i])
        highNote[i] = lowNote[i];

      const bool en = cs.enabled.load();

      // Enable / Mute toggle
      enableBtns[i].setClickingTogglesState(true);
      enableBtns[i].setWantsKeyboardFocus(false);
      enableBtns[i].setToggleState(en, juce::dontSendNotification);
      updateEnableButtonText(i);
      enableBtns[i].onClick = [this, i] {
        const bool on = enableBtns[i].getToggleState();
        slot.getChainSlotSettings(i).enabled.store(on);
        updateEnableButtonText(i);
        syncOverallSlotRange();
        repaint();
      };
      addAndMakeVisible(enableBtns[i]);

      // Learn button (click to arm; click again while armed to disarm)
      learnBtns[i].setWantsKeyboardFocus(false);
      learnBtns[i].onClick = [this, i] {
        if (learning && activeSocket == i) {
          learning = false;
          learnedLow = -1;
          learnedHigh = -1;
        } else {
          activeSocket = i;
          learning = true;
          learnedLow = -1;
          learnedHigh = -1;
        }
        if (onRequestArmLearner)
          onRequestArmLearner(learning ? this : nullptr);
        if (onActiveSocketChanged)
          onActiveSocketChanged(activeSocket);
        updateLearnButtons();
        repaint();
      };
      addAndMakeVisible(learnBtns[i]);

      // Reset button
      resetBtns[i].setWantsKeyboardFocus(false);
      resetBtns[i].setButtonText("RESET");
      Fanfare::setButtonRole(resetBtns[i], Fanfare::ButtonRole::Danger);
      resetBtns[i].setTooltip("Reset Socket " + juce::String(i + 1) + " to full range (C-1 - G9)");
      resetBtns[i].onClick = [this, i] {
        lowNote[i] = 0;
        highNote[i] = 127;
        slot.getChainSlotSettings(i).lowNote.store(0);
        slot.getChainSlotSettings(i).highNote.store(127);
        if (activeSocket == i) {
          learnedLow = -1;
          learnedHigh = -1;
        }
        syncOverallSlotRange();
        repaint();
      };
      addAndMakeVisible(resetBtns[i]);
    }

    updateLearnButtons();

    auto closeSelf = [this] {
      learning = false;
      if (onRequestArmLearner)
        onRequestArmLearner(nullptr);
      if (onClose) {
        onClose();
        return;
      }
      if (auto *co = findParentComponentOfClass<juce::CallOutBox>())
        co->dismiss();
    };

    // Global Done & top-right X buttons
    doneButton.setButtonText("DONE");
    Fanfare::setButtonRole(doneButton, Fanfare::ButtonRole::Primary);
    doneButton.onClick = closeSelf;
    addAndMakeVisible(doneButton);

    closeButton.setWantsKeyboardFocus(false);
    Fanfare::setButtonRole(closeButton, Fanfare::ButtonRole::Subtle);
    closeButton.setTooltip("Close Note Ranges dialog");
    closeButton.onClick = closeSelf;
    addAndMakeVisible(closeButton);

    // Global Reset All button
    resetAllButton.setButtonText("RESET ALL");
    Fanfare::setButtonRole(resetAllButton, Fanfare::ButtonRole::Danger);
    resetAllButton.setTooltip("Reset all 4 sockets to full keyboard range (C-1 - G9)");
    resetAllButton.onClick = [this] {
      learnedLow = -1;
      learnedHigh = -1;
      for (int i = 0; i < kNumSockets; ++i) {
        lowNote[i] = 0;
        highNote[i] = 127;
        slot.getChainSlotSettings(i).lowNote.store(0);
        slot.getChainSlotSettings(i).highNote.store(127);
      }
      syncOverallSlotRange();
      repaint();
    };
    addAndMakeVisible(resetAllButton);

    // Help launcher
    Fanfare::styleHelpButton(helpButton, "#note-range",
                            "Open the Note Range & Keyboard Split section of the User's Manual");
    addAndMakeVisible(helpButton);

    // Strip transpose — same setting as the MIDI FX dialog's transpose, so
    // splits and transposition live in one place.
    transposeSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    transposeSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    transposeSlider.setRange(-48, 48, 1);
    transposeSlider.setValue(slot.getTransposeSemis(), juce::dontSendNotification);
    transposeSlider.setTooltip(
        "Transpose this whole strip up/down in semitones (-48..+48). This is the same setting as Transpose in the MIDI effects dialog.");
    transposeSlider.onValueChange = [this] {
      slot.setTransposeSemis((int)transposeSlider.getValue());
      repaint();
    };
    addAndMakeVisible(transposeSlider);

    static constexpr int trspDeltas[] = {-12, -1, 0, 1, 12};
    const char *trspLabels[] = {"-12", "-1", "0", "+1", "+12"};
    for (int i = 0; i < 5; ++i) {
      trspBtns[i].setButtonText(trspLabels[i]);
      Fanfare::setButtonRole(trspBtns[i], Fanfare::ButtonRole::Standard);
      trspBtns[i].setTooltip(i == 2 ? "Clear transpose (0)"
                                    : "Transpose " + juce::String(trspDeltas[i] > 0 ? "+" : "") +
                                          juce::String(trspDeltas[i]) + " semitones from current");
      trspBtns[i].onClick = [this, i] {
        const int cur = slot.getTransposeSemis();
        const int next = (trspDeltas[i] == 0) ? 0 : juce::jlimit(-48, 48, cur + trspDeltas[i]);
        slot.setTransposeSemis(next);
        transposeSlider.setValue(next, juce::dontSendNotification);
        repaint();
      };
      addAndMakeVisible(trspBtns[i]);
    }

    startTimerHz(25);
    setSize(860, 436);
  }

  ~NoteRangeComponent() override { stopTimer(); }

  std::function<void()> onClose;
  std::function<void(int)> onActiveSocketChanged;
  std::function<void(juce::Component *)> onRequestArmLearner;

  int getActiveSocket() const noexcept { return activeSocket; }

  void setActiveSocket(int socketIdx, bool armLearn = false) {
    activeSocket = juce::jlimit(0, kNumSockets - 1, socketIdx);
    learnedLow = -1;
    learnedHigh = -1;
    learning = armLearn;
    updateLearnButtons();
    repaint();
  }

  void disarmLearn() {
    if (!learning)
      return;
    learning = false;
    learnedLow = -1;
    learnedHigh = -1;
    updateLearnButtons();
    repaint();
  }

  void updateForHostBounds(juce::Rectangle<int> hostArea) {
    const int w = juce::jmin(860, juce::jmax(520, hostArea.getWidth() - 28));
    const int h = juce::jmin(436, juce::jmax(300, hostArea.getHeight() - 16));
    if (overlayDragger.userMoved) {
      setBounds(getBounds().withSize(w, h).constrainedWithin(hostArea.reduced(6)));
    } else {
      setBounds(hostArea.withSizeKeepingCentre(w, h));
    }
  }

  void resized() override {
    auto r = getLocalBounds().reduced(10, 6);

    // Header area reserved at top (26px)
    headerArea = r.removeFromTop(26);
    closeButton.setBounds(headerArea.removeFromRight(26).reduced(1, 2));
    r.removeFromTop(4);

    // Bottom action bar (28px)
    auto bottomArea = r.removeFromBottom(28);
    doneButton.setBounds(bottomArea.removeFromLeft(80));
    bottomArea.removeFromLeft(8);
    resetAllButton.setBounds(bottomArea.removeFromLeft(96));
    helpButton.setBounds(bottomArea.removeFromRight(76));
    r.removeFromBottom(4);

    // Transpose bar (34px): label + readout painted, slider + quick buttons live
    auto trspRow = r.removeFromBottom(34);
    r.removeFromTop(3);
    transposeArea = trspRow;
    {
      auto btnsR = trspRow.removeFromRight(5 * 46 + 4 * 3);
      for (int i = 0; i < 5; ++i) {
        trspBtns[i].setBounds(btnsR.removeFromLeft(46).reduced(1, 2));
        btnsR.removeFromLeft(3);
      }
      trspRow.removeFromLeft(150); // painted label + readout zone
      trspRow.removeFromRight(6);
      transposeSlider.setBounds(trspRow.reduced(2, 6));
    }

    // 4 Socket lanes
    const int totalAvailable = r.getHeight();
    const int gap = 5;
    const int laneH = (totalAvailable - (gap * (kNumSockets - 1))) / kNumSockets;

    for (int i = 0; i < kNumSockets; ++i) {
      auto lane = r.removeFromTop(laneH);
      if (i < kNumSockets - 1)
        r.removeFromTop(gap);

      auto headerRow = lane.removeFromTop(21);
      socketHeaderAreas[i] = headerRow;

      // Socket enable/mute button on left
      enableBtns[i].setBounds(headerRow.removeFromLeft(52).reduced(0, 1));
      headerRow.removeFromLeft(6);

      // Buttons on right
      resetBtns[i].setBounds(headerRow.removeFromRight(58).reduced(0, 1));
      headerRow.removeFromRight(6);
      learnBtns[i].setBounds(headerRow.removeFromRight(70).reduced(0, 1));

      // Remaining lane area is the keyboard lane
      lane.removeFromTop(2);
      keyboardAreas[i] = lane.toFloat();
    }
  }

  void paint(juce::Graphics &g) override {
    auto bounds = getLocalBounds().toFloat();

    // Dialog background
    g.setColour(ThemeManager::get(Theme::Role::panel));
    g.fillRoundedRectangle(bounds, 4.0f);

    // Top dialog header bar
    auto headR = bounds.removeFromTop(32.0f);
    g.setColour(ThemeManager::get(Theme::Role::sunken));
    g.fillRect(headR);
    g.setColour(ThemeManager::get(Theme::Role::hairline));
    g.drawHorizontalLine((int)headR.getBottom(), bounds.getX(), bounds.getRight());

    // Dialog Title
    g.setColour(ThemeManager::get(Theme::Role::text));
    g.setFont(BoutiqueLookAndFeel::condensedFont(14.5f, 0.05f));
    g.drawText("NOTE RANGES, SPLITS & TRANSPOSE", 14, 5, 230, 20, juce::Justification::centredLeft);

    // Strip name pill
    g.setColour(ThemeManager::get(Theme::Role::accent));
    g.setFont(BoutiqueLookAndFeel::monoFont(11.5f, true));
    g.drawText("[STRIP: " + slot.getName() + "]", 244, 6, 200, 18, juce::Justification::centredLeft);

    // Subtitle instruction
    g.setColour(ThemeManager::get(Theme::Role::textDim));
    g.setFont(BoutiqueLookAndFeel::uiFont(11.0f, false));
    g.drawText("Click/drag handles, play MIDI, or click Stage Keyboard below",
               getWidth() - 376, 5, 336, 20, juce::Justification::centredRight);

    // Frame border
    g.setColour(ThemeManager::get(Theme::Role::borderStrong));
    g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 4.0f, 1.0f);

    // Paint each of the 4 socket rows
    for (int i = 0; i < kNumSockets; ++i) {
      paintSocketRow(g, i);
    }

    // Transpose bar chrome
    if (transposeArea.getHeight() > 0) {
      const auto tr = transposeArea.toFloat();
      Fanfare::ModalFrame::paintRecessedWell(g, tr, 2.0f);
      g.setColour(ThemeManager::get(Theme::Role::textDim));
      g.setFont(BoutiqueLookAndFeel::condensedFont(12.5f, 0.05f));
      g.drawText("TRANSPOSE", tr.getX() + 12, tr.getY(), 92, tr.getHeight(),
                 juce::Justification::centredLeft);
      const int semis = slot.getTransposeSemis();
      const juce::String readout =
          semis == 0 ? "no transpose" : ((semis > 0 ? "+" : "") + juce::String(semis) + " st");
      g.setColour(semis == 0 ? ThemeManager::get(Theme::Role::textFaint)
                             : ThemeManager::get(Theme::Role::accent));
      g.setFont(BoutiqueLookAndFeel::monoFont(11.5f, true));
      g.drawText(readout, tr.getX() + 104, tr.getY(), 42, tr.getHeight(),
                 juce::Justification::centredLeft);
    }
  }

  void mouseDown(const juce::MouseEvent &e) override {
    dragSocket = -1;
    if (e.y < 32) {
      overlayDragger.beginDrag(*this, e, 32);
      return;
    }
    const auto p = e.position;

    for (int i = 0; i < kNumSockets; ++i) {
      if (keyboardAreas[i].contains(p)) {
        const bool socketChanged = (activeSocket != i);
        activeSocket = i;
        learnedLow = -1;
        learnedHigh = -1;
        dragSocket = i;

        const auto area = keyboardAreas[i];
        const int note = Fanfare::PianoKeyGeometry::hitTestPianoKey(area, p, 0.60f);

        float lowX = area.getX(), dummy = 0.0f, highX = area.getRight();
        Fanfare::PianoKeyGeometry::computeNoteXSpan(area, lowNote[i], lowX, dummy);
        Fanfare::PianoKeyGeometry::computeNoteXSpan(area, highNote[i], dummy, highX);

        if (std::abs(p.getX() - lowX) <= std::abs(p.getX() - highX)) {
          dragIsLow = true;
          lowNote[i] = juce::jmin(note, highNote[i]);
        } else {
          dragIsLow = false;
          highNote[i] = juce::jmax(note, lowNote[i]);
        }

        slot.getChainSlotSettings(i).lowNote.store(lowNote[i]);
        slot.getChainSlotSettings(i).highNote.store(highNote[i]);
        syncOverallSlotRange();
        updateLearnButtons();
        if (socketChanged && onActiveSocketChanged)
          onActiveSocketChanged(activeSocket);
        repaint();
        break;
      }
    }
  }

  void mouseDrag(const juce::MouseEvent &e) override {
    if (overlayDragger.dragging) {
      overlayDragger.continueDrag(*this, e);
      return;
    }
    if (dragSocket >= 0 && dragSocket < kNumSockets) {
      const int i = dragSocket;
      const auto area = keyboardAreas[i];
      int note = 60;
      if (e.position.x <= area.getX() + 0.5f && dragIsLow) {
        note = 0;
      } else if (e.position.x >= area.getRight() - 0.5f && !dragIsLow) {
        note = 127;
      } else {
        const float clampedY = juce::jlimit(area.getY(), area.getBottom(), e.position.y);
        note = Fanfare::PianoKeyGeometry::hitTestPianoKey(area, {e.position.x, clampedY}, 0.60f);
      }

      if (dragIsLow) {
        lowNote[i] = juce::jmin(note, highNote[i]);
      } else {
        highNote[i] = juce::jmax(note, lowNote[i]);
      }

      slot.getChainSlotSettings(i).lowNote.store(lowNote[i]);
      slot.getChainSlotSettings(i).highNote.store(highNote[i]);
      syncOverallSlotRange();
      repaint();
    }
  }

  void mouseUp(const juce::MouseEvent &) override {
    overlayDragger.endDrag();
    dragSocket = -1;
  }

  void mouseMove(const juce::MouseEvent &e) override {
    bool overHandle = false;
    for (int i = 0; i < kNumSockets; ++i) {
      if (keyboardAreas[i].contains(e.position)) {
        const auto area = keyboardAreas[i];
        float lowX = area.getX(), dummy = 0.0f, highX = area.getRight();
        Fanfare::PianoKeyGeometry::computeNoteXSpan(area, lowNote[i], lowX, dummy);
        Fanfare::PianoKeyGeometry::computeNoteXSpan(area, highNote[i], dummy, highX);
        if (std::abs(e.position.getX() - lowX) < 6.0f || std::abs(e.position.getX() - highX) < 6.0f) {
          overHandle = true;
          break;
        }
      }
    }
    setMouseCursor(overHandle ? juce::MouseCursor::LeftRightResizeCursor
                              : juce::MouseCursor::NormalCursor);
  }

  // --- IMidiNoteLearner Interface ---
  void handleMidiNote(int noteNumber) override {
    if (!learning || activeSocket < 0 || activeSocket >= kNumSockets)
      return;

    if (learnedLow < 0) {
      learnedLow = noteNumber;
      learnedHigh = noteNumber;
    } else {
      learnedLow = std::min(learnedLow, noteNumber);
      learnedHigh = std::max(learnedHigh, noteNumber);
    }

    lowNote[activeSocket] = learnedLow;
    highNote[activeSocket] = learnedHigh;
    slot.getChainSlotSettings(activeSocket).lowNote.store(learnedLow);
    slot.getChainSlotSettings(activeSocket).highNote.store(learnedHigh);

    // Auto-disarm once a 2-key range (low != high) has been captured so
    // auditioning notes afterwards doesn't accidentally widen/overwrite the split.
    if (learnedLow != learnedHigh) {
      learning = false;
      if (onRequestArmLearner)
        onRequestArmLearner(nullptr);
      updateLearnButtons();
    }

    syncOverallSlotRange();
    repaint();
  }

  bool isLearning() const override { return learning; }

private:
  RackSlot &slot;
  const Fanfare::LiveMidiMonitorState *liveMonitor = nullptr;
  uint64_t cachedLoMask = 0;
  uint64_t cachedHiMask = 0;
  Fanfare::OverlayDragger overlayDragger;

  int lowNote[kNumSockets] = {0, 0, 0, 0};
  int highNote[kNumSockets] = {127, 127, 127, 127};

  int activeSocket = 0;
  bool learning = true;
  int learnedLow = -1;
  int learnedHigh = -1;

  int dragSocket = -1;
  bool dragIsLow = false;

  juce::Rectangle<int> headerArea;
  juce::Rectangle<int> socketHeaderAreas[kNumSockets];
  juce::Rectangle<float> keyboardAreas[kNumSockets];
  juce::Rectangle<int> transposeArea;

  juce::TextButton enableBtns[kNumSockets];
  juce::TextButton learnBtns[kNumSockets];
  juce::TextButton resetBtns[kNumSockets];

  juce::TextButton doneButton;
  juce::TextButton resetAllButton;
  juce::TextButton helpButton{"Help"};
  juce::TextButton closeButton{"X"};

  juce::Slider transposeSlider;
  juce::TextButton trspBtns[5];

  void timerCallback() override {
    // Periodically refresh in case slot settings or live MIDI keys change externally
    bool changed = false;
    if (liveMonitor != nullptr) {
      uint64_t lo = 0, hi = 0;
      int pb = 8192, mw = 0;
      bool sus = false;
      liveMonitor->getSnapshot(lo, hi, pb, mw, sus);
      if (lo != cachedLoMask || hi != cachedHiMask) {
        cachedLoMask = lo;
        cachedHiMask = hi;
        changed = true;
      }
    }
    for (int i = 0; i < kNumSockets; ++i) {
      const auto &cs = slot.getChainSlotSettings(i);
      const int lo = cs.lowNote.load();
      const int hi = cs.highNote.load();
      const bool en = cs.enabled.load();
      if (lo != lowNote[i] || hi != highNote[i]) {
        lowNote[i] = lo;
        highNote[i] = hi;
        changed = true;
      }
      if (en != enableBtns[i].getToggleState()) {
        enableBtns[i].setToggleState(en, juce::dontSendNotification);
        updateEnableButtonText(i);
        changed = true;
      }
    }
    const int extSemis = slot.getTransposeSemis();
    if ((int)transposeSlider.getValue() != extSemis) {
      transposeSlider.setValue(extSemis, juce::dontSendNotification);
      changed = true;
    }
    if (changed)
      repaint();
  }

  juce::Colour getSocketColor(int idx) const {
    return Fanfare::PianoKeyGeometry::layerColour(idx);
  }

  juce::String getSocketDisplayName(int idx) const {
    juce::String name = slot.getPluginName(idx);
    if (name.isNotEmpty())
      return name;
    if (slot.isChainSlotMidiOut(idx)) {
      juce::String dev = slot.getChainSlotMidiOutName(idx);
      return "MIDI Out: " + (dev.isNotEmpty() ? dev : ("Port " + juce::String(idx + 1)));
    }
    return "(Empty Socket " + juce::String(idx + 1) + ")";
  }

  static juce::String midiNoteToName(int note) {
    static const char *names[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                  "F#", "G",  "G#", "A",  "A#", "B"};
    return juce::String(names[note % 12]) + juce::String(note / 12 - 1);
  }

  static bool isBlackKey(int note) {
    const int n = note % 12;
    return (n == 1 || n == 3 || n == 6 || n == 8 || n == 10);
  }

  void updateEnableButtonText(int i) {
    const bool on = enableBtns[i].getToggleState();
    enableBtns[i].setButtonText(on ? "ON" : "MUTE");
    Fanfare::setButtonRole(enableBtns[i], on ? Fanfare::ButtonRole::Standard
                                            : Fanfare::ButtonRole::Mute);
  }

  void updateLearnButtons() {
    for (int i = 0; i < kNumSockets; ++i) {
      if (activeSocket == i && learning) {
        learnBtns[i].setButtonText("ARMED");
        Fanfare::setButtonRole(learnBtns[i], Fanfare::ButtonRole::Primary);
        learnBtns[i].setTooltip("Socket " + juce::String(i + 1) + " is armed for MIDI note learning. Play keys to set range.");
      } else {
        learnBtns[i].setButtonText("LEARN");
        Fanfare::setButtonRole(learnBtns[i], Fanfare::ButtonRole::Standard);
        learnBtns[i].setTooltip("Arm Socket " + juce::String(i + 1) + " for MIDI note learning");
      }
    }
  }

  void syncOverallSlotRange() {
    slot.syncStripNoteRangeFromLayers();
  }

  void paintSocketRow(juce::Graphics &g, int idx) {
    const auto sockCol = getSocketColor(idx);
    const bool isArmed = (activeSocket == idx && learning);

    // Socket header area
    auto headR = socketHeaderAreas[idx];
    const int badgeW = 20;
    auto badgeR = juce::Rectangle<int>(headR.getX() + 58, headR.getY(), badgeW, headR.getHeight() - 2);

    // Socket badge [ 1 / 2 / 3 ]
    g.setColour(sockCol.withAlpha(isArmed ? 0.35f : 0.18f));
    g.fillRoundedRectangle(badgeR.toFloat(), 2.0f);
    g.setColour(sockCol);
    g.drawRoundedRectangle(badgeR.toFloat(), 2.0f, 1.0f);
    g.setFont(BoutiqueLookAndFeel::monoFont(10.5f, true));
    g.drawText(juce::String(idx + 1), badgeR, juce::Justification::centred);

    // Socket instrument name
    const int nameX = badgeR.getRight() + 8;
    const int nameW = 230;
    juce::Rectangle<int> nameRect(nameX, headR.getY(), nameW, headR.getHeight());
    g.setColour(ThemeManager::get(Theme::Role::text));
    g.setFont(BoutiqueLookAndFeel::condensedFont(13.0f, 0.05f));
    g.drawText(getSocketDisplayName(idx), nameRect, juce::Justification::centredLeft, true);

    // Note Range Readout (e.g. LOW: C1 (36)   HIGH: B3 (59))
    const int readoutX = nameRect.getRight() + 8;
    const int readoutW = 220;
    juce::Rectangle<int> readoutRect(readoutX, headR.getY(), readoutW, headR.getHeight());

    const juce::String loStr = midiNoteToName(lowNote[idx]) + " (" + juce::String(lowNote[idx]) + ")";
    const juce::String hiStr = midiNoteToName(highNote[idx]) + " (" + juce::String(highNote[idx]) + ")";
    const juce::String readout = "LOW: " + loStr + "   HIGH: " + hiStr;

    g.setColour(sockCol);
    g.setFont(BoutiqueLookAndFeel::monoFont(11.0f, true));
    g.drawText(readout, readoutRect, juce::Justification::centredLeft, false);

    // Armed indicator or hint
    if (isArmed) {
      const int hintX = readoutRect.getRight() + 4;
      const int hintW = juce::jmax(10, socketHeaderAreas[idx].getRight() - 146 - hintX);
      if (hintW > 40) {
        g.setColour(ThemeManager::get(Theme::Role::accent));
        g.setFont(BoutiqueLookAndFeel::condensedFont(10.5f, 0.04f));
        g.drawText("PLAY KEYS TO SET", hintX, headR.getY(), hintW, headR.getHeight(),
                   juce::Justification::centredRight, false);
      }
    }

    // Keyboard Well & Keys
    const auto kbArea = keyboardAreas[idx];
    Fanfare::ModalFrame::paintRecessedWell(g, kbArea.expanded(1.0f), 2.0f);
    drawKeyboard(g, kbArea);
    drawRangeOverlay(g, kbArea, idx);

    // Highlight border around armed lane
    if (isArmed) {
      g.setColour(sockCol.withAlpha(0.6f));
      g.drawRoundedRectangle(kbArea.expanded(1.0f), 2.0f, 1.0f);
    }
  }

  void drawKeyboard(juce::Graphics &g, juce::Rectangle<float> area) {
    using namespace Fanfare::PianoKeyGeometry;
    const float whiteW = area.getWidth() / (float)kTotalWhiteKeys;
    const float blackW = whiteW * kBlackKeyWidthRatio;
    const float blackH = area.getHeight() * 0.60f;

    const juce::Colour ivoryCol(0xFFEFECE4);
    const juce::Colour extIvoryCol(0xFFDAD7CF);
    const juce::Colour ebonyCol(0xFF171A1F);
    const juce::Colour activeKey = ThemeManager::get(Theme::Role::accent);

    g.setColour(ThemeManager::get(Theme::Role::background).darker(0.35f));
    g.fillRect(area);

    // 1. Contiguous 75 white keys (C-1..G9)
    int whiteIdx = 0;
    for (int n = kMinNote; n <= kMaxNote; ++n) {
      if (isBlackKey(n))
        continue;
      const juce::Rectangle<float> kr(area.getX() + (float)whiteIdx * whiteW,
                                      area.getY(),
                                      juce::jmax(1.0f, whiteW - 0.8f),
                                      area.getHeight());
      const bool lit = (liveMonitor != nullptr) && liveMonitor->isNoteActive(n);
      const bool inStandard88 = (n >= 21 && n <= 108);
      const juce::Colour col = lit ? activeKey : (inStandard88 ? ivoryCol : extIvoryCol);
      g.setColour(col);
      g.fillRect(kr);

      g.setColour(col.darker(0.10f));
      g.fillRect(kr.getX(), kr.getBottom() - 1.5f, kr.getWidth(), 1.5f);

      if (n % 12 == 0) {
        const int oct = n / 12 - 1;
        if (oct >= 0 || whiteW >= 9.5f) {
          g.setColour(ebonyCol.withAlpha(0.68f));
          g.setFont(BoutiqueLookAndFeel::condensedFont(7.5f, 0.01f));
          g.drawText("C" + juce::String(oct),
                     kr.withTrimmedTop(area.getHeight() * 0.62f).withTrimmedBottom(1.5f),
                     juce::Justification::centredBottom, false);
        }
      }
      ++whiteIdx;
    }

    // 2. Overlapping 53 black keys
    for (int n = kMinNote; n <= kMaxNote; ++n) {
      if (!isBlackKey(n))
        continue;
      const float bx = blackKeyLeftX(area.getX(), countWhiteKeysBefore(n), whiteW, n);
      const juce::Rectangle<float> kr(bx, area.getY(), blackW, blackH);
      const bool lit = (liveMonitor != nullptr) && liveMonitor->isNoteActive(n);
      g.setColour(lit ? activeKey.brighter(0.18f) : ebonyCol);
      g.fillRect(kr);
      g.setColour(juce::Colour(0x22FFFFFF));
      g.fillRect(kr.getX() + 0.5f, kr.getBottom() - 1.5f,
                 juce::jmax(1.0f, kr.getWidth() - 1.0f), 0.9f);
      g.setColour(juce::Colour(0x66000000));
      g.drawRect(kr, 0.5f);
    }
  }

  void drawRangeOverlay(juce::Graphics &g, juce::Rectangle<float> area, int idx) {
    float x1 = area.getX(), dummy = 0.0f, x2 = area.getRight();
    Fanfare::PianoKeyGeometry::computeNoteXSpan(area, lowNote[idx], x1, dummy);
    Fanfare::PianoKeyGeometry::computeNoteXSpan(area, highNote[idx], dummy, x2);
    const auto sockCol = getSocketColor(idx);

    // Dimmed out-of-range regions
    g.setColour(juce::Colour(0xA6111317));
    if (x1 > area.getX())
      g.fillRect(area.withWidth(x1 - area.getX()));
    if (x2 < area.getRight())
      g.fillRect(area.withX(x2).withWidth(area.getRight() - x2));

    // Active range highlight
    g.setColour(sockCol.withAlpha(0.26f));
    g.fillRect(juce::Rectangle<float>(x1, area.getY(), juce::jmax(2.0f, x2 - x1), area.getHeight()));

    // Boundary handles
    g.setColour(sockCol);
    g.fillRect(x1, area.getY(), 2.0f, area.getHeight());
    g.fillRect(juce::jmax(area.getX(), x2 - 2.0f), area.getY(), 2.0f, area.getHeight());

    // Handle notches at top & bottom
    juce::Path lowCap;
    lowCap.addTriangle(x1, area.getY(), x1 + 5.0f, area.getY(), x1, area.getY() + 6.0f);
    g.fillPath(lowCap);

    juce::Path highCap;
    highCap.addTriangle(x2, area.getY(), x2 - 5.0f, area.getY(), x2, area.getY() + 6.0f);
    g.fillPath(highCap);
  }

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(NoteRangeComponent)
};
