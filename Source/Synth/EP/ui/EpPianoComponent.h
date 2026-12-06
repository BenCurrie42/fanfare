#pragma once

#include <JuceHeader.h>
#include <array>
#include <cctype>
#include <cmath>
#include <functional>
#include <map>
#include <set>

#include "../../../RackSlot.h"
#include "../../../ThemeManager.h"
#include "../../../BoutiqueLookAndFeel.h"
#include "../EpPianoProcessor.h"
#include "../../SynthFaceplatesData.h"
#include "../../SynthMidiLearn.h"

// ============================================================================
// EpPianoComponent — editor overlay for the built-in "HotelBar" E-piano.
// 1970s dim-lit cocktail lounge aesthetic: crinkled black Tolex frame,
// brass pinstripes, clickable vintage diamond brass hotel room-key fob
// toggling ROOM 73 (Rhodes Tine) <-> ROOM 200A (Wurli Reed), live-pulsing
// optical tremolo/vibrato jewel lamp, vintage skirted knobs, and a two-octave
// ivory-and-ebony keyboard whose strike velocity follows mouse height.
// ============================================================================

class EpPianoComponent : public juce::Component, private juce::Timer {
public:
  EpPianoComponent(RackSlot &slot, std::function<void()> onClose, int chainIdx = 0)
      : slotRef(slot), chainIndex(juce::jlimit(0, 2, chainIdx)),
        proc(slot.getEpPiano(chainIndex)), closeCallback(std::move(onClose)),
        roomKeyFob(proc), keyboard(proc),
        learnHelper(
            *this, slotRef, "HotelBar",
            [this](const juce::String &id) { return proc.getCCForParam(id); },
            [this](const juce::String &id, int cc) { proc.setCCForParam(id, cc); },
            [this](const juce::String &msg) {
              const bool active = learnHelper.isLearnMode() ||
                                  (Fanfare::MidiLearnBus::getInstance().isArmed() &&
                                   learnHelper.getArmedParamId().isNotEmpty());
              learnBtn.setToggleState(active, juce::dontSendNotification);
              learnBtn.setButtonText(active ? "MOVE CC..." : "LEARN");
              if (msg.isNotEmpty())
                learnBtn.setTooltip(msg);
            }) {
    setWantsKeyboardFocus(true);

    // ---- Header ----
    titleLbl.setText("HOTELBAR  [S" + juce::String(chainIndex + 1) + "]",
                     juce::dontSendNotification);
    titleLbl.setFont(BoutiqueLookAndFeel::condensedFont(18.0f, 0.08f));
    titleLbl.setColour(juce::Label::textColourId, juce::Colour(0xFFE8C882));
    addAndMakeVisible(titleLbl);

    powerBtn.setButtonText(proc.enabled.load() ? "ON" : "OFF");
    powerBtn.setToggleState(proc.enabled.load(), juce::dontSendNotification);
    powerBtn.setTooltip("Enable or bypass HotelBar on this rack slot");
    powerBtn.onClick = [this] {
      proc.enabled.store(powerBtn.getToggleState());
      powerBtn.setButtonText(powerBtn.getToggleState() ? "ON" : "OFF");
      powerBtn.setColour(juce::TextButton::buttonColourId,
                         powerBtn.getToggleState()
                             ? ThemeManager::get(Theme::Role::ok)
                             : ThemeManager::get(Theme::Role::bypassed));
    };
    powerBtn.setColour(juce::TextButton::buttonColourId,
                       proc.enabled.load() ? ThemeManager::get(Theme::Role::ok)
                                           : ThemeManager::get(Theme::Role::bypassed));
    addAndMakeVisible(powerBtn);

    prevBtn.setButtonText("<");
    prevBtn.setTooltip("Previous preset");
    prevBtn.onClick = [this] { stepPreset(-1); };
    addAndMakeVisible(prevBtn);
    nextBtn.setButtonText(">");
    nextBtn.setTooltip("Next preset");
    nextBtn.onClick = [this] { stepPreset(1); };
    addAndMakeVisible(nextBtn);

    refreshPresetBox();
    presetBox.onChange = [this] {
      const int idx = presetBox.getSelectedId() - 1;
      if (idx >= 0)
        proc.loadPresetAtIndex(idx);
      syncControlsFromProc();
    };
    addAndMakeVisible(presetBox);

    saveBtn.setButtonText("SAVE");
    saveBtn.setTooltip("Save current settings as a user preset");
    saveBtn.onClick = [this] { promptSavePreset(); };
    addAndMakeVisible(saveBtn);

    panicBtn.setButtonText("ALL OFF");
    panicBtn.setTooltip("Silence all held HotelBar notes");
    panicBtn.setColour(juce::TextButton::buttonColourId,
                       ThemeManager::get(Theme::Role::danger).darker(0.35f));
    panicBtn.onClick = [this] { proc.requestPanic(); };
    addAndMakeVisible(panicBtn);

    opacityBtn.setButtonText("100%");
    opacityBtn.setTooltip("Cycle window opacity (100% / 82% / 65%)");
    opacityBtn.onClick = [this] {
      opacityStep = (opacityStep + 1) % 3;
      static constexpr float kAlphas[3] = {1.0f, 0.82f, 0.65f};
      static constexpr const char *kLabels[3] = {"100%", "82%", "65%"};
      setAlpha(kAlphas[opacityStep]);
      opacityBtn.setButtonText(kLabels[opacityStep]);
    };
    addAndMakeVisible(opacityBtn);

    minBtn.setButtonText("_");
    minBtn.setTooltip("Minimize / restore HotelBar editor");
    minBtn.onClick = [this] {
      minimized = !minimized;
      minBtn.setButtonText(minimized ? "+" : "_");
      if (auto *p = getParentComponent())
        updateForHostBounds(p->getLocalBounds());
      else
        resized();
      repaint();
    };
    addAndMakeVisible(minBtn);

    closeBtn.setButtonText("X");
    closeBtn.setTooltip("Close HotelBar editor");
    closeBtn.onClick = [this] {
      if (closeCallback)
        closeCallback();
    };
    addAndMakeVisible(closeBtn);

    // ---- Brass Hotel Room-Key Fob (Mode Toggle: ROOM 73 <-> ROOM 200A) ----
    roomKeyFob.onToggle = [this] {
      const int next = proc.getMode() == EpPianoProcessor::Rhodes
                           ? EpPianoProcessor::Wurli
                           : EpPianoProcessor::Rhodes;
      proc.setMode(next);
      proc.requestPanic(); // different model -> retrigger cleanly
      knobLnf.isWurli = (next == EpPianoProcessor::Wurli);
      repaint();
    };
    addAndMakeVisible(roomKeyFob);

    knobLnf.isWurli = (proc.getMode() == EpPianoProcessor::Wurli);

    // ---- Knobs ----
    struct KnobDef {
      const char *id;
      const char *label;
      float value;
      std::function<void(float)> set;
    };
    const std::array<KnobDef, 14> defs = {{
        {"volume",    "VOLUME",     proc.getVolume(),      [this](float v) { proc.setVolume(v); }},
        {"tone",      "TONE",       proc.getTone(),        [this](float v) { proc.setTone(v); }},
        {"bark",      "BARK",       proc.getBark(),        [this](float v) { proc.setBark(v); }},
        {"drive",     "DRIVE",      proc.getAmpDrive(),    [this](float v) { proc.setAmpDrive(v); }},
        {"decay",     "DECAY",      proc.getDecay(),       [this](float v) { proc.setDecay(v); }},
        {"velCurve",  "VEL CURVE",  proc.getVelCurve(),    [this](float v) { proc.setVelCurve(v); }},
        {"width",     "WIDTH",      proc.getStereoWidth(), [this](float v) { proc.setStereoWidth(v); }},
        {"tremRate",  "TREM RATE",  proc.getTremRate(),    [this](float v) { proc.setTremRate(v); }},
        {"tremDepth", "TREM DEPTH", proc.getTremDepth(),   [this](float v) { proc.setTremDepth(v); }},
        {"phaser",    "PHASER",     proc.getPhaserMix(),   [this](float v) { proc.setPhaserMix(v); }},
        {"chorus",    "CHORUS",     proc.getChorusMix(),   [this](float v) { proc.setChorusMix(v); }},
        {"leslie",    "LESLIE",     proc.getLeslieAmt(),   [this](float v) { proc.setLeslieAmt(v); }},
        {"delay",     "DELAY",      proc.getDelayMix(),    [this](float v) { proc.setDelayMix(v); }},
        {"room",      "ROOM",       proc.getRoomMix(),     [this](float v) { proc.setRoomMix(v); }},
    }};
    for (int i = 0; i < 14; ++i) {
      auto &sl = knobs[(size_t)i];
      sl.setLookAndFeel(&knobLnf);
      sl.setSliderStyle(juce::Slider::RotaryVerticalDrag);
      sl.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
      sl.setRange(0.0, 1.0, 0.001);
      sl.setValue(defs[(size_t)i].value, juce::dontSendNotification);
      sl.onValueChange = [this, i, set = defs[(size_t)i].set] {
        set((float)knobs[(size_t)i].getValue());
      };
      addAndMakeVisible(sl);
      learnHelper.bind(sl, defs[(size_t)i].id, defs[(size_t)i].label);
      auto &lbl = knobLabels[(size_t)i];
      lbl.setText(defs[(size_t)i].label, juce::dontSendNotification);
      lbl.setJustificationType(juce::Justification::centred);
      lbl.setFont(BoutiqueLookAndFeel::monoFont(9.5f, true));
      lbl.setColour(juce::Label::textColourId, juce::Colour(0xFFD6C5A1));
      addAndMakeVisible(lbl);
    }
    learnHelper.bind(roomKeyFob, "mode", "Mode (Room 73 / 200A)");

    learnBtn.setButtonText("LEARN");
    learnBtn.setClickingTogglesState(true);
    learnBtn.setTooltip("MIDI Learn: click LEARN then click any knob (or right-click any knob)");
    Fanfare::setButtonRole(learnBtn, Fanfare::ButtonRole::Standard);
    learnBtn.onClick = [this] {
      learnHelper.setLearnMode(learnBtn.getToggleState());
    };
    addAndMakeVisible(learnBtn);

    addAndMakeVisible(keyboard);
    octDownBtn.setButtonText("OCT -");
    octDownBtn.onClick = [this] { keyboard.shiftOctave(-12); };
    addAndMakeVisible(octDownBtn);
    octUpBtn.setButtonText("OCT +");
    octUpBtn.onClick = [this] { keyboard.shiftOctave(12); };
    addAndMakeVisible(octUpBtn);

    startTimerHz(20);
  }

