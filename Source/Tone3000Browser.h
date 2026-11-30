#pragma once

#include <JuceHeader.h>
#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "FanfareConstants.h"
#include "ThemeManager.h"
#include <functional>
#include <vector>

namespace Fanfare {

//==============================================================================
// Tone3000Browser — Online TONE3000 Search/Download + Local NAM & IR Library.
//==============================================================================
class Tone3000Browser : public juce::Component {
public:
  enum class FilterMode { All = 0, NamOnly = 1, IrOnly = 2 };

  static juce::File getCapturesDirectory() {
    auto dir = FanfareConstants::getAppDirectory().getChildFile("captures");
    dir.createDirectory();
    return dir;
  }

  static juce::File getNamDirectory() {
    auto dir = getCapturesDirectory().getChildFile("nam");
    dir.createDirectory();
    return dir;
  }

  static juce::File getIrDirectory() {
    auto dir = getCapturesDirectory().getChildFile("ir");
    dir.createDirectory();
    return dir;
  }

  static std::vector<juce::File> listLocalNams() {
    std::vector<juce::File> out;
    juce::Array<juce::File> files;
    getNamDirectory().findChildFiles(files, juce::File::findFiles, true, "*.nam");
    files.sort();
    for (const auto &f : files)
      out.push_back(f);
    return out;
  }

  static std::vector<juce::File> listLocalIrs() {
    std::vector<juce::File> out;
    juce::Array<juce::File> files;
    getIrDirectory().findChildFiles(files, juce::File::findFiles, true, "*.wav");
    files.sort();
    for (const auto &f : files)
      out.push_back(f);
    return out;
  }

  static juce::File apiKeySettingsFile() {
    return FanfareConstants::getSettingsDirectory().getChildFile("tone3000.json");
  }

  static juce::String loadApiKey() {
    const auto f = apiKeySettingsFile();
    if (!f.existsAsFile())
      return {};
    const auto parsed = juce::JSON::parse(f);
    if (auto *obj = parsed.getDynamicObject())
      return obj->getProperty("apiKey").toString().trim();
    return {};
  }

  static void saveApiKey(const juce::String &key) {
    auto *obj = new juce::DynamicObject();
    obj->setProperty("apiKey", key.trim());
    apiKeySettingsFile().replaceWithText(juce::JSON::toString(juce::var(obj)));
  }

