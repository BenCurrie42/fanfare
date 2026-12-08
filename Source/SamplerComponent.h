#pragma once

#include <JuceHeader.h>
#include "RackSlot.h"
#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "WaveformSpliceEditor.h"
#include "HelpLauncher.h"
#include "SamplerDragPayloads.h"
#include "ThemeManager.h"

class SamplerSlotRow : public juce::Component,
                       public juce::FileDragAndDropTarget {
public:
    SamplerSlotRow(RackSlot& slot, int slotIndex, int ownerStripIdx = -1)
        : slotRef(slot), idx(slotIndex), ownerStripIndex(ownerStripIdx),
          padBadge(slotIndex, [this] { if (onRowSelected) onRowSelected(); }, [this] { startPadDrag(); })
    {
        addAndMakeVisible(padBadge);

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

        dropButton.setButtonText("+ Load Audio or Drop File");
        Fanfare::setButtonRole(dropButton, Fanfare::ButtonRole::PluginSlot);
        dropButton.onClick = [this] {
            if (onRowSelected) onRowSelected();
            chooseFile();
        };
        dropButton.onStartPadDrag = [this] { startPadDrag(); };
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

        rangeLoEditor.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain));
        rangeLoEditor.setJustification(juce::Justification::centred);
        rangeLoEditor.setInputRestrictions(4);
        rangeLoEditor.setTooltip("Low key (type note e.g. C2, or drag pad/handles on Stage Keyboard below)");
        rangeLoEditor.onReturnKey = [this] { commitRangeEditor(true); };
        rangeLoEditor.onFocusLost = [this] { commitRangeEditor(true); };
        addAndMakeVisible(rangeLoEditor);

        rangeHiEditor.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::plain));
        rangeHiEditor.setJustification(juce::Justification::centred);
        rangeHiEditor.setInputRestrictions(4);
        rangeHiEditor.setTooltip("High key (type note e.g. G3, or drag pad/handles on Stage Keyboard below)");
        rangeHiEditor.onReturnKey = [this] { commitRangeEditor(false); };
        rangeHiEditor.onFocusLost = [this] { commitRangeEditor(false); };
        addAndMakeVisible(rangeHiEditor);

        fullRangeBtn.setButtonText("FULL");
        fullRangeBtn.setTooltip("Reset pad key range to full keyboard (C-1 - G9)");
        Fanfare::setButtonRole(fullRangeBtn, Fanfare::ButtonRole::Subtle);
        fullRangeBtn.onClick = [this] {
            if (onRowSelected) onRowSelected();
            keyLowVal = 0;
            keyHighVal = 127;
            updateConfig();
            updateUI();
        };
        addAndMakeVisible(fullRangeBtn);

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
        if (!rangeDashBounds.isEmpty()) {
            g.setColour(ThemeManager::get(Theme::Role::textDim));
            g.setFont(BoutiqueLookAndFeel::monoFont(11.0f, true));
            g.drawText("-", rangeDashBounds, juce::Justification::centred, false);
        }
    }

    void resized() override {
        auto bounds = getLocalBounds().reduced(2);
        padBadge.setBounds(bounds.removeFromLeft(44).reduced(2, 3));
        learnBtn.setBounds(bounds.removeFromLeft(20).reduced(2));
        clearBtn.setBounds(bounds.removeFromRight(25).reduced(2));

        auto rangeArea = bounds.removeFromRight(144);
        rangeLoEditor.setBounds(rangeArea.removeFromLeft(46).reduced(1, 3));
        rangeDashBounds = rangeArea.removeFromLeft(8);
        rangeHiEditor.setBounds(rangeArea.removeFromLeft(46).reduced(1, 3));
        rangeArea.removeFromLeft(2);
        fullRangeBtn.setBounds(rangeArea.reduced(1, 3));

        rootSlider.setBounds(bounds.removeFromRight(48).reduced(2));
        pitchSlider.setBounds(bounds.removeFromRight(48).reduced(2));
        loopBtn.setBounds(bounds.removeFromRight(54).reduced(2));
        volCcBtn.setBounds(bounds.removeFromRight(48).reduced(2));
        volSlider.setBounds(bounds.removeFromRight(48).reduced(2));
        dropButton.setBounds(bounds.reduced(2));
    }

    bool isInterestedInFileDrag(const juce::StringArray& files) override {
        if (files.size() > 0)
            return Fanfare::SamplerPadDragPayload::isSupportedAudioFile(juce::File(files[0]));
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
            padBadge.setSelected(s);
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
        const bool hasFile = cfg.wavPath.isNotEmpty();
        dropButton.setHasSampleLoaded(hasFile);
        if (hasFile) {
            juce::File f(cfg.wavPath);
            dropButton.setButtonText(f.getFileName());
            dropButton.setTooltip("Click to replace sample, or drag down onto Stage Keyboard to assign key");
            dropButton.getProperties().set("hasPlugin", true);
            dropButton.getProperties().set("slotAccent", (juce::int64)ThemeManager::get(Theme::Role::ok).getARGB());
        } else {
            dropButton.setButtonText("+ Load Audio or Drop File");
            dropButton.setTooltip("Load an audio sample (.wav, .aif, .flac, .ogg, .mp3)");
            dropButton.getProperties().set("hasPlugin", false);
            dropButton.getProperties().remove("slotAccent");
        }
        dropButton.repaint();

        volSlider.setValue(cfg.volume, juce::dontSendNotification);
        pitchSlider.setValue(cfg.pitchOffsetSemitones, juce::dontSendNotification);
        rootSlider.setValue(cfg.rootNote, juce::dontSendNotification);
        keyLowVal = juce::jlimit(0, 127, cfg.keyLow);
        keyHighVal = juce::jlimit(keyLowVal, 127, cfg.keyHigh);
        rangeLoEditor.setText(noteToText(keyLowVal), juce::dontSendNotification);
        rangeHiEditor.setText(noteToText(keyHighVal), juce::dontSendNotification);
        fullRangeBtn.setEnabled(!(keyLowVal == 0 && keyHighVal == 127));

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
    void startPadDrag() {
        auto* container = juce::DragAndDropContainer::findParentDragContainerFor(this);
        if (container == nullptr)
            return;
        const auto cfg = slotRef.getSampler().getSlotConfig(idx);
        const juce::String sampleName =
            cfg.wavPath.isNotEmpty() ? juce::File(cfg.wavPath).getFileName() : juce::String();
        container->startDragging(
            Fanfare::SamplerPadDragPayload::toVar(ownerStripIndex, idx, sampleName),
            this, Fanfare::SamplerPadDragPayload::createDragBadge(idx, sampleName), true);
    }

    struct PadDragBadge final : public juce::Component,
                                public juce::SettableTooltipClient {
        PadDragBadge(int padIdxToUse, std::function<void()> onSelectCb, std::function<void()> onDragCb)
            : padIdx(padIdxToUse), onSelect(std::move(onSelectCb)), onDrag(std::move(onDragCb)) {
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
            setTooltip("Drag PAD " + juce::String(padIdx + 1) +
                       " onto Stage Keyboard to assign key (Shift+drop expands range)");
        }

        void setSelected(bool s) {
            if (selected != s) {
                selected = s;
                repaint();
            }
        }

        void paint(juce::Graphics& g) override {
            const auto b = getLocalBounds().toFloat().reduced(0.5f);
            g.setColour(ThemeManager::get(Theme::Role::panelAlt));
            g.fillRoundedRectangle(b, 3.0f);
            g.setColour(selected ? ThemeManager::get(Theme::Role::accent)
                                 : ThemeManager::get(Theme::Role::border));
            g.drawRoundedRectangle(b, 3.0f, 1.0f);

            // Tactile 2x3 grip dots on the left
            g.setColour(ThemeManager::get(Theme::Role::textFaint));
            const float gx = b.getX() + 3.5f;
            const float midY = b.getCentreY();
            for (int row = -1; row <= 1; ++row) {
                for (int col = 0; col < 2; ++col) {
                    g.fillEllipse(gx + (float)col * 3.0f, midY + (float)row * 3.5f - 1.0f, 1.8f, 1.8f);
                }
            }

            g.setColour(selected ? ThemeManager::get(Theme::Role::accent)
                                 : ThemeManager::get(Theme::Role::engrave));
            g.setFont(BoutiqueLookAndFeel::condensedFont(11.5f, 0.03f));
            g.drawText("P" + juce::String(padIdx + 1),
                       b.withTrimmedLeft(10.0f).withTrimmedRight(2.0f),
                       juce::Justification::centred, false);
        }

        void mouseDown(const juce::MouseEvent&) override {
            dragStarted = false;
            if (onSelect) onSelect();
        }

        void mouseDrag(const juce::MouseEvent& e) override {
            if (!dragStarted && e.getDistanceFromDragStart() >= 4) {
                dragStarted = true;
                if (onDrag) onDrag();
            }
        }

        void mouseUp(const juce::MouseEvent&) override {
            dragStarted = false;
        }

        int padIdx = 0;
        bool selected = false;
        bool dragStarted = false;
        std::function<void()> onSelect;
        std::function<void()> onDrag;
    };

    struct DraggableSampleSlotButton final : public juce::TextButton {
        void setHasSampleLoaded(bool loaded) noexcept { hasSampleLoaded = loaded; }

        void mouseDown(const juce::MouseEvent& e) override {
            dragStarted = false;
            juce::TextButton::mouseDown(e);
        }

        void mouseDrag(const juce::MouseEvent& e) override {
            if (hasSampleLoaded && !dragStarted && e.getDistanceFromDragStart() >= 5) {
                dragStarted = true;
                setState(juce::Button::buttonNormal);
                if (onStartPadDrag) onStartPadDrag();
                return;
            }
            if (!dragStarted)
                juce::TextButton::mouseDrag(e);
        }

        void mouseUp(const juce::MouseEvent& e) override {
            if (dragStarted) {
                dragStarted = false;
                setState(juce::Button::buttonNormal);
                return;
            }
            juce::TextButton::mouseUp(e);
        }

        std::function<void()> onStartPadDrag;
        bool hasSampleLoaded = false;
        bool dragStarted = false;
    };

    void chooseFile() {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Select an audio sample...",
            juce::File::getSpecialLocation(juce::File::userHomeDirectory),
            "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3"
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
        cfg.keyLow = juce::jlimit(0, 127, keyLowVal);
        cfg.keyHigh = juce::jlimit(cfg.keyLow, 127, keyHighVal);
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
        const int curLow = keyLowVal;
        const int curHigh = keyHighVal;
        const double parsed = noteFromText(ed.getText());
        if (parsed < 0.0) {
            ed.setText(noteToText(isLow ? curLow : curHigh), juce::dontSendNotification);
            return;
        }
        const int v = (int)parsed;
        int lo = isLow ? v : curLow;
        int hi = isLow ? curHigh : v;
        if (lo > hi) {
            if (isLow) hi = lo;
            else lo = hi;
        }
        keyLowVal = juce::jlimit(0, 127, lo);
        keyHighVal = juce::jlimit(keyLowVal, 127, hi);
        updateConfig();
        rangeLoEditor.setText(noteToText(keyLowVal), juce::dontSendNotification);
        rangeHiEditor.setText(noteToText(keyHighVal), juce::dontSendNotification);
        fullRangeBtn.setEnabled(!(keyLowVal == 0 && keyHighVal == 127));
    }

    RackSlot& slotRef;
    int idx;
    int ownerStripIndex = -1;
    int keyLowVal = 0;
    int keyHighVal = 127;
    juce::Rectangle<int> rangeDashBounds;

    PadDragBadge padBadge;
    juce::TextButton learnBtn;
    DraggableSampleSlotButton dropButton;
    juce::Slider volSlider;
    juce::TextButton volCcBtn;
    juce::TextButton loopBtn;
    juce::Slider pitchSlider;
    juce::Slider rootSlider;
    juce::TextEditor rangeLoEditor;
    juce::TextEditor rangeHiEditor;
    juce::TextButton fullRangeBtn;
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
    SamplerComponent(RackSlot& slot, std::function<void()> onClose, int ownerStripIdx = -1)
        : slotRef(slot), closeCallback(onClose), ownerStripIndex(ownerStripIdx),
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
            auto* row = new SamplerSlotRow(slotRef, i, ownerStripIndex);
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

        auto headerArea = bounds.removeFromTop(20).reduced(2, 0);
        headerArea.removeFromLeft(44);
        learnHeader.setBounds(headerArea.removeFromLeft(20));
        headerArea.removeFromRight(25);

        rangeHeader.setBounds(headerArea.removeFromRight(144));
        rootHeader.setBounds(headerArea.removeFromRight(48));
        pitchHeader.setBounds(headerArea.removeFromRight(48));
        modeHeader.setBounds(headerArea.removeFromRight(54));
        ccHeader.setBounds(headerArea.removeFromRight(48));
        volHeader.setBounds(headerArea.removeFromRight(48));
        headerArea.removeFromLeft(4);
        fileHeader.setBounds(headerArea);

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
        if (onPadSelected)
            onPadSelected(idx);
    }

    std::function<void(int)> onPadSelected;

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

    void updateForHostBounds(juce::Rectangle<int> hostArea) {
        const int targetW = juce::jmax(560, juce::jmin(hostArea.getWidth() - 28, 740));
        const int targetH = juce::jmax(360, juce::jmin(hostArea.getHeight() - 16, 580));
        if (!dragger.userMoved) {
            setBounds(hostArea.withSizeKeepingCentre(targetW, targetH));
        } else {
            auto b = getBounds().withSize(targetW, targetH);
            const int minX = hostArea.getX();
            const int maxX = juce::jmax(minX, hostArea.getRight() - targetW);
            const int minY = hostArea.getY();
            const int maxY = juce::jmax(minY, hostArea.getBottom() - targetH);
            setBounds(juce::jlimit(minX, maxX, b.getX()),
                      juce::jlimit(minY, maxY, b.getY()), targetW, targetH);
        }
    }

    void refreshFromModel(int selectPadIdx = -1) {
        const bool on = slotRef.getSampler().enabled.load();
        enableBtn.setToggleState(on, juce::dontSendNotification);
        enableBtn.setButtonText(on ? "SAMPLER: ON" : "SAMPLER: OFF");
        Fanfare::setButtonRole(enableBtn, on ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
        enableBtn.repaint();

        for (auto* row : rows) {
            if (row != nullptr)
                row->updateUI();
        }
        if (selectPadIdx >= 0 && selectPadIdx < 8)
            selectRow(selectPadIdx);
        else
            selectRow(selectedRowIndex);
    }

    void mouseDown(const juce::MouseEvent& e) override {
        dragger.beginDrag(*this, e, 48);
    }

    void mouseDrag(const juce::MouseEvent& e) override {
        dragger.continueDrag(*this, e);
    }

    void mouseUp(const juce::MouseEvent&) override {
        dragger.endDrag();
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
    int ownerStripIndex = -1;
    Fanfare::OverlayDragger dragger;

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
