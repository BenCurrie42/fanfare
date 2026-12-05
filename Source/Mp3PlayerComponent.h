#pragma once

#include <JuceHeader.h>
#include "Mp3PlayerProcessor.h"
#include "ThemeManager.h"
#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "ChannelStripComponent.h"
#include "YoutubeDownloadManager.h"
#include "MidiLearnBus.h"
#include "SetupMidiTriggers.h"

class Mp3ContextButton : public juce::TextButton {
public:
    std::function<void()> onRightClick;

    void mouseDown(const juce::MouseEvent& e) override {
        if (e.mods.isPopupMenu() || e.mods.isRightButtonDown()) {
            if (onRightClick) onRightClick();
            return;
        }
        juce::TextButton::mouseDown(e);
    }
};

class Mp3PlayerComponent : public juce::Component,
                           public juce::Timer,
                           public juce::ListBoxModel,
                           public juce::FileDragAndDropTarget {
public:
    Mp3PlayerComponent(Mp3PlayerProcessor& proc, int strip, std::function<void()> onClose)
        : processor(proc), stripIndex(strip), closeCallback(onClose),
          levelerMeter(processor.getLevelerReference())
    {
        setOpaque(true);
        setWantsKeyboardFocus(true);

        // Header Title & Close
        titleLabel.setText("FANFARE DUAL-DECK DJ & BREAK MUSIC", juce::dontSendNotification);
        titleLabel.setFont(juce::FontOptions("Barlow Condensed", 15.5f, juce::Font::bold));
        titleLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::text));
        addAndMakeVisible(titleLabel);

        closeBtn.setButtonText("CLOSE");
        Fanfare::setButtonRole(closeBtn, Fanfare::ButtonRole::Danger);
        closeBtn.onClick = [this] {
            if (closeCallback) closeCallback();
        };
        addAndMakeVisible(closeBtn);
        Fanfare::styleHelpButton(helpBtn, "#break-music", "Open the Break Music & Dual-Deck DJ section of the User's Manual");
        addAndMakeVisible(helpBtn);

        modeDjBtn.setButtonText("DJ BREAK");
        modeDjBtn.setTooltip("Dual-Deck DJ & Break Music mode (crossfader, Auto-DJ, playlist banks)");
        modeDjBtn.onClick = [this] {
            processor.setPlayerMode(Mp3PlayerProcessor::PlayerMode::DjBreak);
            updateModeVisibility();
        };
        addAndMakeVisible(modeDjBtn);

        modeBackingBtn.setButtonText("BACKING TRACK");
        modeBackingBtn.setTooltip("Stage-safe Backing Track Engine (Auto-Stop, Split FOH/IEM, Transpose, Section Markers, Count-In)");
        modeBackingBtn.onClick = [this] {
            processor.setPlayerMode(Mp3PlayerProcessor::PlayerMode::BackingTrack);
            updateModeVisibility();
        };
        addAndMakeVisible(modeBackingBtn);

        // 1. Preset Playlist Banks (1..6)
        for (int i = 0; i < 6; ++i) {
            auto btn = std::make_unique<Mp3ContextButton>();
            int bankIdx = i;
            btn->setButtonText(getBankButtonLabel(bankIdx));
            btn->setTooltip("Left-Click: Load & Play Bank " + juce::String(bankIdx + 1) + "\nRight-Click: Assign Music Folder / Rename");
            btn->onClick = [this, bankIdx] {
                processor.loadBank(bankIdx, true);
                updateBankButtonsState();
                listBox.updateContent();
                updateTrackUI();
            };
            btn->onRightClick = [this, bankIdx] {
                showBankContextMenu(bankIdx);
            };
            addAndMakeVisible(*btn);
            bankButtons.push_back(std::move(btn));
        }

        // 2. DECK A Controls
        deckALabel.setText("DECK A // IDLE", juce::dontSendNotification);
        deckALabel.setFont(juce::FontOptions("Barlow Condensed", 13.5f, juce::Font::bold));
        deckALabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::iem));
        addAndMakeVisible(deckALabel);

        deckABpmLabel.setText("-- BPM", juce::dontSendNotification);
        deckABpmLabel.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::bold));
        deckABpmLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::iem));
        deckABpmLabel.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(deckABpmLabel);

        deckALoadBtn.setButtonText("LOAD A...");
        Fanfare::setButtonRole(deckALoadBtn, Fanfare::ButtonRole::Standard);
        deckALoadBtn.setTooltip("Select audio file to load into Deck A");
        deckALoadBtn.onClick = [this] { chooseFileForDeck(0); };
        addAndMakeVisible(deckALoadBtn);

        deckATrackLabel.setText("No file loaded in Deck A", juce::dontSendNotification);
        deckATrackLabel.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        deckATrackLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::text));
        addAndMakeVisible(deckATrackLabel);

        deckATimeLabel.setText("00:00 / 00:00", juce::dontSendNotification);
        deckATimeLabel.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.0f, juce::Font::plain));
        deckATimeLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textDim));
        addAndMakeVisible(deckATimeLabel);

        deckAPosSlider.setSliderStyle(juce::Slider::LinearHorizontal);
        deckAPosSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        deckAPosSlider.setRange(0.0, 1.0, 0.001);
        deckAPosSlider.onValueChange = [this] {
            if (isScrubbingA && processor.getDeckLength(0) > 0.0) {
                processor.setDeckPosition(0, deckAPosSlider.getValue() * processor.getDeckLength(0));
            }
        };
        deckAPosSlider.onDragStart = [this] { isScrubbingA = true; };
        deckAPosSlider.onDragEnd = [this] { isScrubbingA = false; };
        addAndMakeVisible(deckAPosSlider);

        deckASetInBtn.setButtonText("SET IN");
        deckASetInBtn.setTooltip("Set Cue-In point to current playhead (skips intro chatter/silence)");
        Fanfare::setButtonRole(deckASetInBtn, Fanfare::ButtonRole::Standard);
        deckASetInBtn.onClick = [this] { processor.setDeckCueIn(0); updateTrackUI(); };
        addAndMakeVisible(deckASetInBtn);

        deckASetOutBtn.setButtonText("SET OUT");
        deckASetOutBtn.setTooltip("Set Cue-Out point to current playhead (triggers Auto-DJ early crossfade)");
        Fanfare::setButtonRole(deckASetOutBtn, Fanfare::ButtonRole::Standard);
        deckASetOutBtn.onClick = [this] { processor.setDeckCueOut(0); updateTrackUI(); };
        addAndMakeVisible(deckASetOutBtn);

        deckAClrCueBtn.setButtonText("CLR");
        deckAClrCueBtn.setTooltip("Clear In/Out Cue points for this track");
        deckAClrCueBtn.onClick = [this] { processor.clearDeckCues(0); updateTrackUI(); };
        addAndMakeVisible(deckAClrCueBtn);

        // Transport buttons use the same glyph set as the tablet web remote
        // (app.js: play &#9658;, pause &#10074;&#10074;); stop is U+25A0. All are
        // core-font glyphs, and UTF-8 escapes keep the source ASCII (MSVC would
        // mangle raw \u literals to "?" in narrow strings under the default
        // codepage).
        deckAPlayBtn.setButtonText(juce::String::fromUTF8("\xE2\x96\xBA")); // ►
        deckAPlayBtn.setTooltip("Play Deck A");
        Fanfare::setButtonRole(deckAPlayBtn, Fanfare::ButtonRole::Primary);
        deckAPlayBtn.onClick = [this] { processor.playDeck(0); updateTrackUI(); };
        addAndMakeVisible(deckAPlayBtn);

        deckAPauseBtn.setButtonText(juce::String::fromUTF8("\xE2\x9D\x9A\xE2\x9D\x9A")); // ❚❚
        deckAPauseBtn.setTooltip("Pause Deck A");
        deckAPauseBtn.onClick = [this] { processor.pauseDeck(0); updateTrackUI(); };
        addAndMakeVisible(deckAPauseBtn);

        deckAStopBtn.setButtonText(juce::String::fromUTF8("\xE2\x96\xA0")); // ■
        deckAStopBtn.setTooltip("Stop Deck A");
        deckAStopBtn.onClick = [this] { processor.stopDeck(0); updateTrackUI(); };
        addAndMakeVisible(deckAStopBtn);

        deckASyncBtn.setButtonText("SYNC TO B");
        deckASyncBtn.setTooltip("Lock Deck A tempo to Deck B");
        Fanfare::setButtonRole(deckASyncBtn, Fanfare::ButtonRole::Standard);
        deckASyncBtn.onClick = [this] {
            processor.syncDeckToOther(0);
            updateTrackUI();
        };
        addAndMakeVisible(deckASyncBtn);

        // 3. DECK B Controls
        deckBLabel.setText("DECK B // IDLE", juce::dontSendNotification);
        deckBLabel.setFont(juce::FontOptions("Barlow Condensed", 13.5f, juce::Font::bold));
        deckBLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::foh));
        addAndMakeVisible(deckBLabel);

        deckBBpmLabel.setText("-- BPM", juce::dontSendNotification);
        deckBBpmLabel.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.5f, juce::Font::bold));
        deckBBpmLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::foh));
        deckBBpmLabel.setJustificationType(juce::Justification::centredRight);
        addAndMakeVisible(deckBBpmLabel);

        deckBLoadBtn.setButtonText("LOAD B...");
        Fanfare::setButtonRole(deckBLoadBtn, Fanfare::ButtonRole::Standard);
        deckBLoadBtn.setTooltip("Select audio file to load into Deck B");
        deckBLoadBtn.onClick = [this] { chooseFileForDeck(1); };
        addAndMakeVisible(deckBLoadBtn);

        deckBTrackLabel.setText("No file loaded in Deck B", juce::dontSendNotification);
        deckBTrackLabel.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        deckBTrackLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::text));
        addAndMakeVisible(deckBTrackLabel);

        deckBTimeLabel.setText("00:00 / 00:00", juce::dontSendNotification);
        deckBTimeLabel.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 11.0f, juce::Font::plain));
        deckBTimeLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textDim));
        addAndMakeVisible(deckBTimeLabel);

        deckBPosSlider.setSliderStyle(juce::Slider::LinearHorizontal);
        deckBPosSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        deckBPosSlider.setRange(0.0, 1.0, 0.001);
        deckBPosSlider.onValueChange = [this] {
            if (isScrubbingB && processor.getDeckLength(1) > 0.0) {
                processor.setDeckPosition(1, deckBPosSlider.getValue() * processor.getDeckLength(1));
            }
        };
        deckBPosSlider.onDragStart = [this] { isScrubbingB = true; };
        deckBPosSlider.onDragEnd = [this] { isScrubbingB = false; };
        addAndMakeVisible(deckBPosSlider);

        deckBSetInBtn.setButtonText("SET IN");
        deckBSetInBtn.setTooltip("Set Cue-In point to current playhead (skips intro chatter/silence)");
        Fanfare::setButtonRole(deckBSetInBtn, Fanfare::ButtonRole::Standard);
        deckBSetInBtn.onClick = [this] { processor.setDeckCueIn(1); updateTrackUI(); };
        addAndMakeVisible(deckBSetInBtn);

        deckBSetOutBtn.setButtonText("SET OUT");
        deckBSetOutBtn.setTooltip("Set Cue-Out point to current playhead (triggers Auto-DJ early crossfade)");
        Fanfare::setButtonRole(deckBSetOutBtn, Fanfare::ButtonRole::Standard);
        deckBSetOutBtn.onClick = [this] { processor.setDeckCueOut(1); updateTrackUI(); };
        addAndMakeVisible(deckBSetOutBtn);

        deckBClrCueBtn.setButtonText("CLR");
        deckBClrCueBtn.setTooltip("Clear In/Out Cue points for this track");
        deckBClrCueBtn.onClick = [this] { processor.clearDeckCues(1); updateTrackUI(); };
        addAndMakeVisible(deckBClrCueBtn);

        deckBPlayBtn.setButtonText(juce::String::fromUTF8("\xE2\x96\xBA")); // ►
        deckBPlayBtn.setTooltip("Play Deck B");
        Fanfare::setButtonRole(deckBPlayBtn, Fanfare::ButtonRole::Primary);
        deckBPlayBtn.onClick = [this] { processor.playDeck(1); updateTrackUI(); };
        addAndMakeVisible(deckBPlayBtn);

        deckBPauseBtn.setButtonText(juce::String::fromUTF8("\xE2\x9D\x9A\xE2\x9D\x9A")); // ❚❚
        deckBPauseBtn.setTooltip("Pause Deck B");
        deckBPauseBtn.onClick = [this] { processor.pauseDeck(1); updateTrackUI(); };
        addAndMakeVisible(deckBPauseBtn);

        deckBStopBtn.setButtonText(juce::String::fromUTF8("\xE2\x96\xA0")); // ■
        deckBStopBtn.setTooltip("Stop Deck B");
        deckBStopBtn.onClick = [this] { processor.stopDeck(1); updateTrackUI(); };
        addAndMakeVisible(deckBStopBtn);

        deckBSyncBtn.setButtonText("SYNC TO A");
        deckBSyncBtn.setTooltip("Lock Deck B tempo to Deck A");
        Fanfare::setButtonRole(deckBSyncBtn, Fanfare::ButtonRole::Standard);
        deckBSyncBtn.onClick = [this] {
            processor.syncDeckToOther(1);
            updateTrackUI();
        };
        addAndMakeVisible(deckBSyncBtn);

        // 4. Center Crossfader Section
        fadeToABtn.setButtonText("<< FADE A");
        fadeToABtn.setTooltip("Trigger smooth crossfade to Deck A");
        fadeToABtn.onClick = [this] { processor.triggerCrossfadeToDeck(0); };
        addAndMakeVisible(fadeToABtn);

        crossfaderSlider.setSliderStyle(juce::Slider::LinearHorizontal);
        crossfaderSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        crossfaderSlider.setRange(0.0, 1.0, 0.001);
        crossfaderSlider.setValue(0.0, juce::dontSendNotification);
        crossfaderSlider.setTooltip("DJ Equal-Power Crossfader (Left = Deck A, Right = Deck B)");
        crossfaderSlider.onValueChange = [this] {
            if (isManualCrossfading) {
                processor.setManualCrossfadePos((float)crossfaderSlider.getValue());
            }
        };
        crossfaderSlider.onDragStart = [this] { isManualCrossfading = true; };
        crossfaderSlider.onDragEnd = [this] { isManualCrossfading = false; };
        addAndMakeVisible(crossfaderSlider);

        fadeToBBtn.setButtonText("FADE B >>");
        fadeToBBtn.setTooltip("Trigger smooth crossfade to Deck B");
        fadeToBBtn.onClick = [this] { processor.triggerCrossfadeToDeck(1); };
        addAndMakeVisible(fadeToBBtn);

        // Sync Mode Toggle (Clean Vinyl Resampler vs Key-Lock Time-Stretcher)
        updateSyncModeBtnState();
        syncModeBtn.setTooltip("Left-Click to switch DJ Sync Mode:\n- VINYL (CLEAN): High-fidelity continuous resampling (0 artifacts, punchy kick drums, 100% studio clean)\n- KEY-LOCK: WSOLA time-stretching with pitch preservation");
        syncModeBtn.onClick = [this] {
            auto cur = processor.getSyncMode();
            auto next = (cur == Mp3PlayerProcessor::SyncMode::CleanVinyl) 
                ? Mp3PlayerProcessor::SyncMode::KeyLock 
                : Mp3PlayerProcessor::SyncMode::CleanVinyl;
            processor.setSyncMode(next);
            updateSyncModeBtnState();
        };
        addAndMakeVisible(syncModeBtn);

        // Beat-Sync Toggle
        beatSyncBtn.setButtonText(processor.isBeatSyncEnabled() ? "BEAT-SYNC: ON" : "BEAT-SYNC: OFF");
        beatSyncBtn.setTooltip("Automatically match tempo and quantize downbeats during crossfades");
        Fanfare::setButtonRole(beatSyncBtn, processor.isBeatSyncEnabled() ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
        beatSyncBtn.onClick = [this] {
            bool bs = !processor.isBeatSyncEnabled();
            processor.setBeatSyncEnabled(bs);
            beatSyncBtn.setButtonText(bs ? "BEAT-SYNC: ON" : "BEAT-SYNC: OFF");
            Fanfare::setButtonRole(beatSyncBtn, bs ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
            beatSyncBtn.repaint();
        };
        addAndMakeVisible(beatSyncBtn);

        // Auto-DJ Toggle
        autoDjBtn.setButtonText(processor.isAutoDjEnabled() ? "AUTO-DJ: ON" : "AUTO-DJ: OFF");
        autoDjBtn.setTooltip("Automatically crossfade to next song 5s before track ends with zero dead air");
        Fanfare::setButtonRole(autoDjBtn, processor.isAutoDjEnabled() ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
        autoDjBtn.onClick = [this] {
            bool adj = !processor.isAutoDjEnabled();
            processor.setAutoDjEnabled(adj);
            autoDjBtn.setButtonText(adj ? "AUTO-DJ: ON" : "AUTO-DJ: OFF");
            Fanfare::setButtonRole(autoDjBtn, adj ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
            autoDjBtn.repaint();
        };
        addAndMakeVisible(autoDjBtn);

        // Crossfade Duration Selector
        updateCrossfadeBtnText();
        crossfadeBtn.setTooltip("Click to cycle Crossfade Duration (Cut, 2s, 4s, 6s, 8s)");
        crossfadeBtn.onClick = [this] {
            float dur = processor.getCrossfadeDuration();
            if (dur <= 0.1f) dur = 2.0f;
            else if (dur <= 2.1f) dur = 4.0f;
            else if (dur <= 4.1f) dur = 6.0f;
            else if (dur <= 6.1f) dur = 8.0f;
            else dur = 0.0f;
            processor.setCrossfadeDuration(dur);
            updateCrossfadeBtnText();
        };
        addAndMakeVisible(crossfadeBtn);

        // 5. Right Master Volume & Auto-Leveler Column
        levelerBtn.setButtonText(processor.isLevelerEnabled() ? "LEVEL: ON" : "LEVEL: OFF");
        levelerBtn.setTooltip("Auto-normalize track volumes across your playlist");
        Fanfare::setButtonRole(levelerBtn, processor.isLevelerEnabled() ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
        levelerBtn.onClick = [this] {
            bool lev = !processor.isLevelerEnabled();
            processor.setLevelerEnabled(lev);
            levelerBtn.setButtonText(lev ? "LEVEL: ON" : "LEVEL: OFF");
            Fanfare::setButtonRole(levelerBtn, lev ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
            levelerBtn.repaint();
        };
        addAndMakeVisible(levelerBtn);
        addAndMakeVisible(levelerMeter);

        volLabel.setText("GAIN", juce::dontSendNotification);
        volLabel.setFont(juce::FontOptions("Barlow Condensed", 12.0f, juce::Font::bold));
        volLabel.setJustificationType(juce::Justification::centred);
        volLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::engrave));
        addAndMakeVisible(volLabel);

        volSlider.setSliderStyle(juce::Slider::LinearVertical);
        volSlider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 48, 16);
        volSlider.setRange(0.0, 1.5, 0.01);
        volSlider.setValue(processor.getGain(), juce::dontSendNotification);
        volSlider.setTooltip("Master MP3 Output Gain");
        volSlider.onValueChange = [this] { processor.setGain((float)volSlider.getValue()); };
        addAndMakeVisible(volSlider);

        // 6. Bottom Shared Playlist ListBox
        listBox.setModel(this);
        listBox.setRowHeight(24);
        listBox.setColour(juce::ListBox::backgroundColourId, ThemeManager::get(Theme::Role::sunken));
        listBox.setColour(juce::ListBox::outlineColourId, ThemeManager::get(Theme::Role::border));
        listBox.setOutlineThickness(1);
        addAndMakeVisible(listBox);

        // 7. Bottom Action Toolbar
        addFilesBtn.setButtonText("Add Files...");
        addFilesBtn.onClick = [this] { chooseFiles(); };
        addAndMakeVisible(addFilesBtn);

        addFolderBtn.setButtonText("Add Folder...");
        addFolderBtn.onClick = [this] { chooseFolder(); };
        addAndMakeVisible(addFolderBtn);

        moveUpBtn.setButtonText("^ Up");
        moveUpBtn.setTooltip("Move selected song UP (Shortcut: Alt+Up)");
        moveUpBtn.onClick = [this] { moveSelectedUp(); };
        addAndMakeVisible(moveUpBtn);

        moveDownBtn.setButtonText("v Dn");
        moveDownBtn.setTooltip("Move selected song DOWN (Shortcut: Alt+Down)");
        moveDownBtn.onClick = [this] { moveSelectedDown(); };
        addAndMakeVisible(moveDownBtn);

        smartArrangeBtn.setButtonText("SMART ARRANGE");
        smartArrangeBtn.setTooltip("Intelligently arrange playlist sequence by BPM (Smooth Ramp, Minimal Jump, Energy Wave, Fit Duration)");
        Fanfare::setButtonRole(smartArrangeBtn, Fanfare::ButtonRole::Primary);
        smartArrangeBtn.onClick = [this] { showSmartArrangeMenu(); };
        addAndMakeVisible(smartArrangeBtn);

        grabYoutubeBtn.setButtonText("GRAB YOUTUBE");
        grabYoutubeBtn.setTooltip("Paste YouTube link, pick destination folder, and convert directly to MP3 192k");
        Fanfare::setButtonRole(grabYoutubeBtn, Fanfare::ButtonRole::Standard);
        grabYoutubeBtn.onClick = [this] { promptYoutubeDownload(); };
        addAndMakeVisible(grabYoutubeBtn);

        loadToDeckABtn.setButtonText("TO DECK A");
        Fanfare::setButtonRole(loadToDeckABtn, Fanfare::ButtonRole::Standard);
        loadToDeckABtn.onClick = [this] {
            int sel = listBox.getSelectedRow();
            if (sel >= 0 && sel < (int)processor.getPlaylist().size()) {
                processor.loadFileToDeck(0, processor.getPlaylist()[sel].file, false);
                updateTrackUI();
            }
        };
        addAndMakeVisible(loadToDeckABtn);

        loadToDeckBBtn.setButtonText("TO DECK B");
        Fanfare::setButtonRole(loadToDeckBBtn, Fanfare::ButtonRole::Standard);
        loadToDeckBBtn.onClick = [this] {
            int sel = listBox.getSelectedRow();
            if (sel >= 0 && sel < (int)processor.getPlaylist().size()) {
                processor.loadFileToDeck(1, processor.getPlaylist()[sel].file, false);
                updateTrackUI();
            }
        };
        addAndMakeVisible(loadToDeckBBtn);

        removeBtn.setButtonText("REMOVE");
        Fanfare::setButtonRole(removeBtn, Fanfare::ButtonRole::Danger);
        removeBtn.onClick = [this] {
            int selected = listBox.getSelectedRow();
            if (selected >= 0) {
                processor.removeTrack(selected);
                listBox.updateContent();
                updateTrackUI();
            }
        };
        addAndMakeVisible(removeBtn);

        clearBtn.setButtonText("CLEAR");
        Fanfare::setButtonRole(clearBtn, Fanfare::ButtonRole::Danger);
        clearBtn.onClick = [this] {
            processor.clearPlaylist();
            listBox.updateContent();
            updateTrackUI();
        };
        addAndMakeVisible(clearBtn);

        savePlaylistBtn.setButtonText("Save...");
        savePlaylistBtn.onClick = [this] { savePlaylist(); };
        addAndMakeVisible(savePlaylistBtn);

        loadPlaylistBtn.setButtonText("Load...");
        loadPlaylistBtn.onClick = [this] { loadPlaylist(); };
        addAndMakeVisible(loadPlaylistBtn);

        exportBtn.setButtonText("EXPORT");
        exportBtn.setTooltip("Export library metadata (CSV, JSON, Extended M3U, SQLite DB Backup)");
        Fanfare::setButtonRole(exportBtn, Fanfare::ButtonRole::Standard);
        exportBtn.onClick = [this] { showExportMenu(); };
        addAndMakeVisible(exportBtn);

        updateBankButtonsState();
        updateTrackUI();
        initBackingTrackControls();
        startTimerHz(20);
    }

    ~Mp3PlayerComponent() override {
        stopTimer();
        Fanfare::MidiLearnBus::getInstance().disarmIfOwner(this);
    }

    void updateSyncModeBtnState() {
        bool isVinyl = (processor.getSyncMode() == Mp3PlayerProcessor::SyncMode::CleanVinyl);
        syncModeBtn.setButtonText(isVinyl ? "MODE: VINYL (CLEAN)" : "MODE: KEY-LOCK");
        Fanfare::setButtonRole(syncModeBtn, isVinyl ? Fanfare::ButtonRole::Standard : Fanfare::ButtonRole::Primary);
        syncModeBtn.repaint();
    }

    bool keyPressed(const juce::KeyPress& key) override {
        if (key.getModifiers().isAltDown()) {
            if (key.isKeyCode(juce::KeyPress::upKey)) {
                moveSelectedUp();
                return true;
            }
            if (key.isKeyCode(juce::KeyPress::downKey)) {
                moveSelectedDown();
                return true;
            }
        }
        if (key.isKeyCode(juce::KeyPress::deleteKey) || key.isKeyCode(juce::KeyPress::backspaceKey)) {
            int sel = listBox.getSelectedRow();
            if (sel >= 0) {
                processor.removeTrack(sel);
                listBox.updateContent();
                updateTrackUI();
                return true;
            }
        }
        return juce::Component::keyPressed(key);
    }

    void moveSelectedUp() {
        int sel = listBox.getSelectedRow();
        if (sel > 0 && sel < (int)processor.getPlaylist().size()) {
            processor.moveTrack(sel, sel - 1);
            listBox.updateContent();
            listBox.selectRow(sel - 1);
            updateTrackUI();
        }
    }

    void moveSelectedDown() {
        int sel = listBox.getSelectedRow();
        if (sel >= 0 && sel < (int)processor.getPlaylist().size() - 1) {
            processor.moveTrack(sel, sel + 1);
            listBox.updateContent();
            listBox.selectRow(sel + 1);
            updateTrackUI();
        }
    }

    void moveSelectedToTop() {
        int sel = listBox.getSelectedRow();
        if (sel > 0 && sel < (int)processor.getPlaylist().size()) {
            processor.moveTrack(sel, 0);
            listBox.updateContent();
            listBox.selectRow(0);
            updateTrackUI();
        }
    }

    void moveSelectedToBottom() {
        int sel = listBox.getSelectedRow();
        int last = (int)processor.getPlaylist().size() - 1;
        if (sel >= 0 && sel < last) {
            processor.moveTrack(sel, last);
            listBox.updateContent();
            listBox.selectRow(last);
            updateTrackUI();
        }
    }

    void showSmartArrangeMenu() {
        juce::PopupMenu m;
        m.addItem(1, "Smooth BPM Ramp (Low -> High)");
        m.addItem(2, "Smooth BPM Ramp (High -> Low)");
        m.addItem(3, "Minimal Tempo Step (Smooth Flow)");
        m.addItem(4, "Energy Wave (Build & Peak)");
        m.addSeparator();
        m.addItem(5, "Fit Playlist to 30 Minutes");
        m.addItem(6, "Fit Playlist to 45 Minutes");
        m.addItem(7, "Fit Playlist to 60 Minutes");

        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        m.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&smartArrangeBtn), [safeThis](int result) {
            if (safeThis == nullptr) return;
            if (result == 1) {
                safeThis->processor.sortPlaylistByBpm(true);
            } else if (result == 2) {
                safeThis->processor.sortPlaylistByBpm(false);
            } else if (result == 3) {
                safeThis->processor.sortPlaylistMinimalDelta(0);
            } else if (result == 4) {
                safeThis->processor.sortPlaylistEnergyWave();
            } else if (result == 5) {
                safeThis->processor.fitPlaylistToDuration(30.0);
            } else if (result == 6) {
                safeThis->processor.fitPlaylistToDuration(45.0);
            } else if (result == 7) {
                safeThis->processor.fitPlaylistToDuration(60.0);
            }
            safeThis->listBox.updateContent();
            safeThis->updateTrackUI();
        });
    }

    void showExportMenu() {
        juce::PopupMenu menu;
        menu.addSectionHeader("EXPORT LIBRARY & BACKUP");
        menu.addItem(1, "Export to CSV (Excel / Spreadsheet)");
        menu.addItem(2, "Export to JSON (Portable Backup)");
        menu.addItem(3, "Export Extended M3U Playlist (With Cue Points)");
        menu.addItem(4, "Backup SQLite Database (.db Snapshot)");
        menu.addSeparator();
        menu.addSectionHeader("IMPORT DATA");
        menu.addItem(5, "Import Library Metadata from CSV...");

        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&exportBtn), [safeThis](int result) {
            if (safeThis == nullptr) return;
            if (result == 1) {
                // Export CSV
                safeThis->fileChooser = std::make_unique<juce::FileChooser>(
                    "Export Fanfare Library to CSV...",
                    safeThis->processor.getLastFolder().getChildFile("fanfare_library_export.csv"),
                    "*.csv"
                );
                safeThis->fileChooser->launchAsync(
                    juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                    [](const juce::FileChooser& fc) {
                        auto file = fc.getResult();
                        if (file != juce::File()) {
                            if (Fanfare::LibraryDatabase::getInstance().exportToCsv(file)) {
                                auto* alert = new juce::AlertWindow("CSV Export Successful", "Exported " + juce::String(Fanfare::LibraryDatabase::getInstance().getTrackCount()) + " tracks to:\n" + file.getFullPathName(), juce::AlertWindow::InfoIcon);
                                alert->addButton("OK", 1);
                                alert->enterModalState(true, nullptr, true);
                            }
                        }
                    }
                );
            } else if (result == 2) {
                // Export JSON
                safeThis->fileChooser = std::make_unique<juce::FileChooser>(
                    "Export Fanfare Library to JSON...",
                    safeThis->processor.getLastFolder().getChildFile("fanfare_library_export.json"),
                    "*.json"
                );
                safeThis->fileChooser->launchAsync(
                    juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                    [](const juce::FileChooser& fc) {
                        auto file = fc.getResult();
                        if (file != juce::File()) {
                            if (Fanfare::LibraryDatabase::getInstance().exportToJson(file)) {
                                auto* alert = new juce::AlertWindow("JSON Export Successful", "Exported JSON backup to:\n" + file.getFullPathName(), juce::AlertWindow::InfoIcon);
                                alert->addButton("OK", 1);
                                alert->enterModalState(true, nullptr, true);
                            }
                        }
                    }
                );
            } else if (result == 3) {
                // Export Extended M3U
                safeThis->fileChooser = std::make_unique<juce::FileChooser>(
                    "Export Extended M3U Playlist...",
                    safeThis->processor.getLastFolder().getChildFile("fanfare_playlist_export.m3u"),
                    "*.m3u"
                );
                safeThis->fileChooser->launchAsync(
                    juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                    [](const juce::FileChooser& fc) {
                        auto file = fc.getResult();
                        if (file != juce::File()) {
                            if (Fanfare::LibraryDatabase::getInstance().exportToM3u(file)) {
                                auto* alert = new juce::AlertWindow("M3U Export Successful", "Exported Extended M3U playlist to:\n" + file.getFullPathName(), juce::AlertWindow::InfoIcon);
                                alert->addButton("OK", 1);
                                alert->enterModalState(true, nullptr, true);
                            }
                        }
                    }
                );
            } else if (result == 4) {
                // Backup SQLite Database
                safeThis->fileChooser = std::make_unique<juce::FileChooser>(
                    "Backup SQLite Library Database...",
                    safeThis->processor.getLastFolder().getChildFile("fanfare_library_backup.db"),
                    "*.db"
                );
                safeThis->fileChooser->launchAsync(
                    juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                    [](const juce::FileChooser& fc) {
                        auto file = fc.getResult();
                        if (file != juce::File()) {
                            if (Fanfare::LibraryDatabase::getInstance().backupDatabase(file)) {
                                auto* alert = new juce::AlertWindow("Database Backup Successful", "Live SQLite database backup created at:\n" + file.getFullPathName(), juce::AlertWindow::InfoIcon);
                                alert->addButton("OK", 1);
                                alert->enterModalState(true, nullptr, true);
                            }
                        }
                    }
                );
            } else if (result == 5) {
                // Import CSV
                safeThis->fileChooser = std::make_unique<juce::FileChooser>(
                    "Import Library Metadata from CSV...",
                    safeThis->processor.getLastFolder(),
                    "*.csv"
                );
                safeThis->fileChooser->launchAsync(
                    juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                    [safeThis](const juce::FileChooser& fc) {
                        if (safeThis == nullptr) return;
                        auto file = fc.getResult();
                        if (file.existsAsFile()) {
                            if (Fanfare::LibraryDatabase::getInstance().importFromCsv(file)) {
                                safeThis->processor.loadBpmCache();
                                safeThis->listBox.updateContent();
                                safeThis->updateTrackUI();
                                auto* alert = new juce::AlertWindow("CSV Import Successful", "Successfully imported library metadata from:\n" + file.getFullPathName(), juce::AlertWindow::InfoIcon);
                                alert->addButton("OK", 1);
                                alert->enterModalState(true, nullptr, true);
                            }
                        }
                    }
                );
            }
        });
    }

    // ListBoxModel Callbacks
    int getNumRows() override {
        return (int)processor.getPlaylist().size();
    }

    void paintListBoxItem(int rowNumber, juce::Graphics& g, int width, int height, bool rowIsSelected) override {
        if (rowNumber < 0 || rowNumber >= (int)processor.getPlaylist().size()) return;

        const auto& playlist = processor.getPlaylist();
        const auto& track = playlist[rowNumber];

        if (rowIsSelected) {
            g.setColour(ThemeManager::get(Theme::Role::accent).withAlpha(0.18f));
            g.fillRoundedRectangle(2.0f, 1.0f, (float)width - 4.0f, (float)height - 2.0f, 3.0f);
        }

        // Deck A or Deck B indicators
        bool isDeckA = (processor.isDeckLoaded(0) && processor.getDeckATrack().file == track.file);
        bool isDeckB = (processor.isDeckLoaded(1) && processor.getDeckBTrack().file == track.file);

        if (isDeckA && isDeckB) {
            g.setColour(ThemeManager::get(Theme::Role::accent));
        } else if (isDeckA) {
            g.setColour(ThemeManager::get(Theme::Role::iem));
        } else if (isDeckB) {
            g.setColour(ThemeManager::get(Theme::Role::foh));
        } else {
            g.setColour(ThemeManager::get(Theme::Role::text));
        }

        g.setFont(juce::FontOptions(12.0f, (isDeckA || isDeckB) ? juce::Font::bold : juce::Font::plain));

        juce::String deckTag;
        if (isDeckA) deckTag += "[DECK A] ";
        if (isDeckB) deckTag += "[DECK B] ";

        juce::String text = juce::String(rowNumber + 1) + ". " + deckTag + track.title;
        g.drawText(text, 8, 0, width - 260, height, juce::Justification::centredLeft, true);

        // Cue Trim Indicator Tag
        if (track.hasCues()) {
            juce::String cueTag = "[TRIM: " + formatTime(track.cueInSeconds) + "->" + formatTime(track.getEffectiveEnd()) + "]";
            g.setColour(ThemeManager::get(Theme::Role::ok));
            g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
            g.drawText(cueTag, width - 255, 0, 105, height, juce::Justification::centredLeft, true);
        }

        // BPM Text & Delta from previous track
        juce::String bpmStr;
        if (track.bpm > 0.0f) {
            bpmStr = juce::String((int)std::round(track.bpm)) + " BPM";
            if (rowNumber > 0 && playlist[rowNumber - 1].bpm > 0.0f) {
                float delta = track.bpm - playlist[rowNumber - 1].bpm;
                if (std::abs(delta) >= 1.0f) {
                    bpmStr += (delta > 0 ? " (+" : " (") + juce::String((int)std::round(delta)) + ")";
                }
            }
        } else {
            bpmStr = "-- BPM";
        }
        g.setColour(ThemeManager::get(Theme::Role::accent).withAlpha(0.85f));
        g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
        g.drawText(bpmStr, width - 145, 0, 75, height, juce::Justification::centredRight, true);

        // Effective Duration text
        double effDur = track.getEffectiveDuration();
        int mins = (int)(effDur / 60);
        int secs = (int)std::fmod(effDur, 60.0);
        juce::String durStr = juce::String::formatted("%02d:%02d", mins, secs);

        g.setColour(track.hasCues() ? ThemeManager::get(Theme::Role::ok) : ThemeManager::get(Theme::Role::textDim));
        g.setFont(juce::FontOptions(12.0f));
        g.drawText(durStr, width - 65, 0, 55, height, juce::Justification::centredRight, true);
    }

    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override {
        if (row >= 0 && row < (int)processor.getPlaylist().size()) {
            processor.playTrack(row, true);
            updateTrackUI();
            listBox.repaint();
        }
    }

    void listBoxItemClicked(int row, const juce::MouseEvent& e) override {
        if (e.mods.isPopupMenu() || e.mods.isRightButtonDown()) {
            showTrackContextMenu(row);
        }
    }

    void showTrackContextMenu(int trackIdx) {
        if (trackIdx < 0 || trackIdx >= (int)processor.getPlaylist().size()) return;
        const auto& track = processor.getPlaylist()[trackIdx];

        juce::PopupMenu m;
        m.addItem(1, "Load into Deck A");
        m.addItem(2, "Load into Deck B");
        m.addSeparator();
        m.addItem(3, "Play Now (Crossfade)");
        m.addSeparator();
        m.addItem(4, "Move Up (Alt+Up)");
        m.addItem(5, "Move Down (Alt+Down)");
        m.addItem(6, "Move to Top");
        m.addItem(7, "Move to Bottom");
        m.addSeparator();
        m.addItem(8, "Set / Edit Track BPM (" + (track.bpm > 0 ? juce::String((int)std::round(track.bpm)) : "None") + ")...");
        m.addSeparator();
        m.addItem(11, "Set Cue-In from Deck A (" + formatTime(processor.getDeckPosition(0)) + ")");
        m.addItem(12, "Set Cue-Out from Deck A (" + formatTime(processor.getDeckPosition(0)) + ")");
        m.addItem(13, "Set Cue-In from Deck B (" + formatTime(processor.getDeckPosition(1)) + ")");
        m.addItem(14, "Set Cue-Out from Deck B (" + formatTime(processor.getDeckPosition(1)) + ")");
        m.addItem(15, "Clear Cue Points");
        m.addSeparator();
        m.addItem(9, "Reveal File in Windows Explorer");
        m.addItem(10, "Remove from Playlist");

        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        m.showMenuAsync(juce::PopupMenu::Options(), [safeThis, trackIdx, track](int result) {
            if (safeThis == nullptr) return;
            if (result == 1) {
                safeThis->processor.loadFileToDeck(0, track.file, false);
                safeThis->updateTrackUI();
                safeThis->listBox.repaint();
            } else if (result == 2) {
                safeThis->processor.loadFileToDeck(1, track.file, false);
                safeThis->updateTrackUI();
                safeThis->listBox.repaint();
            } else if (result == 3) {
                safeThis->processor.playTrack(trackIdx, true);
                safeThis->updateTrackUI();
                safeThis->listBox.repaint();
            } else if (result == 4) {
                safeThis->moveSelectedUp();
            } else if (result == 5) {
                safeThis->moveSelectedDown();
            } else if (result == 6) {
                safeThis->moveSelectedToTop();
            } else if (result == 7) {
                safeThis->moveSelectedToBottom();
            } else if (result == 8) {
                safeThis->promptEditBpm(trackIdx);
            } else if (result == 11) {
                safeThis->processor.setTrackCueIn(trackIdx, safeThis->processor.getDeckPosition(0));
                safeThis->updateTrackUI();
            } else if (result == 12) {
                safeThis->processor.setTrackCueOut(trackIdx, safeThis->processor.getDeckPosition(0));
                safeThis->updateTrackUI();
            } else if (result == 13) {
                safeThis->processor.setTrackCueIn(trackIdx, safeThis->processor.getDeckPosition(1));
                safeThis->updateTrackUI();
            } else if (result == 14) {
                safeThis->processor.setTrackCueOut(trackIdx, safeThis->processor.getDeckPosition(1));
                safeThis->updateTrackUI();
            } else if (result == 15) {
                safeThis->processor.clearTrackCues(trackIdx);
                safeThis->updateTrackUI();
            } else if (result == 9) {
                YoutubeDownloadManager::openFolderInExplorer(track.file.getParentDirectory());
            } else if (result == 10) {
                safeThis->processor.removeTrack(trackIdx);
                safeThis->listBox.updateContent();
                safeThis->updateTrackUI();
            }
        });
    }

    void promptEditBpm(int trackIdx) {
        if (trackIdx < 0 || trackIdx >= (int)processor.getPlaylist().size()) return;
        float curBpm = processor.getPlaylist()[trackIdx].bpm;

        auto* alert = new juce::AlertWindow("Edit Track BPM", "Enter exact BPM for: " + processor.getPlaylist()[trackIdx].title, juce::AlertWindow::QuestionIcon);
        alert->addTextEditor("bpm", curBpm > 0.0f ? juce::String(curBpm, 1) : "120.0");
        alert->addButton("Save BPM", 1, juce::KeyPress(juce::KeyPress::returnKey));
        alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        juce::Component::SafePointer<juce::AlertWindow> safeAlert(alert);
        alert->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, safeAlert, trackIdx](int result) {
            if (safeThis != nullptr && safeAlert != nullptr && result == 1) {
                float bpm = (float)safeAlert->getTextEditorContents("bpm").getDoubleValue();
                if (bpm >= 40.0f && bpm <= 250.0f) {
                    safeThis->processor.setTrackBpm(trackIdx, bpm);
                    safeThis->updateTrackUI();
                }
            }
        }), true);
    }

    // Drag and Drop
    bool isInterestedInFileDrag(const juce::StringArray& files) override {
        for (const auto& f : files) {
            juce::String ext = juce::File(f).getFileExtension().toLowerCase();
            if (ext == ".mp3" || ext == ".wav" || ext == ".flac" || ext == ".ogg" || ext == ".aiff" || ext == ".m4a" || ext == ".aac") {
                return true;
            }
        }
        return false;
    }

    void filesDropped(const juce::StringArray& files, int, int) override {
        for (const auto& f : files) {
            processor.addFile(juce::File(f));
        }
        listBox.updateContent();
        updateTrackUI();
    }

    void showBankContextMenu(int bankIdx) {
        if (bankIdx < 0 || bankIdx >= (int)processor.getBanks().size()) return;

        juce::PopupMenu m;
        m.addItem(1, "Assign Music Folder to Preset " + juce::String(bankIdx + 1) + "...");
        m.addItem(2, "Rename Preset Button (" + processor.getBanks()[bankIdx].name + ")...");
        m.addItem(3, "Open Preset Folder in Windows Explorer");
        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        m.showMenuAsync(juce::PopupMenu::Options(), [safeThis, bankIdx](int result) {
            if (safeThis == nullptr) return;
            if (result == 1) {
                safeThis->fileChooser = std::make_unique<juce::FileChooser>(
                    "Select Music Folder for " + safeThis->processor.getBanks()[bankIdx].name + "...",
                    safeThis->processor.getLastFolder()
                );
                safeThis->fileChooser->launchAsync(
                    juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                    [safeThis, bankIdx](const juce::FileChooser& fc) {
                        if (safeThis == nullptr) return;
                        auto dir = fc.getResult();
                        if (dir.isDirectory()) {
                            safeThis->processor.assignBankFolder(bankIdx, dir);
                            safeThis->updateBankButtonsState();
                        }
                    }
                );
            } else if (result == 2) {
                safeThis->promptRenameBank(bankIdx);
            } else if (result == 3) {
                juce::File folder(safeThis->processor.getBanks()[bankIdx].folderPath);
                if (folder.isDirectory()) {
                    YoutubeDownloadManager::openFolderInExplorer(folder);
                } else {
                    YoutubeDownloadManager::openFolderInExplorer(safeThis->processor.getLastFolder());
                }
            }
        });
    }

    void promptRenameBank(int bankIdx) {
        auto* alert = new juce::AlertWindow("Rename Preset Bank", "Enter new name for Preset " + juce::String(bankIdx + 1) + ":", juce::AlertWindow::QuestionIcon);
        alert->addTextEditor("name", processor.getBanks()[bankIdx].name);
        alert->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
        alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        juce::Component::SafePointer<juce::AlertWindow> safeAlert(alert);
        alert->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, safeAlert, bankIdx](int result) {
            if (safeThis != nullptr && safeAlert != nullptr && result == 1) {
                juce::String newName = safeAlert->getTextEditorContents("name").trim();
                if (newName.isNotEmpty()) {
                    juce::File folder(safeThis->processor.getBanks()[bankIdx].folderPath);
                    safeThis->processor.assignBankFolder(bankIdx, folder, newName);
                    safeThis->updateBankButtonsState();
                }
            }
        }), true);
    }

    void chooseFileForDeck(int deckId) {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Select Audio File for Deck " + juce::String(deckId == 0 ? "A" : "B") + "...",
            processor.getLastFolder(),
            "*.mp3;*.wav;*.flac;*.ogg;*.aiff;*.m4a;*.aac"
        );
        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        fileChooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safeThis, deckId](const juce::FileChooser& fc) {
                if (safeThis == nullptr) return;
                auto file = fc.getResult();
                if (file.existsAsFile()) {
                    safeThis->processor.loadFileToDeck(deckId, file, false);
                    safeThis->updateTrackUI();
                    safeThis->listBox.repaint();
                }
            }
        );
    }

    juce::String getBankButtonLabel(int bankIdx) {
        const auto& banks = processor.getBanks();
        if (bankIdx >= 0 && bankIdx < (int)banks.size()) {
            return juce::String(bankIdx + 1) + ": " + banks[bankIdx].name;
        }
        return "BANK " + juce::String(bankIdx + 1);
    }

    void updateBankButtonsState() {
        int activeBank = processor.getActiveBankIndex();
        for (int i = 0; i < (int)bankButtons.size(); ++i) {
            bankButtons[i]->setButtonText(getBankButtonLabel(i));
            bool isCurrentBank = (i == activeBank);
            Fanfare::setButtonRole(*bankButtons[i], isCurrentBank ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
            bankButtons[i]->repaint();
        }
    }

    void updateCrossfadeBtnText() {
        float dur = processor.getCrossfadeDuration();
        if (dur <= 0.1f) crossfadeBtn.setButtonText("XFADE: CUT");
        else crossfadeBtn.setButtonText("XFADE: " + juce::String((int)dur) + "s");
    }

    void paint(juce::Graphics& g) override {
        Fanfare::ModalFrame::paintOverlayScrimAndPanel(
            g, getLocalBounds(), getLocalBounds(), "", 42);

        if (!deckABounds.isEmpty() && processor.getPlayerMode() == Mp3PlayerProcessor::PlayerMode::DjBreak) {
            auto aRect = deckABounds.toFloat();
            Fanfare::ModalFrame::paintRecessedWell(g, aRect, 3.0f);
            g.setColour(ThemeManager::get(Theme::Role::iem));
            g.fillRect(aRect.getX() + 1.0f, aRect.getY() + 1.0f, aRect.getWidth() - 2.0f, 2.5f);
        }

        if (!deckBBounds.isEmpty() && processor.getPlayerMode() == Mp3PlayerProcessor::PlayerMode::DjBreak) {
            auto bRect = deckBBounds.toFloat();
            Fanfare::ModalFrame::paintRecessedWell(g, bRect, 3.0f);
            g.setColour(ThemeManager::get(Theme::Role::foh));
            g.fillRect(bRect.getX() + 1.0f, bRect.getY() + 1.0f, bRect.getWidth() - 2.0f, 2.5f);
        }

        if (processor.getPlayerMode() == Mp3PlayerProcessor::PlayerMode::BackingTrack && !btHeroBounds.isEmpty()) {
            auto hRect = btHeroBounds.toFloat();
            Fanfare::ModalFrame::paintRecessedWell(g, hRect, 4.0f);
            g.setColour(ThemeManager::get(Theme::Role::accent));
            g.fillRect(hRect.getX() + 1.0f, hRect.getY() + 1.0f, hRect.getWidth() - 2.0f, 2.5f);

            if (!btTimelineBounds.isEmpty()) {
                auto tl = btTimelineBounds.toFloat();
                g.setColour(juce::Colours::black.withAlpha(0.45f));
                g.fillRoundedRectangle(tl, 4.0f);
                g.setColour(juce::Colours::white.withAlpha(0.12f));
                g.drawRoundedRectangle(tl, 4.0f, 1.0f);

                double len = processor.getDeckLength(0);
                double pos = processor.getDeckPosition(0);
                if (len > 0.0) {
                    auto markers = processor.getSectionMarkers();
                    int loopIdx = processor.getLoopSectionIndex();
                    if (loopIdx >= 0 && loopIdx < (int)markers.size()) {
                        double s = markers[(size_t)loopIdx].timeSeconds;
                        double e = (loopIdx + 1 < (int)markers.size()) ? markers[(size_t)(loopIdx + 1)].timeSeconds : len;
                        float x1 = tl.getX() + (float)(juce::jlimit(0.0, 1.0, s / len) * tl.getWidth());
                        float x2 = tl.getX() + (float)(juce::jlimit(0.0, 1.0, e / len) * tl.getWidth());
                        g.setColour(ThemeManager::get(Theme::Role::iem).withAlpha(0.22f));
                        g.fillRect(x1, tl.getY() + 2.0f, juce::jmax(2.0f, x2 - x1), tl.getHeight() - 4.0f);
                    }

                    float progW = (float)(juce::jlimit(0.0, 1.0, pos / len) * tl.getWidth());
                    g.setColour(ThemeManager::get(Theme::Role::accent).withAlpha(0.32f));
                    g.fillRoundedRectangle(tl.getX(), tl.getY(), progW, tl.getHeight(), 3.0f);

                    for (size_t i = 0; i < markers.size(); ++i) {
                        float mx = tl.getX() + (float)(juce::jlimit(0.0, 1.0, markers[i].timeSeconds / len) * tl.getWidth());
                        g.setColour(((int)i == loopIdx) ? ThemeManager::get(Theme::Role::iem) : juce::Colour(0xffffbf00));
                        g.drawVerticalLine((int)mx, tl.getY() + 2.0f, tl.getBottom() - 2.0f);
                        g.setFont(10.0f);
                        g.drawText(markers[i].name, (int)mx + 3, (int)tl.getY() + 2, 72, 14, juce::Justification::left, true);
                    }

                    float px = tl.getX() + progW;
                    g.setColour(juce::Colours::white);
                    g.drawVerticalLine((int)px, tl.getY() + 1.0f, tl.getBottom() - 1.0f);
                }
            }
        }
    }

    void resized() override {
        auto area = getLocalBounds().reduced(12);

        // Header Row (Title & Close)
        auto header = area.removeFromTop(26);
        closeBtn.setBounds(header.removeFromRight(56));
        header.removeFromRight(4);
        helpBtn.setBounds(header.removeFromRight(62).reduced(0, 1));
        header.removeFromRight(6);
        modeBackingBtn.setBounds(header.removeFromRight(114).reduced(0, 1));
        header.removeFromRight(2);
        modeDjBtn.setBounds(header.removeFromRight(84).reduced(0, 1));
        header.removeFromRight(8);
        titleLabel.setBounds(header);

        if (processor.getPlayerMode() == Mp3PlayerProcessor::PlayerMode::BackingTrack) {
            layoutBackingTrackMode(area);
            return;
        }

        area.removeFromTop(6);

        // Preset Playlist Banks Row (6 buttons)
        auto bankRow = area.removeFromTop(26);
        int bankW = bankRow.getWidth() / 6;
        for (size_t i = 0; i < bankButtons.size(); ++i) {
            bankButtons[i]->setBounds(bankRow.removeFromLeft(bankW).reduced(2));
        }

        area.removeFromTop(8);

        // Master Output Fader Column on Far Right
        auto faderCol = area.removeFromRight(52);
        volLabel.setBounds(faderCol.removeFromTop(18));
        levelerBtn.setBounds(faderCol.removeFromTop(22));
        faderCol.removeFromTop(4);
        levelerMeter.setBounds(faderCol.removeFromTop(50));
        faderCol.removeFromTop(6);
        volSlider.setBounds(faderCol);

        area.removeFromRight(8);

        // Bottom Playlist Action Buttons — 2 spacious rows instead of 13 crammed into 1
        auto btnRow2 = area.removeFromBottom(28);
        area.removeFromBottom(3);
        auto btnRow1 = area.removeFromBottom(28);

        // Row 1 (6 buttons): Add / Grab / Smart Arrange / Load Decks
        {
            const int n1 = 6;
            const int w1 = btnRow1.getWidth() / n1;
            addFilesBtn.setBounds(btnRow1.removeFromLeft(w1).reduced(2, 1));
            addFolderBtn.setBounds(btnRow1.removeFromLeft(w1).reduced(2, 1));
            grabYoutubeBtn.setBounds(btnRow1.removeFromLeft(w1).reduced(2, 1));
            smartArrangeBtn.setBounds(btnRow1.removeFromLeft(w1).reduced(2, 1));
            loadToDeckABtn.setBounds(btnRow1.removeFromLeft(w1).reduced(2, 1));
            loadToDeckBBtn.setBounds(btnRow1.reduced(2, 1));
        }

        // Row 2 (7 buttons): Reorder / Remove / Clear / Playlist Save-Load-Export
        {
            const int n2 = 7;
            const int w2 = btnRow2.getWidth() / n2;
            moveUpBtn.setBounds(btnRow2.removeFromLeft(w2).reduced(2, 1));
            moveDownBtn.setBounds(btnRow2.removeFromLeft(w2).reduced(2, 1));
            removeBtn.setBounds(btnRow2.removeFromLeft(w2).reduced(2, 1));
            clearBtn.setBounds(btnRow2.removeFromLeft(w2).reduced(2, 1));
            savePlaylistBtn.setBounds(btnRow2.removeFromLeft(w2).reduced(2, 1));
            loadPlaylistBtn.setBounds(btnRow2.removeFromLeft(w2).reduced(2, 1));
            exportBtn.setBounds(btnRow2.reduced(2, 1));
        }

        area.removeFromBottom(8);

        // Dual Deck Area (Top half: Deck A on Left, Deck B on Right)
        auto decksArea = area.removeFromTop(188);
        int deckWidth = (decksArea.getWidth() - 10) / 2;

        deckABounds = decksArea.removeFromLeft(deckWidth);
        decksArea.removeFromLeft(10);
        deckBBounds = decksArea;

        // Layout Deck A Inside deckABounds
        auto aInner = deckABounds.reduced(8);
        auto aHeader = aInner.removeFromTop(22);
        deckALoadBtn.setBounds(aHeader.removeFromRight(75));
        deckABpmLabel.setBounds(aHeader.removeFromRight(80).reduced(4, 0));
        deckALabel.setBounds(aHeader);

        deckATrackLabel.setBounds(aInner.removeFromTop(18));
        deckATimeLabel.setBounds(aInner.removeFromTop(16));
        deckAPosSlider.setBounds(aInner.removeFromTop(16));
        aInner.removeFromTop(2);

        auto aCueRow = aInner.removeFromTop(20);
        int aCueW = aCueRow.getWidth() / 3;
        deckASetInBtn.setBounds(aCueRow.removeFromLeft(aCueW).reduced(2, 0));
        deckASetOutBtn.setBounds(aCueRow.removeFromLeft(aCueW).reduced(2, 0));
        deckAClrCueBtn.setBounds(aCueRow.reduced(2, 0));
        aInner.removeFromTop(4);

        auto aTransport = aInner.removeFromTop(24);
        int aBtnW = aTransport.getWidth() / 4;
        deckAPlayBtn.setBounds(aTransport.removeFromLeft(aBtnW).reduced(2, 0));
        deckAPauseBtn.setBounds(aTransport.removeFromLeft(aBtnW).reduced(2, 0));
        deckAStopBtn.setBounds(aTransport.removeFromLeft(aBtnW).reduced(2, 0));
        deckASyncBtn.setBounds(aTransport.reduced(2, 0));

        // Layout Deck B Inside deckBBounds
        auto bInner = deckBBounds.reduced(8);
        auto bHeader = bInner.removeFromTop(22);
        deckBLoadBtn.setBounds(bHeader.removeFromRight(75));
        deckBBpmLabel.setBounds(bHeader.removeFromRight(80).reduced(4, 0));
        deckBLabel.setBounds(bHeader);

        deckBTrackLabel.setBounds(bInner.removeFromTop(18));
        deckBTimeLabel.setBounds(bInner.removeFromTop(16));
        deckBPosSlider.setBounds(bInner.removeFromTop(16));
        bInner.removeFromTop(2);

        auto bCueRow = bInner.removeFromTop(20);
        int bCueW = bCueRow.getWidth() / 3;
        deckBSetInBtn.setBounds(bCueRow.removeFromLeft(bCueW).reduced(2, 0));
        deckBSetOutBtn.setBounds(bCueRow.removeFromLeft(bCueW).reduced(2, 0));
        deckBClrCueBtn.setBounds(bCueRow.reduced(2, 0));
        bInner.removeFromTop(4);

        auto bTransport = bInner.removeFromTop(24);
        int bBtnW = bTransport.getWidth() / 4;
        deckBPlayBtn.setBounds(bTransport.removeFromLeft(bBtnW).reduced(2, 0));
        deckBPauseBtn.setBounds(bTransport.removeFromLeft(bBtnW).reduced(2, 0));
        deckBStopBtn.setBounds(bTransport.removeFromLeft(bBtnW).reduced(2, 0));
        deckBSyncBtn.setBounds(bTransport.reduced(2, 0));

        area.removeFromTop(6);

        // Center DJ Crossfader Bar (with Sync Mode, Beat-Sync, Auto-DJ, and Duration)
        auto xfadeRow = area.removeFromTop(28);
        fadeToABtn.setBounds(xfadeRow.removeFromLeft(75).reduced(2));
        fadeToBBtn.setBounds(xfadeRow.removeFromRight(75).reduced(2));
        crossfadeBtn.setBounds(xfadeRow.removeFromRight(80).reduced(2));
        autoDjBtn.setBounds(xfadeRow.removeFromRight(95).reduced(2));
        beatSyncBtn.setBounds(xfadeRow.removeFromRight(100).reduced(2));
        syncModeBtn.setBounds(xfadeRow.removeFromRight(135).reduced(2));
        crossfaderSlider.setBounds(xfadeRow.reduced(6, 2));

        area.removeFromTop(6);

        // Shared Playlist ListBox
        listBox.setBounds(area);
    }

    void timerCallback() override {
        if (learningBackingAction && !Fanfare::MidiLearnBus::getInstance().isArmedForOwner(this)) {
            learningBackingAction.reset();
            updateBackingMidiButtons();
        }
        const bool isBacking = (processor.getPlayerMode() == Mp3PlayerProcessor::PlayerMode::BackingTrack);
        if (isBacking) {
            titleLabel.setText("FANFARE BACKING TRACK ENGINE  //  STAGE MODE (AUTO-STOP)", juce::dontSendNotification);
            updateBackingTrackTimerUI();
            return;
        }
        // Update Title with total effective time
        titleLabel.setText("FANFARE DUAL-DECK DJ & BREAK MUSIC  //  " + juce::String((int)processor.getPlaylist().size()) + " Tracks (" + formatTime(processor.getTotalPlaylistEffectiveDuration()) + ")", juce::dontSendNotification);

        // 1. Deck A Updates
        bool isDeckAPlaying = processor.isDeckPlaying(0);
        bool isDeckALoaded = processor.isDeckLoaded(0);
        float gainA = processor.getDeckAGain();
        float bpmA = processor.getDeckBpm(0);
        float ratioA = processor.getDeckTempoRatio(0);

        if (isDeckAPlaying) {
            deckALabel.setText("DECK A // LIVE " + juce::String((int)(gainA * 100)) + "%", juce::dontSendNotification);
            deckALabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::iem));
        } else if (isDeckALoaded) {
            deckALabel.setText("DECK A // PAUSED", juce::dontSendNotification);
            deckALabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::text));
        } else {
            deckALabel.setText("DECK A // EMPTY", juce::dontSendNotification);
            deckALabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::engrave));
        }

        if (bpmA > 0.0f) {
            if (std::abs(ratioA - 1.0f) > 0.005f) {
                float effectiveBpm = bpmA * ratioA;
                deckABpmLabel.setText(juce::String(effectiveBpm, 1) + " BPM (" + (ratioA >= 1.0f ? "+" : "") + juce::String((int)std::round((ratioA - 1.0f) * 100.0f)) + "%)", juce::dontSendNotification);
                deckABpmLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::ok));
            } else {
                deckABpmLabel.setText(juce::String(bpmA, 1) + " BPM", juce::dontSendNotification);
                deckABpmLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::iem));
            }
        } else {
            deckABpmLabel.setText("-- BPM", juce::dontSendNotification);
            deckABpmLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textDim));
        }

        if (isDeckALoaded) {
            deckATrackLabel.setText(processor.getDeckATrack().title, juce::dontSendNotification);
            double posA = processor.getDeckPosition(0);
            double lenA = processor.getDeckLength(0);
            const auto& trkA = processor.getDeckATrack();
            juce::String timeStr = formatTime(posA) + " / " + formatTime(lenA) + " (-" + formatTime(juce::jmax(0.0, lenA - posA)) + ")";
            if (trkA.hasCues()) {
                timeStr += " [IN: " + formatTime(trkA.cueInSeconds) + " | OUT: " + formatTime(trkA.getEffectiveEnd()) + "]";
            }
            deckATimeLabel.setText(timeStr, juce::dontSendNotification);
            if (!isScrubbingA && lenA > 0.0) {
                deckAPosSlider.setValue(posA / lenA, juce::dontSendNotification);
            }
        } else {
            deckATrackLabel.setText("No file loaded in Deck A", juce::dontSendNotification);
            deckATimeLabel.setText("00:00 / 00:00", juce::dontSendNotification);
            deckAPosSlider.setValue(0.0, juce::dontSendNotification);
        }

        // 2. Deck B Updates
        bool isDeckBPlaying = processor.isDeckPlaying(1);
        bool isDeckBLoaded = processor.isDeckLoaded(1);
        float gainB = processor.getDeckBGain();
        float bpmB = processor.getDeckBpm(1);
        float ratioB = processor.getDeckTempoRatio(1);

        if (isDeckBPlaying) {
            deckBLabel.setText("DECK B // LIVE " + juce::String((int)(gainB * 100)) + "%", juce::dontSendNotification);
            deckBLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::foh));
        } else if (isDeckBLoaded) {
            deckBLabel.setText("DECK B // PAUSED", juce::dontSendNotification);
            deckBLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::text));
        } else {
            deckBLabel.setText("DECK B // EMPTY", juce::dontSendNotification);
            deckBLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::engrave));
        }

        if (bpmB > 0.0f) {
            if (std::abs(ratioB - 1.0f) > 0.005f) {
                float effectiveBpm = bpmB * ratioB;
                deckBBpmLabel.setText(juce::String(effectiveBpm, 1) + " BPM (" + (ratioB >= 1.0f ? "+" : "") + juce::String((int)std::round((ratioB - 1.0f) * 100.0f)) + "%)", juce::dontSendNotification);
                deckBBpmLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::ok));
            } else {
                deckBBpmLabel.setText(juce::String(bpmB, 1) + " BPM", juce::dontSendNotification);
                deckBBpmLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::foh));
            }
        } else {
            deckBBpmLabel.setText("-- BPM", juce::dontSendNotification);
            deckBBpmLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textDim));
        }

        if (isDeckBLoaded) {
            deckBTrackLabel.setText(processor.getDeckBTrack().title, juce::dontSendNotification);
            double posB = processor.getDeckPosition(1);
            double lenB = processor.getDeckLength(1);
            const auto& trkB = processor.getDeckBTrack();
            juce::String timeStr = formatTime(posB) + " / " + formatTime(lenB) + " (-" + formatTime(juce::jmax(0.0, lenB - posB)) + ")";
            if (trkB.hasCues()) {
                timeStr += " [IN: " + formatTime(trkB.cueInSeconds) + " | OUT: " + formatTime(trkB.getEffectiveEnd()) + "]";
            }
            deckBTimeLabel.setText(timeStr, juce::dontSendNotification);
            if (!isScrubbingB && lenB > 0.0) {
                deckBPosSlider.setValue(posB / lenB, juce::dontSendNotification);
            }
        } else {
            deckBTrackLabel.setText("No file loaded in Deck B", juce::dontSendNotification);
            deckBTimeLabel.setText("00:00 / 00:00", juce::dontSendNotification);
            deckBPosSlider.setValue(0.0, juce::dontSendNotification);
        }

        // 3. Crossfader Position Update
        if (!isManualCrossfading) {
            float manualPos = processor.getManualCrossfadePos();
            if (manualPos >= 0.0f) {
                crossfaderSlider.setValue(manualPos, juce::dontSendNotification);
            } else {
                int active = processor.getActiveDeckIndex();
                crossfaderSlider.setValue((active == 0) ? 0.0 : 1.0, juce::dontSendNotification);
            }
        }
    }

    void updateTrackUI() {
        listBox.repaint();
    }

    juce::String formatTime(double seconds) {
        int m = (int)(seconds / 60);
        int s = (int)std::fmod(seconds, 60.0);
        return juce::String::formatted("%02d:%02d", m, s);
    }

    void chooseFiles() {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Add Audio Files to Playlist...",
            processor.getLastFolder(),
            "*.mp3;*.wav;*.flac;*.ogg;*.aiff;*.m4a;*.aac"
        );
        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        fileChooser->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectMultipleItems,
            [safeThis](const juce::FileChooser& fc) {
                if (safeThis == nullptr) return;
                auto results = fc.getResults();
                for (const auto& f : results) {
                    safeThis->processor.addFile(f);
                }
                safeThis->listBox.updateContent();
                safeThis->updateTrackUI();
            }
        );
    }

    void chooseFolder() {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Add Music Folder to Playlist...",
            processor.getLastFolder()
        );
        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        fileChooser->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [safeThis](const juce::FileChooser& fc) {
                if (safeThis == nullptr) return;
                auto dir = fc.getResult();
                if (dir.isDirectory()) {
                    safeThis->processor.addFolder(dir);
                    safeThis->listBox.updateContent();
                    safeThis->updateTrackUI();
                }
            }
        );
    }

    void promptYoutubeDownload() {
        juce::File defaultDir = YoutubeDownloadManager::getInstance().getDownloadsDir();
        juce::String currentDest = defaultDir.getFullPathName();

        auto* alert = new juce::AlertWindow(
            "Download Song from YouTube (MP3 192k)",
            "Destination: " + currentDest + "\nPaste YouTube link below:",
            juce::AlertWindow::QuestionIcon
        );
        alert->addTextEditor("url", juce::SystemClipboard::getTextFromClipboard().trim().startsWith("http") ? juce::SystemClipboard::getTextFromClipboard().trim() : "");
        alert->addButton("Look Up & Download", 1, juce::KeyPress(juce::KeyPress::returnKey));
        alert->addButton("Look Up & Play Now", 2);
        alert->addButton("Change Save Folder...", 3);
        alert->addButton("Open Downloads Folder", 4);
        alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        juce::Component::SafePointer<juce::AlertWindow> safeAlert(alert);
        alert->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, safeAlert](int result) {
            if (safeThis == nullptr) return;
            juce::String url = safeAlert != nullptr ? safeAlert->getTextEditorContents("url").trim() : juce::String();

            if (result == 1 || result == 2) {
                bool playNow = (result == 2);
                if (url.isNotEmpty()) {
                    safeThis->deckATrackLabel.setText("Looking up song details: " + url + "...", juce::dontSendNotification);
                    
                    YoutubeDownloadManager::fetchVideoInfoAsync(url, [safeThis, url, playNow](const YoutubeDownloadManager::VideoInfo& info) {
                        if (safeThis == nullptr) return;
                        safeThis->deckATrackLabel.setText(info.success ? ("Found: " + info.title) : "Starting download...", juce::dontSendNotification);
                        safeThis->showDownloadConfirmation(url, info, playNow);
                    });
                }
            } else if (result == 3) {
                safeThis->fileChooser = std::make_unique<juce::FileChooser>(
                    "Select Destination Folder for YouTube Downloads...",
                    YoutubeDownloadManager::getInstance().getDownloadsDir()
                );
                safeThis->fileChooser->launchAsync(
                    juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                    [safeThis](const juce::FileChooser& fc) {
                        if (safeThis == nullptr) return;
                        auto dir = fc.getResult();
                        if (dir.isDirectory()) {
                            YoutubeDownloadManager::getInstance().setDownloadsDir(dir);
                            safeThis->promptYoutubeDownload();
                        }
                    }
                );
            } else if (result == 4) {
                YoutubeDownloadManager::openFolderInExplorer(YoutubeDownloadManager::getInstance().getDownloadsDir());
            }
        }), true);
    }

    void showDownloadConfirmation(const juce::String& url, const YoutubeDownloadManager::VideoInfo& info, bool defaultPlayNow) {
        juce::String msg;
        if (info.success) {
            msg = "Is this the correct song?\n\n"
                  "Track:  " + info.title + "\n";
            if (info.uploader.isNotEmpty()) msg += "Artist/Channel:  " + info.uploader + "\n";
            if (info.duration.isNotEmpty()) msg += "Duration:  " + info.duration + "\n";
            msg += "\nSaved as MP3 192k to:\n" + YoutubeDownloadManager::getInstance().getDownloadsDir().getFullPathName();
        } else {
            msg = "Could not preview song title automatically.\n\nURL: " + url + "\n\nDownload anyway as MP3 192k?";
        }

        auto* confirm = new juce::AlertWindow(
            "Confirm Song Download",
            msg,
            info.success ? juce::AlertWindow::QuestionIcon : juce::AlertWindow::WarningIcon
        );

        if (defaultPlayNow) {
            confirm->addButton("Download & Play Now", 2, juce::KeyPress(juce::KeyPress::returnKey));
            confirm->addButton("Download to Playlist", 1);
        } else {
            confirm->addButton("Download (MP3 192k)", 1, juce::KeyPress(juce::KeyPress::returnKey));
            confirm->addButton("Download & Play Now", 2);
        }
        confirm->addButton("Cancel / Wrong Song", 0, juce::KeyPress(juce::KeyPress::escapeKey));

        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        confirm->enterModalState(true, juce::ModalCallbackFunction::create([safeThis, url](int result) {
            if (safeThis == nullptr) return;
            if (result == 1 || result == 2) {
                bool playNow = (result == 2);
                safeThis->deckATrackLabel.setText("Downloading: " + url + "...", juce::dontSendNotification);
                YoutubeDownloadManager::getInstance().queueDownload(url, playNow, {},
                    [safeThis, playNow](bool success, const juce::File& file, const juce::String& /*title*/, const juce::String& err) {
                        if (safeThis == nullptr) return;
                        if (success && file.existsAsFile()) {
                            safeThis->processor.addFile(file);
                            safeThis->listBox.updateContent();
                            if (playNow) {
                                int newIdx = (int)safeThis->processor.getPlaylist().size() - 1;
                                safeThis->processor.playTrack(newIdx, true);
                            }
                            safeThis->updateTrackUI();
                        } else {
                            auto* errBox = new juce::AlertWindow("Download Failed", err.isNotEmpty() ? err : "Failed to download audio from YouTube URL", juce::AlertWindow::WarningIcon);
                            errBox->addButton("OK", 1);
                            errBox->enterModalState(true, nullptr, true);
                        }
                    },
                    [safeThis](const juce::String& status, float /*progress*/) {
                        if (safeThis != nullptr)
                            safeThis->deckATrackLabel.setText(status, juce::dontSendNotification);
                    }
                );
            }
        }), true);
    }

    void savePlaylist() {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Save Playlist As...",
            processor.getLastFolder().getChildFile("playlist.m3u"),
            "*.m3u;*.json"
        );
        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        fileChooser->launchAsync(
            juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
            [safeThis](const juce::FileChooser& fc) {
                if (safeThis == nullptr) return;
                auto file = fc.getResult();
                if (file != juce::File()) {
                    if (file.getFileExtension().isEmpty()) {
                        file = file.withFileExtension("m3u");
                    }
                    safeThis->processor.savePlaylist(file);
                    safeThis->processor.setLastFolder(file);
                }
            }
        );
    }

    void loadPlaylist() {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Load Playlist...",
            processor.getLastFolder(),
            "*.m3u;*.json"
        );
        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        fileChooser->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safeThis](const juce::FileChooser& fc) {
                if (safeThis == nullptr) return;
                auto file = fc.getResult();
                if (file.existsAsFile()) {
                    safeThis->processor.loadPlaylist(file);
                    safeThis->processor.setLastFolder(file);
                    safeThis->listBox.updateContent();
                    safeThis->updateTrackUI();
                }
            }
        );
    }

    Mp3PlayerProcessor& processor;
    const int stripIndex;
    std::function<void()> closeCallback;

    juce::Label titleLabel;
    juce::TextButton closeBtn;
    juce::TextButton helpBtn{"Help"};
    juce::TextButton modeDjBtn;
    juce::TextButton modeBackingBtn;

    // Backing Track Engine UI
    juce::Rectangle<int> btHeroBounds;
    juce::Rectangle<int> btTimelineBounds;
    juce::Label btTrackLabel;
    juce::Label btRemainingLabel;
    juce::Label btBpmLabel;
    juce::TextButton btLoadBtn;
    Mp3ContextButton btPlayBtn;
    Mp3ContextButton btPauseBtn;
    Mp3ContextButton btFadeStopBtn;
    juce::TextButton btStopBtn;
    juce::TextButton btPitchDownBtn;
    juce::Label btPitchLabel;
    juce::TextButton btPitchUpBtn;
    juce::TextButton btCountInBtn;
    juce::TextButton btSplitBtn;
    juce::TextButton btQuantizeBtn;
    juce::TextButton btAddMarkerBtn;
    juce::TextButton btClearMarkersBtn;
    juce::TextButton btLoopSectionBtn;
    std::vector<std::unique_ptr<juce::TextButton>> btMarkerButtons;

    using BackingAction = SetupMidiTriggers::BackingAction;
    std::optional<BackingAction> learningBackingAction;
    unsigned backingLearnAttempt = 0;

    void updateBackingMidiButtons() {
        btPlayBtn.setButtonText(learningBackingAction == BackingAction::playPause ? "MOVE CC" : "PLAY");
        btFadeStopBtn.setButtonText(learningBackingAction == BackingAction::fadeStop ? "MOVE CC" : "FADE STOP");
    }

    void showBackingMidiMenu(BackingAction action, juce::Component& anchor) {
        const auto key = SetupMidiTriggers::backingTriggerKey(stripIndex, action);
        const auto binding = SetupMidiTriggers::getInstance().getTrigger(key);
        const juce::String actionName = action == BackingAction::playPause ? "Play/Pause" : "Fade Stop";
        const auto armed = Fanfare::MidiLearnBus::getInstance().isArmedForOwner(this)
                        && learningBackingAction == action;
        juce::PopupMenu menu;
        if (binding.number >= 0)
            menu.addSectionHeader(binding.toString() + " / Ch " + juce::String(binding.channel));
        menu.addItem(1, armed ? "Cancel MIDI Learn" : "Learn " + actionName + " MIDI CC");
        menu.addItem(2, "Clear MIDI binding", binding.number >= 0);

        juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor),
                           [safeThis, action, actionName, key, armed](int result) {
            if (safeThis == nullptr || result == 0 ||
                safeThis->processor.getPlayerMode() != Mp3PlayerProcessor::PlayerMode::BackingTrack)
                return;

            auto& bus = Fanfare::MidiLearnBus::getInstance();
            const auto attempt = ++safeThis->backingLearnAttempt;
            bus.disarmIfOwner(safeThis.getComponent());
            safeThis->learningBackingAction.reset();
            if (result == 2) {
                SetupMidiTriggers::getInstance().clearTrigger(key);
            } else if (!armed) {
                safeThis->learningBackingAction = action;
                Fanfare::MidiLearnBus::Target target;
                target.label = "Backing Track " + actionName;
                target.targetId = key;
                target.minimumValue = Fanfare::MidiLearnBus::kTransportPressValue;
                bus.arm(std::move(target), safeThis.getComponent(), [safeThis, key, attempt](int cc, int channel) {
                    if (safeThis == nullptr || safeThis->backingLearnAttempt != attempt)
                        return;
                    safeThis->learningBackingAction.reset();
                    safeThis->updateBackingMidiButtons();
                    if (!SetupMidiTriggers::getInstance().setTrigger(key, {false, cc, channel}, false)) {
                        juce::AlertWindow::showMessageBoxAsync(
                            juce::MessageBoxIconType::WarningIcon, "MIDI CC already assigned",
                            "CC " + juce::String(cc) + " on channel " + juce::String(channel)
                                + " already triggers another action. Choose a different control.");
                    }
                });
            }
            safeThis->updateBackingMidiButtons();
        });
    }

    void initBackingTrackControls() {
        btTrackLabel.setText("No backing track bound to this song", juce::dontSendNotification);
        btTrackLabel.setFont(juce::FontOptions("Barlow Condensed", 18.0f, juce::Font::bold));
        btTrackLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::text));
        addChildComponent(btTrackLabel);

        btRemainingLabel.setText("-00:00", juce::dontSendNotification);
        btRemainingLabel.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 26.0f, juce::Font::bold));
        btRemainingLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::accent));
        btRemainingLabel.setJustificationType(juce::Justification::centredRight);
        addChildComponent(btRemainingLabel);

        btBpmLabel.setText("-- BPM", juce::dontSendNotification);
        btBpmLabel.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::bold));
        btBpmLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::iem));
        addChildComponent(btBpmLabel);

        btLoadBtn.setButtonText("BIND TRACK...");
        Fanfare::setButtonRole(btLoadBtn, Fanfare::ButtonRole::Primary);
        btLoadBtn.onClick = [this] {
            fileChooser = std::make_unique<juce::FileChooser>(
                "Select Backing Track for This Song",
                juce::File::getSpecialLocation(juce::File::userMusicDirectory),
                "*.mp3;*.wav;*.flac;*.ogg;*.aiff;*.m4a");
            juce::Component::SafePointer<Mp3PlayerComponent> safeThis(this);
            fileChooser->launchAsync(
                juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [safeThis](const juce::FileChooser& fc) {
                    if (!safeThis) return;
                    auto file = fc.getResult();
                    if (file.existsAsFile()) {
                        safeThis->processor.setBoundTrackPath(file.getFullPathName());
                        safeThis->processor.loadFileToDeck(0, file, false);
                        safeThis->updateBackingTrackTimerUI();
                        safeThis->repaint();
                    }
                });
        };
        addChildComponent(btLoadBtn);

        btPlayBtn.setButtonText("PLAY");
        btPlayBtn.setTooltip("Play the backing track. Right-click to learn the Play/Pause MIDI CC.");
        btPlayBtn.onRightClick = [this] { showBackingMidiMenu(BackingAction::playPause, btPlayBtn); };
        Fanfare::setButtonRole(btPlayBtn, Fanfare::ButtonRole::Primary);
        btPlayBtn.onClick = [this] { processor.play(); updateBackingTrackTimerUI(); };
        addChildComponent(btPlayBtn);

        btPauseBtn.setButtonText("PAUSE");
        btPauseBtn.setTooltip("Pause the backing track. Right-click to learn the Play/Pause MIDI CC.");
        btPauseBtn.onRightClick = [this] { showBackingMidiMenu(BackingAction::playPause, btPauseBtn); };
        Fanfare::setButtonRole(btPauseBtn, Fanfare::ButtonRole::Standard);
        btPauseBtn.onClick = [this] { processor.pause(); updateBackingTrackTimerUI(); };
        addChildComponent(btPauseBtn);

        btFadeStopBtn.setButtonText("FADE STOP");
        btFadeStopBtn.setTooltip("Fade out and rewind. Right-click to learn the Fade Stop MIDI CC.");
        btFadeStopBtn.onRightClick = [this] { showBackingMidiMenu(BackingAction::fadeStop, btFadeStopBtn); };
        Fanfare::setButtonRole(btFadeStopBtn, Fanfare::ButtonRole::Standard);
        btFadeStopBtn.onClick = [this] { processor.stopWithFadeOut(); updateBackingTrackTimerUI(); };
        addChildComponent(btFadeStopBtn);

        btStopBtn.setButtonText("STOP");
        Fanfare::setButtonRole(btStopBtn, Fanfare::ButtonRole::Danger);
        btStopBtn.onClick = [this] { processor.stopAndRewind(); updateBackingTrackTimerUI(); };
        addChildComponent(btStopBtn);

        btPitchDownBtn.setButtonText("-1 st");
        Fanfare::setButtonRole(btPitchDownBtn, Fanfare::ButtonRole::Standard);
        btPitchDownBtn.onClick = [this] {
            processor.setPitchSemitones(processor.getPitchSemitones() - 1);
            updateBackingTrackTimerUI();
        };
        addChildComponent(btPitchDownBtn);

        btPitchLabel.setText("KEY: 0 st", juce::dontSendNotification);
        btPitchLabel.setJustificationType(juce::Justification::centred);
        btPitchLabel.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 12.0f, juce::Font::bold));
        addChildComponent(btPitchLabel);

        btPitchUpBtn.setButtonText("+1 st");
        Fanfare::setButtonRole(btPitchUpBtn, Fanfare::ButtonRole::Standard);
        btPitchUpBtn.onClick = [this] {
            processor.setPitchSemitones(processor.getPitchSemitones() + 1);
            updateBackingTrackTimerUI();
        };
        addChildComponent(btPitchUpBtn);

        btCountInBtn.setButtonText("COUNT-IN: OFF");
        btCountInBtn.onClick = [this] {
            int next = (processor.getCountInBars() + 1) % 3;
            processor.setCountInBars(next);
            updateBackingTrackTimerUI();
        };
        addChildComponent(btCountInBtn);

        btSplitBtn.setButtonText("ROUTING: STEREO");
        btSplitBtn.onClick = [this] {
            int next = ((int)processor.getSplitRouting() + 1) % 3;
            processor.setSplitRouting((Mp3PlayerProcessor::SplitRouting)next);
            updateBackingTrackTimerUI();
        };
        addChildComponent(btSplitBtn);

        btQuantizeBtn.setButtonText("QUANTIZE: BAR");
        btQuantizeBtn.onClick = [this] {
            processor.setQuantizeMarkers(!processor.isQuantizeMarkers());
            updateBackingTrackTimerUI();
        };
        addChildComponent(btQuantizeBtn);

        btAddMarkerBtn.setButtonText("+ MARKER");
        Fanfare::setButtonRole(btAddMarkerBtn, Fanfare::ButtonRole::Primary);
        btAddMarkerBtn.onClick = [this] {
            static const char* defaultNames[] = { "Intro", "Verse 1", "Chorus 1", "Verse 2", "Bridge", "Solo", "Vamp", "Outro" };
            auto existing = processor.getSectionMarkers();
            int idx = juce::jmin(7, (int)existing.size());
            processor.addSectionMarkerAtPlayhead(defaultNames[idx]);
            updateBackingTrackTimerUI();
            repaint();
        };
        addChildComponent(btAddMarkerBtn);

        btClearMarkersBtn.setButtonText("CLR MARKERS");
        btClearMarkersBtn.onClick = [this] {
            processor.setSectionMarkers({});
            updateBackingTrackTimerUI();
            repaint();
        };
        addChildComponent(btClearMarkersBtn);

        btLoopSectionBtn.setButtonText("LOOP SEC: OFF");
        btLoopSectionBtn.onClick = [this] {
            if (processor.getLoopSectionIndex() >= 0) {
                processor.setLoopSection(-1);
            } else {
                auto mks = processor.getSectionMarkers();
                double pos = processor.getDeckPosition(0);
                int cur = -1;
                for (int i = 0; i < (int)mks.size(); ++i) {
                    if (mks[(size_t)i].timeSeconds <= pos + 0.25) cur = i;
                }
                if (cur >= 0) processor.setLoopSection(cur);
            }
            updateBackingTrackTimerUI();
            repaint();
        };
        addChildComponent(btLoopSectionBtn);

        for (int i = 0; i < 8; ++i) {
            auto mb = std::make_unique<juce::TextButton>();
            mb->onClick = [this, i] {
                if (juce::ModifierKeys::currentModifiers.isShiftDown())
                    processor.setLoopSection(i);
                else
                    processor.jumpToMarker(i);
                updateBackingTrackTimerUI();
                repaint();
            };
            addChildComponent(*mb);
            btMarkerButtons.push_back(std::move(mb));
        }

        updateModeVisibility();
    }

    void updateModeVisibility() {
        const bool isBacking = (processor.getPlayerMode() == Mp3PlayerProcessor::PlayerMode::BackingTrack);
        if (!isBacking && learningBackingAction) {
            ++backingLearnAttempt;
            Fanfare::MidiLearnBus::getInstance().disarmIfOwner(this);
            learningBackingAction.reset();
            updateBackingMidiButtons();
        }
        Fanfare::setButtonRole(modeDjBtn, isBacking ? Fanfare::ButtonRole::Standard : Fanfare::ButtonRole::Primary);
        Fanfare::setButtonRole(modeBackingBtn, isBacking ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);

        for (auto& b : bankButtons) b->setVisible(!isBacking);
        for (auto* c : std::initializer_list<juce::Component*>{
                &deckALabel, &deckABpmLabel, &deckALoadBtn, &deckATrackLabel, &deckATimeLabel, &deckAPosSlider,
                &deckASetInBtn, &deckASetOutBtn, &deckAClrCueBtn, &deckAPlayBtn, &deckAPauseBtn, &deckAStopBtn, &deckASyncBtn,
                &deckBLabel, &deckBBpmLabel, &deckBLoadBtn, &deckBTrackLabel, &deckBTimeLabel, &deckBPosSlider,
                &deckBSetInBtn, &deckBSetOutBtn, &deckBClrCueBtn, &deckBPlayBtn, &deckBPauseBtn, &deckBStopBtn, &deckBSyncBtn,
                &fadeToABtn, &crossfaderSlider, &fadeToBBtn, &syncModeBtn, &beatSyncBtn, &autoDjBtn, &crossfadeBtn,
                &listBox, &addFilesBtn, &addFolderBtn, &moveUpBtn, &moveDownBtn, &smartArrangeBtn, &grabYoutubeBtn,
                &loadToDeckABtn, &loadToDeckBBtn, &removeBtn, &clearBtn, &savePlaylistBtn, &loadPlaylistBtn, &exportBtn }) {
            c->setVisible(!isBacking);
        }

        for (auto* c : std::initializer_list<juce::Component*>{
                &btTrackLabel, &btRemainingLabel, &btBpmLabel, &btLoadBtn,
                &btPlayBtn, &btPauseBtn, &btFadeStopBtn, &btStopBtn,
                &btPitchDownBtn, &btPitchLabel, &btPitchUpBtn,
                &btCountInBtn, &btSplitBtn, &btQuantizeBtn,
                &btAddMarkerBtn, &btClearMarkersBtn, &btLoopSectionBtn }) {
            c->setVisible(isBacking);
        }
        for (auto& mb : btMarkerButtons) mb->setVisible(isBacking);

        resized();
        repaint();
    }

    void layoutBackingTrackMode(juce::Rectangle<int> area) {
        area.removeFromTop(8);
        auto faderCol = area.removeFromRight(56);
        volLabel.setBounds(faderCol.removeFromTop(18));
        levelerBtn.setBounds(faderCol.removeFromTop(22));
        faderCol.removeFromTop(4);
        levelerMeter.setBounds(faderCol.removeFromTop(50));
        faderCol.removeFromTop(6);
        volSlider.setBounds(faderCol);

        area.removeFromRight(10);

        btHeroBounds = area.removeFromTop(210);
        auto inner = btHeroBounds.reduced(12);

        auto topInfo = inner.removeFromTop(36);
        btRemainingLabel.setBounds(topInfo.removeFromRight(140));
        btLoadBtn.setBounds(topInfo.removeFromRight(115).reduced(4, 3));
        btTrackLabel.setBounds(topInfo);

        auto subInfo = inner.removeFromTop(20);
        btBpmLabel.setBounds(subInfo);
        inner.removeFromTop(6);

        btTimelineBounds = inner.removeFromTop(54);
        inner.removeFromTop(10);

        auto transport = inner.removeFromTop(34);
        int tw = transport.getWidth() / 4;
        btPlayBtn.setBounds(transport.removeFromLeft(tw).reduced(3, 0));
        btPauseBtn.setBounds(transport.removeFromLeft(tw).reduced(3, 0));
        btFadeStopBtn.setBounds(transport.removeFromLeft(tw).reduced(3, 0));
        btStopBtn.setBounds(transport.reduced(3, 0));

        inner.removeFromTop(8);
        auto opts = inner.removeFromTop(26);
        btPitchDownBtn.setBounds(opts.removeFromLeft(52).reduced(2, 0));
        btPitchLabel.setBounds(opts.removeFromLeft(78));
        btPitchUpBtn.setBounds(opts.removeFromLeft(52).reduced(2, 0));
        opts.removeFromLeft(10);
        int remW = opts.getWidth() / 3;
        btCountInBtn.setBounds(opts.removeFromLeft(remW).reduced(2, 0));
        btSplitBtn.setBounds(opts.removeFromLeft(remW).reduced(2, 0));
        btQuantizeBtn.setBounds(opts.reduced(2, 0));

        area.removeFromTop(10);
        auto mkCtrlRow = area.removeFromTop(28);
        int cw = mkCtrlRow.getWidth() / 3;
        btAddMarkerBtn.setBounds(mkCtrlRow.removeFromLeft(cw).reduced(2, 0));
        btLoopSectionBtn.setBounds(mkCtrlRow.removeFromLeft(cw).reduced(2, 0));
        btClearMarkersBtn.setBounds(mkCtrlRow.reduced(2, 0));

        area.removeFromTop(8);
        auto row1 = area.removeFromTop(38);
        int mw = row1.getWidth() / 4;
        for (int i = 0; i < 4; ++i)
            btMarkerButtons[i]->setBounds(row1.removeFromLeft(mw).reduced(3, 2));
        area.removeFromTop(4);
        auto row2 = area.removeFromTop(38);
        int mw2 = row2.getWidth() / 4;
        for (int i = 4; i < 8; ++i)
            btMarkerButtons[i]->setBounds(row2.removeFromLeft(mw2).reduced(3, 2));
    }

    void updateBackingTrackTimerUI() {
        bool loaded = processor.isDeckLoaded(0);
        bool playing = processor.isDeckPlaying(0);
        bool counting = processor.isCountingIn();
        double pos = processor.getDeckPosition(0);
        double len = processor.getDeckLength(0);
        double rem = juce::jmax(0.0, len - pos);

        btTrackLabel.setText(loaded ? processor.getDeckATrack().title : "No backing track bound to this song", juce::dontSendNotification);
        btRemainingLabel.setText(counting ? "COUNT..." : ("-" + formatTime(rem)), juce::dontSendNotification);

        float bpm = processor.getDeckBpm(0);
        btBpmLabel.setText(bpm > 0.0f ? (juce::String(bpm, 1) + " BPM   //   Total " + formatTime(len)) : ("Total " + formatTime(len)),
                           juce::dontSendNotification);

        int st = processor.getPitchSemitones();
        btPitchLabel.setText("KEY: " + (st > 0 ? ("+" + juce::String(st)) : juce::String(st)) + " st", juce::dontSendNotification);

        int ci = processor.getCountInBars();
        btCountInBtn.setButtonText(ci == 0 ? "COUNT-IN: OFF" : ("COUNT-IN: " + juce::String(ci) + " BAR" + (ci > 1 ? "S" : "")));

        auto sp = processor.getSplitRouting();
        btSplitBtn.setButtonText(sp == Mp3PlayerProcessor::SplitRouting::Stereo ? "ROUTING: STEREO"
            : (sp == Mp3PlayerProcessor::SplitRouting::LeftFohRightIem ? "SPLIT: L=FOH R=IEM" : "SPLIT: R=FOH L=IEM"));

        btQuantizeBtn.setButtonText(processor.isQuantizeMarkers() ? "QUANTIZE: BAR" : "QUANTIZE: OFF");

        int loopIdx = processor.getLoopSectionIndex();
        int qIdx = processor.getQueuedMarkerIndex();
        auto markers = processor.getSectionMarkers();
        btLoopSectionBtn.setButtonText(loopIdx >= 0 && loopIdx < (int)markers.size()
            ? ("LOOP: " + markers[(size_t)loopIdx].name)
            : "LOOP SEC: OFF");
        Fanfare::setButtonRole(btLoopSectionBtn, loopIdx >= 0 ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);

        for (int i = 0; i < 8; ++i) {
            if (i < (int)markers.size()) {
                btMarkerButtons[i]->setEnabled(true);
                btMarkerButtons[i]->setButtonText(markers[(size_t)i].name + " (" + formatTime(markers[(size_t)i].timeSeconds) + ")");
                bool active = (i == loopIdx || i == qIdx);
                Fanfare::setButtonRole(*btMarkerButtons[i], active ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
            } else {
                btMarkerButtons[i]->setEnabled(false);
                btMarkerButtons[i]->setButtonText("--");
                Fanfare::setButtonRole(*btMarkerButtons[i], Fanfare::ButtonRole::Standard);
            }
        }

        Fanfare::setButtonRole(btPlayBtn, (playing || counting) ? Fanfare::ButtonRole::Primary : Fanfare::ButtonRole::Standard);
        if (playing) repaint();
    }

    void mouseDown(const juce::MouseEvent& e) override {
        scrubBackingTimeline(e);
    }
    void mouseDrag(const juce::MouseEvent& e) override {
        scrubBackingTimeline(e);
    }
    void scrubBackingTimeline(const juce::MouseEvent& e) {
        if (processor.getPlayerMode() != Mp3PlayerProcessor::PlayerMode::BackingTrack)
            return;
        if (!btTimelineBounds.contains(e.getPosition()))
            return;
        double len = processor.getDeckLength(0);
        if (len <= 0.0) return;
        double frac = juce::jlimit(0.0, 1.0, (double)(e.x - btTimelineBounds.getX()) / (double)btTimelineBounds.getWidth());
        processor.setDeckPosition(0, frac * len);
        repaint();
    }
    std::vector<std::unique_ptr<Mp3ContextButton>> bankButtons;

    // Deck A Components
    juce::Rectangle<int> deckABounds;
    juce::Label deckALabel;
    juce::Label deckABpmLabel;
    juce::TextButton deckALoadBtn;
    juce::Label deckATrackLabel;
    juce::Label deckATimeLabel;
    juce::Slider deckAPosSlider;
    juce::TextButton deckASetInBtn;
    juce::TextButton deckASetOutBtn;
    juce::TextButton deckAClrCueBtn;
    juce::TextButton deckAPlayBtn;
    juce::TextButton deckAPauseBtn;
    juce::TextButton deckAStopBtn;
    juce::TextButton deckASyncBtn;

    // Deck B Components
    juce::Rectangle<int> deckBBounds;
    juce::Label deckBLabel;
    juce::Label deckBBpmLabel;
    juce::TextButton deckBLoadBtn;
    juce::Label deckBTrackLabel;
    juce::Label deckBTimeLabel;
    juce::Slider deckBPosSlider;
    juce::TextButton deckBSetInBtn;
    juce::TextButton deckBSetOutBtn;
    juce::TextButton deckBClrCueBtn;
    juce::TextButton deckBPlayBtn;
    juce::TextButton deckBPauseBtn;
    juce::TextButton deckBStopBtn;
    juce::TextButton deckBSyncBtn;

    // Center Crossfader & DJ Controls
    juce::TextButton fadeToABtn;
    juce::Slider crossfaderSlider;
    juce::TextButton fadeToBBtn;
    juce::TextButton syncModeBtn;
    juce::TextButton beatSyncBtn;
    juce::TextButton autoDjBtn;
    juce::TextButton crossfadeBtn;

    // Master / Leveler
    juce::TextButton levelerBtn;
    GainReductionMeter levelerMeter;
    juce::Label volLabel;
    juce::Slider volSlider;

    // Playlist
    juce::ListBox listBox;
    juce::TextButton addFilesBtn;
    juce::TextButton addFolderBtn;
    juce::TextButton moveUpBtn;
    juce::TextButton moveDownBtn;
    juce::TextButton smartArrangeBtn;
    juce::TextButton grabYoutubeBtn;
    juce::TextButton loadToDeckABtn;
    juce::TextButton loadToDeckBBtn;
    juce::TextButton removeBtn;
    juce::TextButton clearBtn;
    juce::TextButton savePlaylistBtn;
    juce::TextButton loadPlaylistBtn;
    juce::TextButton exportBtn;

    bool isScrubbingA = false;
    bool isScrubbingB = false;
    bool isManualCrossfading = false;
    std::unique_ptr<juce::FileChooser> fileChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Mp3PlayerComponent)
};