  ~EpPianoComponent() override {
    stopTimer();
    for (auto &sl : knobs)
      sl.setLookAndFeel(nullptr);
  }

  void updateForHostBounds(juce::Rectangle<int> host) {
    lastHostBounds = host;
    if (minimized) {
      const int w = juce::jmin(800, juce::jmax(480, host.getWidth() - 24));
      const int h = 48;
      setBounds(host.getCentreX() - w / 2, host.getBottom() - h - 28, w, h);
      return;
    }
    const int w = juce::jmin(800, juce::jmax(360, host.getWidth() - 16));
    const int h = juce::jmin(520, juce::jmax(320, host.getHeight() - 16));
    if (overlayDragger.userMoved) {
      setBounds(getX(), getY(), w, h);
      Fanfare::OverlayDragger::clampToParent(*this);
    } else {
      setBounds(host.withSizeKeepingCentre(w, h));
    }
  }

  void mouseDown(const juce::MouseEvent &e) override { overlayDragger.beginDrag(*this, e, 48); }
  void mouseDrag(const juce::MouseEvent &e) override { overlayDragger.continueDrag(*this, e); }
  void mouseUp(const juce::MouseEvent &) override { overlayDragger.endDrag(); }

  void paint(juce::Graphics &g) override {
    const bool isWurli = (proc.getMode() == EpPianoProcessor::Wurli);
    auto b = getLocalBounds().toFloat();

    // 1. Embedded HotelBar vintage Tolex & brushed-bronze hardware faceplate
    g.saveState();
    {
      juce::Path clip;
      clip.addRoundedRectangle(b, 10.0f);
      g.reduceClipRegion(clip);
      const auto fp = FanfareFaceplates::get(FanfareFaceplates::Id::HotelBar);
      if (fp.isValid()) {
        g.drawImage(fp, b, juce::RectanglePlacement::stretchToFit);
        // Subtle scrim for crisp knob/label contrast (warm olive tint in Wurli mode)
        g.setColour(isWurli ? juce::Colour(0x48141A0E) : juce::Colour(0x340A0806));
        g.fillRect(b);
      } else {
        g.setColour(juce::Colour(0xFF141312));
        g.fillRoundedRectangle(b, 10.0f);
      }
    }
    g.restoreState();

    auto plate = b.reduced(10.0f);
    const juce::Colour brass(0xFFC8A45D);
    g.setColour(brass.withAlpha(0.45f));
    g.drawRoundedRectangle(b.reduced(0.5f), 10.0f, 1.2f);

    // Subtle brushed-aluminum horizontal hairline rule below header
    if (minimized) {
      g.setColour(juce::Colour(0xFF3A342B));
      g.drawRoundedRectangle(b.reduced(0.5f), 10.0f, 1.5f);
      return;
    }
    const float headerRuleY = 48.0f;
    g.setColour(brass.withAlpha(0.32f));
    g.drawLine(plate.getX() + 10.0f, headerRuleY, plate.getRight() - 10.0f, headerRuleY, 1.0f);

    // 3. Lounge plaque subtitle + live optical tremolo/vibrato jewel lamp
    auto plaqueArea = juce::Rectangle<float>(plate.getX() + 16.0f, 54.0f, 230.0f, 44.0f);
    g.setColour(brass.withAlpha(0.82f));
    g.setFont(BoutiqueLookAndFeel::monoFont(9.5f, true));
    g.drawText(isWurli ? "EST. 1974  *  REED & 4x8 AMP"
                       : "EST. 1974  *  SUITCASE TINE",
               plaqueArea.removeFromTop(18.0f), juce::Justification::centredLeft);
    g.setColour(juce::Colour(0xFF9C8D73));
    g.setFont(BoutiqueLookAndFeel::monoFont(8.5f, false));
    g.drawText("STEREO OPTICAL TREMOLO",
               plaqueArea.removeFromTop(16.0f), juce::Justification::centredLeft);

    // Glowing vintage jewel lamp on right side of the mode strip
    const float tremGlow = juce::jlimit(0.0f, 1.0f, proc.getTremIndicator());
    const bool on = proc.enabled.load(std::memory_order_relaxed);
    const juce::Point<float> lampPos(plate.getRight() - 36.0f, 75.0f);
    const juce::Colour jewelBase = isWurli ? juce::Colour(0xFFFFA828) : juce::Colour(0xFFE84230);
    if (on && tremGlow > 0.01f) {
      g.setGradientFill(juce::ColourGradient(
          jewelBase.withAlpha(0.45f * tremGlow), lampPos.x, lampPos.y,
          jewelBase.withAlpha(0.0f), lampPos.x + 22.0f, lampPos.y, true));
      g.fillEllipse(lampPos.x - 22.0f, lampPos.y - 22.0f, 44.0f, 44.0f);
    }
    // Brass bezel around jewel
    g.setColour(brass.darker(0.25f));
    g.fillEllipse(lampPos.x - 8.5f, lampPos.y - 8.5f, 17.0f, 17.0f);
    const float lit = on ? (0.28f + 0.72f * tremGlow) : 0.12f;
    g.setColour(jewelBase.withMultipliedBrightness(lit));
    g.fillEllipse(lampPos.x - 6.0f, lampPos.y - 6.0f, 12.0f, 12.0f);
    g.setColour(juce::Colours::white.withAlpha(0.45f * lit));
    g.fillEllipse(lampPos.x - 3.0f, lampPos.y - 3.5f, 3.5f, 3.5f);
    g.setColour(brass.withAlpha(0.75f));
    g.setFont(BoutiqueLookAndFeel::monoFont(8.0f, true));
    g.drawText(isWurli ? "TREM" : "VIBE",
               juce::Rectangle<float>(lampPos.x - 24.0f, lampPos.y + 10.0f, 48.0f, 12.0f),
               juce::Justification::centred);

    // 4. Stereo output meter strip along bottom edge (warm amber/brass glow)
    const float pl = juce::jlimit(0.0f, 1.0f, proc.getOutputPeakL());
    const float pr = juce::jlimit(0.0f, 1.0f, proc.getOutputPeakR());
    auto meter = plate.removeFromBottom(5.0f).reduced(8.0f, 0.0f);
    g.setColour(juce::Colour(0xFF0E0D0C));
    g.fillRoundedRectangle(meter, 2.0f);
    g.setColour(juce::Colour(0xFFE0A94F));
    g.fillRoundedRectangle(meter.withWidth(meter.getWidth() * 0.5f * pl), 2.0f);
    g.fillRoundedRectangle(meter.withX(meter.getRight() - meter.getWidth() * 0.5f * pr)
                                .withWidth(meter.getWidth() * 0.5f * pr), 2.0f);

    // Outer border stroke
    g.setColour(juce::Colour(0xFF3A342B));
    g.drawRoundedRectangle(b.reduced(0.5f), 10.0f, 1.5f);
  }

