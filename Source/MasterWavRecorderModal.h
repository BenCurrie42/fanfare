#pragma once

#include <JuceHeader.h>
#include <functional>

#include "BoutiqueLookAndFeel.h"
#include "MasterWavRecorder.h"
#include "ThemeManager.h"

// ============================================================================
// MasterWavRecorderModal — Clean overlay panel for Main-output WAV recording,
// naming, saving, loading, and audition playback.
// ============================================================================
class MasterWavRecorderModal : public juce::Component,
                               private juce::ListBoxModel,
                               private juce::Timer {
public:
  MasterWavRecorderModal(MasterWavRecorder &rec, std::function<void()> onClose)
      : recorder(rec), closeCallback(std::move(onClose)) {
    setWantsKeyboardFocus(true);

    titleLbl.setText("MAIN WAV RECORDER", juce::dontSendNotification);
    titleLbl.setFont(BoutiqueLookAndFeel::condensedFont(18.0f, 0.08f));
    titleLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::text));
    addAndMakeVisible(titleLbl);

    formatLbl.setJustificationType(juce::Justification::centredRight);
    formatLbl.setFont(BoutiqueLookAndFeel::monoFont(10.5f, true));
    formatLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textFaint));
    addAndMakeVisible(formatLbl);

    closeBtn.setButtonText("X");
    closeBtn.onClick = [this] {
      if (closeCallback)
        closeCallback();
    };
    addAndMakeVisible(closeBtn);

    // ---- Take Name + Record Row ----
    nameLbl.setText("FILE NAME:", juce::dontSendNotification);
    nameLbl.setFont(BoutiqueLookAndFeel::monoFont(10.0f, true));
    nameLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textDim));
    addAndMakeVisible(nameLbl);

    nameEditor.setTextToShowWhenEmpty("Auto timestamp (or e.g. Rhodes_Ref)",
                                      ThemeManager::get(Theme::Role::textFaint));
    nameEditor.setFont(BoutiqueLookAndFeel::monoFont(12.0f, false));
    addAndMakeVisible(nameEditor);

    recBtn.setButtonText("REC");
    recBtn.onClick = [this] { toggleRecord(); };
    addAndMakeVisible(recBtn);

    timerLbl.setText("00:00", juce::dontSendNotification);
    timerLbl.setFont(BoutiqueLookAndFeel::monoFont(15.0f, true));
    timerLbl.setJustificationType(juce::Justification::centred);
    timerLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::text));
    addAndMakeVisible(timerLbl);

    // ---- Save Folder Row ----
    folderLbl.setFont(BoutiqueLookAndFeel::monoFont(10.0f, false));
    folderLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textDim));
    addAndMakeVisible(folderLbl);

    chooseFolderBtn.setButtonText("FOLDER...");
    chooseFolderBtn.onClick = [this] { chooseSaveFolder(); };
    addAndMakeVisible(chooseFolderBtn);

    revealBtn.setButtonText("REVEAL");
    revealBtn.onClick = [this] {
      auto dir = recorder.getRecordingsDirectory();
      if (!dir.isDirectory())
        dir.createDirectory();
      auto sel = getSelectedFile();
      if (sel.existsAsFile())
        sel.revealToUser();
      else
        dir.revealToUser();
    };
    addAndMakeVisible(revealBtn);

    // ---- Recordings List ----
    listBox.setModel(this);
    listBox.setRowHeight(24);
    listBox.setColour(juce::ListBox::backgroundColourId,
                      ThemeManager::get(Theme::Role::panel).darker(0.35f));
    listBox.setColour(juce::ListBox::outlineColourId,
                      ThemeManager::get(Theme::Role::border));
    listBox.setOutlineThickness(1);
    addAndMakeVisible(listBox);

    // ---- Playback Transport Row ----
    loadedLbl.setText("No file loaded", juce::dontSendNotification);
    loadedLbl.setFont(BoutiqueLookAndFeel::monoFont(10.5f, true));
    loadedLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textDim));
    addAndMakeVisible(loadedLbl);

    playBtn.setButtonText("PLAY");
    playBtn.onClick = [this] { togglePlay(); };
    addAndMakeVisible(playBtn);

    stopPlayBtn.setButtonText("STOP");
    stopPlayBtn.onClick = [this] {
      recorder.stopPlayback();
      syncTransportUi();
    };
    addAndMakeVisible(stopPlayBtn);

    scrubSlider.setSliderStyle(juce::Slider::LinearHorizontal);
    scrubSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    scrubSlider.setRange(0.0, 1.0, 0.001);
    scrubSlider.onValueChange = [this] {
      if (scrubSlider.isMouseButtonDown())
        recorder.seekNorm((float)scrubSlider.getValue());
    };
    addAndMakeVisible(scrubSlider);

    playTimeLbl.setText("0:00 / 0:00", juce::dontSendNotification);
    playTimeLbl.setFont(BoutiqueLookAndFeel::monoFont(10.5f, false));
    playTimeLbl.setJustificationType(juce::Justification::centredRight);
    playTimeLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textFaint));
    addAndMakeVisible(playTimeLbl);

    // ---- File Action Row ----
    loadFileBtn.setButtonText("LOAD WAV...");
    loadFileBtn.onClick = [this] { promptLoadFile(); };
    addAndMakeVisible(loadFileBtn);

    saveAsBtn.setButtonText("SAVE AS...");
    saveAsBtn.onClick = [this] { promptSaveAs(); };
    addAndMakeVisible(saveAsBtn);

    renameBtn.setButtonText("RENAME");
    renameBtn.onClick = [this] { promptRename(); };
    addAndMakeVisible(renameBtn);

    deleteBtn.setButtonText("DELETE");
    deleteBtn.setColour(juce::TextButton::buttonColourId,
                        ThemeManager::get(Theme::Role::danger).darker(0.4f));
    deleteBtn.onClick = [this] { deleteSelected(); };
    addAndMakeVisible(deleteBtn);

    statusLbl.setFont(BoutiqueLookAndFeel::monoFont(10.0f, false));
    statusLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textFaint));
    addAndMakeVisible(statusLbl);

    refreshList();
    syncTransportUi();
    startTimerHz(15);
  }

  ~MasterWavRecorderModal() override { stopTimer(); }

  void updateForHostBounds(juce::Rectangle<int> host) {
    const int w = juce::jmin(620, juce::jmax(440, host.getWidth() - 40));
    const int h = juce::jmin(470, juce::jmax(360, host.getHeight() - 40));
    setBounds(host.withSizeKeepingCentre(w, h));
  }

  void paint(juce::Graphics &g) override {
    auto b = getLocalBounds().toFloat();
    g.setColour(ThemeManager::get(Theme::Role::panel).darker(0.15f));
    g.fillRoundedRectangle(b, 8.0f);
    g.setColour(ThemeManager::get(Theme::Role::border));
    g.drawRoundedRectangle(b.reduced(0.5f), 8.0f, 1.5f);
  }

  void resized() override {
    auto b = getLocalBounds().reduced(14);

    // Header
    auto header = b.removeFromTop(28);
    titleLbl.setBounds(header.removeFromLeft(220));
    closeBtn.setBounds(header.removeFromRight(28).reduced(2));
    formatLbl.setBounds(header.reduced(4, 0));

    b.removeFromTop(8);
    // Record row
    auto recRow = b.removeFromTop(30);
    nameLbl.setBounds(recRow.removeFromLeft(74));
    timerLbl.setBounds(recRow.removeFromRight(66));
    recRow.removeFromRight(6);
    recBtn.setBounds(recRow.removeFromRight(84).reduced(1));
    recRow.removeFromRight(8);
    nameEditor.setBounds(recRow.reduced(0, 1));

    b.removeFromTop(6);
    // Folder row
    auto folderRow = b.removeFromTop(24);
    revealBtn.setBounds(folderRow.removeFromRight(68).reduced(1));
    folderRow.removeFromRight(4);
    chooseFolderBtn.setBounds(folderRow.removeFromRight(78).reduced(1));
    folderRow.removeFromRight(6);
    folderLbl.setBounds(folderRow);

    b.removeFromTop(8);
    // Bottom status + file actions + playback transport
    statusLbl.setBounds(b.removeFromBottom(18));
    b.removeFromBottom(4);
    auto actionRow = b.removeFromBottom(26);
    const int aw = (actionRow.getWidth() - 12) / 4;
    loadFileBtn.setBounds(actionRow.removeFromLeft(aw).reduced(1));
    actionRow.removeFromLeft(4);
    saveAsBtn.setBounds(actionRow.removeFromLeft(aw).reduced(1));
    actionRow.removeFromLeft(4);
    renameBtn.setBounds(actionRow.removeFromLeft(aw).reduced(1));
    actionRow.removeFromLeft(4);
    deleteBtn.setBounds(actionRow.reduced(1));

    b.removeFromBottom(8);
    auto playRow = b.removeFromBottom(26);
    playBtn.setBounds(playRow.removeFromLeft(62).reduced(1));
    playRow.removeFromLeft(4);
    stopPlayBtn.setBounds(playRow.removeFromLeft(56).reduced(1));
    playRow.removeFromLeft(6);
    playTimeLbl.setBounds(playRow.removeFromRight(88));
    playRow.removeFromRight(4);
    scrubSlider.setBounds(playRow);

    b.removeFromBottom(2);
    loadedLbl.setBounds(b.removeFromBottom(18));
    b.removeFromBottom(6);

    // Remaining space = recordings list
    listBox.setBounds(b);
  }

  bool keyPressed(const juce::KeyPress &key) override {
    if (key == juce::KeyPress::escapeKey) {
      if (closeCallback)
        closeCallback();
      return true;
    }
    return false;
  }