  Tone3000Browser(FilterMode mode,
                  std::function<void(juce::File, bool isIr)> onSelect,
                  std::function<void()> onDismiss)
      : filterMode(mode), onCaptureSelected(std::move(onSelect)),
        onClose(std::move(onDismiss)) {
    setWantsKeyboardFocus(true);

    titleLbl.setText("TONE3000 CAPTURE & IR LIBRARY", juce::dontSendNotification);
    titleLbl.setFont(BoutiqueLookAndFeel::condensedFont(14.5f, 0.08f));
    addAndMakeVisible(titleLbl);

    tabOnlineBtn.setButtonText("TONE3000 Online");
    tabLocalBtn.setButtonText("My Captures");
    tabOnlineBtn.setClickingTogglesState(true);
    tabLocalBtn.setClickingTogglesState(true);
    tabOnlineBtn.setToggleState(true, juce::dontSendNotification);
    Fanfare::setButtonRole(tabOnlineBtn, Fanfare::ButtonRole::Primary);
    Fanfare::setButtonRole(tabLocalBtn, Fanfare::ButtonRole::Subtle);
    tabOnlineBtn.onClick = [this] { switchTab(true); };
    tabLocalBtn.onClick = [this] { switchTab(false); };
    addAndMakeVisible(tabOnlineBtn);
    addAndMakeVisible(tabLocalBtn);

    apiKeyBtn.setButtonText(loadApiKey().isNotEmpty() ? "API Key ✓" : "Set API Key...");
    Fanfare::setButtonRole(apiKeyBtn, loadApiKey().isNotEmpty() ? Fanfare::ButtonRole::Foh
                                                                : Fanfare::ButtonRole::Primary);
    apiKeyBtn.setTooltip("Set your free TONE3000 API key from tone3000.com/settings");
    apiKeyBtn.onClick = [this] { promptApiKey(); };
    addAndMakeVisible(apiKeyBtn);

    closeBtn.setButtonText("X");
    Fanfare::setButtonRole(closeBtn, Fanfare::ButtonRole::Subtle);
    closeBtn.onClick = [this] {
      if (onClose)
        onClose();
    };
    addAndMakeVisible(closeBtn);

    searchEdit.setTextToShowWhenEmpty("Search amps, pedals, or cab IRs (e.g. JCM800, Deluxe, V30)...",
                                      ThemeManager::get(Theme::Role::textDim));
    searchEdit.onReturnKey = [this] { runOnlineSearch(); };
    addAndMakeVisible(searchEdit);

    formatCombo.addItem("Amps / NAM", 1);
    formatCombo.addItem("Cab IRs (.wav)", 2);
    formatCombo.setSelectedId(mode == FilterMode::IrOnly ? 2 : 1, juce::dontSendNotification);
    formatCombo.onChange = [this] {
      if (showingOnline)
        runOnlineSearch();
      else
        refreshLocalList();
    };
    addAndMakeVisible(formatCombo);

    sortCombo.addItem("Most Downloaded", 1);
    sortCombo.addItem("Trending", 2);
    sortCombo.addItem("Newest", 3);
    sortCombo.setSelectedId(1, juce::dontSendNotification);
    sortCombo.onChange = [this] { runOnlineSearch(); };
    addAndMakeVisible(sortCombo);

    searchBtn.setButtonText("Search");
    Fanfare::setButtonRole(searchBtn, Fanfare::ButtonRole::Primary);
    searchBtn.onClick = [this] { runOnlineSearch(); };
    addAndMakeVisible(searchBtn);

    toneList.setModel(&toneModel);
    toneList.setRowHeight(40);
    addAndMakeVisible(toneList);

    variantList.setModel(&variantModel);
    variantList.setRowHeight(32);
    addAndMakeVisible(variantList);

    downloadBtn.setButtonText("Download & Load");
    Fanfare::setButtonRole(downloadBtn, Fanfare::ButtonRole::Foh);
    downloadBtn.onClick = [this] { downloadOrLoadSelected(); };
    addAndMakeVisible(downloadBtn);

    importBtn.setButtonText("Import Local File...");
    Fanfare::setButtonRole(importBtn, Fanfare::ButtonRole::Standard);
    importBtn.onClick = [this] { promptImportLocalFile(); };
    addAndMakeVisible(importBtn);

    deleteLocalBtn.setButtonText("Delete");
    Fanfare::setButtonRole(deleteLocalBtn, Fanfare::ButtonRole::Danger);
    deleteLocalBtn.onClick = [this] { deleteSelectedLocal(); };
    addAndMakeVisible(deleteLocalBtn);

    statusLbl.setFont(BoutiqueLookAndFeel::monoFont(11.0f, false));
    statusLbl.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textDim));
    addAndMakeVisible(statusLbl);