  void resized() override {
    auto b = getLocalBounds().reduced(minimized ? 9 : 14);
    auto header = b.removeFromTop(30);
    titleLbl.setBounds(header.removeFromLeft(152));
    powerBtn.setBounds(header.removeFromLeft(44).reduced(2));
    header.removeFromLeft(4);
    prevBtn.setBounds(header.removeFromLeft(24));
    nextBtn.setBounds(header.removeFromLeft(24));
    header.removeFromLeft(4);
    presetBox.setBounds(header.removeFromLeft(178));
    header.removeFromLeft(4);
    saveBtn.setBounds(header.removeFromLeft(48).reduced(2));
    header.removeFromLeft(4);
    panicBtn.setBounds(header.removeFromLeft(58).reduced(2));
    header.removeFromLeft(4);
    learnBtn.setBounds(header.removeFromLeft(74).reduced(2));
    closeBtn.setBounds(header.removeFromRight(28).reduced(2));
    minBtn.setBounds(header.removeFromRight(28).reduced(2));
    opacityBtn.setBounds(header.removeFromRight(42).reduced(2));

    const bool showBody = !minimized;
    roomKeyFob.setVisible(showBody);
    keyboard.setVisible(showBody);
    octUpBtn.setVisible(showBody);
    octDownBtn.setVisible(showBody);
    for (int i = 0; i < 14; ++i) {
      knobs[(size_t)i].setVisible(showBody);
      knobLabels[(size_t)i].setVisible(showBody);
    }
    if (!showBody)
      return;

    b.removeFromTop(6);
    auto modeRow = b.removeFromTop(62);
    roomKeyFob.setBounds(modeRow.withSizeKeepingCentre(210, 56));

    auto knobArea = b.removeFromTop(170);
    const int kw = knobArea.getWidth() / 7;
    const int kh = knobArea.getHeight() / 2;
    for (int i = 0; i < 14; ++i) {
      auto cell = juce::Rectangle<int>(knobArea.getX() + (i % 7) * kw,
                                       knobArea.getY() + (i / 7) * kh, kw, kh);
      knobs[(size_t)i].setBounds(cell.withSizeKeepingCentre(58, kh - 18));
      knobLabels[(size_t)i].setBounds(cell.removeFromBottom(15));
    }

    b.removeFromBottom(6); // meter clearance
    auto kbRow = b.removeFromBottom(120);
    auto octCol = kbRow.removeFromLeft(58);
    octUpBtn.setBounds(octCol.removeFromTop(kbRow.getHeight() / 2).reduced(2));
    octDownBtn.setBounds(octCol.reduced(2));
    keyboard.setBounds(kbRow.reduced(2));
  }