private:
  static juce::String formatTime(double secs) {
    const int total = juce::jmax(0, (int)std::floor(secs));
    const int m = total / 60;
    const int s = total % 60;
    return juce::String(m) + ":" + juce::String(s).paddedLeft('0', 2);
  }

  // ---- ListBoxModel ----
  int getNumRows() override { return files.size(); }

  void paintListBoxItem(int row, juce::Graphics &g, int w, int h, bool selected) override {
    if (row < 0 || row >= files.size())
      return;
    const auto &f = files.getReference(row);
    const bool isLoaded = (f == recorder.getLoadedPlaybackFile());
    if (selected) {
      g.fillAll(ThemeManager::get(Theme::Role::accent).withAlpha(0.28f));
    } else if (row & 1) {
      g.fillAll(juce::Colours::white.withAlpha(0.03f));
    }
    g.setColour(isLoaded ? ThemeManager::get(Theme::Role::ok)
                         : ThemeManager::get(Theme::Role::text));
    g.setFont(BoutiqueLookAndFeel::monoFont(11.5f, isLoaded));
    g.drawText(f.getFileName(), 8, 0, w - 110, h, juce::Justification::centredLeft, true);

    const double mb = (double)f.getSize() / (1024.0 * 1024.0);
    juce::String sz = mb >= 1.0 ? juce::String(mb, 1) + " MB"
                                : juce::String((int)(f.getSize() / 1024)) + " KB";
    g.setColour(ThemeManager::get(Theme::Role::textFaint));
    g.setFont(BoutiqueLookAndFeel::monoFont(10.0f, false));
    g.drawText(sz, w - 98, 0, 90, h, juce::Justification::centredRight);
  }

  void listBoxItemDoubleClicked(int row, const juce::MouseEvent &) override {
    if (row >= 0 && row < files.size()) {
      if (recorder.loadFileForPlayback(files[row])) {
        recorder.setPlaying(true);
        statusLbl.setText("Playing: " + files[row].getFileName(), juce::dontSendNotification);
        syncTransportUi();
        listBox.repaint();
      }
    }
  }

  juce::File getSelectedFile() const {
    const int row = listBox.getSelectedRow();
    if (row >= 0 && row < files.size())
      return files[row];
    return recorder.getLoadedPlaybackFile();
  }

  void refreshList() {
    auto dir = recorder.getRecordingsDirectory();
    folderLbl.setText("Folder: " + dir.getFullPathName(), juce::dontSendNotification);
    files.clear();
    if (dir.isDirectory()) {
      auto found = dir.findChildFiles(juce::File::findFiles, false, "*.wav;*.aiff;*.mp3;*.flac");
      // Sort newest first
      std::sort(found.begin(), found.end(), [](const juce::File &a, const juce::File &b) {
        return a.getLastModificationTime() > b.getLastModificationTime();
      });
      files = std::move(found);
    }
    listBox.updateContent();
    listBox.repaint();
  }

  void toggleRecord() {
    if (recorder.isRecording()) {
      auto saved = recorder.stopRecording();
      refreshList();
      if (saved.existsAsFile()) {
        recorder.loadFileForPlayback(saved);
        const int idx = files.indexOf(saved);
        if (idx >= 0)
          listBox.selectRow(idx);
        statusLbl.setText("Saved: " + saved.getFileName(), juce::dontSendNotification);
      }
    } else {
      recorder.stopPlayback();
      if (recorder.startRecording(nameEditor.getText())) {
        statusLbl.setText("Recording Main L/R -> " +
                              recorder.getActiveRecordingFile().getFileName(),
                          juce::dontSendNotification);
      } else {
        statusLbl.setText(recorder.getLastError(), juce::dontSendNotification);
      }
    }
    syncTransportUi();
  }

  void togglePlay() {
    if (recorder.isPlaying()) {
      recorder.setPlaying(false);
    } else {
      auto sel = getSelectedFile();
      if (sel.existsAsFile() && sel != recorder.getLoadedPlaybackFile())
        recorder.loadFileForPlayback(sel);
      if (recorder.getLoadedPlaybackFile().existsAsFile()) {
        recorder.setPlaying(true);
        listBox.repaint();
      } else {
        statusLbl.setText("Select or load a WAV file first.", juce::dontSendNotification);
      }
    }
    syncTransportUi();
  }

  void chooseSaveFolder() {
    chooser = std::make_unique<juce::FileChooser>(
        "Select Recordings Folder", recorder.getRecordingsDirectory());
    chooser->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
        [this](const juce::FileChooser &fc) {
          auto dir = fc.getResult();
          if (dir.isDirectory()) {
            recorder.setRecordingsDirectory(dir);
            refreshList();
          }
        });
  }

  void promptLoadFile() {
    chooser = std::make_unique<juce::FileChooser>(
        "Load Audio File for Playback", recorder.getRecordingsDirectory(),
        "*.wav;*.aiff;*.mp3;*.flac");
    chooser->launchAsync(
        juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
        [this](const juce::FileChooser &fc) {
          auto f = fc.getResult();
          if (f.existsAsFile()) {
            if (recorder.loadFileForPlayback(f)) {
              recorder.setPlaying(true);
              statusLbl.setText("Loaded & playing: " + f.getFileName(),
                                juce::dontSendNotification);
              syncTransportUi();
              listBox.repaint();
            } else {
              statusLbl.setText("Could not decode: " + f.getFileName(),
                                juce::dontSendNotification);
            }
          }
        });
  }

  void promptSaveAs() {
    auto src = getSelectedFile();
    if (!src.existsAsFile()) {
      statusLbl.setText("Select a recording to Save As.", juce::dontSendNotification);
      return;
    }
    chooser = std::make_unique<juce::FileChooser>(
        "Save Recording Copy As...",
        juce::File::getSpecialLocation(juce::File::userDesktopDirectory)
            .getChildFile(src.getFileName()),
        "*.wav");
    chooser->launchAsync(
        juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
            juce::FileBrowserComponent::warnAboutOverwriting,
        [this, src](const juce::FileChooser &fc) {
          auto dst = fc.getResult();
          if (dst == juce::File())
            return;
          if (!dst.hasFileExtension(".wav"))
            dst = dst.withFileExtension(".wav");
          if (src.copyFileTo(dst)) {
            statusLbl.setText("Saved copy: " + dst.getFullPathName(),
                              juce::dontSendNotification);
            refreshList();
          } else {
            statusLbl.setText("Failed to save copy.", juce::dontSendNotification);
          }
        });
  }

  void promptRename() {
    auto src = getSelectedFile();
    if (!src.existsAsFile()) {
      statusLbl.setText("Select a recording to rename.", juce::dontSendNotification);
      return;
    }
    juce::Component::SafePointer<MasterWavRecorderModal> safe(this);
    auto *w = new juce::AlertWindow("Rename Recording", "New file name:",
                                    juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor("name", src.getFileNameWithoutExtension());
    w->addButton("Rename", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe, w, src](int r) {
          const juce::String newBase =
              juce::File::createLegalFileName(w->getTextEditorContents("name").trim());
          delete w;
          if (safe == nullptr || r != 1 || newBase.isEmpty())
            return;
          auto dst = src.getSiblingFile(newBase + src.getFileExtension());
          if (dst == src)
            return;
          if (src == safe->recorder.getLoadedPlaybackFile())
            safe->recorder.stopPlayback();
          if (src.moveFileTo(dst)) {
            safe->statusLbl.setText("Renamed to: " + dst.getFileName(),
                                    juce::dontSendNotification);
            safe->refreshList();
            const int idx = safe->files.indexOf(dst);
            if (idx >= 0)
              safe->listBox.selectRow(idx);
          } else {
            safe->statusLbl.setText("Could not rename file.", juce::dontSendNotification);
          }
        }));
  }

  void deleteSelected() {
    auto src = getSelectedFile();
    if (!src.existsAsFile())
      return;
    if (src == recorder.getLoadedPlaybackFile())
      recorder.stopPlayback();
    if (src.moveToTrash()) {
      statusLbl.setText("Moved to Trash: " + src.getFileName(), juce::dontSendNotification);
      refreshList();
    }
  }

  void syncTransportUi() {
    const double srK = recorder.getSampleRate() / 1000.0;
    formatLbl.setText(juce::String(srK, 1) + " kHz  24-BIT STEREO",
                      juce::dontSendNotification);

    const bool rec = recorder.isRecording();
    recBtn.setButtonText(rec ? "STOP" : "REC");
    recBtn.setColour(juce::TextButton::buttonColourId,
                     rec ? juce::Colour(0xFFD92B2B) : juce::Colour(0xFF7A2222));
    timerLbl.setText(formatTime(recorder.getRecordedSeconds()), juce::dontSendNotification);
    timerLbl.setColour(juce::Label::textColourId,
                       rec ? juce::Colour(0xFFFF5555)
                           : ThemeManager::get(Theme::Role::text));

    const bool playing = recorder.isPlaying();
    playBtn.setButtonText(playing ? "PAUSE" : "PLAY");
    playBtn.setColour(juce::TextButton::buttonColourId,
                      playing ? ThemeManager::get(Theme::Role::ok)
                              : ThemeManager::get(Theme::Role::panel).brighter(0.15f));

    auto lf = recorder.getLoadedPlaybackFile();
    loadedLbl.setText(lf.existsAsFile() ? ("Loaded: " + lf.getFileName()) : "No file loaded",
                      juce::dontSendNotification);
    if (!scrubSlider.isMouseButtonDown())
      scrubSlider.setValue(recorder.getPlaybackProgress(), juce::dontSendNotification);
    playTimeLbl.setText(formatTime(recorder.getPlaybackPositionSeconds()) + " / " +
                            formatTime(recorder.getPlaybackDurationSeconds()),
                        juce::dontSendNotification);
  }

  void timerCallback() override { syncTransportUi(); }

  MasterWavRecorder &recorder;
  std::function<void()> closeCallback;
  juce::Array<juce::File> files;
  std::unique_ptr<juce::FileChooser> chooser;

  juce::Label titleLbl, formatLbl, nameLbl, timerLbl, folderLbl, loadedLbl, playTimeLbl, statusLbl;
  juce::TextEditor nameEditor;
  juce::TextButton closeBtn, recBtn, chooseFolderBtn, revealBtn;
  juce::TextButton playBtn, stopPlayBtn, loadFileBtn, saveAsBtn, renameBtn, deleteBtn;
  juce::Slider scrubSlider;
  juce::ListBox listBox;
};