    refreshLocalList();
    if (loadApiKey().isNotEmpty())
      runOnlineSearch();
    else {
      statusLbl.setText("Tip: Click 'Set API Key...' (free at tone3000.com/settings) or use My Captures / Import Local File.",
                        juce::dontSendNotification);
    }
    updateControls();
  }

  void paint(juce::Graphics &g) override {
    g.fillAll(juce::Colours::black.withAlpha(0.62f));
    const auto &t = ThemeManager::getInstance().active();
    const auto box = cardBounds().toFloat();
    juce::DropShadow(juce::Colours::black.withAlpha(0.78f), 26, {0, 8})
        .drawForRectangle(g, cardBounds());
    g.setColour(t.isStudio() ? juce::Colour(0xFF17191E) : t.panel);
    g.fillRoundedRectangle(box, 8.0f);
    g.setColour(t.borderStrong);
    g.drawRoundedRectangle(box.reduced(0.5f), 8.0f, 1.2f);
  }

  void resized() override {
    auto a = cardBounds().reduced(12, 10);
    auto hdr = a.removeFromTop(28);
    titleLbl.setBounds(hdr.removeFromLeft(230));
    tabOnlineBtn.setBounds(hdr.removeFromLeft(126).reduced(2, 1));
    tabLocalBtn.setBounds(hdr.removeFromLeft(108).reduced(2, 1));
    closeBtn.setBounds(hdr.removeFromRight(28).reduced(0, 1));
    hdr.removeFromRight(6);
    apiKeyBtn.setBounds(hdr.removeFromRight(106).reduced(0, 1));

    a.removeFromTop(8);
    auto bar = a.removeFromTop(26);
    if (showingOnline) {
      searchBtn.setBounds(bar.removeFromRight(76));
      bar.removeFromRight(6);
      sortCombo.setBounds(bar.removeFromRight(130));
      bar.removeFromRight(6);
      formatCombo.setBounds(bar.removeFromRight(120));
      bar.removeFromRight(6);
      searchEdit.setBounds(bar);
    } else {
      formatCombo.setBounds(bar.removeFromLeft(136));
      bar.removeFromLeft(8);
      importBtn.setBounds(bar.removeFromLeft(140));
    }

    a.removeFromTop(8);
    auto footer = a.removeFromBottom(28);
    a.removeFromBottom(6);

    downloadBtn.setBounds(footer.removeFromRight(145));
    if (!showingOnline) {
      footer.removeFromRight(6);
      deleteLocalBtn.setBounds(footer.removeFromRight(74));
    }
    footer.removeFromRight(8);
    statusLbl.setBounds(footer);

    if (showingOnline) {
      auto left = a.removeFromLeft((int)(a.getWidth() * 0.56f));
      a.removeFromLeft(8);
      toneList.setBounds(left);
      variantList.setBounds(a);
    } else {
      toneList.setBounds(a);
    }
  }

  bool keyPressed(const juce::KeyPress &key) override {
    if (key == juce::KeyPress::escapeKey) {
      if (onClose)
        onClose();
      return true;
    }
    return false;
  }