  bool keyPressed(const juce::KeyPress &key) override {
    return keyboard.handleKeyPressed(key);
  }

  bool keyStateChanged(bool isKeyDown) override {
    if (!isKeyDown)
      return keyboard.syncReleasedKeys();
    return false;
  }

private:
  // ---- Vintage Skirted Rhodes/Wurli Knob LookAndFeel ----
  struct HotelBarKnobLnf : public juce::LookAndFeel_V4 {
    bool isWurli = false;

    void drawRotarySlider(juce::Graphics &g, int x, int y, int w, int h,
                          float sliderPos, float startAngle, float endAngle,
                          juce::Slider &) override {
      const float r = juce::jmin((float)w, (float)h) * 0.44f;
      const float cx = (float)x + (float)w * 0.5f;
      const float cy = (float)y + (float)h * 0.5f;
      const float angle = startAngle + sliderPos * (endAngle - startAngle);

      // Subtle track & active brass/amber arc
      juce::Path track;
      track.addCentredArc(cx, cy, r + 4.0f, r + 4.0f, 0.0f, startAngle, endAngle, true);
      g.setColour(juce::Colour(0x30C8A45D));
      g.strokePath(track, juce::PathStrokeType(2.2f, juce::PathStrokeType::curved,
                                               juce::PathStrokeType::rounded));
      juce::Path activeArc;
      activeArc.addCentredArc(cx, cy, r + 4.0f, r + 4.0f, 0.0f, startAngle, angle, true);
      g.setColour(isWurli ? juce::Colour(0xFFE59A38) : juce::Colour(0xFFE4C072));
      g.strokePath(activeArc, juce::PathStrokeType(2.4f, juce::PathStrokeType::curved,
                                                   juce::PathStrokeType::rounded));

      // Drop shadow
      g.setColour(juce::Colour(0x66000000));
      g.fillEllipse(cx - r + 1.5f, cy - r + 3.0f, r * 2.0f, r * 2.0f);

      // Black Bakelite/Fender skirt
      g.setColour(juce::Colour(0xFF151413));
      g.fillEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
      g.setColour(juce::Colour(0xFF3A352D));
      g.drawEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f, 1.0f);

