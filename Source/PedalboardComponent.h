#pragma once

#include <JuceHeader.h>
#include <array>
#include <functional>
#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "PedalboardProcessor.h"
#include "RackSlot.h"
#include "ThemeManager.h"
#include "Tone3000Browser.h"

namespace Fanfare {

//==============================================================================
// PedalboardComponent — 12-slot Series/Parallel VST3/AU, NAM & Native FX Pedalboard.
//==============================================================================
class PedalboardComponent : public juce::Component, private juce::Timer {
public:
  struct Callbacks {
    std::function<void(int pedalIdx, juce::Component *anchor, std::function<void()> onUpdated)> onPickPlugin;
    std::function<void(int pedalIdx)> onOpenPedalGui;
    std::function<void(juce::AudioPluginInstance *)> onBeforeDestroyPlugin;
    std::function<void(const juce::var &state, std::function<void()> onUpdated)> onApplyBoardState;
    std::function<void()> onClose;
  };

  PedalboardComponent(RackSlot &slot, int chainIdx, Callbacks cbs)
      : slotRef(slot), chainIndex(juce::jlimit(0, RackSlot::kMaxChainSlots - 1, chainIdx)),
        board(slot.getPedalboard(chainIndex)), callbacks(std::move(cbs)) {
    setWantsKeyboardFocus(true);

    titleLbl.setText("PEDALBOARD  [S" + juce::String(chainIndex + 1) + "]",
                     juce::dontSendNotification);
    titleLbl.setFont(BoutiqueLookAndFeel::condensedFont(15.0f, 0.08f));
    addAndMakeVisible(titleLbl);

    powerBtn.setClickingTogglesState(true);
    powerBtn.setToggleState(board.enabled.load(), juce::dontSendNotification);
    powerBtn.onClick = [this] {
      board.enabled.store(powerBtn.getToggleState());
      refreshAll();
    };
    addAndMakeVisible(powerBtn);

    for (int s = 0; s < 4; ++s) {
      static constexpr const char *kLetters[4] = {"A", "B", "C", "D"};
      auto &sb = sceneBtns[(size_t)s];
      sb.setButtonText(kLetters[s]);
      sb.setTooltip("Scene " + juce::String(kLetters[s]) +
                    " (Left-click: Recall/Save, Right-click: Save/MIDI Learn)");
      sb.onClick = [this, s] {
        if (board.isScenePopulated(s))
          board.recallScene(s);
        else
          board.saveScene(s);
        refreshAll();
      };
      sb.addMouseListener(this, false);
      addAndMakeVisible(sb);
    }

    tunerBtn.setButtonText("TUNER");
    tunerBtn.setClickingTogglesState(true);
    tunerBtn.setTooltip("Built-in Chromatic Guitar Tuner (Mute + Strobe Bar)");
    tunerBtn.onClick = [this] {
      board.setTunerActive(tunerBtn.getToggleState());
      resized();
      refreshAll();
    };
    addAndMakeVisible(tunerBtn);

    tunerMuteBtn.setButtonText("MUTE");
    tunerMuteBtn.setClickingTogglesState(true);
    tunerMuteBtn.setToggleState(board.isTunerMute(), juce::dontSendNotification);
    tunerMuteBtn.setTooltip("Mute signal while tuning");
    tunerMuteBtn.onClick = [this] {
      board.setTunerMute(tunerMuteBtn.getToggleState());
      refreshAll();
    };
    addChildComponent(tunerMuteBtn);

    tone3000Btn.setButtonText("TONE3000");
    Fanfare::setButtonRole(tone3000Btn, Fanfare::ButtonRole::Iem);
    tone3000Btn.setTooltip("Browse TONE3000 NAM Amps & Cab IRs");
    tone3000Btn.onClick = [this] {
      openTone3000Overlay(Tone3000Browser::FilterMode::All, -1);
    };
    addAndMakeVisible(tone3000Btn);

    midiBtn.setButtonText("MIDI");
    Fanfare::setButtonRole(midiBtn, Fanfare::ButtonRole::Standard);
    midiBtn.setTooltip("MIDI Learn (Tuner, Presets, Soft Takeover, Clear CCs)");
    midiBtn.onClick = [this] { showMidiMenu(); };
    addAndMakeVisible(midiBtn);

    presetCombo.setTooltip("Load saved Pedalboard preset");
    presetCombo.onChange = [this] {
      const int idx = presetCombo.getSelectedItemIndex();
      if (idx >= 0 && idx < (int)presetFiles.size()) {
        const auto parsed = juce::JSON::parse(presetFiles[(size_t)idx]);
        if (parsed.isObject() && callbacks.onApplyBoardState) {
          juce::Component::SafePointer<PedalboardComponent> safe(this);
          callbacks.onApplyBoardState(parsed, [safe] {
            if (safe != nullptr)
              safe->refreshAll();
          });
        }
      }
    };
    addAndMakeVisible(presetCombo);

    saveBtn.setButtonText("Save...");
    Fanfare::setButtonRole(saveBtn, Fanfare::ButtonRole::Primary);
    saveBtn.onClick = [this] { promptSavePreset(); };
    addAndMakeVisible(saveBtn);

    libraryBtn.setButtonText("Library...");
    Fanfare::setButtonRole(libraryBtn, Fanfare::ButtonRole::Standard);
    libraryBtn.onClick = [this] { openLibraryOverlay(); };
    addAndMakeVisible(libraryBtn);

    clearBtn.setButtonText("Clear");
    Fanfare::setButtonRole(clearBtn, Fanfare::ButtonRole::Danger);
    clearBtn.onClick = [this] {
      for (int i = 0; i < PedalboardProcessor::kMaxPedals; ++i) {
        if (auto *p = board.getPedalPlugin(i)) {
          if (callbacks.onBeforeDestroyPlugin)
            callbacks.onBeforeDestroyPlugin(p);
        }
      }
      board.clearAll();
      board.enabled.store(true);
      refreshAll();
    };
    addAndMakeVisible(clearBtn);

    maxBtn.setButtonText("Max");
    Fanfare::setButtonRole(maxBtn, Fanfare::ButtonRole::Subtle);
    maxBtn.setTooltip("Expand / Restore Pedalboard window size");
    maxBtn.onClick = [this] {
      maximized = !maximized;
      maxBtn.setButtonText(maximized ? "Restore" : "Max");
      if (!lastHostBounds.isEmpty())
        updateForHostBounds(lastHostBounds);
      else if (auto *p = getParentComponent())
        updateForHostBounds(p->getLocalBounds());
    };
    addAndMakeVisible(maxBtn);

    closeBtn.setButtonText("X");
    Fanfare::setButtonRole(closeBtn, Fanfare::ButtonRole::Subtle);
    closeBtn.onClick = [this] {
      if (callbacks.onClose)
        callbacks.onClose();
    };
    addAndMakeVisible(closeBtn);

    for (int i = 0; i < PedalboardProcessor::kMaxPedals; ++i) {
      auto &card = cards[(size_t)i];
      card = std::make_unique<PedalCard>(*this, i);
      addAndMakeVisible(card.get());
    }

    refreshPresetCombo();
    refreshAll();
    lastUiSync = board.getUiSyncCounter();
    startTimerHz(30);
  }

  ~PedalboardComponent() override {
    stopTimer();
  }

  void updateForHostBounds(juce::Rectangle<int> hostBounds) {
    lastHostBounds = hostBounds;
    if (maximized) {
      setBounds(hostBounds.reduced(12, 12));
    } else {
      const int w = juce::jmin(1160, juce::jmax(760, hostBounds.getWidth() - 36));
      const int h = juce::jmin(640, juce::jmax(460, hostBounds.getHeight() - 36));
      setBounds(hostBounds.withSizeKeepingCentre(w, h));
    }
  }