private:
  struct ToneEntry {
    int id = 0;
    juce::String title;
    juce::String creator;
    juce::String gear;
    int downloads = 0;
  };

  struct VariantEntry {
    juce::String name;
    juce::String url;
    juce::String arch;
    bool isIr = false;
  };

  juce::Rectangle<int> cardBounds() const {
    const int w = juce::jmin(860, juce::jmax(580, getWidth() - 48));
    const int h = juce::jmin(500, juce::jmax(360, getHeight() - 48));
    return getLocalBounds().withSizeKeepingCentre(w, h);
  }

  void switchTab(bool online) {
    showingOnline = online;
    tabOnlineBtn.setToggleState(online, juce::dontSendNotification);
    tabLocalBtn.setToggleState(!online, juce::dontSendNotification);
    Fanfare::setButtonRole(tabOnlineBtn, online ? Fanfare::ButtonRole::Primary
                                                : Fanfare::ButtonRole::Subtle);
    Fanfare::setButtonRole(tabLocalBtn, !online ? Fanfare::ButtonRole::Primary
                                                : Fanfare::ButtonRole::Subtle);
    updateControls();
    resized();
    if (!online)
      refreshLocalList();
  }

  void updateControls() {
    searchEdit.setVisible(showingOnline);
    sortCombo.setVisible(showingOnline);
    searchBtn.setVisible(showingOnline);
    variantList.setVisible(showingOnline);
    importBtn.setVisible(!showingOnline);
    deleteLocalBtn.setVisible(!showingOnline);
    downloadBtn.setButtonText(showingOnline ? "Download & Load" : "Load Selected");
    if (showingOnline) {
      const int vr = variantList.getSelectedRow();
      downloadBtn.setEnabled(vr >= 0 && vr < (int)variants.size());
    } else {
      const int lr = toneList.getSelectedRow();
      const bool ok = lr >= 0 && lr < (int)localFiles.size();
      downloadBtn.setEnabled(ok);
      deleteLocalBtn.setEnabled(ok);
    }
  }

  void refreshLocalList() {
    const bool irMode = (formatCombo.getSelectedId() == 2);
    localFiles = irMode ? listLocalIrs() : listLocalNams();
    toneList.updateContent();
    if (!localFiles.empty())
      toneList.selectRow(0, true, true);
    updateControls();
  }

  void promptApiKey() {
    juce::Component::SafePointer<Tone3000Browser> safe(this);
    auto *w = new juce::AlertWindow(
        "TONE3000 API Key",
        "Get a free API key at tone3000.com/settings and paste it below:",
        juce::MessageBoxIconType::NoIcon, this);
    w->addTextEditor("key", loadApiKey(), "API Key:");
    w->addButton("Save", 1, juce::KeyPress(juce::KeyPress::returnKey));
    w->addButton("Open tone3000.com/settings", 2);
    w->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    w->enterModalState(true, juce::ModalCallbackFunction::create([safe, w](int res) {
      std::unique_ptr<juce::AlertWindow> guard(w);
      if (safe == nullptr)
        return;
      if (res == 2) {
        juce::URL("https://www.tone3000.com/settings").launchInDefaultBrowser();
        safe->promptApiKey();
        return;
      }
      if (res == 1) {
        const auto key = w->getTextEditorContents("key").trim();
        saveApiKey(key);
        safe->apiKeyBtn.setButtonText(key.isNotEmpty() ? "API Key ✓" : "Set API Key...");
        Fanfare::setButtonRole(safe->apiKeyBtn,
                               key.isNotEmpty() ? Fanfare::ButtonRole::Foh
                                                : Fanfare::ButtonRole::Primary);
        if (key.isNotEmpty())
          safe->runOnlineSearch();
      }
    }));
  }

  void runOnlineSearch() {
    const auto key = loadApiKey();
    if (key.isEmpty()) {
      statusLbl.setText("Set your TONE3000 API Key first (free at tone3000.com/settings).",
                        juce::dontSendNotification);
      promptApiKey();
      return;
    }

    const juce::String qText = searchEdit.getText().trim();
    const juce::String fmt = (formatCombo.getSelectedId() == 2) ? "ir" : "nam";
    juce::String sortStr = "downloads-all-time";
    if (sortCombo.getSelectedId() == 2) sortStr = "trending";
    else if (sortCombo.getSelectedId() == 3) sortStr = "newest";

    juce::String urlStr = "https://www.tone3000.com/api/v1/tones/search?page=1&page_size=24&format=" +
                          fmt + "&sort=" + sortStr;
    if (qText.isNotEmpty())
      urlStr += "&query=" + juce::URL::addEscapeChars(qText, true);

    statusLbl.setText("Searching TONE3000...", juce::dontSendNotification);
    juce::Component::SafePointer<Tone3000Browser> safe(this);
    juce::Thread::launch([safe, urlStr, key] {
      int statusCode = 0;
      const auto opts =
          juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
              .withExtraHeaders("Authorization: Bearer " + key + "\r\nAccept: application/json")
              .withConnectionTimeoutMs(10000)
              .withStatusCode(&statusCode);
      auto stream = juce::URL(urlStr).createInputStream(opts);
      juce::String body = stream ? stream->readEntireStreamAsString() : juce::String();
      juce::MessageManager::callAsync([safe, statusCode, body] {
        if (safe == nullptr)
          return;
        safe->handleSearchResponse(statusCode, body);
      });
    });
  }

  void handleSearchResponse(int statusCode, const juce::String &body) {
    if (statusCode == 401 || statusCode == 403) {
      statusLbl.setText("TONE3000 rejected the API key (HTTP " + juce::String(statusCode) + "). Check API Key.",
                        juce::dontSendNotification);
      return;
    }
    if (body.isEmpty()) {
      statusLbl.setText("No response from TONE3000 (HTTP " + juce::String(statusCode) + ").",
                        juce::dontSendNotification);
      return;
    }
    const auto parsed = juce::JSON::parse(body);
    auto *dataArr = parsed.getProperty("data", juce::var()).getArray();
    if (dataArr == nullptr && parsed.isArray())
      dataArr = parsed.getArray();

    tones.clear();
    variants.clear();
    variantList.updateContent();
    if (dataArr != nullptr) {
      for (const auto &v : *dataArr) {
        if (auto *o = v.getDynamicObject()) {
          ToneEntry te;
          te.id = (int)o->getProperty("id");
          te.title = o->getProperty("title").toString();
          if (auto *u = o->getProperty("user").getDynamicObject())
            te.creator = u->getProperty("username").toString();
          if (te.creator.isEmpty())
            te.creator = o->getProperty("username").toString();
          te.gear = o->getProperty("gear").toString();
          te.downloads = (int)o->getProperty("downloads_count");
          tones.push_back(std::move(te));
        }
      }
    }
    toneList.updateContent();
    if (!tones.empty()) {
      toneList.selectRow(0, true, true);
      statusLbl.setText("Found " + juce::String(tones.size()) + " tones.",
                        juce::dontSendNotification);
    } else {
      statusLbl.setText("No matching tones found.", juce::dontSendNotification);
    }
    updateControls();
  }

  void fetchModelsForTone(int toneIdx) {
    if (toneIdx < 0 || toneIdx >= (int)tones.size())
      return;
    const int toneId = tones[(size_t)toneIdx].id;
    const auto key = loadApiKey();
    if (toneId <= 0 || key.isEmpty())
      return;

    const juce::String urlStr =
        "https://www.tone3000.com/api/v1/models?tone_id=" + juce::String(toneId);
    statusLbl.setText("Fetching capture variants...", juce::dontSendNotification);
    juce::Component::SafePointer<Tone3000Browser> safe(this);
    juce::Thread::launch([safe, urlStr, key, toneId] {
      int statusCode = 0;
      const auto opts =
          juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
              .withExtraHeaders("Authorization: Bearer " + key + "\r\nAccept: application/json")
              .withConnectionTimeoutMs(10000)
              .withStatusCode(&statusCode);
      auto stream = juce::URL(urlStr).createInputStream(opts);
      juce::String body = stream ? stream->readEntireStreamAsString() : juce::String();
      juce::MessageManager::callAsync([safe, toneId, body] {
        if (safe == nullptr)
          return;
        safe->handleModelsResponse(toneId, body);
      });
    });
  }

  void handleModelsResponse(int toneId, const juce::String &body) {
    const int sel = toneList.getSelectedRow();
    if (sel < 0 || sel >= (int)tones.size() || tones[(size_t)sel].id != toneId)
      return;

    variants.clear();
    const auto parsed = juce::JSON::parse(body);
    auto *arr = parsed.getProperty("data", juce::var()).getArray();
    if (arr == nullptr && parsed.isArray())
      arr = parsed.getArray();

    const bool defaultIr = (formatCombo.getSelectedId() == 2);
    if (arr != nullptr) {
      for (const auto &v : *arr) {
        if (auto *o = v.getDynamicObject()) {
          const juce::String url = o->getProperty("model_url").toString();
          if (url.isEmpty())
            continue;
          VariantEntry ve;
          ve.name = o->getProperty("name").toString();
          if (ve.name.isEmpty())
            ve.name = "Model #" + juce::String(variants.size() + 1);
          ve.url = url;
          ve.arch = o->getProperty("architecture").toString();
          ve.isIr = defaultIr || url.toLowerCase().contains(".wav");
          variants.push_back(std::move(ve));
        }
      }
    }
    variantList.updateContent();
    if (!variants.empty())
      variantList.selectRow(0, true, true);
    statusLbl.setText(variants.empty() ? "No downloadable captures on this tone."
                                       : (juce::String(variants.size()) + " capture variant(s) ready."),
                      juce::dontSendNotification);
    updateControls();
  }

  void downloadOrLoadSelected() {
    if (!showingOnline) {
      const int row = toneList.getSelectedRow();
      if (row >= 0 && row < (int)localFiles.size()) {
        const auto f = localFiles[(size_t)row];
        const bool isIr = f.hasFileExtension("wav");
        if (onCaptureSelected)
          onCaptureSelected(f, isIr);
      }
      return;
    }

    const int tRow = toneList.getSelectedRow();
    const int vRow = variantList.getSelectedRow();
    if (tRow < 0 || tRow >= (int)tones.size() || vRow < 0 || vRow >= (int)variants.size())
      return;

    const auto &t = tones[(size_t)tRow];
    const auto &v = variants[(size_t)vRow];
    const auto cleanBase = juce::File::createLegalFileName(t.title + " - " + v.name).trim();
    const juce::String ext = v.isIr ? ".wav" : ".nam";
    auto destDir = v.isIr ? getIrDirectory() : getNamDirectory();
    auto destFile = destDir.getChildFile(cleanBase + ext);
    if (destFile.existsAsFile() && destFile.getSize() > 128) {
      statusLbl.setText("Loaded cached " + destFile.getFileName(), juce::dontSendNotification);
      if (onCaptureSelected)
        onCaptureSelected(destFile, v.isIr);
      return;
    }

    const auto key = loadApiKey();
    statusLbl.setText("Downloading " + cleanBase + ext + "...", juce::dontSendNotification);
    downloadBtn.setEnabled(false);

    juce::Component::SafePointer<Tone3000Browser> safe(this);
    const juce::String urlStr = v.url;
    const bool isIr = v.isIr;
    juce::Thread::launch([safe, urlStr, key, destFile, isIr] {
      const auto opts =
          juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
              .withExtraHeaders(key.isNotEmpty() ? ("Authorization: Bearer " + key) : "")
              .withConnectionTimeoutMs(20000);
      auto stream = juce::URL(urlStr).createInputStream(opts);
      bool ok = false;
      if (stream != nullptr) {
        juce::MemoryBlock mb;
        stream->readIntoMemoryBlock(mb);
        if (mb.getSize() > 64) {
          juce::TemporaryFile tmp(destFile);
          if (tmp.getFile().replaceWithData(mb.getData(), mb.getSize()))
            ok = tmp.overwriteTargetFileWithTemporary();
        }
      }
      juce::MessageManager::callAsync([safe, ok, destFile, isIr] {
        if (safe == nullptr)
          return;
        safe->updateControls();
        if (ok) {
          safe->statusLbl.setText("Downloaded & loaded: " + destFile.getFileName(),
                                  juce::dontSendNotification);
          safe->refreshLocalList();
          if (safe->onCaptureSelected)
            safe->onCaptureSelected(destFile, isIr);
        } else {
          safe->statusLbl.setText("Download failed. Try again or check API key.",
                                  juce::dontSendNotification);
        }
      });
    });
  }

  void promptImportLocalFile() {
    const bool irMode = (formatCombo.getSelectedId() == 2);
    auto chooser = std::make_shared<juce::FileChooser>(
        irMode ? "Import Cab Impulse Response (.wav)" : "Import NAM Capture (.nam)",
        juce::File::getSpecialLocation(juce::File::userHomeDirectory),
        irMode ? "*.wav" : "*.nam");
    juce::Component::SafePointer<Tone3000Browser> safe(this);
    chooser->launchAsync(juce::FileBrowserComponent::openMode |
                             juce::FileBrowserComponent::canSelectFiles,
                         [safe, chooser, irMode](const juce::FileChooser &fc) {
                           if (safe == nullptr)
                             return;
                           const auto src = fc.getResult();
                           if (!src.existsAsFile())
                             return;
                           auto dest = (irMode ? getIrDirectory() : getNamDirectory())
                                           .getChildFile(src.getFileName());
                           if (src != dest)
                             src.copyFileTo(dest);
                           safe->refreshLocalList();
                           if (safe->onCaptureSelected)
                             safe->onCaptureSelected(dest.existsAsFile() ? dest : src, irMode);
                         });
  }

  void deleteSelectedLocal() {
    const int row = toneList.getSelectedRow();
    if (row < 0 || row >= (int)localFiles.size())
      return;
    const auto file = localFiles[(size_t)row];
    juce::Component::SafePointer<Tone3000Browser> safe(this);
    juce::AlertWindow::showOkCancelBox(
        juce::MessageBoxIconType::WarningIcon, "Delete Capture",
        "Delete \"" + file.getFileName() + "\" from disk?", "Delete", "Cancel", this,
        juce::ModalCallbackFunction::create([safe, file](int res) {
          if (safe == nullptr || res == 0)
            return;
          if (file.deleteFile())
            safe->refreshLocalList();
        }));
  }

  class ToneListModel : public juce::ListBoxModel {
  public:
    ToneListModel(Tone3000Browser &b) : owner(b) {}
    int getNumRows() override {
      return owner.showingOnline ? (int)owner.tones.size()
                                 : (int)owner.localFiles.size();
    }
    void paintListBoxItem(int row, juce::Graphics &g, int w, int h, bool selected) override {
      const auto &t = ThemeManager::getInstance().active();
      if (selected)
        g.fillAll(t.foh.withAlpha(0.24f));
      else if (row % 2 == 1)
        g.fillAll(t.panelAlt.withAlpha(0.32f));

      if (owner.showingOnline) {
        if (row < 0 || row >= (int)owner.tones.size())
          return;
        const auto &it = owner.tones[(size_t)row];
        g.setColour(t.text);
        g.setFont(BoutiqueLookAndFeel::uiFont(13.0f, true));
        g.drawText(it.title, 8, 3, w - 16, 17, juce::Justification::centredLeft, true);
        g.setColour(t.textDim);
        g.setFont(BoutiqueLookAndFeel::monoFont(10.5f, false));
        juce::String sub = it.creator;
        if (it.gear.isNotEmpty()) sub += " · " + it.gear;
        if (it.downloads > 0) sub += " · " + juce::String(it.downloads) + " DL";
        g.drawText(sub, 8, 21, w - 16, 15, juce::Justification::centredLeft, true);
      } else {
        if (row < 0 || row >= (int)owner.localFiles.size())
          return;
        const auto &f = owner.localFiles[(size_t)row];
        g.setColour(t.text);
        g.setFont(BoutiqueLookAndFeel::uiFont(13.0f, true));
        g.drawText(f.getFileNameWithoutExtension(), 8, 4, w - 16, 17,
                   juce::Justification::centredLeft, true);
        g.setColour(t.textDim);
        g.setFont(BoutiqueLookAndFeel::monoFont(10.0f, false));
        g.drawText(f.getFileExtension().toUpperCase() + " · " +
                       juce::String(f.getSize() / 1024) + " KB",
                   8, 22, w - 16, 14, juce::Justification::centredLeft, true);
      }
    }
    void selectedRowsChanged(int lastRowSelected) override {
      if (owner.showingOnline)
        owner.fetchModelsForTone(lastRowSelected);
      else
        owner.updateControls();
    }
    void listBoxItemDoubleClicked(int, const juce::MouseEvent &) override {
      if (!owner.showingOnline)
        owner.downloadOrLoadSelected();
    }
  private:
    Tone3000Browser &owner;
  };

  class VariantListModel : public juce::ListBoxModel {
  public:
    VariantListModel(Tone3000Browser &b) : owner(b) {}
    int getNumRows() override { return (int)owner.variants.size(); }
    void paintListBoxItem(int row, juce::Graphics &g, int w, int h, bool selected) override {
      if (row < 0 || row >= (int)owner.variants.size())
        return;
      const auto &t = ThemeManager::getInstance().active();
      const auto &v = owner.variants[(size_t)row];
      if (selected)
        g.fillAll(t.foh.withAlpha(0.24f));
      else if (row % 2 == 1)
        g.fillAll(t.panelAlt.withAlpha(0.32f));
      g.setColour(t.text);
      g.setFont(BoutiqueLookAndFeel::uiFont(12.5f, true));
      const juce::String label = v.arch.isNotEmpty() ? (v.name + " [" + v.arch + "]") : v.name;
      g.drawText(label, 8, 0, w - 16, h, juce::Justification::centredLeft, true);
    }
    void selectedRowsChanged(int) override { owner.updateControls(); }
    void listBoxItemDoubleClicked(int, const juce::MouseEvent &) override {
      owner.downloadOrLoadSelected();
    }
  private:
    Tone3000Browser &owner;
  };

  FilterMode filterMode = FilterMode::All;
  std::function<void(juce::File, bool isIr)> onCaptureSelected;
  std::function<void()> onClose;
  bool showingOnline = true;

  juce::Label titleLbl, statusLbl;
  juce::TextButton tabOnlineBtn, tabLocalBtn, apiKeyBtn, closeBtn, searchBtn,
      downloadBtn, importBtn, deleteLocalBtn;
  juce::TextEditor searchEdit;
  juce::ComboBox formatCombo, sortCombo;
  juce::ListBox toneList{"Tones"}, variantList{"Variants"};
  ToneListModel toneModel{*this};
  VariantListModel variantModel{*this};
  std::vector<ToneEntry> tones;
  std::vector<VariantEntry> variants;
  std::vector<juce::File> localFiles;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Tone3000Browser)
};

} // namespace Fanfare
