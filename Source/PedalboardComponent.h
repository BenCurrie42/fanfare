#pragma once

#include <JuceHeader.h>
#include <array>
#include <functional>
#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "PedalboardProcessor.h"
#include "RackSlot.h"
#include "ThemeManager.h"

namespace Fanfare {

//==============================================================================
// PedalboardComponent — 12-slot Series/Parallel VST3/AU FX Pedalboard editor.
//==============================================================================
class PedalboardComponent : public juce::Component {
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
  }

  void updateForHostBounds(juce::Rectangle<int> hostBounds) {
    const int w = juce::jmin(1040, juce::jmax(760, hostBounds.getWidth() - 48));
    const int h = juce::jmin(540, juce::jmax(420, hostBounds.getHeight() - 48));
    setBounds(hostBounds.withSizeKeepingCentre(w, h));
  }

  void paint(juce::Graphics &g) override {
    const auto &t = ThemeManager::getInstance().active();
    const auto b = getLocalBounds().toFloat();
    juce::DropShadow(juce::Colours::black.withAlpha(0.65f), 28, {0, 8})
        .drawForRectangle(g, getLocalBounds());

    g.setColour(t.isStudio() ? juce::Colour(0xFF1A1C20) : t.panel);
    g.fillRoundedRectangle(b, 8.0f);
    g.setColour(t.borderStrong);
    g.drawRoundedRectangle(b.reduced(0.5f), 8.0f, 1.2f);

    // Subtle pedalboard rail lines across top & middle rows
    g.setColour(t.hairline.withAlpha(0.5f));
    g.drawHorizontalLine(46, 12.0f, b.getWidth() - 12.0f);
  }

  void resized() override {
    auto area = getLocalBounds().reduced(12, 8);
    auto hdr = area.removeFromTop(32);
    titleLbl.setBounds(hdr.removeFromLeft(165));
    powerBtn.setBounds(hdr.removeFromLeft(66).reduced(2, 3));
    hdr.removeFromLeft(10);

    closeBtn.setBounds(hdr.removeFromRight(32).reduced(0, 3));
    hdr.removeFromRight(6);
    clearBtn.setBounds(hdr.removeFromRight(62).reduced(0, 3));
    hdr.removeFromRight(6);
    libraryBtn.setBounds(hdr.removeFromRight(76).reduced(0, 3));
    hdr.removeFromRight(6);
    saveBtn.setBounds(hdr.removeFromRight(68).reduced(0, 3));
    hdr.removeFromRight(8);
    presetCombo.setBounds(hdr.reduced(0, 3));

    area.removeFromTop(10);
    const int cols = 6;
    const int rows = 2;
    const int gapX = 8;
    const int gapY = 10;
    const int cardW = (area.getWidth() - (cols - 1) * gapX) / cols;
    const int cardH = (area.getHeight() - (rows - 1) * gapY) / rows;
    for (int r = 0; r < rows; ++r) {
      for (int c = 0; c < cols; ++c) {
        const int idx = r * cols + c;
        cards[(size_t)idx]->setBounds(area.getX() + c * (cardW + gapX),
                                      area.getY() + r * (cardH + gapY),
                                      cardW, cardH);
      }
    }
    if (libraryOverlay != nullptr)
      libraryOverlay->setBounds(getLocalBounds());
  }