  void paint(juce::Graphics &g) override {
    const auto &t = ThemeManager::getInstance().active();
    const auto b = getLocalBounds().toFloat();
    juce::DropShadow(juce::Colours::black.withAlpha(0.76f), 28, {0, 8})
        .drawForRectangle(g, getLocalBounds());

    // Anodized dark brushed-metal outer frame
    const auto bgTop = t.isStudio() ? juce::Colour(0xFF1D2027) : t.panel;
    const auto bgBot = t.isStudio() ? juce::Colour(0xFF111317) : t.sunken;
    g.setGradientFill(juce::ColourGradient(bgTop, 0.0f, 0.0f, bgBot, 0.0f, b.getBottom(), false));
    g.fillRoundedRectangle(b, 9.0f);

    // Inner bevel + outer border
    g.setColour(juce::Colours::white.withAlpha(0.06f));
    g.drawRoundedRectangle(b.reduced(1.5f), 8.0f, 1.0f);
    g.setColour(t.borderStrong);
    g.drawRoundedRectangle(b.reduced(0.5f), 8.0f, 1.2f);

    // 4 Corner hex bolts
    auto drawScrew = [&](float cx, float cy) {
      g.setColour(juce::Colour(0xFF0A0B0E));
      g.fillEllipse(cx - 4.5f, cy - 4.5f, 9.0f, 9.0f);
      g.setColour(juce::Colour(0xFF4D5462));
      g.fillEllipse(cx - 3.5f, cy - 3.5f, 7.0f, 7.0f);
      g.setColour(juce::Colour(0xFF181B20));
      g.drawLine(cx - 2.2f, cy - 1.4f, cx + 2.2f, cy + 1.4f, 1.2f);
    };
    drawScrew(9.0f, 9.0f);
    drawScrew(b.getRight() - 9.0f, 9.0f);
    drawScrew(9.0f, b.getBottom() - 9.0f);
    drawScrew(b.getRight() - 9.0f, b.getBottom() - 9.0f);

    // Header separator
    if (!deckBounds.isEmpty()) {
      g.setColour(t.hairline.withAlpha(0.55f));
      g.drawHorizontalLine(deckBounds.getY() - 5, 12.0f, b.getWidth() - 12.0f);
    }

    // Segmented Stereo LED Levels Meter (IN L/R & OUT L/R)
    if (!meterBounds.isEmpty()) {
      const auto mb = meterBounds.toFloat();
      g.setColour(juce::Colour(0xFF0A0C0F));
      g.fillRoundedRectangle(mb, 4.0f);
      g.setColour(t.border.withAlpha(0.75f));
      g.drawRoundedRectangle(mb, 4.0f, 1.0f);

      auto drawStereoLadder = [&](juce::Rectangle<int> r, const char *lbl, float pkL, float pkR) {
        g.setColour(t.textFaint);
        g.setFont(BoutiqueLookAndFeel::monoFont(8.5f, true));
        g.drawText(lbl, r.getX() + 3, r.getY(), 22, r.getHeight(), juce::Justification::centredLeft);
        auto barArea = r.withTrimmedLeft(25).reduced(2, 2);
        constexpr int kSegs = 14;
        const float segW = ((float)barArea.getWidth() - (float)(kSegs - 1) * 1.5f) / (float)kSegs;
        const float chH = ((float)barArea.getHeight() - 1.5f) * 0.5f;
        const float lNorm = juce::jlimit(0.0f, 1.0f, std::pow(juce::jmax(0.0f, pkL), 0.55f));
        const float rNorm = juce::jlimit(0.0f, 1.0f, std::pow(juce::jmax(0.0f, pkR), 0.55f));
        for (int s = 0; s < kSegs; ++s) {
          const float thresh = (float)(s + 1) / (float)kSegs;
          const float sx = (float)barArea.getX() + (float)s * (segW + 1.5f);
          juce::Colour litCol = (s >= 12) ? juce::Colour(0xFFFF4545)
                                : (s >= 9 ? juce::Colour(0xFFFFB830)
                                          : juce::Colour(0xFF39D98A));
          const juce::Colour offCol = juce::Colour(0xFF1A1E24);
          g.setColour(lNorm >= thresh ? litCol : offCol);
          g.fillRoundedRectangle(sx, (float)barArea.getY(), segW, chH, 1.0f);
          g.setColour(rNorm >= thresh ? litCol : offCol);
          g.fillRoundedRectangle(sx, (float)barArea.getY() + chH + 1.5f, segW, chH, 1.0f);
        }
      };

      auto inner = meterBounds.reduced(3, 2);
      const int halfW = (inner.getWidth() - 6) / 2;
      drawStereoLadder(inner.withWidth(halfW), "IN", board.getInputPeakL(), board.getInputPeakR());
      drawStereoLadder(inner.withLeft(inner.getX() + halfW + 6), "OUT", board.getOutputPeakL(), board.getOutputPeakR());
    }

    // MIDI Learn banner when active
    if (board.getLearnKind() != PedalboardProcessor::LearnNone && !learnBannerBounds.isEmpty()) {
      g.setColour(juce::Colour(0xFF4A310E));
      g.fillRoundedRectangle(learnBannerBounds.toFloat(), 4.0f);
      g.setColour(t.accent);
      g.drawRoundedRectangle(learnBannerBounds.toFloat(), 4.0f, 1.0f);
      g.setFont(BoutiqueLookAndFeel::monoFont(11.0f, true));
      g.setColour(juce::Colours::white);
      g.drawText("MIDI LEARN ACTIVE: Press a floorboard footswitch or sweep an expression pedal (Click MIDI -> Cancel Learn)",
                 learnBannerBounds.reduced(8, 0), juce::Justification::centred, true);
    }

    // Chromatic Tuner Strip when active
    if (board.isTunerActive() && !tunerBarBounds.isEmpty()) {
      paintTunerStrip(g, tunerBarBounds, t);
    }

    // Pedaltrain slatted brushed-aluminum board deck + braided patch cables
    if (!deckBounds.isEmpty()) {
      const auto db = deckBounds.toFloat();
      g.setColour(juce::Colour(0xFF0A0B0E));
      g.fillRoundedRectangle(db, 6.0f);

      // Slatted aluminum rails across each pedal row
      for (int r = 0; r < gridRows; ++r) {
        const int firstIdx = r * gridCols;
        if (firstIdx >= PedalboardProcessor::kMaxPedals || cards[(size_t)firstIdx] == nullptr)
          continue;
        const auto rowB = cards[(size_t)firstIdx]->getBounds();
        const float yTop = (float)rowB.getY() + 14.0f;
        const float yBot = (float)rowB.getBottom() - 14.0f;
        const float slatH = 18.0f;
        auto drawSlat = [&](float sy) {
          juce::Rectangle<float> sr(db.getX() + 4.0f, sy, db.getWidth() - 8.0f, slatH);
          g.setGradientFill(juce::ColourGradient(juce::Colour(0xFF232730), 0.0f, sy,
                                                 juce::Colour(0xFF161920), 0.0f, sy + slatH, false));
          g.fillRoundedRectangle(sr, 2.0f);
          g.setColour(juce::Colours::white.withAlpha(0.05f));
          g.drawHorizontalLine((int)sy + 1, sr.getX(), sr.getRight());
          g.setColour(juce::Colours::black.withAlpha(0.45f));
          g.drawHorizontalLine((int)(sy + slatH - 1), sr.getX(), sr.getRight());
        };
        drawSlat(yTop);
        drawSlat(yBot - slatH);
      }

      // Braided glowing signal-path patch cable meandering snake-wise across rows
      const bool active = board.enabled.load();
      const juce::Colour cableGlow = active ? t.accent.withAlpha(0.28f) : t.hairline.withAlpha(0.14f);
      const juce::Colour cableCore = active ? t.accent.withAlpha(0.75f) : t.hairline.withAlpha(0.30f);
      for (int r = 0; r < gridRows; ++r) {
        const int rowStart = r * gridCols;
        const int rowEnd = juce::jmin(PedalboardProcessor::kMaxPedals - 1, rowStart + gridCols - 1);
        if (rowStart >= PedalboardProcessor::kMaxPedals) break;
        const bool leftToRight = (r % 2 == 0);
        const int leftIdx = leftToRight ? rowStart : rowEnd;
        const int rightIdx = leftToRight ? rowEnd : rowStart;
        const float y = (float)cards[(size_t)rowStart]->getBounds().getCentreY();
        const float xL = (float)cards[(size_t)leftIdx]->getX() - 4.0f;
        const float xR = (float)cards[(size_t)rightIdx]->getRight() + 4.0f;
        g.setColour(cableGlow);
        g.drawLine(xL, y, xR, y, 6.0f);
        g.setColour(cableCore);
        g.drawLine(xL, y, xR, y, 2.2f);
        if (r + 1 < gridRows) {
          const int nextStart = (r + 1) * gridCols;
          if (nextStart < PedalboardProcessor::kMaxPedals) {
            const float yNext = (float)cards[(size_t)nextStart]->getBounds().getCentreY();
            const float turnX = leftToRight ? xR : xL;
            g.setColour(cableGlow);
            g.drawLine(turnX, y, turnX, yNext, 6.0f);
            g.setColour(cableCore);
            g.drawLine(turnX, y, turnX, yNext, 2.2f);
          }
        }
      }

      // Highlight glowing cyan parallel FX loops around any active PAR card
      for (int i = 0; i < PedalboardProcessor::kMaxPedals; ++i) {
        if (board.isPedalParallel(i) && board.getPedalName(i).isNotEmpty()) {
          const auto cb = cards[(size_t)i]->getBounds().toFloat();
          g.setColour(t.iem.withAlpha(0.50f));
          g.drawRoundedRectangle(cb.expanded(2.5f), 7.5f, 1.8f);
        }
      }
    }
  }

