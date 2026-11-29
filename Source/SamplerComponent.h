#pragma once

#include <JuceHeader.h>
#include "RackSlot.h"
#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "WaveformSpliceEditor.h"
#include "HelpLauncher.h"
#include "ThemeManager.h"

class SamplerSlotRow : public juce::Component,
                       public juce::FileDragAndDropTarget {
public:
    SamplerSlotRow(RackSlot& slot, int slotIndex)
        : slotRef(slot), idx(slotIndex)
    {
        padLabel.setText("PAD " + juce::String(idx + 1), juce::dontSendNotification);
        padLabel.setFont(juce::FontOptions("Barlow Condensed", 13.0f, juce::Font::bold));
        padLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::engrave));
        addAndMakeVisible(padLabel);

        // MIDI Learn Button (L)
        learnBtn.setButtonText("L");
        learnBtn.setTooltip("MIDI Learn Root & Range");
        Fanfare::setButtonRole(learnBtn, Fanfare::ButtonRole::Standard);
        learnBtn.onClick = [this] {
            isLearning = !isLearning;
            setLearningState(isLearning);
            if (onLearnToggled) onLearnToggled(isLearning);
        };
        addAndMakeVisible(learnBtn);

        dropButton.setButtonText("+ Load WAV or Drop File");
        Fanfare::setButtonRole(dropButton, Fanfare::ButtonRole::PluginSlot);
        dropButton.onClick = [this] {
            if (onRowSelected) onRowSelected();
            chooseFile();
        };
        addAndMakeVisible(dropButton);

        volSlider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        volSlider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 45, 15);
        volSlider.setRange(0.0, 1.5, 0.01);
        volSlider.setTooltip("Volume");
        volSlider.onValueChange = [this] { updateConfig(); };
        addAndMakeVisible(volSlider);

        volCcBtn.setButtonText("CC: --");
        volCcBtn.setTooltip("Set MIDI CC mapping for pad volume");
        Fanfare::setButtonRole(volCcBtn, Fanfare::ButtonRole::Standard);
        volCcBtn.onClick = [this] { showCcMenu(); };
        addAndMakeVisible(volCcBtn);

        loopBtn.setButtonText("1-SHOT");
        loopBtn.setClickingTogglesState(true);
        loopBtn.setTooltip("Toggle between ONE-SHOT (plays full sample) and LOOP (loops between start/end with ADSR)");
        Fanfare::setButtonRole(loopBtn, Fanfare::ButtonRole::Standard);
        loopBtn.onClick = [this] {
            updateLoopBtnVisual();
            updateConfig();
            if (onRowSelected) onRowSelected();
        };
        addAndMakeVisible(loopBtn);

        pitchSlider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        pitchSlider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 45, 15);
        pitchSlider.setRange(-24, 24, 1);
        pitchSlider.setTooltip("Pitch Offset (semitones)");
        pitchSlider.onValueChange = [this] { updateConfig(); };
        pitchSlider.textFromValueFunction = [](double v) {
            return (v > 0 ? "+" : "") + juce::String((int)v) + " st";
        };
        addAndMakeVisible(pitchSlider);

        rootSlider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
        rootSlider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 45, 15);
        rootSlider.setRange(0, 127, 1);
        rootSlider.setTooltip("Root Note");
        rootSlider.onValueChange = [this] { updateConfig(); };
        rootSlider.textFromValueFunction = [this](double v) { return noteToText(v); };
        rootSlider.valueFromTextFunction = [this](const juce::String& t) {
            double n = noteFromText(t);
            return n >= 0 ? n : rootSlider.getValue();
        };
        rootSlider.setTextBoxIsEditable(true);
        addAndMakeVisible(rootSlider);

        rangeSlider.setSliderStyle(juce::Slider::TwoValueHorizontal);
        rangeSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        rangeSlider.setRange(0, 127, 1);
        rangeSlider.setTooltip("Key Range (Low - High)");
        rangeSlider.onValueChange = [this] {
            updateConfig();
            rangeLoEditor.setText(noteToText(rangeSlider.getMinValue()), juce::dontSendNotification);
            rangeHiEditor.setText(noteToText(rangeSlider.getMaxValue()), juce::dontSendNotification);
        };
        addAndMakeVisible(rangeSlider);

        rangeLoEditor.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain));
        rangeLoEditor.setJustification(juce::Justification::centred);
        rangeLoEditor.setInputRestrictions(4);
        rangeLoEditor.onReturnKey = [this] { commitRangeEditor(true); };
        rangeLoEditor.onFocusLost = [this] { commitRangeEditor(true); };
        addAndMakeVisible(rangeLoEditor);

        rangeHiEditor.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain));
        rangeHiEditor.setJustification(juce::Justification::centred);
        rangeHiEditor.setInputRestrictions(4);
        rangeHiEditor.onReturnKey = [this] { commitRangeEditor(false); };
        rangeHiEditor.onFocusLost = [this] { commitRangeEditor(false); };
        addAndMakeVisible(rangeHiEditor);

        clearBtn.setButtonText("X");
        clearBtn.setTooltip("Clear sample");
        Fanfare::setButtonRole(clearBtn, Fanfare::ButtonRole::Danger);
        clearBtn.onClick = [this] {
            auto cfg = slotRef.getSampler().getSlotConfig(idx);
            cfg.wavPath = "";
            slotRef.getSampler().setSlotConfig(idx, cfg);
            updateUI();
        };
        addAndMakeVisible(clearBtn);

        updateUI();
    }

    void paint(juce::Graphics& g) override {
        if (isSelected) {
            const auto accent = ThemeManager::get(Theme::Role::accent);
            g.setColour(accent.withAlpha(0.12f));
            g.fillRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 3.0f);
            g.setColour(accent.withAlpha(0.45f));
            g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 3.0f, 1.0f);
        }
    }

    void resized() override {
        auto bounds = getLocalBounds().reduced(2);
        padLabel.setBounds(bounds.removeFromLeft(40).reduced(2));
        learnBtn.setBounds(bounds.removeFromLeft(20).reduced(2));
        clearBtn.setBounds(bounds.removeFromRight(25).reduced(2));

        int w = bounds.getWidth();
        dropButton.setBounds(bounds.removeFromLeft((int)(w * 0.28f)).reduced(2));
        volSlider.setBounds(bounds.removeFromLeft((int)(w * 0.10f)).reduced(2));
        volCcBtn.setBounds(bounds.removeFromLeft(48).reduced(2));
        loopBtn.setBounds(bounds.removeFromLeft(52).reduced(2));
        pitchSlider.setBounds(bounds.removeFromLeft((int)(w * 0.10f)).reduced(2));
        rootSlider.setBounds(bounds.removeFromLeft((int)(w * 0.10f)).reduced(2));
        rangeLoEditor.setBounds(bounds.removeFromLeft(42).reduced(2));
        rangeHiEditor.setBounds(bounds.removeFromLeft(42).reduced(2));
        rangeSlider.setBounds(bounds.reduced(2));
    }

    bool isInterestedInFileDrag(const juce::StringArray& files) override {
        if (files.size() > 0) {
            juce::File f(files[0]);
            return f.getFileExtension().equalsIgnoreCase(".wav");
        }
        return false;
    }

    void filesDropped(const juce::StringArray& files, int /*x*/, int /*y*/) override {
        if (files.size() > 0) {
            loadWavFile(juce::File(files[0]));
        }
    }

    void mouseDown(const juce::MouseEvent& /*e*/) override {
        if (onRowSelected) onRowSelected();
    }

    void setSelected(bool s) {
        if (isSelected != s) {
            isSelected = s;
            padLabel.setColour(juce::Label::textColourId,
                               isSelected ? ThemeManager::get(Theme::Role::accent)
                                          : ThemeManager::get(Theme::Role::engrave));
            repaint();
        }
    }

    void setLearningState(bool l) {
        isLearning = l;
        learnBtn.setButtonText("L");
        Fanfare::setButtonRole(learnBtn, isLearning ? Fanfare::ButtonRole::Panic : Fanfare::ButtonRole::Standard);
        learnBtn.repaint();
    }

    void updateUI() {
        auto cfg = slotRef.getSampler().getSlotConfig(idx);
        if (cfg.wavPath.isNotEmpty()) {
            juce::File f(cfg.wavPath);
            dropButton.setButtonText(f.getFileName());
            dropButton.getProperties().set("hasPlugin", true);
            dropButton.getProperties().set("slotAccent", (juce::int64)ThemeManager::get(Theme::Role::ok).getARGB());
        } else {
            dropButton.setButtonText("+ Load WAV or Drop File");
            dropButton.getProperties().set("hasPlugin", false);
            dropButton.getProperties().remove("slotAccent");
        }
        dropButton.repaint();

        volSlider.setValue(cfg.volume, juce::dontSendNotification);
        pitchSlider.setValue(cfg.pitchOffsetSemitones, juce::dontSendNotification);
        rootSlider.setValue(cfg.rootNote, juce::dontSendNotification);
        rangeSlider.setMinAndMaxValues(cfg.keyLow, cfg.keyHigh, juce::dontSendNotification);
        rangeLoEditor.setText(noteToText(cfg.keyLow), juce::dontSendNotification);
        rangeHiEditor.setText(noteToText(cfg.keyHigh), juce::dontSendNotification);

        loopBtn.setToggleState(cfg.isLooping, juce::dontSendNotification);
        updateLoopBtnVisual();
        if (cfg.volumeCC >= 0) {
            volCcBtn.setButtonText("CC: " + juce::String(cfg.volumeCC));
            Fanfare::setButtonRole(volCcBtn, Fanfare::ButtonRole::Primary);
        } else {
            volCcBtn.setButtonText("CC: --");
            Fanfare::setButtonRole(volCcBtn, Fanfare::ButtonRole::Standard);
        }
        volCcBtn.repaint();
    }

    std::function<void()> onRowSelected;
    std::function<void(bool)> onLearnToggled;