  bool keyPressed(const juce::KeyPress &key) override {
    if (key == juce::KeyPress::escapeKey) {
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
    titleLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::text));
    for (auto &c : cards)
      c->sync();
    if (libraryOverlay != nullptr)
      libraryOverlay->setBounds(getLocalBounds());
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
        if (comp.callbacks.onOpenPedalGui)
          comp.callbacks.onOpenPedalGui(idx);
      };

      addAndMakeVisible(mixSlider);
      mixSlider.setSliderStyle(juce::Slider::LinearHorizontal);
      mixSlider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 42, 18);
      mixSlider.setRange(0.0, 100.0, 1.0);
      mixSlider.setTextValueSuffix("%");
      mixSlider.setTooltip("Wet Mix / Native FX Amount (drag horizontally)");
      mixSlider.onValueChange = [this] {
        comp.board.setPedalMix(idx, (float)(mixSlider.getValue() / 100.0));
      };

      addAndMakeVisible(footswitchBtn);
      footswitchBtn.setClickingTogglesState(true);
      footswitchBtn.onClick = [this] {
        comp.board.setPedalEnabled(idx, footswitchBtn.getToggleState());
        sync();
      };
    }

    void sync() {
      const auto nm = comp.board.getPedalName(idx);
      const bool loaded = nm.isNotEmpty();
      const bool isNative = comp.board.isPedalNative(idx);
      const bool on = comp.board.isPedalEnabled(idx);
      const bool par = comp.board.isPedalParallel(idx);

      pickBtn.setButtonText(loaded ? nm : "+ Load FX...");
      Fanfare::setButtonRole(pickBtn, loaded ? Fanfare::ButtonRole::Standard
                                             : Fanfare::ButtonRole::Subtle);
      editBtn.setButtonText(isNative ? "Native DSP" : "Edit GUI");
      editBtn.setEnabled(loaded && !isNative);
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
      repaint();
    }

    void paint(juce::Graphics &g) override {
      const auto &t = ThemeManager::getInstance().active();
      const auto b = getLocalBounds().toFloat();
      const bool loaded = comp.board.getPedalName(idx).isNotEmpty();
      const bool on = loaded && comp.board.isPedalEnabled(idx);

      g.setColour(loaded ? (t.isStudio() ? juce::Colour(0xFF23262C) : t.panelAlt)
                         : (t.isStudio() ? juce::Colour(0xFF141619) : t.sunken));
      g.fillRoundedRectangle(b, 5.0f);
      g.setColour(on ? t.accent.withAlpha(0.65f) : t.border);
      g.drawRoundedRectangle(b.reduced(0.5f), 5.0f, on ? 1.3f : 1.0f);

      // Pedal slot number badge
      g.setColour(t.textFaint);
      g.setFont(BoutiqueLookAndFeel::monoFont(10.0f, true));
      g.drawText("#" + juce::String(idx + 1), 6, 4, 26, 18, juce::Justification::centredLeft);

      // Status LED dot
      g.setColour(on ? t.foh : juce::Colour(0xFF3A3C42));
      g.fillEllipse(b.getCentreX() - 3.5f, 9.0f, 7.0f, 7.0f);
    }

    void resized() override {
      auto a = getLocalBounds().reduced(6, 4);
      auto top = a.removeFromTop(20);
      top.removeFromLeft(28); // #N
      clearBtn.setBounds(top.removeFromRight(18));
      top.removeFromRight(2);
      rightBtn.setBounds(top.removeFromRight(18));
      leftBtn.setBounds(top.removeFromRight(18));
      top.removeFromRight(3);
      modeBtn.setBounds(top.removeFromRight(34));

      a.removeFromTop(4);
      pickBtn.setBounds(a.removeFromTop(30));
      a.removeFromTop(4);
      editBtn.setBounds(a.removeFromTop(22));
      a.removeFromTop(4);

      footswitchBtn.setBounds(a.removeFromBottom(26));
      a.removeFromBottom(2);
      mixSlider.setBounds(a.withSizeKeepingCentre(a.getWidth(), juce::jmin(32, a.getHeight())));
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

  RackSlot &slotRef;
  int chainIndex = 0;
  PedalboardProcessor &board;
  Callbacks callbacks;

  juce::Label titleLbl;
  juce::TextButton powerBtn{"ON"}, saveBtn{"Save..."}, libraryBtn{"Library..."}, clearBtn{"Clear"}, closeBtn{"X"};
  juce::ComboBox presetCombo;
  std::vector<juce::File> presetFiles;
  std::array<std::unique_ptr<PedalCard>, PedalboardProcessor::kMaxPedals> cards;
  std::unique_ptr<LibraryOverlay> libraryOverlay;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PedalboardComponent)
};

} // namespace Fanfare