  void resized() override {
    auto area = getLocalBounds().reduced(12, 8);

    // Row 1: Title, Power, Segmented Stereo IN/OUT LED Ladder Meter, Scenes A-D, Max, Close
    auto hdr1 = area.removeFromTop(28);
    titleLbl.setBounds(hdr1.removeFromLeft(142));
    powerBtn.setBounds(hdr1.removeFromLeft(46).reduced(2, 2));
    hdr1.removeFromLeft(6);

    closeBtn.setBounds(hdr1.removeFromRight(28).reduced(0, 2));
    hdr1.removeFromRight(4);
    maxBtn.setBounds(hdr1.removeFromRight(54).reduced(0, 2));
    hdr1.removeFromRight(8);

    // Scenes A B C D
    auto sceneArea = hdr1.removeFromRight(116);
    for (int s = 0; s < 4; ++s)
      sceneBtns[(size_t)s].setBounds(sceneArea.removeFromLeft(29).reduced(1, 2));
    hdr1.removeFromRight(8);

    // Remaining space in Row 1 goes to the segmented IN/OUT stereo LED meter (clamped nicely)
    const int meterW = juce::jlimit(160, 280, hdr1.getWidth());
    meterBounds = hdr1.withWidth(meterW).reduced(0, 1);

    area.removeFromTop(4);

    // Row 2: TUNER, TONE3000, MIDI, Preset Combo, Save, Library, Clear
    auto hdr2 = area.removeFromTop(26);
    tunerBtn.setBounds(hdr2.removeFromLeft(58).reduced(1, 1));
    hdr2.removeFromLeft(4);
    tone3000Btn.setBounds(hdr2.removeFromLeft(78).reduced(1, 1));
    hdr2.removeFromLeft(4);
    midiBtn.setBounds(hdr2.removeFromLeft(54).reduced(1, 1));
    hdr2.removeFromLeft(8);

    clearBtn.setBounds(hdr2.removeFromRight(52).reduced(0, 1));
    hdr2.removeFromRight(4);
    libraryBtn.setBounds(hdr2.removeFromRight(68).reduced(0, 1));
    hdr2.removeFromRight(4);
    saveBtn.setBounds(hdr2.removeFromRight(58).reduced(0, 1));
    hdr2.removeFromRight(6);
    presetCombo.setBounds(hdr2.reduced(0, 1));

    area.removeFromTop(8);
    if (board.getLearnKind() != PedalboardProcessor::LearnNone) {
      learnBannerBounds = area.removeFromTop(22);
      area.removeFromTop(6);
    } else {
      learnBannerBounds = {};
    }

    if (board.isTunerActive()) {
      tunerBarBounds = area.removeFromTop(38);
      tunerMuteBtn.setVisible(true);
      tunerMuteBtn.setBounds(tunerBarBounds.reduced(6, 6).removeFromRight(64));
      area.removeFromTop(6);
    } else {
      tunerBarBounds = {};
      tunerMuteBtn.setVisible(false);
    }

    deckBounds = area;
    auto grid = deckBounds.reduced(8, 8);
    // Super-flexible responsive grid: 6x2 wide, 4x3 medium, 3x4 compact
    if (grid.getWidth() >= 920) {
      gridCols = 6;
      gridRows = 2;
    } else if (grid.getWidth() >= 640) {
      gridCols = 4;
      gridRows = 3;
    } else {
      gridCols = 3;
      gridRows = 4;
    }

    const int gapX = 10;
    const int gapY = 12;
    const int cardW = (grid.getWidth() - (gridCols - 1) * gapX) / gridCols;
    const int cardH = (grid.getHeight() - (gridRows - 1) * gapY) / gridRows;
    for (int r = 0; r < gridRows; ++r) {
      const bool leftToRight = (r % 2 == 0);
      for (int c = 0; c < gridCols; ++c) {
        const int idx = r * gridCols + c;
        if (idx < PedalboardProcessor::kMaxPedals) {
          const int visualCol = leftToRight ? c : (gridCols - 1 - c);
          cards[(size_t)idx]->setBounds(grid.getX() + visualCol * (cardW + gapX),
                                        grid.getY() + r * (cardH + gapY),
                                        cardW, cardH);
        }
      }
    }
    if (libraryOverlay != nullptr)
      libraryOverlay->setBounds(getLocalBounds());
    if (tone3000Overlay != nullptr)
      tone3000Overlay->setBounds(getLocalBounds());
  }

  void mouseDown(const juce::MouseEvent &e) override {
    if (e.mods.isPopupMenu()) {
      for (int s = 0; s < 4; ++s) {
        if (e.originalComponent == &sceneBtns[(size_t)s]) {
          showSceneMenu(s);
          return;
        }
      }
    }
    juce::Component::mouseDown(e);
  }

  bool keyPressed(const juce::KeyPress &key) override {
    if (key == juce::KeyPress::escapeKey) {
      if (tone3000Overlay != nullptr) {
        closeTone3000Overlay();
        return true;
      }
      if (libraryOverlay != nullptr) {
        closeLibraryOverlay();
        return true;
      }
      if (board.getLearnKind() != PedalboardProcessor::LearnNone) {
        board.cancelMidiLearn();
        resized();
        refreshAll();
        return true;
      }
      if (callbacks.onClose)
        callbacks.onClose();
      return true;
    }
    return false;
  }

  void refreshAll() {
    powerBtn.setButtonText(board.enabled.load() ? "ON" : "BYP");
    powerBtn.setToggleState(board.enabled.load(), juce::dontSendNotification);
    Fanfare::setButtonRole(powerBtn, board.enabled.load() ? Fanfare::ButtonRole::Foh
                                                          : Fanfare::ButtonRole::Standard);

    const int curScene = board.getActiveScene();
    for (int s = 0; s < 4; ++s) {
      auto &sb = sceneBtns[(size_t)s];
      const bool pop = board.isScenePopulated(s);
      const bool isCur = (pop && s == curScene);
      Fanfare::setButtonRole(sb, isCur ? Fanfare::ButtonRole::Primary
                                       : (pop ? Fanfare::ButtonRole::Standard
                                              : Fanfare::ButtonRole::Subtle));
    }

    tunerBtn.setToggleState(board.isTunerActive(), juce::dontSendNotification);
    Fanfare::setButtonRole(tunerBtn, board.isTunerActive() ? Fanfare::ButtonRole::Foh
                                                           : Fanfare::ButtonRole::Standard);
    tunerMuteBtn.setToggleState(board.isTunerMute(), juce::dontSendNotification);
    Fanfare::setButtonRole(tunerMuteBtn, board.isTunerMute() ? Fanfare::ButtonRole::Danger
                                                             : Fanfare::ButtonRole::Subtle);

    const bool learning = (board.getLearnKind() != PedalboardProcessor::LearnNone);
    midiBtn.setButtonText(learning ? "LEARN.." : "MIDI");
    Fanfare::setButtonRole(midiBtn, learning ? Fanfare::ButtonRole::Primary
                                             : Fanfare::ButtonRole::Standard);

    titleLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::text));
    for (auto &c : cards)
      c->sync();
    if (libraryOverlay != nullptr)
      libraryOverlay->setBounds(getLocalBounds());
    if (tone3000Overlay != nullptr)
      tone3000Overlay->setBounds(getLocalBounds());
    resized();
    repaint();
  }