private:
    void chooseFile() {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Select a WAV file...",
            juce::File::getSpecialLocation(juce::File::userHomeDirectory),
            "*.wav"
        );
        juce::Component::SafePointer<SamplerSlotRow> safeThis(this);
        fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safeThis](const juce::FileChooser& fc) {
                if (safeThis == nullptr) return;
                auto file = fc.getResult();
                if (file.existsAsFile()) {
                    safeThis->loadWavFile(file);
                }
            }
        );
    }

    void loadWavFile(const juce::File& file) {
        auto cfg = slotRef.getSampler().getSlotConfig(idx);
        cfg.wavPath = file.getFullPathName();
        slotRef.getSampler().setSlotConfig(idx, cfg);
        updateUI();
        if (onRowSelected) onRowSelected();
    }

    void updateLoopBtnVisual() {
        const bool isLoop = loopBtn.getToggleState();
        loopBtn.setButtonText(isLoop ? "LOOP" : "1-SHOT");
        Fanfare::setButtonRole(loopBtn, isLoop ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
        loopBtn.repaint();
    }

    void updateConfig() {
        auto cfg = slotRef.getSampler().getSlotConfig(idx);
        cfg.volume = (float)volSlider.getValue();
        cfg.pitchOffsetSemitones = (float)pitchSlider.getValue();
        cfg.rootNote = (int)rootSlider.getValue();
        cfg.keyLow = (int)rangeSlider.getMinValue();
        cfg.keyHigh = (int)rangeSlider.getMaxValue();
        cfg.isLooping = loopBtn.getToggleState();
        slotRef.getSampler().setSlotConfig(idx, cfg);
    }

    juce::String noteToText(double v) const {
        static const char* names[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                      "F#", "G",  "G#", "A",  "A#", "B"};
        int note = juce::jlimit(0, 127, (int)v);
        int octave = note / 12 - 1;
        return juce::String(names[note % 12]) + juce::String(octave);
    }

    double noteFromText(const juce::String& input) const {
        static const int baseSemitone[] = {9, 11, 0, 2, 4, 5, 7}; // A..G
        juce::String s = input.trim();
        if (s.isEmpty())
            return -1.0;

        juce::juce_wchar ch0 = juce::CharacterFunctions::toLowerCase((juce::juce_wchar)s[0]);
        if (ch0 < 'a' || ch0 > 'g')
            return -1.0;
        int base = baseSemitone[ch0 - 'a'];

        int i = 1;
        int delta = 0;
        while (i < s.length()) {
            juce::juce_wchar c = (juce::juce_wchar)s[i];
            if (c == '#') {
                delta += 1;
                ++i;
            } else if (c == 'b' || c == 0x266D) {
                delta -= 1;
                ++i;
            } else {
                break;
            }
        }

        int sign = 1;
        if (i < s.length() && (s[i] == '+' || s[i] == '-')) {
            sign = (s[i] == '-') ? -1 : 1;
            ++i;
        }

        int octave = 0;
        int numDigits = 0;
        while (i < s.length() && juce::CharacterFunctions::isDigit((juce::juce_wchar)s[i])) {
            octave = octave * 10 + (s[i] - '0');
            ++i;
            ++numDigits;
        }

        if (numDigits == 0)
            return -1.0;
        if (i != s.length())
            return -1.0;

        octave *= sign;
        int note = (octave + 1) * 12 + base + delta;
        if (note < 0 || note > 127)
            return -1.0;
        return (double)note;
    }

    void commitRangeEditor(bool isLow) {
        auto& ed = isLow ? rangeLoEditor : rangeHiEditor;
        int curLow = (int)rangeSlider.getMinValue();
        int curHigh = (int)rangeSlider.getMaxValue();
        double parsed = noteFromText(ed.getText());
        if (parsed < 0.0) {
            ed.setText(noteToText(isLow ? curLow : curHigh), juce::dontSendNotification);
            return;
        }
        int v = (int)parsed;
        int lo = isLow ? v : curLow;
        int hi = isLow ? curHigh : v;
        if (lo > hi) {
            if (isLow) hi = lo;
            else lo = hi;
        }
        rangeSlider.setMinAndMaxValues(lo, hi, juce::dontSendNotification);
        updateConfig();
        rangeLoEditor.setText(noteToText((int)rangeSlider.getMinValue()), juce::dontSendNotification);
        rangeHiEditor.setText(noteToText((int)rangeSlider.getMaxValue()), juce::dontSendNotification);
    }

    RackSlot& slotRef;
    int idx;

    juce::Label padLabel;
    juce::TextButton learnBtn;
    juce::TextButton dropButton;
    juce::Slider volSlider;
    juce::TextButton volCcBtn;
    juce::TextButton loopBtn;
    juce::Slider pitchSlider;
    juce::Slider rootSlider;
    juce::Slider rangeSlider;
    juce::TextEditor rangeLoEditor;
    juce::TextEditor rangeHiEditor;
    juce::TextButton clearBtn;

    void showCcMenu() {
        juce::PopupMenu m;
        m.addSectionHeader("Volume MIDI CC");
        m.addItem(1, "Off (-1)", true, slotRef.getSampler().getSlotConfig(idx).volumeCC == -1);
        m.addSeparator();
        m.addItem(2, "CC 7 (Volume)", true, slotRef.getSampler().getSlotConfig(idx).volumeCC == 7);
        m.addItem(3, "CC 11 (Expression)", true, slotRef.getSampler().getSlotConfig(idx).volumeCC == 11);
        m.addItem(4, "CC 16 (General 1)", true, slotRef.getSampler().getSlotConfig(idx).volumeCC == 16);
        m.addItem(5, "CC 17 (General 2)", true, slotRef.getSampler().getSlotConfig(idx).volumeCC == 17);
        m.addItem(6, "CC 18 (General 3)", true, slotRef.getSampler().getSlotConfig(idx).volumeCC == 18);
        m.addItem(7, "CC 19 (General 4)", true, slotRef.getSampler().getSlotConfig(idx).volumeCC == 19);

        juce::Component::SafePointer<SamplerSlotRow> safeThis(this);
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&volCcBtn), [safeThis](int result) {
            if (safeThis == nullptr || result == 0) return;
            auto cfg = safeThis->slotRef.getSampler().getSlotConfig(safeThis->idx);
            if (result == 1) cfg.volumeCC = -1;
            else if (result == 2) cfg.volumeCC = 7;
            else if (result == 3) cfg.volumeCC = 11;
            else if (result == 4) cfg.volumeCC = 16;
            else if (result == 5) cfg.volumeCC = 17;
            else if (result == 6) cfg.volumeCC = 18;
            else if (result == 7) cfg.volumeCC = 19;
            safeThis->slotRef.getSampler().setSlotConfig(safeThis->idx, cfg);
            safeThis->updateUI();
        });
    }

    bool isSelected = false;
    bool isLearning = false;

    std::unique_ptr<juce::FileChooser> fileChooser;
};