      // Inner brushed metallic cap (silver-champagne on Rhodes, dark brass on Wurli)
      const float capR = r * 0.68f;
      const juce::Colour capTop = isWurli ? juce::Colour(0xFF6B5C3E) : juce::Colour(0xFFD8D0C2);
      const juce::Colour capBot = isWurli ? juce::Colour(0xFF3B3322) : juce::Colour(0xFF8C8476);
      g.setGradientFill(juce::ColourGradient(capTop, cx, cy - capR, capBot, cx, cy + capR, false));
      g.fillEllipse(cx - capR, cy - capR, capR * 2.0f, capR * 2.0f);

      // Pointer line
      const float px1 = cx + std::sin(angle) * (capR * 0.25f);
      const float py1 = cy - std::cos(angle) * (capR * 0.25f);
      const float px2 = cx + std::sin(angle) * (r * 0.92f);
      const float py2 = cy - std::cos(angle) * (r * 0.92f);
      g.setColour(isWurli ? juce::Colour(0xFFFFE4A8) : juce::Colour(0xFF1A1816));
      g.drawLine(px1, py1, px2, py2, 2.4f);
    }
  };

  // ---- Clickable Vintage Diamond Brass Hotel Room-Key Fob ----
  class RoomKeyFob : public juce::Component, public juce::SettableTooltipClient {
  public:
    explicit RoomKeyFob(EpPianoProcessor &p) : proc(p) {
      setMouseCursor(juce::MouseCursor::PointingHandCursor);
      setTooltip("Click to flip between Room 73 (Rhodes Tine) and Room 200A (Wurli Reed)");
    }
    std::function<void()> onToggle;

    void paint(juce::Graphics &g) override {
      const bool isWurli = (proc.getMode() == EpPianoProcessor::Wurli);
      auto b = getLocalBounds().toFloat().reduced(4.0f, 2.0f);
      const float cx = b.getCentreX();
      const float cy = b.getCentreY();

      // Classic elongated diamond hotel key tag
      juce::Path diamond;
      diamond.startNewSubPath(b.getX() + 14.0f, cy);
      diamond.lineTo(cx, b.getY());
      diamond.lineTo(b.getRight() - 4.0f, cy);
      diamond.lineTo(cx, b.getBottom());
      diamond.closeSubPath();

      // Drop shadow
      g.setColour(juce::Colour(0x66000000));
      g.fillPath(diamond, juce::AffineTransform::translation(1.5f, 2.5f));

      // Brushed brass gradient (slightly warmer antique gold in Wurli mode)
      const juce::Colour hi = isWurli ? juce::Colour(0xFFE2B45A) : juce::Colour(0xFFF0D58A);
      const juce::Colour lo = isWurli ? juce::Colour(0xFF8C6426) : juce::Colour(0xFFA6813B);
      g.setGradientFill(juce::ColourGradient(hi, b.getX(), b.getY(),
                                             lo, b.getRight(), b.getBottom(), false));
      g.fillPath(diamond);

      // Engraved inner outline
      g.setColour(juce::Colour(0xFF3A2A10).withAlpha(hovered ? 0.95f : 0.72f));
      g.strokePath(diamond, juce::PathStrokeType(hovered ? 1.8f : 1.3f));

      // Brass key-ring on the left tip
      const float ringX = b.getX() + 10.0f;
      g.setColour(juce::Colour(0xFFD8B56A));
      g.drawEllipse(ringX - 8.0f, cy - 8.0f, 16.0f, 16.0f, 2.2f);
      g.setColour(juce::Colour(0xFF1A1714));
      g.fillEllipse(b.getX() + 19.0f, cy - 3.0f, 6.0f, 6.0f);

      // Stamped hotel room number + model subtitle
      auto txt = b.reduced(28.0f, 7.0f);
      g.setColour(juce::Colour(0xFF1E1508));
      g.setFont(BoutiqueLookAndFeel::condensedFont(17.0f, 0.08f));
      g.drawText(isWurli ? "ROOM 200A" : "ROOM 73",
                 txt.removeFromTop(20.0f), juce::Justification::centred);
      g.setFont(BoutiqueLookAndFeel::monoFont(8.5f, true));
      g.drawText(isWurli ? "WURLI REED  [CLICK]" : "RHODES TINE  [CLICK]",
                 txt, juce::Justification::centred);
    }

    void mouseEnter(const juce::MouseEvent &) override { hovered = true; repaint(); }
    void mouseExit(const juce::MouseEvent &) override  { hovered = false; repaint(); }
    void mouseUp(const juce::MouseEvent &e) override {
      if (e.mouseWasClicked() && onToggle)
        onToggle();
    }

  private:
    EpPianoProcessor &proc;
    bool hovered = false;
  };

  void timerCallback() override {
    // Reflect external changes (MIDI CC, host automation) without fighting
    // the knob the user is currently dragging.
    const std::array<std::function<float()>, 14> getters = {
        [this] { return proc.getVolume(); },      [this] { return proc.getTone(); },
        [this] { return proc.getBark(); },        [this] { return proc.getAmpDrive(); },
        [this] { return proc.getDecay(); },       [this] { return proc.getVelCurve(); },
        [this] { return proc.getStereoWidth(); }, [this] { return proc.getTremRate(); },
        [this] { return proc.getTremDepth(); },   [this] { return proc.getPhaserMix(); },
        [this] { return proc.getChorusMix(); },   [this] { return proc.getLeslieAmt(); },
        [this] { return proc.getDelayMix(); },    [this] { return proc.getRoomMix(); }};
    for (int i = 0; i < 14; ++i) {
      if (!knobs[(size_t)i].isMouseButtonDownAnywhere())
        knobs[(size_t)i].setValue(getters[(size_t)i](), juce::dontSendNotification);
    }
    const bool isWurli = (proc.getMode() == EpPianoProcessor::Wurli);
    if (knobLnf.isWurli != isWurli) {
      knobLnf.isWurli = isWurli;
      roomKeyFob.repaint();
    }
    if (powerBtn.getToggleState() != proc.enabled.load()) {
      powerBtn.setToggleState(proc.enabled.load(), juce::dontSendNotification);
      powerBtn.setButtonText(powerBtn.getToggleState() ? "ON" : "OFF");
    }
    const int idx = proc.getCurrentPresetIndex();
    if (idx >= 0 && presetBox.getSelectedId() != idx + 1)
      presetBox.setSelectedId(idx + 1, juce::dontSendNotification);
    repaint();
  }

  void refreshPresetBox() {
    presetBox.clear(juce::dontSendNotification);
    const auto &cat = proc.getPresetCatalog();
    for (int i = 0; i < (int)cat.size(); ++i) {
      juce::String label = cat[(size_t)i].name;
      if (cat[(size_t)i].category.isNotEmpty())
        label += "  [" + cat[(size_t)i].category + "]";
      presetBox.addItem(label, i + 1);
    }
    const int idx = proc.getCurrentPresetIndex();
    if (idx >= 0)
      presetBox.setSelectedId(idx + 1, juce::dontSendNotification);
  }

  void stepPreset(int delta) {
    const auto &cat = proc.getPresetCatalog();
    if (cat.empty())
      return;
    int idx = proc.getCurrentPresetIndex();
    if (idx < 0)
      idx = 0;
    else
      idx = (idx + delta + (int)cat.size()) % (int)cat.size();
    proc.loadPresetAtIndex(idx);
    syncControlsFromProc();
  }

  void syncControlsFromProc() {
    refreshPresetBox();
    knobs[0].setValue(proc.getVolume(), juce::dontSendNotification);
    knobs[1].setValue(proc.getTone(), juce::dontSendNotification);
    knobs[2].setValue(proc.getBark(), juce::dontSendNotification);
    knobs[3].setValue(proc.getAmpDrive(), juce::dontSendNotification);
    knobs[4].setValue(proc.getDecay(), juce::dontSendNotification);
    knobs[5].setValue(proc.getVelCurve(), juce::dontSendNotification);
    knobs[6].setValue(proc.getStereoWidth(), juce::dontSendNotification);
    knobs[7].setValue(proc.getTremRate(), juce::dontSendNotification);
    knobs[8].setValue(proc.getTremDepth(), juce::dontSendNotification);
    knobs[9].setValue(proc.getPhaserMix(), juce::dontSendNotification);
    knobs[10].setValue(proc.getChorusMix(), juce::dontSendNotification);
    knobs[11].setValue(proc.getLeslieAmt(), juce::dontSendNotification);
    knobs[12].setValue(proc.getDelayMix(), juce::dontSendNotification);
    knobs[13].setValue(proc.getRoomMix(), juce::dontSendNotification);
    knobLnf.isWurli = (proc.getMode() == EpPianoProcessor::Wurli);
    roomKeyFob.repaint();
    repaint();
  }

  void promptSavePreset() {
    juce::Component::SafePointer<EpPianoComponent> safe(this);
    auto *w = new juce::AlertWindow("Save HotelBar Preset", "Preset name:",
                                    juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor("name", proc.getCurrentPresetName());
    w->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe, w](int r) {
          const juce::String name = w->getTextEditorContents("name").trim();
          delete w;
          if (safe == nullptr || r != 1 || name.isEmpty())
            return;
          if (safe->proc.saveUserPreset(name)) {
            safe->proc.refreshPresetCatalog();
            safe->refreshPresetBox();
          }
        }));
  }

  // ---- Mini two-octave ivory/ebony keyboard; strike velocity = mouse height ----
  class EpMiniKeyboard : public juce::Component {
  public:
    explicit EpMiniKeyboard(EpPianoProcessor &p) : proc(p) {
      setWantsKeyboardFocus(true);
      const char *rows[2] = {"zsxdcvgbhnjm,q", "2w3er5t6y7uio"};
      int off = 0;
      for (const char *row : rows) {
        for (int i = 0; row[i] != 0 && row[i] != ','; ++i)
          keyMap[(int)row[i]] = off + i;
        off += 12;
      }
    }

    void shiftOctave(int semis) {
      releaseAll();
      baseNote = juce::jlimit(24, 96, baseNote + semis);
      repaint();
    }

    void releaseAll() {
      for (int n : activeNotes)
        proc.injectNote(n, false);
      activeNotes.clear();
      lastNote = -1;
      repaint();
    }

    bool handleKeyPressed(const juce::KeyPress &key) {
      const int ch = (int)std::tolower((unsigned char)key.getTextCharacter());
      auto it = keyMap.find(ch);
      if (it == keyMap.end())
        return false;
      const int note = baseNote + it->second;
      if (activeNotes.insert(note).second) {
        proc.injectNote(note, true, 0.85f);
        repaint();
      }
      return true;
    }

    bool syncReleasedKeys() {
      bool changed = false;
      for (const auto &kv : keyMap) {
        const int note = baseNote + kv.second;
        if (activeNotes.count(note) > 0 &&
            !juce::KeyPress::isKeyCurrentlyDown(kv.first) &&
            !juce::KeyPress::isKeyCurrentlyDown(std::toupper(kv.first))) {
          activeNotes.erase(note);
          proc.injectNote(note, false);
          changed = true;
        }
      }
      if (changed)
        repaint();
      return changed;
    }

    void paint(juce::Graphics &g) override {
      auto b = getLocalBounds();
      g.fillAll(juce::Colour(0xFF12100E));
      const int numWhite = 14; // two octaves from C
      const float ww = (float)b.getWidth() / (float)numWhite;
      const float wh = (float)b.getHeight();
      const bool isBlack[12] = {false, true, false, true, false, false, true,
                                false, true, false, true, false};
      for (int i = 0; i < numWhite; ++i) {
        const float x = (float)b.getX() + i * ww;
        const bool active = isNoteActive(whiteNoteAt(i));
        g.setColour(active ? juce::Colour(0xFFE4B45C) : juce::Colour(0xFFEDE4D2));
        g.fillRoundedRectangle(x + 1.0f, (float)b.getY(), ww - 2.0f, wh - 1.0f, 2.5f);
      }
      const float bh = wh * 0.62f;
      for (int i = 0; i < 24; ++i) {
        if (!isBlack[i % 12])
          continue;
        int whitesBefore = 0;
        for (int j = 0; j < i; ++j)
          if (!isBlack[j % 12])
            ++whitesBefore;
        const float x = (float)b.getX() + (float)whitesBefore * ww - ww * 0.32f;
        const bool active = activeNotes.count(baseNote + i) > 0;
        g.setColour(active ? juce::Colour(0xFFC48830) : juce::Colour(0xFF1A1816));
        g.fillRoundedRectangle(x, (float)b.getY(), ww * 0.64f, bh, 2.0f);
      }
      g.setColour(juce::Colour(0xFF6B5836));
      g.drawRect(b.toFloat(), 1.0f);
    }

    void mouseDown(const juce::MouseEvent &e) override {
      grabKeyboardFocus();
      pressAt(e.position, true);
    }
    void mouseDrag(const juce::MouseEvent &e) override { pressAt(e.position, false); }
    void mouseUp(const juce::MouseEvent &) override { releaseAll(); }

  private:
    int whiteNoteAt(int whiteIdx) const {
      static const int semi[7] = {0, 2, 4, 5, 7, 9, 11};
      const int oct = whiteIdx / 7;
      return baseNote + oct * 12 + semi[whiteIdx % 7];
    }

    int noteAt(juce::Point<float> pos) const {
      auto b = getLocalBounds().toFloat();
      const float ww = b.getWidth() / 14.0f;
      const float bh = b.getHeight() * 0.62f;
      const bool isBlack[12] = {false, true, false, true, false, false, true,
                                false, true, false, true, false};
      for (int i = 0; i < 24; ++i) {
        if (!isBlack[i % 12])
          continue;
        int whitesBefore = 0;
        for (int j = 0; j < i; ++j)
          if (!isBlack[j % 12])
            ++whitesBefore;
        const float x = b.getX() + (float)whitesBefore * ww - ww * 0.32f;
        if (pos.x >= x && pos.x <= x + ww * 0.64f && pos.y <= b.getY() + bh)
          return baseNote + i;
      }
      const int wi = juce::jlimit(0, 13, (int)((pos.x - b.getX()) / ww));
      return whiteNoteAt(wi);
    }

    bool isNoteActive(int note) const { return activeNotes.count(note) > 0; }

    void pressAt(juce::Point<float> pos, bool isDown) {
      const int note = noteAt(pos);
      // Velocity from mouse height: top of the key = fortissimo (more bark).
      const float hFrac = juce::jlimit(0.0f, 1.0f,
          1.0f - (pos.y - (float)getLocalBounds().getY()) / (float)juce::jmax(1, getHeight()));
      const float vel = 0.25f + 0.75f * hFrac;
      if (isDown || note != lastNote) {
        if (lastNote >= 0 && activeNotes.erase(lastNote) > 0 && note != lastNote)
          proc.injectNote(lastNote, false);
        if (activeNotes.insert(note).second)
          proc.injectNote(note, true, vel);
        lastNote = note;
        repaint();
      }
    }

    EpPianoProcessor &proc;
    int baseNote = 48; // C3
    int lastNote = -1;
    std::map<int, int> keyMap;
    std::set<int> activeNotes;
  };

  RackSlot &slotRef;
  int chainIndex;
  EpPianoProcessor &proc;
  std::function<void()> closeCallback;

  HotelBarKnobLnf knobLnf;
  juce::Label titleLbl;
  juce::ToggleButton powerBtn;
  juce::TextButton prevBtn, nextBtn, saveBtn, panicBtn, learnBtn, opacityBtn, minBtn, closeBtn, octDownBtn, octUpBtn;
  Fanfare::SynthMidiLearnHelper learnHelper;
  bool minimized = false;
  int opacityStep = 0;
  juce::Rectangle<int> lastHostBounds;
  juce::ComboBox presetBox;
  RoomKeyFob roomKeyFob;
  std::array<juce::Slider, 14> knobs;
  std::array<juce::Label, 14> knobLabels;
  EpMiniKeyboard keyboard;
  Fanfare::OverlayDragger overlayDragger;
};