private:
  class PedalCard : public juce::Component {
  public:
    PedalCard(PedalboardComponent &owner, int pedalIdx)
        : comp(owner), idx(pedalIdx) {
      addAndMakeVisible(modeBtn);
      modeBtn.onClick = [this] {
        comp.board.setPedalParallel(idx, !comp.board.isPedalParallel(idx));
        sync();
      };

      addAndMakeVisible(leftBtn);
      leftBtn.setButtonText("<");
      leftBtn.setTooltip("Move pedal earlier in chain");
      leftBtn.onClick = [this] {
        if (idx > 0) {
          comp.board.swapPedals(idx, idx - 1);
          comp.refreshAll();
        }
      };

      addAndMakeVisible(rightBtn);
      rightBtn.setButtonText(">");
      rightBtn.setTooltip("Move pedal later in chain");
      rightBtn.onClick = [this] {
        if (idx + 1 < PedalboardProcessor::kMaxPedals) {
          comp.board.swapPedals(idx, idx + 1);
          comp.refreshAll();
        }
      };

      addAndMakeVisible(clearBtn);
      clearBtn.setButtonText("x");
      clearBtn.setTooltip("Remove pedal");
      clearBtn.onClick = [this] {
        if (auto *p = comp.board.getPedalPlugin(idx)) {
          if (comp.callbacks.onBeforeDestroyPlugin)
            comp.callbacks.onBeforeDestroyPlugin(p);
        }
        auto old = comp.board.clearPedal(idx);
        if (old) {
          FanfareLog::safeExecutePluginCall([&]() {
            old->releaseResources();
            old.reset();
          }, "Pedalboard remove pedal");
        }
        comp.refreshAll();
      };

      addAndMakeVisible(pickBtn);
      pickBtn.onClick = [this] {
        if (comp.callbacks.onPickPlugin) {
          juce::Component::SafePointer<PedalboardComponent> safe(&comp);
          comp.callbacks.onPickPlugin(idx, &pickBtn, [safe] {
            if (safe != nullptr)
              safe->refreshAll();
          });
        }
      };

      addAndMakeVisible(editBtn);
      editBtn.setButtonText("Edit GUI");
      Fanfare::setButtonRole(editBtn, Fanfare::ButtonRole::Standard);
      editBtn.onClick = [this] {
        const auto nt = comp.board.getPedalNativeType(idx);
        if (nt == PedalboardProcessor::NativeFxType::NamAmp) {
          showNamMenu();
          return;
        }
        if (nt == PedalboardProcessor::NativeFxType::DynCabIr) {
          showIrMenu();
          return;
        }
        if (comp.callbacks.onOpenPedalGui)
          comp.callbacks.onOpenPedalGui(idx);
      };

      addAndMakeVisible(mixSlider);
      mixSlider.setSliderStyle(juce::Slider::LinearHorizontal);
      mixSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 42, 18);
      mixSlider.setRange(0.0, 100.0, 1.0);
      mixSlider.setTextValueSuffix("%");
      mixSlider.setTooltip("Wet Mix / Drive / Native FX Amount (Right-click card for MIDI Learn)");
      mixSlider.onValueChange = [this] {
        comp.board.setPedalMix(idx, (float)(mixSlider.getValue() / 100.0));
      };

      addAndMakeVisible(footswitchBtn);
      footswitchBtn.setClickingTogglesState(true);
      footswitchBtn.onClick = [this] {
        comp.board.setPedalEnabled(idx, footswitchBtn.getToggleState());
        sync();
      };

      addMouseListener(this, true);
    }

    void mouseDown(const juce::MouseEvent &e) override {
      if (e.mods.isPopupMenu()) {
        showContextMenu();
        return;
      }
      juce::Component::mouseDown(e);
    }

    void sync() {
      const auto nm = comp.board.getPedalName(idx);
      const bool loaded = nm.isNotEmpty();
      const bool isNative = comp.board.isPedalNative(idx);
      const auto nt = comp.board.getPedalNativeType(idx);
      const bool on = comp.board.isPedalEnabled(idx);
      const bool par = comp.board.isPedalParallel(idx);
      const bool showEdit = loaded && (!isNative ||
                                       nt == PedalboardProcessor::NativeFxType::NamAmp ||
                                       nt == PedalboardProcessor::NativeFxType::DynCabIr);

      // Hide all clutter on empty slots so loaded stompboxes pop off the board!
      modeBtn.setVisible(loaded);
      leftBtn.setVisible(loaded);
      rightBtn.setVisible(loaded);
      clearBtn.setVisible(loaded);
      editBtn.setVisible(showEdit);
      mixSlider.setVisible(loaded);
      footswitchBtn.setVisible(loaded);

      pickBtn.setButtonText(loaded ? nm : "+ Add Pedal");
      Fanfare::setButtonRole(pickBtn, loaded ? Fanfare::ButtonRole::Standard
                                             : Fanfare::ButtonRole::Subtle);
      if (nt == PedalboardProcessor::NativeFxType::NamAmp) {
        editBtn.setButtonText(comp.board.getPedalNamPath(idx).isEmpty() ? "Load NAM..." : "Change NAM...");
        editBtn.setEnabled(true);
      } else if (nt == PedalboardProcessor::NativeFxType::DynCabIr) {
        editBtn.setButtonText("Load IR...");
        editBtn.setEnabled(true);
      } else {
        editBtn.setButtonText("Edit GUI");
        editBtn.setEnabled(loaded && !isNative);
      }
      clearBtn.setEnabled(loaded);
      leftBtn.setEnabled(idx > 0);
      rightBtn.setEnabled(idx + 1 < PedalboardProcessor::kMaxPedals);

      modeBtn.setButtonText(par ? "PAR" : "SER");
      modeBtn.setTooltip(par ? "Parallel wet blend (click for Series)"
                             : "Series in-line (click for Parallel)");
      Fanfare::setButtonRole(modeBtn, par ? Fanfare::ButtonRole::Iem
                                          : Fanfare::ButtonRole::Standard);

      footswitchBtn.setToggleState(on, juce::dontSendNotification);
      footswitchBtn.setButtonText(on ? "ON" : "BYP");
      Fanfare::setButtonRole(footswitchBtn, (loaded && on) ? Fanfare::ButtonRole::Foh
                                                           : Fanfare::ButtonRole::Subtle);

      mixSlider.setValue(comp.board.getPedalMix(idx) * 100.0, juce::dontSendNotification);
      mixSlider.setEnabled(loaded);
      resized();
      repaint();
    }

    static const char *stompCategory(PedalboardProcessor::NativeFxType nt, bool isNative) {
      using NT = PedalboardProcessor::NativeFxType;
      if (!isNative) return "VST3 / AU";
      switch (nt) {
      case NT::NamAmp:         return "NEURAL AMP";
      case NT::TubeDrive:      return "OVERDRIVE";
      case NT::AnalogPhaser:   return "6-STAGE PHASER";
      case NT::JunoChorus:     return "BBD CHORUS";
      case NT::Leslie122:      return "ROTARY CAB";
      case NT::OpticalTremolo: return "OPTICAL TREM";
      case NT::PingPongDelay:  return "TAPE DELAY";
      case NT::LushReverb:     return "HALL REVERB";
      case NT::DynGate:        return "NOISE GATE";
      case NT::DynEq:          return "10-BAND EQ";
      case NT::DynComp:        return "OPTICAL COMP";
      case NT::DynCabIr:       return "CAB / SPACE IR";
      default:                 return "NATIVE DSP";
      }
    }

    static std::pair<juce::Colour, juce::Colour> stompPalette(
        PedalboardProcessor::NativeFxType nt, bool loaded, const Theme &t) {
      using NT = PedalboardProcessor::NativeFxType;
      if (!loaded)
        return {t.isStudio() ? juce::Colour(0xFF101216) : t.sunken,
                t.isStudio() ? juce::Colour(0xFF0C0E11) : t.sunken};
      switch (nt) {
      case NT::NamAmp:         return {juce::Colour(0xFF3A2D1E), juce::Colour(0xFF1E170F)};
      case NT::TubeDrive:      return {juce::Colour(0xFF56251C), juce::Colour(0xFF2B110D)};
      case NT::AnalogPhaser:   return {juce::Colour(0xFF3F2458), juce::Colour(0xFF1F112E)};
      case NT::JunoChorus:     return {juce::Colour(0xFF19464D), juce::Colour(0xFF0E262B)};
      case NT::Leslie122:      return {juce::Colour(0xFF4F3420), juce::Colour(0xFF29190E)};
      case NT::OpticalTremolo: return {juce::Colour(0xFF1C4631), juce::Colour(0xFF0F261A)};
      case NT::PingPongDelay:  return {juce::Colour(0xFF1C375A), juce::Colour(0xFF0F1E33)};
      case NT::LushReverb:     return {juce::Colour(0xFF252C5C), juce::Colour(0xFF131733)};
      case NT::DynGate:
      case NT::DynEq:
      case NT::DynComp:
      case NT::DynCabIr:       return {juce::Colour(0xFF303640), juce::Colour(0xFF1B1F26)};
      default:                 return {juce::Colour(0xFF32363F), juce::Colour(0xFF1D2026)};
      }
    }

    void paint(juce::Graphics &g) override {
      const auto &t = ThemeManager::getInstance().active();
      const auto full = getLocalBounds().toFloat();
      const bool loaded = comp.board.getPedalName(idx).isNotEmpty();
      const bool on = loaded && comp.board.isPedalEnabled(idx);
      const auto nt = comp.board.getPedalNativeType(idx);
      const bool isNative = comp.board.isPedalNative(idx);

      if (!loaded) {
        // Clean recessed velcro bay on the Pedaltrain deck
        const auto bay = full.reduced(2.0f);
        g.setColour(juce::Colour(0xFF0E1014).withAlpha(0.72f));
        g.fillRoundedRectangle(bay, 6.0f);
        juce::Path p;
        p.addRoundedRectangle(bay.reduced(0.5f), 6.0f);
        const float dashes[2] = {4.0f, 4.0f};
        juce::PathStrokeType(1.0f).createDashedStroke(p, p, dashes, 2);
        g.setColour(t.border.withAlpha(0.45f));
        g.strokePath(p, juce::PathStrokeType(1.0f));
        g.setColour(t.textFaint.withAlpha(0.6f));
        g.setFont(BoutiqueLookAndFeel::monoFont(10.0f, true));
        g.drawText("#" + juce::String(idx + 1), 8, 5, 24, 16, juce::Justification::centredLeft);
        return;
      }

      // Boutique stompbox hardware enclosure with side 1/4" jack nuts & 3D drop shadow
      const auto box = full.reduced(3.0f, 1.0f);
      g.setColour(juce::Colours::black.withAlpha(0.55f));
      g.fillRoundedRectangle(box.translated(0.0f, 3.0f), 7.0f);

      // Metallic 1/4" side input/output jack nuts
      const float jy = box.getCentreY() - 6.0f;
      g.setColour(juce::Colour(0xFF8B93A1));
      g.fillRoundedRectangle(0.0f, jy, 4.0f, 12.0f, 1.5f);
      g.fillRoundedRectangle(full.getRight() - 4.0f, jy, 4.0f, 12.0f, 1.5f);

      auto [topC, botC] = stompPalette(nt, true, t);
      g.setGradientFill(juce::ColourGradient(topC, 0.0f, box.getY(), botC, 0.0f, box.getBottom(), false));
      g.fillRoundedRectangle(box, 7.0f);

      // Top metallic sheen + inner bevel
      g.setColour(juce::Colours::white.withAlpha(0.11f));
      g.drawRoundedRectangle(box.reduced(1.2f), 6.0f, 1.0f);

      const bool isLearningThis =
          (comp.board.getLearnIndex() == idx &&
           (comp.board.getLearnKind() == PedalboardProcessor::LearnPedalBypass ||
            comp.board.getLearnKind() == PedalboardProcessor::LearnPedalMix));
      g.setColour(isLearningThis ? t.accent
                                 : (on ? t.accent.withAlpha(0.85f) : t.borderStrong));
      g.drawRoundedRectangle(box.reduced(0.5f), 7.0f, (on || isLearningThis) ? 1.6f : 1.0f);

      // 4 Tiny corner enclosure screws
      auto screw = [&](float sx, float sy) {
        g.setColour(juce::Colours::black.withAlpha(0.55f));
        g.fillEllipse(sx - 2.3f, sy - 2.3f, 4.6f, 4.6f);
        g.setColour(juce::Colour(0xFF6A7280));
        g.fillEllipse(sx - 1.5f, sy - 1.5f, 3.0f, 3.0f);
      };
      screw(box.getX() + 6.0f, box.getY() + 6.0f);
      screw(box.getRight() - 6.0f, box.getY() + 6.0f);
      screw(box.getX() + 6.0f, box.getBottom() - 6.0f);
      screw(box.getRight() - 6.0f, box.getBottom() - 6.0f);

      // Pedal slot number badge
      g.setColour(t.textDim);
      g.setFont(BoutiqueLookAndFeel::monoFont(9.5f, true));
      g.drawText("#" + juce::String(idx + 1), (int)box.getX() + 10, (int)box.getY() + 4,
                 22, 16, juce::Justification::centredLeft);

      // Bright jeweled LED with radial glow halo
      const float ledX = box.getCentreX() - 4.0f;
      const float ledY = box.getY() + 7.0f;
      if (on) {
        g.setColour(t.foh.withAlpha(0.32f));
        g.fillEllipse(ledX - 5.0f, ledY - 5.0f, 18.0f, 18.0f);
        g.setColour(t.foh.withAlpha(0.65f));
        g.fillEllipse(ledX - 2.0f, ledY - 2.0f, 12.0f, 12.0f);
      }
      g.setColour(on ? t.foh : juce::Colour(0xFF2B2E35));
      g.fillEllipse(ledX, ledY, 8.0f, 8.0f);
      g.setColour(juce::Colours::white.withAlpha(on ? 0.65f : 0.15f));
      g.fillEllipse(ledX + 1.8f, ledY + 1.5f, 2.5f, 2.5f);

      // Silk-screened category label above fader
      g.setColour(juce::Colours::white.withAlpha(0.45f));
      g.setFont(BoutiqueLookAndFeel::condensedFont(9.5f, 0.14f));
      g.drawText(stompCategory(nt, isNative), (int)box.getX() + 8, mixSlider.getY() - 13,
                 (int)box.getWidth() - 16, 12, juce::Justification::centred, true);

      // Machined chrome 3PDT stomp footswitch ring framing footswitchBtn
      const auto fb = footswitchBtn.getBounds().toFloat().expanded(1.5f);
      g.setColour(juce::Colour(0xFF0C0D10));
      g.fillRoundedRectangle(fb.expanded(1.0f), 6.0f);
      g.setGradientFill(juce::ColourGradient(juce::Colour(0xFF9EA6B5), fb.getX(), fb.getY(),
                                             juce::Colour(0xFF474D59), fb.getX(), fb.getBottom(), false));
      g.drawRoundedRectangle(fb, 5.5f, 1.8f);

      // Assigned MIDI CC badges above footswitch
      const int bCc = comp.board.getPedalBypassCc(idx);
      const int mCc = comp.board.getPedalMixCc(idx);
      if (bCc >= 0 || mCc >= 0) {
        juce::String badge;
        if (bCc >= 0) badge += "FS:" + juce::String(bCc);
        if (mCc >= 0) {
          if (badge.isNotEmpty()) badge += " ";
          badge += "EX:" + juce::String(mCc);
        }
        g.setColour(t.accent.withAlpha(0.92f));
        g.setFont(BoutiqueLookAndFeel::monoFont(9.0f, true));
        g.drawText(badge, (int)box.getX() + 8, footswitchBtn.getY() - 15,
                   (int)box.getWidth() - 16, 12, juce::Justification::centredRight, true);
      }
    }

    void showContextMenu() {
      juce::PopupMenu m;
      const int bCc = comp.board.getPedalBypassCc(idx);
      const int mCc = comp.board.getPedalMixCc(idx);
      m.addSectionHeader("Pedal #" + juce::String(idx + 1) + " MIDI & Options");
      m.addItem(1, bCc >= 0 ? ("MIDI Learn Footswitch (CC " + juce::String(bCc) + ")...")
                            : "MIDI Learn Footswitch (ON/BYP)...");
      if (bCc >= 0) m.addItem(2, "Clear Footswitch CC");
      m.addItem(3, mCc >= 0 ? ("MIDI Learn Mix / Exp (CC " + juce::String(mCc) + ")...")
                            : "MIDI Learn Mix / Exp Pedal...");
      if (mCc >= 0) m.addItem(4, "Clear Mix CC");

      const auto nt = comp.board.getPedalNativeType(idx);
      if (nt == PedalboardProcessor::NativeFxType::PingPongDelay ||
          nt == PedalboardProcessor::NativeFxType::LushReverb) {
        m.addSeparator();
        m.addItem(5, "Trails / Spillover on Bypass", true, comp.board.getPedalTrails(idx));
      }

      juce::Component::SafePointer<PedalboardComponent> safeComp(&comp);
      const int pIdx = idx;
      m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
                      [safeComp, pIdx](int res) {
                        if (safeComp == nullptr || res == 0) return;
                        if (res == 1)
                          safeComp->board.startMidiLearn(PedalboardProcessor::LearnPedalBypass, pIdx);
                        else if (res == 2)
                          safeComp->board.setPedalBypassCc(pIdx, -1);
                        else if (res == 3)
                          safeComp->board.startMidiLearn(PedalboardProcessor::LearnPedalMix, pIdx);
                        else if (res == 4)
                          safeComp->board.setPedalMixCc(pIdx, -1);
                        else if (res == 5)
                          safeComp->board.setPedalTrails(pIdx, !safeComp->board.getPedalTrails(pIdx));
                        safeComp->refreshAll();
                      });
    }

    void showNamMenu() {
      juce::PopupMenu m;
      m.addItem(1, "Browse TONE3000 Amps...");
      m.addItem(2, "Browse Local .nam File...");
      const auto locals = Tone3000Browser::listLocalNams();
      if (!locals.empty()) {
        m.addSeparator();
        m.addSectionHeader("Downloaded NAM Captures");
        for (size_t i = 0; i < locals.size(); ++i)
          m.addItem(100 + (int)i, locals[i].getFileNameWithoutExtension());
      }
      juce::Component::SafePointer<PedalboardComponent> safeComp(&comp);
      const int pIdx = idx;
      m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&editBtn),
                      [safeComp, pIdx, locals](int res) {
                        if (safeComp == nullptr || res == 0) return;
                        if (res == 1) {
                          safeComp->openTone3000Overlay(Tone3000Browser::FilterMode::NamOnly, pIdx);
                        } else if (res == 2) {
                          auto chooser = std::make_shared<juce::FileChooser>(
                              "Select Neural Amp Modeler (.nam)", Tone3000Browser::getNamDirectory(), "*.nam");
                          chooser->launchAsync(
                              juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safeComp, chooser, pIdx](const juce::FileChooser &fc) {
                                if (safeComp == nullptr) return;
                                const auto f = fc.getResult();
                                if (f.existsAsFile()) {
                                  juce::String err;
                                  if (!safeComp->board.setPedalNamPath(pIdx, f.getFullPathName(), &err) &&
                                      err.isNotEmpty()) {
                                    juce::AlertWindow::showMessageBoxAsync(
                                        juce::MessageBoxIconType::WarningIcon, "NAM Load Failed", err);
                                  }
                                  safeComp->refreshAll();
                                }
                              });
                        } else if (res >= 100 && (size_t)(res - 100) < locals.size()) {
                          juce::String err;
                          safeComp->board.setPedalNamPath(pIdx, locals[(size_t)(res - 100)].getFullPathName(), &err);
                          safeComp->refreshAll();
                        }
                      });
    }

    void showIrMenu() {
      juce::PopupMenu m;
      m.addItem(1, "Browse TONE3000 Cab IRs...");
      m.addItem(2, "Browse Local .wav IR...");
      m.addSeparator();
      m.addSectionHeader("Built-In Spaces & Cabs");
      const auto *builtins = FanfareDSP::ConvolutionReverb::getBuiltinPresets();
      const auto curIr = comp.board.getPedalIrPath(idx);
      for (int i = 0; i < FanfareDSP::ConvolutionReverb::kNumBuiltinPresets; ++i) {
        m.addItem(10 + i, builtins[i].menuLabel, true, curIr == builtins[i].id);
      }
      const auto locals = Tone3000Browser::listLocalIrs();
      if (!locals.empty()) {
        m.addSeparator();
        m.addSectionHeader("Downloaded .wav IRs");
        for (size_t i = 0; i < locals.size(); ++i) {
          m.addItem(100 + (int)i, locals[i].getFileNameWithoutExtension(),
                    true, curIr == locals[i].getFullPathName());
        }
      }
      juce::Component::SafePointer<PedalboardComponent> safeComp(&comp);
      const int pIdx = idx;
      m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&editBtn),
                      [safeComp, pIdx, builtins, locals](int res) {
                        if (safeComp == nullptr || res == 0) return;
                        if (res == 1) {
                          safeComp->openTone3000Overlay(Tone3000Browser::FilterMode::IrOnly, pIdx);
                        } else if (res == 2) {
                          auto chooser = std::make_shared<juce::FileChooser>(
                              "Select Cab Impulse Response (.wav)", Tone3000Browser::getIrDirectory(), "*.wav");
                          chooser->launchAsync(
                              juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safeComp, chooser, pIdx](const juce::FileChooser &fc) {
                                if (safeComp == nullptr) return;
                                const auto f = fc.getResult();
                                if (f.existsAsFile()) {
                                  safeComp->board.setPedalIrPath(pIdx, f.getFullPathName());
                                  safeComp->refreshAll();
                                }
                              });
                        } else if (res >= 10 && res < 10 + FanfareDSP::ConvolutionReverb::kNumBuiltinPresets) {
                          safeComp->board.setPedalIrPath(pIdx, builtins[res - 10].id);
                          safeComp->refreshAll();
                        } else if (res >= 100 && (size_t)(res - 100) < locals.size()) {
                          safeComp->board.setPedalIrPath(pIdx, locals[(size_t)(res - 100)].getFullPathName());
                          safeComp->refreshAll();
                        }
                      });
    }

    void resized() override {
      const bool loaded = comp.board.getPedalName(idx).isNotEmpty();
      if (!loaded) {
        pickBtn.setBounds(getLocalBounds().withSizeKeepingCentre(
            juce::jmin(116, getWidth() - 20), 30));
        return;
      }
      auto a = getLocalBounds().reduced(10, 6);
      auto top = a.removeFromTop(20);
      top.removeFromLeft(24); // #N
      clearBtn.setBounds(top.removeFromRight(18));
      top.removeFromRight(2);
      rightBtn.setBounds(top.removeFromRight(18));
      leftBtn.setBounds(top.removeFromRight(18));
      top.removeFromRight(3);
      modeBtn.setBounds(top.removeFromRight(32));

      a.removeFromTop(6);
      pickBtn.setBounds(a.removeFromTop(28));
      a.removeFromTop(4);
      if (editBtn.isVisible()) {
        editBtn.setBounds(a.removeFromTop(22));
        a.removeFromTop(4);
      }

      auto footRow = a.removeFromBottom(28);
      footswitchBtn.setBounds(footRow.withSizeKeepingCentre(juce::jmin(72, footRow.getWidth()), 24));
      a.removeFromBottom(4);
      mixSlider.setBounds(a.withSizeKeepingCentre(a.getWidth(), juce::jmin(28, a.getHeight())));
    }

  private:
    PedalboardComponent &comp;
    int idx = 0;
    juce::TextButton modeBtn, leftBtn, rightBtn, clearBtn, pickBtn, editBtn, footswitchBtn;
    juce::Slider mixSlider;
  };

  class LibraryOverlay : public juce::Component {
  public:
    LibraryOverlay(PedalboardComponent &ownerComp) : comp(ownerComp) {
      setWantsKeyboardFocus(true);

      titleLbl.setText("PEDALBOARD LIBRARY", juce::dontSendNotification);
      titleLbl.setFont(BoutiqueLookAndFeel::condensedFont(14.0f, 0.08f));
      addAndMakeVisible(titleLbl);

      closeBtn.setButtonText("X");
      Fanfare::setButtonRole(closeBtn, Fanfare::ButtonRole::Subtle);
      closeBtn.onClick = [this] { comp.closeLibraryOverlay(); };
      addAndMakeVisible(closeBtn);

      newFolderBtn.setButtonText("+ Folder");
      Fanfare::setButtonRole(newFolderBtn, Fanfare::ButtonRole::Standard);
      newFolderBtn.onClick = [this] { promptNewFolder(); };
      addAndMakeVisible(newFolderBtn);

      delFolderBtn.setButtonText("Del Folder");
      Fanfare::setButtonRole(delFolderBtn, Fanfare::ButtonRole::Danger);
      delFolderBtn.onClick = [this] { promptDeleteFolder(); };
      addAndMakeVisible(delFolderBtn);

      loadBtn.setButtonText("Load");
      Fanfare::setButtonRole(loadBtn, Fanfare::ButtonRole::Primary);
      loadBtn.onClick = [this] { loadSelectedPreset(); };
      addAndMakeVisible(loadBtn);

      saveHereBtn.setButtonText("Save Here...");
      Fanfare::setButtonRole(saveHereBtn, Fanfare::ButtonRole::Foh);
      saveHereBtn.onClick = [this] {
        const auto folder = currentSaveFolder();
        comp.promptSavePreset(folder, [this] { refreshAll(); });
      };
      addAndMakeVisible(saveHereBtn);

      renameBtn.setButtonText("Rename...");
      Fanfare::setButtonRole(renameBtn, Fanfare::ButtonRole::Standard);
      renameBtn.onClick = [this] { promptRenameSelected(); };
      addAndMakeVisible(renameBtn);

      deleteBtn.setButtonText("Delete");
      Fanfare::setButtonRole(deleteBtn, Fanfare::ButtonRole::Danger);
      deleteBtn.onClick = [this] { promptDeleteSelected(); };
      addAndMakeVisible(deleteBtn);

      folderList.setModel(&folderModel);
      folderList.setRowHeight(24);
      addAndMakeVisible(folderList);

      presetList.setModel(&presetModel);
      presetList.setRowHeight(38);
      addAndMakeVisible(presetList);

      refreshAll();
    }

    void refreshAll() {
      folders.clear();
      folders.add("All Setups");
      folders.add("(Root)");
      for (const auto &f : PedalboardProcessor::listFolders())
        folders.add(f);

      if (selectedFolderRow < 0 || selectedFolderRow >= folders.size())
        selectedFolderRow = 0;

      folderList.updateContent();
      folderList.selectRow(selectedFolderRow, true, true);
      refreshPresets();
      updateButtonStates();
    }

    void refreshPresets() {
      juce::String filter;
      if (selectedFolderRow == 0)
        filter = "__ALL__";
      else if (selectedFolderRow == 1)
        filter = "";
      else if (selectedFolderRow >= 2 && selectedFolderRow < folders.size())
        filter = folders[selectedFolderRow];

      auto files = PedalboardProcessor::listPresetFiles(filter);
      items.clear();
      const auto rootDir = PedalboardProcessor::getPresetsDirectory();
      for (const auto &f : files) {
        PresetItem pi;
        pi.file = f;
        pi.name = f.getFileNameWithoutExtension();
        auto parent = f.getParentDirectory();
        if (parent != rootDir)
          pi.folder = parent.getFileName();
        pi.summary = PedalboardProcessor::describePresetFile(f);
        items.push_back(std::move(pi));
      }
      presetList.updateContent();
      if (!items.empty())
        presetList.selectRow(juce::jlimit(0, (int)items.size() - 1, presetList.getSelectedRow()), true, true);
      updateButtonStates();
    }

    void paint(juce::Graphics &g) override {
      g.fillAll(juce::Colours::black.withAlpha(0.58f));
      const auto &t = ThemeManager::getInstance().active();
      const auto box = cardBounds().toFloat();
      juce::DropShadow(juce::Colours::black.withAlpha(0.75f), 24, {0, 6})
          .drawForRectangle(g, cardBounds());
      g.setColour(t.isStudio() ? juce::Colour(0xFF1B1D22) : t.panel);
      g.fillRoundedRectangle(box, 8.0f);
      g.setColour(t.borderStrong);
      g.drawRoundedRectangle(box.reduced(0.5f), 8.0f, 1.2f);
    }

    void resized() override {
      auto area = cardBounds().reduced(12, 10);
      auto hdr = area.removeFromTop(28);
      titleLbl.setBounds(hdr.removeFromLeft(240));
      closeBtn.setBounds(hdr.removeFromRight(28).reduced(0, 2));
      area.removeFromTop(8);

      auto footer = area.removeFromBottom(28);
      area.removeFromBottom(8);

      auto leftCol = area.removeFromLeft(185);
      area.removeFromLeft(10);

      auto folderBtns = leftCol.removeFromBottom(26);
      leftCol.removeFromBottom(6);
      newFolderBtn.setBounds(folderBtns.removeFromLeft(88));
      folderBtns.removeFromLeft(6);
      delFolderBtn.setBounds(folderBtns);
      folderList.setBounds(leftCol);

      presetList.setBounds(area);

      loadBtn.setBounds(footer.removeFromLeft(78));
      footer.removeFromLeft(6);
      saveHereBtn.setBounds(footer.removeFromLeft(100));
      footer.removeFromLeft(6);
      renameBtn.setBounds(footer.removeFromLeft(86));
      footer.removeFromLeft(6);
      deleteBtn.setBounds(footer.removeFromLeft(78));
    }

    bool keyPressed(const juce::KeyPress &key) override {
      if (key == juce::KeyPress::escapeKey) {
        comp.closeLibraryOverlay();
        return true;
      }
      if (key == juce::KeyPress::returnKey) {
        loadSelectedPreset();
        return true;
      }
      return false;
    }

  private:
    struct PresetItem {
      juce::File file;
      juce::String name;
      juce::String folder;
      juce::String summary;
    };

    juce::Rectangle<int> cardBounds() const {
      const int w = juce::jmin(760, juce::jmax(520, getWidth() - 64));
      const int h = juce::jmin(430, juce::jmax(320, getHeight() - 56));
      return getLocalBounds().withSizeKeepingCentre(w, h);
    }

    juce::String currentSaveFolder() const {
      return (selectedFolderRow >= 2 && selectedFolderRow < folders.size())
                 ? folders[selectedFolderRow]
                 : juce::String();
    }

    void updateButtonStates() {
      const bool hasPreset = presetList.getSelectedRow() >= 0 &&
                             presetList.getSelectedRow() < (int)items.size();
      loadBtn.setEnabled(hasPreset);
      renameBtn.setEnabled(hasPreset);
      deleteBtn.setEnabled(hasPreset);
      delFolderBtn.setEnabled(selectedFolderRow >= 2 && selectedFolderRow < folders.size());
    }

    void loadSelectedPreset() {
      const int row = presetList.getSelectedRow();
      if (row < 0 || row >= (int)items.size())
        return;
      const auto file = items[(size_t)row].file;
      const auto parsed = juce::JSON::parse(file);
      if (parsed.isObject() && comp.callbacks.onApplyBoardState) {
        juce::Component::SafePointer<PedalboardComponent> safeComp(&comp);
        comp.callbacks.onApplyBoardState(parsed, [safeComp] {
          if (safeComp != nullptr) {
            safeComp->refreshPresetCombo();
            safeComp->refreshAll();
            safeComp->closeLibraryOverlay();
          }
        });
      }
    }

    void promptNewFolder() {
      juce::Component::SafePointer<LibraryOverlay> safe(this);
      auto *w = new juce::AlertWindow("New Pedalboard Folder", "Folder name:",
                                      juce::MessageBoxIconType::NoIcon, this);
      w->addTextEditor("name", "");
      w->addButton("Create", 1, juce::KeyPress(juce::KeyPress::returnKey));
      w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
      w->enterModalState(true, juce::ModalCallbackFunction::create([safe, w](int result) {
        std::unique_ptr<juce::AlertWindow> guard(w);
        if (safe == nullptr || result != 1)
          return;
        const auto name = w->getTextEditorContents("name").trim();
        if (name.isNotEmpty() && PedalboardProcessor::createFolder(name)) {
          safe->refreshAll();
          const int idx = safe->folders.indexOf(juce::File::createLegalFileName(name).trim());
          if (idx >= 0) {
            safe->selectedFolderRow = idx;
            safe->folderList.selectRow(idx, true, true);
            safe->refreshPresets();
          }
          safe->comp.refreshPresetCombo();
        }
      }));
    }

    void promptDeleteFolder() {
      if (selectedFolderRow < 2 || selectedFolderRow >= folders.size())
        return;
      const auto folderName = folders[selectedFolderRow];
      juce::Component::SafePointer<LibraryOverlay> safe(this);
      juce::AlertWindow::showOkCancelBox(
          juce::MessageBoxIconType::WarningIcon, "Delete Folder",
          "Delete folder \"" + folderName + "\" and all pedal setups inside it?",
          "Delete", "Cancel", this,
          juce::ModalCallbackFunction::create([safe, folderName](int result) {
            if (safe == nullptr || result == 0)
              return;
            if (PedalboardProcessor::deleteFolder(folderName)) {
              safe->selectedFolderRow = 0;
              safe->refreshAll();
              safe->comp.refreshPresetCombo();
            }
          }));
    }

    void promptRenameSelected() {
      const int row = presetList.getSelectedRow();
      if (row < 0 || row >= (int)items.size())
        return;
      const auto file = items[(size_t)row].file;
      juce::Component::SafePointer<LibraryOverlay> safe(this);
      auto *w = new juce::AlertWindow("Rename Pedalboard Setup", "New name:",
                                      juce::MessageBoxIconType::NoIcon, this);
      w->addTextEditor("name", items[(size_t)row].name);
      w->addButton("Rename", 1, juce::KeyPress(juce::KeyPress::returnKey));
      w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
      w->enterModalState(true, juce::ModalCallbackFunction::create([safe, w, file](int result) {
        std::unique_ptr<juce::AlertWindow> guard(w);
        if (safe == nullptr || result != 1)
          return;
        const auto clean = juce::File::createLegalFileName(w->getTextEditorContents("name").trim()).trim();
        if (clean.isNotEmpty()) {
          auto dest = file.getSiblingFile(clean + ".json");
          if (dest != file && file.moveFileTo(dest)) {
            safe->refreshPresets();
            safe->comp.refreshPresetCombo();
          }
        }
      }));
    }

    void promptDeleteSelected() {
      const int row = presetList.getSelectedRow();
      if (row < 0 || row >= (int)items.size())
        return;
      const auto item = items[(size_t)row];
      juce::Component::SafePointer<LibraryOverlay> safe(this);
      juce::AlertWindow::showOkCancelBox(
          juce::MessageBoxIconType::WarningIcon, "Delete Pedalboard Setup",
          "Delete \"" + item.name + "\"?",
          "Delete", "Cancel", this,
          juce::ModalCallbackFunction::create([safe, item](int result) {
            if (safe == nullptr || result == 0)
              return;
            if (item.file.deleteFile()) {
              safe->refreshPresets();
              safe->comp.refreshPresetCombo();
            }
          }));
    }

    class FolderModel : public juce::ListBoxModel {
    public:
      FolderModel(LibraryOverlay &o) : owner(o) {}
      int getNumRows() override { return owner.folders.size(); }
      void paintListBoxItem(int row, juce::Graphics &g, int w, int h, bool selected) override {
        const auto &t = ThemeManager::getInstance().active();
        if (selected)
          g.fillAll(t.foh.withAlpha(0.24f));
        else if (row % 2 == 1)
          g.fillAll(t.panelAlt.withAlpha(0.35f));
        g.setColour(selected ? t.text : t.textDim);
        g.setFont(BoutiqueLookAndFeel::uiFont(12.5f, row < 2));
        g.drawText(owner.folders[row], 8, 0, w - 12, h, juce::Justification::centredLeft, true);
      }
      void selectedRowsChanged(int lastRowSelected) override {
        if (lastRowSelected >= 0 && lastRowSelected < owner.folders.size() &&
            lastRowSelected != owner.selectedFolderRow) {
          owner.selectedFolderRow = lastRowSelected;
          owner.refreshPresets();
        }
      }
    private:
      LibraryOverlay &owner;
    };

    class PresetModel : public juce::ListBoxModel {
    public:
      PresetModel(LibraryOverlay &o) : owner(o) {}
      int getNumRows() override { return (int)owner.items.size(); }
      void paintListBoxItem(int row, juce::Graphics &g, int w, int h, bool selected) override {
        if (row < 0 || row >= (int)owner.items.size())
          return;
        const auto &t = ThemeManager::getInstance().active();
        const auto &it = owner.items[(size_t)row];
        if (selected)
          g.fillAll(t.foh.withAlpha(0.24f));
        else if (row % 2 == 1)
          g.fillAll(t.panelAlt.withAlpha(0.35f));

        g.setColour(t.text);
        g.setFont(BoutiqueLookAndFeel::uiFont(13.0f, true));
        const juce::String title = it.folder.isNotEmpty() ? ("[" + it.folder + "] " + it.name) : it.name;
        g.drawText(title, 8, 3, w - 16, 17, juce::Justification::centredLeft, true);

        g.setColour(t.textDim);
        g.setFont(BoutiqueLookAndFeel::monoFont(10.5f, false));
        g.drawText(it.summary, 8, 20, w - 16, 14, juce::Justification::centredLeft, true);
      }
      void selectedRowsChanged(int) override { owner.updateButtonStates(); }
      void listBoxItemDoubleClicked(int, const juce::MouseEvent &) override {
        owner.loadSelectedPreset();
      }
    private:
      LibraryOverlay &owner;
    };

    PedalboardComponent &comp;
    juce::Label titleLbl;
    juce::TextButton closeBtn, newFolderBtn, delFolderBtn, loadBtn, saveHereBtn, renameBtn, deleteBtn;
    juce::ListBox folderList{"Folders"}, presetList{"Setups"};
    FolderModel folderModel{*this};
    PresetModel presetModel{*this};
    juce::StringArray folders;
    std::vector<PresetItem> items;
    int selectedFolderRow = 0;
  };

  void openLibraryOverlay() {
    if (libraryOverlay == nullptr) {
      libraryOverlay = std::make_unique<LibraryOverlay>(*this);
      addAndMakeVisible(libraryOverlay.get());
    }
    libraryOverlay->setBounds(getLocalBounds());
    libraryOverlay->refreshAll();
    libraryOverlay->toFront(true);
  }

  void closeLibraryOverlay() {
    libraryOverlay.reset();
    grabKeyboardFocus();
  }

  void refreshPresetCombo() {
    presetCombo.clear(juce::dontSendNotification);
    presetFiles = PedalboardProcessor::listPresetFiles("__ALL__");
    const auto rootDir = PedalboardProcessor::getPresetsDirectory();
    int id = 1;
    for (const auto &f : presetFiles) {
      auto parent = f.getParentDirectory();
      const auto label = (parent != rootDir)
                             ? (parent.getFileName() + " / " + f.getFileNameWithoutExtension())
                             : f.getFileNameWithoutExtension();
      presetCombo.addItem(label, id++);
    }
    presetCombo.setText(board.getCurrentPresetName(), juce::dontSendNotification);
  }

  void promptSavePreset(const juce::String &defaultFolder = {},
                        std::function<void()> onSaved = {}) {
    juce::Component::SafePointer<PedalboardComponent> safe(this);
    auto *w = new juce::AlertWindow("Save Pedalboard Preset", "Choose name and optional folder:",
                                    juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor("name", board.getCurrentPresetName(), "Preset Name:");
    juce::StringArray folderOpts;
    folderOpts.add("(Root)");
    for (const auto &f : PedalboardProcessor::listFolders())
      folderOpts.add(f);
    w->addComboBox("folder", folderOpts, "Folder:");
    if (auto *cb = w->getComboBoxComponent("folder")) {
      const int idx = defaultFolder.isNotEmpty() ? folderOpts.indexOf(defaultFolder) : 0;
      cb->setSelectedItemIndex(idx >= 0 ? idx : 0, juce::dontSendNotification);
    }
    w->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true,
                       juce::ModalCallbackFunction::create([safe, w, onSaved](int result) {
                         std::unique_ptr<juce::AlertWindow> guard(w);
                         if (safe == nullptr || result != 1)
                           return;
                         const auto name = w->getTextEditorContents("name").trim();
                         juce::String folder;
                         if (auto *cb = w->getComboBoxComponent("folder")) {
                           if (cb->getSelectedItemIndex() > 0)
                             folder = cb->getText();
                         }
                         if (name.isNotEmpty()) {
                           safe->board.savePresetToFile(name, folder);
                           safe->refreshPresetCombo();
                           if (onSaved)
                             onSaved();
                         }
                       }));
  }

  void timerCallback() override {
    const uint32_t curSync = board.getUiSyncCounter();
    if (curSync != lastUiSync) {
      lastUiSync = curSync;
      refreshAll();
    }
    const int delta = board.consumePendingPresetDelta();
    if (delta != 0 && !presetFiles.empty()) {
      const int curIdx = presetCombo.getSelectedItemIndex();
      int nextIdx = (curIdx < 0) ? 0 : (curIdx + delta);
      if (nextIdx < 0) nextIdx = (int)presetFiles.size() - 1;
      if (nextIdx >= (int)presetFiles.size()) nextIdx = 0;
      presetCombo.setSelectedItemIndex(nextIdx, juce::sendNotificationSync);
    }
    if (!meterBounds.isEmpty())
      repaint(meterBounds);
    if (board.isTunerActive() && !tunerBarBounds.isEmpty())
      repaint(tunerBarBounds);
  }

  void paintTunerStrip(juce::Graphics &g, juce::Rectangle<int> box, const Theme &t) const {
    const auto bf = box.toFloat();
    g.setColour(juce::Colour(0xFF101217));
    g.fillRoundedRectangle(bf, 5.0f);
    g.setColour(t.border);
    g.drawRoundedRectangle(bf, 5.0f, 1.0f);

    const float hz = board.getTunerFreqHz();
    const float conf = board.getTunerConfidence();
    const bool valid = (hz > 40.0f && conf > 0.25f);

    static constexpr const char *kNoteNames[12] = {
        "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    juce::String noteStr = "--";
    float cents = 0.0f;
    if (valid) {
      const double midiFloat = 69.0 + 12.0 * std::log2((double)hz / 440.0);
      const int midiNote = (int)std::round(midiFloat);
      cents = (float)((midiFloat - (double)midiNote) * 100.0);
      const int pitchClass = ((midiNote % 12) + 12) % 12;
      const int oct = (midiNote / 12) - 1;
      noteStr = juce::String(kNoteNames[pitchClass]) + juce::String(oct);
    }

    const bool inTune = valid && std::abs(cents) <= 3.0f;
    g.setColour(inTune ? juce::Colour(0xFF47E08B) : (valid ? t.text : t.textDim));
    g.setFont(BoutiqueLookAndFeel::condensedFont(20.0f, 0.04f));
    g.drawText(noteStr, box.getX() + 12, box.getY(), 54, box.getHeight(),
               juce::Justification::centredLeft);

    g.setColour(t.textDim);
    g.setFont(BoutiqueLookAndFeel::monoFont(11.0f, false));
    g.drawText(valid ? (juce::String(hz, 1) + " Hz") : "Play a string...",
               box.getX() + 68, box.getY(), 112, box.getHeight(),
               juce::Justification::centredLeft);

    // Horizontal cent gauge in middle
    auto gauge = box.withTrimmedLeft(185).withTrimmedRight(140).reduced(0, 10);
    if (gauge.getWidth() > 40) {
      const float cx = (float)gauge.getCentreX();
      g.setColour(juce::Colour(0xFF1E222B));
      g.fillRoundedRectangle(gauge.toFloat(), 4.0f);
      // Center tick
      g.setColour(inTune ? juce::Colour(0xFF47E08B) : t.hairline);
      g.drawVerticalLine((int)cx, (float)gauge.getY() - 2.0f, (float)gauge.getBottom() + 2.0f);

      if (valid) {
        const float norm = juce::jlimit(-1.0f, 1.0f, cents / 50.0f);
        const float needleX = cx + norm * ((float)gauge.getWidth() * 0.48f);
        g.setColour(inTune ? juce::Colour(0xFF47E08B) : t.accent);
        g.fillRoundedRectangle(needleX - 5.0f, (float)gauge.getY() + 1.0f,
                               10.0f, (float)gauge.getHeight() - 2.0f, 3.0f);
      }
    }

    // Cents readout on right (before MUTE button)
    if (valid) {
      g.setColour(inTune ? juce::Colour(0xFF47E08B) : t.textDim);
      g.setFont(BoutiqueLookAndFeel::monoFont(11.0f, true));
      const juce::String cTxt = (cents >= 0.0f ? "+" : "") + juce::String((int)std::round(cents)) + " ct";
      g.drawText(cTxt, box.getRight() - 134, box.getY(), 54, box.getHeight(),
                 juce::Justification::centredRight);
    }
  }

  void showSceneMenu(int s) {
    static constexpr const char *kLetters[4] = {"A", "B", "C", "D"};
    juce::PopupMenu m;
    m.addSectionHeader("Scene " + juce::String(kLetters[s]));
    m.addItem(1, "Save Current Pedals to Scene " + juce::String(kLetters[s]));
    if (board.isScenePopulated(s))
      m.addItem(2, "Recall Scene " + juce::String(kLetters[s]));
    m.addSeparator();
    const int cc = board.getSceneCc(s);
    m.addItem(3, cc >= 0 ? ("MIDI Learn Scene CC (CC " + juce::String(cc) + ")...")
                         : "MIDI Learn Scene CC...");
    if (cc >= 0) m.addItem(4, "Clear Scene CC");

    juce::Component::SafePointer<PedalboardComponent> safe(this);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&sceneBtns[(size_t)s]),
                    [safe, s](int res) {
                      if (safe == nullptr || res == 0) return;
                      if (res == 1) safe->board.saveScene(s);
                      else if (res == 2) safe->board.recallScene(s);
                      else if (res == 3) safe->board.startMidiLearn(PedalboardProcessor::LearnScene, s);
                      else if (res == 4) safe->board.setSceneCc(s, -1);
                      safe->refreshAll();
                    });
  }

  void showMidiMenu() {
    juce::PopupMenu m;
    const bool learning = (board.getLearnKind() != PedalboardProcessor::LearnNone);
    if (learning) {
      m.addItem(10, "Cancel Active MIDI Learn");
      m.addSeparator();
    }
    const int tCc = board.getTunerCc();
    const int pCc = board.getPrevPresetCc();
    const int nCc = board.getNextPresetCc();
    m.addItem(1, tCc >= 0 ? ("Learn Tuner Toggle CC (CC " + juce::String(tCc) + ")...")
                          : "Learn Tuner Toggle CC...");
    m.addItem(2, pCc >= 0 ? ("Learn Prev Preset CC (CC " + juce::String(pCc) + ")...")
                          : "Learn Prev Preset CC...");
    m.addItem(3, nCc >= 0 ? ("Learn Next Preset CC (CC " + juce::String(nCc) + ")...")
                          : "Learn Next Preset CC...");
    m.addSeparator();
    m.addItem(4, "Soft Takeover (Expression Pedals)", true, board.isSoftTakeover());
    m.addSeparator();
    m.addItem(5, "Clear All Pedalboard MIDI CCs");

    juce::Component::SafePointer<PedalboardComponent> safe(this);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&midiBtn),
                    [safe](int res) {
                      if (safe == nullptr || res == 0) return;
                      if (res == 1) safe->board.startMidiLearn(PedalboardProcessor::LearnTuner);
                      else if (res == 2) safe->board.startMidiLearn(PedalboardProcessor::LearnPrevPreset);
                      else if (res == 3) safe->board.startMidiLearn(PedalboardProcessor::LearnNextPreset);
                      else if (res == 4) safe->board.setSoftTakeover(!safe->board.isSoftTakeover());
                      else if (res == 5) safe->board.clearAllMidiMappings();
                      else if (res == 10) safe->board.cancelMidiLearn();
                      safe->refreshAll();
                    });
  }

  void openTone3000Overlay(Tone3000Browser::FilterMode mode, int targetPedalIdx) {
    juce::Component::SafePointer<PedalboardComponent> safe(this);
    tone3000Overlay = std::make_unique<Tone3000Browser>(
        mode,
        [safe, targetPedalIdx](juce::File file, bool isIr) {
          if (safe == nullptr) return;
          int idx = targetPedalIdx;
          if (idx < 0) {
            for (int i = 0; i < PedalboardProcessor::kMaxPedals; ++i) {
              const auto nt = safe->board.getPedalNativeType(i);
              if ((isIr && nt == PedalboardProcessor::NativeFxType::DynCabIr) ||
                  (!isIr && nt == PedalboardProcessor::NativeFxType::NamAmp)) {
                idx = i;
                break;
              }
            }
            if (idx < 0) {
              for (int i = 0; i < PedalboardProcessor::kMaxPedals; ++i) {
                if (safe->board.getPedalName(i).isEmpty()) {
                  idx = i;
                  break;
                }
              }
            }
          }
          if (idx >= 0) {
            if (safe->board.getPedalNativeType(idx) !=
                (isIr ? PedalboardProcessor::NativeFxType::DynCabIr
                      : PedalboardProcessor::NativeFxType::NamAmp)) {
              if (auto *oldP = safe->board.getPedalPlugin(idx)) {
                if (safe->callbacks.onBeforeDestroyPlugin)
                  safe->callbacks.onBeforeDestroyPlugin(oldP);
              }
              auto old = safe->board.setPedalNativeFx(
                  idx, isIr ? PedalboardProcessor::NativeFxType::DynCabIr
                            : PedalboardProcessor::NativeFxType::NamAmp);
              if (old) {
                FanfareLog::safeExecutePluginCall([&]() {
                  old->releaseResources();
                  old.reset();
                }, "Tone3000 setPedalNativeFx");
              }
            }
            if (isIr)
              safe->board.setPedalIrPath(idx, file.getFullPathName());
            else {
              juce::String err;
              safe->board.setPedalNamPath(idx, file.getFullPathName(), &err);
            }
          }
          safe->closeTone3000Overlay();
          safe->refreshAll();
        },
        [safe] {
          if (safe != nullptr)
            safe->closeTone3000Overlay();
        });
    addAndMakeVisible(tone3000Overlay.get());
    tone3000Overlay->setBounds(getLocalBounds());
    tone3000Overlay->toFront(true);
  }

  void closeTone3000Overlay() {
    tone3000Overlay.reset();
    grabKeyboardFocus();
  }

  RackSlot &slotRef;
  int chainIndex = 0;
  PedalboardProcessor &board;
  Callbacks callbacks;

  juce::Label titleLbl;
  juce::TextButton powerBtn{"ON"}, tunerBtn{"TUNER"}, tunerMuteBtn{"MUTE"},
      tone3000Btn{"TONE3000"}, midiBtn{"MIDI"},
      saveBtn{"Save..."}, libraryBtn{"Library..."}, clearBtn{"Clear"}, maxBtn{"Max"}, closeBtn{"X"};
  std::array<juce::TextButton, 4> sceneBtns;
  juce::ComboBox presetCombo;
  std::vector<juce::File> presetFiles;
  std::array<std::unique_ptr<PedalCard>, PedalboardProcessor::kMaxPedals> cards;
  std::unique_ptr<LibraryOverlay> libraryOverlay;
  std::unique_ptr<Tone3000Browser> tone3000Overlay;
  juce::Rectangle<int> meterBounds, learnBannerBounds, tunerBarBounds, deckBounds, lastHostBounds;
  int gridCols = 6, gridRows = 2;
  bool maximized = false;
  uint32_t lastUiSync = 0;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PedalboardComponent)
};

} // namespace Fanfare