class SamplerComponent : public juce::Component {
public:
    SamplerComponent(RackSlot& slot, std::function<void()> onClose)
        : slotRef(slot), closeCallback(onClose),
          spliceEditor([this](float start, float end) {
              if (selectedRowIndex >= 0 && selectedRowIndex < 8) {
                  auto cfg = slotRef.getSampler().getSlotConfig(selectedRowIndex);
                  cfg.startRatio = start;
                  cfg.endRatio = end;
                  slotRef.getSampler().setSlotConfig(selectedRowIndex, cfg);
              }
          })
    {
        enableBtn.setButtonText(slotRef.getSampler().enabled.load() ? "SAMPLER: ON" : "SAMPLER: OFF");
        enableBtn.setClickingTogglesState(true);
        enableBtn.setToggleState(slotRef.getSampler().enabled.load(), juce::dontSendNotification);
        Fanfare::setButtonRole(enableBtn, enableBtn.getToggleState() ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
        enableBtn.onClick = [this] {
            bool on = enableBtn.getToggleState();
            slotRef.getSampler().enabled.store(on);
            enableBtn.setButtonText(on ? "SAMPLER: ON" : "SAMPLER: OFF");
            Fanfare::setButtonRole(enableBtn, on ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
            enableBtn.repaint();
        };
        addAndMakeVisible(enableBtn);

        closeBtn.setButtonText("CLOSE");
        Fanfare::setButtonRole(closeBtn, Fanfare::ButtonRole::Danger);
        closeBtn.onClick = [this] { if (closeCallback) closeCallback(); };
        addAndMakeVisible(closeBtn);
        Fanfare::styleHelpButton(helpBtn, "#sampler", "Open the 8-Pad Sampler section of the User's Manual");
        addAndMakeVisible(helpBtn);

        auto styleHeader = [this](juce::Label& lbl, const juce::String& text, juce::Justification just = juce::Justification::centred) {
            lbl.setText(text, juce::dontSendNotification);
            lbl.setFont(juce::FontOptions("Barlow Condensed", 12.0f, juce::Font::bold));
            lbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::engrave));
            lbl.setJustificationType(just);
            addAndMakeVisible(lbl);
        };

        styleHeader(learnHeader, "LRN");
        styleHeader(fileHeader, "SAMPLE AUDIO FILE", juce::Justification::centredLeft);
        styleHeader(volHeader, "VOL");
        styleHeader(ccHeader, "CC");
        styleHeader(modeHeader, "MODE");
        styleHeader(pitchHeader, "PITCH");
        styleHeader(rootHeader, "ROOT");
        styleHeader(rangeHeader, "KEY MAP RANGE");

        for (int i = 0; i < 8; ++i) {
            auto* row = new SamplerSlotRow(slotRef, i);
            row->onRowSelected = [this, i] { selectRow(i); };
            row->onLearnToggled = [this, i](bool learning) {
                if (learning) {
                    learningSlotIndex = i;
                    learnedLow = -1;
                    learnedHigh = -1;
                    for (int r = 0; r < 8; ++r) {
                        if (r != i) rows[r]->setLearningState(false);
                    }
                } else {
                    if (learningSlotIndex == i) learningSlotIndex = -1;
                }
            };
            rows.add(row);
            addAndMakeVisible(row);
        }

        addAndMakeVisible(spliceEditor);

        // Selected-pad ADSR Envelope strip (right of waveform splice editor)
        adsrHeader.setText("PAD 1 ENVELOPE (ADSR)", juce::dontSendNotification);
        adsrHeader.setFont(BoutiqueLookAndFeel::condensedFont(11.5f, 0.06f));
        adsrHeader.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::accent));
        adsrHeader.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(adsrHeader);

        auto initAdsrKnob = [this](juce::Slider& sl, juce::Label& lbl, const juce::String& title,
                                   double lo, double hi, double skew, bool isPct) {
            lbl.setText(title, juce::dontSendNotification);
            lbl.setFont(BoutiqueLookAndFeel::condensedFont(10.5f, 0.06f));
            lbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::engrave));
            lbl.setJustificationType(juce::Justification::centred);
            addAndMakeVisible(lbl);

            sl.setSliderStyle(juce::Slider::LinearVertical);
            sl.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 48, 15);
            sl.setRange(lo, hi, 0.001);
            if (skew > 0.0) sl.setSkewFactor(skew);
            sl.textFromValueFunction = [isPct](double v) {
                if (isPct) return juce::String((int)std::round(v * 100.0)) + "%";
                if (v < 1.0) return juce::String((int)std::round(v * 1000.0)) + "ms";
                return juce::String(v, 2) + "s";
            };
            sl.onValueChange = [this] { pushAdsrToSelectedPad(); };
            addAndMakeVisible(sl);
        };
        initAdsrKnob(atkSlider, atkLabel, "ATK", 0.001, 5.0, 0.35, false);
        initAdsrKnob(decSlider, decLabel, "DEC", 0.005, 5.0, 0.35, false);
        initAdsrKnob(susSlider, susLabel, "SUS", 0.0, 1.0, 1.0, true);
        initAdsrKnob(relSlider, relLabel, "REL", 0.005, 8.0, 0.35, false);

        selectRow(0);
    }

    void paint(juce::Graphics& g) override {
        Fanfare::ModalFrame::paintOverlayScrimAndPanel(
            g, getLocalBounds(), getLocalBounds(),
            "SAMPLE PLAYBACK (8 PADS // 1-SHOT & LOOP) // " + slotRef.getName().toUpperCase(), 48);
        if (!adsrBounds.isEmpty())
            Fanfare::ModalFrame::paintRecessedWell(g, adsrBounds.toFloat(), 4.0f);
    }

    void resized() override {
        auto bounds = getLocalBounds().reduced(12);

        auto topArea = bounds.removeFromTop(32);
        closeBtn.setBounds(topArea.removeFromRight(58).reduced(2));
        helpBtn.setBounds(topArea.removeFromRight(76).reduced(2));
        enableBtn.setBounds(topArea.removeFromRight(120).reduced(2));

        bounds.removeFromTop(8);

        auto headerArea = bounds.removeFromTop(20);
        headerArea.removeFromLeft(40);
        learnHeader.setBounds(headerArea.removeFromLeft(20));
        headerArea.removeFromLeft(5);
        headerArea.removeFromRight(27);

        int w = headerArea.getWidth();
        fileHeader.setBounds(headerArea.removeFromLeft((int)(w * 0.28f)));
        volHeader.setBounds(headerArea.removeFromLeft((int)(w * 0.10f)));
        ccHeader.setBounds(headerArea.removeFromLeft(48));
        modeHeader.setBounds(headerArea.removeFromLeft(52));
        pitchHeader.setBounds(headerArea.removeFromLeft((int)(w * 0.10f)));
        rootHeader.setBounds(headerArea.removeFromLeft((int)(w * 0.10f)));
        rangeHeader.setBounds(headerArea);

        bounds.removeFromTop(2);

        auto editorArea = bounds.removeFromBottom(142);
        const int adsrW = juce::jlimit(220, 290, (int)(editorArea.getWidth() * 0.36f));
        auto adsrArea = editorArea.removeFromRight(adsrW);
        editorArea.removeFromRight(8);
        spliceEditor.setBounds(editorArea);

        adsrBounds = adsrArea;
        auto adsrInner = adsrArea.reduced(8, 5);
        adsrHeader.setBounds(adsrInner.removeFromTop(16));
        adsrInner.removeFromTop(2);
        const int kw = adsrInner.getWidth() / 4;
        auto placeKnob = [&](juce::Rectangle<int> cell, juce::Label& lbl, juce::Slider& sl) {
            lbl.setBounds(cell.removeFromTop(14));
            sl.setBounds(cell.reduced(1));
        };
        placeKnob(adsrInner.removeFromLeft(kw), atkLabel, atkSlider);
        placeKnob(adsrInner.removeFromLeft(kw), decLabel, decSlider);
        placeKnob(adsrInner.removeFromLeft(kw), susLabel, susSlider);
        placeKnob(adsrInner, relLabel, relSlider);

        bounds.removeFromBottom(10);

        int rowHeight = bounds.getHeight() / 8;
        for (auto* row : rows) {
            row->setBounds(bounds.removeFromTop(rowHeight));
        }
    }

    void selectRow(int idx) {
        selectedRowIndex = idx;
        for (int i = 0; i < 8; ++i) {
            rows[i]->setSelected(i == idx);
        }

        auto cfg = slotRef.getSampler().getSlotConfig(idx);
        if (cfg.wavPath.isNotEmpty()) {
            spliceEditor.setFile(juce::File(cfg.wavPath), cfg.startRatio, cfg.endRatio);
        } else {
            spliceEditor.setFile(juce::File(), 0.0f, 1.0f);
        }

        adsrHeader.setText("PAD " + juce::String(idx + 1) + (cfg.isLooping ? " ADSR (LOOP)" : " ADSR (1-SHOT)"),
                           juce::dontSendNotification);
        atkSlider.setValue(cfg.attackSec, juce::dontSendNotification);
        decSlider.setValue(cfg.decaySec, juce::dontSendNotification);
        susSlider.setValue(cfg.sustainLevel, juce::dontSendNotification);
        relSlider.setValue(cfg.releaseSec, juce::dontSendNotification);
    }

    void pushAdsrToSelectedPad() {
        if (selectedRowIndex < 0 || selectedRowIndex >= 8)
            return;
        auto cfg = slotRef.getSampler().getSlotConfig(selectedRowIndex);
        cfg.attackSec = (float)atkSlider.getValue();
        cfg.decaySec = (float)decSlider.getValue();
        cfg.sustainLevel = (float)susSlider.getValue();
        cfg.releaseSec = (float)relSlider.getValue();
        slotRef.getSampler().setSlotConfig(selectedRowIndex, cfg);
    }

    void handleMidiNote(int noteNum) {
        if (learningSlotIndex >= 0 && learningSlotIndex < 8) {
            auto* row = rows[learningSlotIndex];
            auto cfg = slotRef.getSampler().getSlotConfig(learningSlotIndex);

            if (learnedLow < 0) {
                learnedLow = noteNum;
                learnedHigh = noteNum;
                cfg.rootNote = noteNum;
            } else {
                learnedLow = std::min(learnedLow, noteNum);
                learnedHigh = std::max(learnedHigh, noteNum);
            }

            cfg.keyLow = learnedLow;
            cfg.keyHigh = learnedHigh;
            slotRef.getSampler().setSlotConfig(learningSlotIndex, cfg);

            row->updateUI();

            if (learningSlotIndex == selectedRowIndex) {
                selectRow(selectedRowIndex);
            }
        }
    }

private:
    RackSlot& slotRef;
    std::function<void()> closeCallback;

    juce::TextButton enableBtn;
    juce::TextButton closeBtn{"CLOSE"};
    juce::TextButton helpBtn{"Help"};

    juce::Label learnHeader, fileHeader, volHeader, ccHeader, modeHeader, pitchHeader, rootHeader, rangeHeader;

    juce::OwnedArray<SamplerSlotRow> rows;
    WaveformSpliceEditor spliceEditor;
    juce::Rectangle<int> adsrBounds;
    juce::Label adsrHeader;
    juce::Label atkLabel, decLabel, susLabel, relLabel;
    juce::Slider atkSlider, decSlider, susSlider, relSlider;

    int selectedRowIndex = 0;
    int learningSlotIndex = -1;
    int learnedLow = -1;
    int learnedHigh = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SamplerComponent)
};
