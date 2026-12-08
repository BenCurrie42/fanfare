#pragma once

#include <JuceHeader.h>
#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "FanfareConstants.h"
#include "FanfareEngine.h"
#include "ThemeManager.h"
#include <algorithm>
#include <vector>

namespace Fanfare {

//==============================================================================
// Plugin Manager Modal Overlay:
// - Configure custom VST3 scan folders (alongside system defaults)
// - Enable / disable discovered plugins (persisted in known_plugins.json)
// - Search by name, manufacturer, or path; filter All / Enabled / Disabled
// - Trigger a fresh background rescan right from the manager
//==============================================================================
class PluginManagerOverlay : public juce::Component {
public:
    PluginManagerOverlay(FanfareEngine& eng,
                         std::function<void()> onTriggerScan,
                         std::function<void()> onCloseCb)
        : engine(eng),
          onScan(std::move(onTriggerScan)),
          onClose(std::move(onCloseCb)),
          folderModel(*this),
          pluginModel(*this) {
        setWantsKeyboardFocus(true);

        // Header actions
        rescanBtn.setButtonText("Rescan Now");
        setButtonRole(rescanBtn, ButtonRole::Primary);
        rescanBtn.onClick = [this] {
            if (onScan)
                onScan();
        };
        addAndMakeVisible(rescanBtn);

        closeBtn.setButtonText("Close");
        setButtonRole(closeBtn, ButtonRole::Subtle);
        closeBtn.onClick = [this] { dismiss(); };
        addAndMakeVisible(closeBtn);

        // Folder controls
        addFolderBtn.setButtonText("+ Add Folder...");
        setButtonRole(addFolderBtn, ButtonRole::Standard);
        addFolderBtn.onClick = [this] { browseAndAddFolder(); };
        addAndMakeVisible(addFolderBtn);

        removeFolderBtn.setButtonText("Remove");
        setButtonRole(removeFolderBtn, ButtonRole::Subtle);
        removeFolderBtn.onClick = [this] { removeSelectedFolder(); };
        addAndMakeVisible(removeFolderBtn);

        folderList.setModel(&folderModel);
        folderList.setRowHeight(24);
        folderList.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        folderList.setColour(juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
        addAndMakeVisible(folderList);

        // Plugin search & filters
        searchBox.setTextToShowWhenEmpty("Search plugins, manufacturer, or path...",
                                         ThemeManager::getInstance().active().textFaint);
        searchBox.onTextChange = [this] { rebuildPluginRows(); };
        addAndMakeVisible(searchBox);

        filterAllBtn.setButtonText("All");
        filterEnabledBtn.setButtonText("Enabled");
        filterDisabledBtn.setButtonText("Disabled");
        for (auto* b : {&filterAllBtn, &filterEnabledBtn, &filterDisabledBtn}) {
            setButtonRole(*b, ButtonRole::Subtle);
            addAndMakeVisible(b);
        }
        filterAllBtn.onClick = [this] { setFilterMode(FilterMode::All); };
        filterEnabledBtn.onClick = [this] { setFilterMode(FilterMode::Enabled); };
        filterDisabledBtn.onClick = [this] { setFilterMode(FilterMode::Disabled); };

        enableAllBtn.setButtonText("Enable All");
        disableAllBtn.setButtonText("Disable All");
        setButtonRole(enableAllBtn, ButtonRole::Standard);
        setButtonRole(disableAllBtn, ButtonRole::Subtle);
        enableAllBtn.onClick = [this] {
            engine.setAllPluginsEnabled(true);
            rebuildPluginRows();
        };
        disableAllBtn.onClick = [this] {
            engine.setAllPluginsEnabled(false);
            rebuildPluginRows();
        };
        addAndMakeVisible(enableAllBtn);
        addAndMakeVisible(disableAllBtn);

        pluginList.setModel(&pluginModel);
        pluginList.setRowHeight(28);
        pluginList.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        pluginList.setColour(juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
        addAndMakeVisible(pluginList);

        refreshData();
        updateFilterButtonStyles();
    }

    void refreshData() {
        folderEntries.clear();
        for (const auto& d : FanfareConstants::getVst3SearchDirectories())
            folderEntries.push_back({d, true});
        for (const auto& d : engine.getCustomPluginDirectories()) {
            bool dup = false;
            for (const auto& e : folderEntries) {
                if (e.dir.getFullPathName().equalsIgnoreCase(d.getFullPathName())) {
                    dup = true;
                    break;
                }
            }
            if (!dup)
                folderEntries.push_back({d, false});
        }
        folderList.updateContent();
        updateRemoveFolderBtnState();
        rebuildPluginRows();
        repaint();
    }

    void paint(juce::Graphics& g) override {
        const auto& t = ThemeManager::getInstance().active();
        g.fillAll(juce::Colours::black.withAlpha(0.55f));

        const auto card = cardBounds().toFloat();
        juce::DropShadow(juce::Colours::black.withAlpha(0.6f), 28, {0, 8})
            .drawForRectangle(g, card.toNearestInt());

        g.setColour(t.panel);
        g.fillRoundedRectangle(card, 6.0f);
        g.setColour(t.borderStrong);
        g.drawRoundedRectangle(card.reduced(0.5f), 6.0f, 1.0f);

        const int padX = (int)card.getX() + 18;
        const int topY = (int)card.getY() + 14;

        g.setColour(t.text);
        g.setFont(BoutiqueLookAndFeel::condensedFont(16.0f, 0.08f));
        g.drawText("PLUGIN MANAGER", padX, topY, 220, 22, juce::Justification::centredLeft, false);

        // Enabled / Total summary badge
        const int total = engine.getNumAvailablePlugins();
        int enabledCount = 0;
        int quarantinedCount = 0;
        for (int i = 0; i < total; ++i) {
            if (engine.isPluginEnabled(i))
                ++enabledCount;
            if (engine.isPluginQuarantined(i))
                ++quarantinedCount;
        }
        juce::String summary = juce::String(enabledCount) + " enabled / " + juce::String(total) + " found";
        if (quarantinedCount > 0)
            summary += "  (" + juce::String(quarantinedCount) + " quarantined)";
        g.setColour(quarantinedCount > 0 ? t.warn : t.textDim);
        g.setFont(BoutiqueLookAndFeel::monoFont(11.5f, false));
        g.drawText(summary, padX + 185, topY + 2, 340, 18, juce::Justification::centredLeft, false);

        // Section labels & recessed wells
        g.setColour(t.textDim);
        g.setFont(BoutiqueLookAndFeel::condensedFont(11.0f, 0.08f));
        g.drawText("SCAN FOLDERS (VST3 / VST2 / CLAP / LV2)", folderWellBounds.getX(), folderWellBounds.getY() - 18,
                   260, 16, juce::Justification::centredLeft, false);

        g.setColour(t.sunken);
        g.fillRoundedRectangle(folderWellBounds.toFloat(), 4.0f);
        g.setColour(t.border);
        g.drawRoundedRectangle(folderWellBounds.toFloat().reduced(0.5f), 4.0f, 1.0f);

        g.setColour(t.sunken);
        g.fillRoundedRectangle(pluginWellBounds.toFloat(), 4.0f);
        g.setColour(t.border);
        g.drawRoundedRectangle(pluginWellBounds.toFloat().reduced(0.5f), 4.0f, 1.0f);

        if (filteredIndices.empty()) {
            g.setColour(t.textFaint);
            g.setFont(BoutiqueLookAndFeel::uiFont(12.5f, false));
            const juce::String emptyMsg = (total == 0)
                ? "No plugins found yet. Add a folder above and click Rescan Now."
                : "No plugins match the current search or filter.";
            g.drawFittedText(emptyMsg, pluginWellBounds.reduced(20), juce::Justification::centred, 2);
        }
    }

    void resized() override {
        const auto card = cardBounds();
        auto area = card.reduced(18, 14);

        // Top header row
        auto hdr = area.removeFromTop(28);
        closeBtn.setBounds(hdr.removeFromRight(64));
        hdr.removeFromRight(8);
        rescanBtn.setBounds(hdr.removeFromRight(104));

        area.removeFromTop(10);

        // Scan folders header + buttons
        auto fHdr = area.removeFromTop(24);
        removeFolderBtn.setBounds(fHdr.removeFromRight(72));
        fHdr.removeFromRight(6);
        addFolderBtn.setBounds(fHdr.removeFromRight(116));

        area.removeFromTop(4);
        folderWellBounds = area.removeFromTop(82);
        folderList.setBounds(folderWellBounds.reduced(3));

        area.removeFromTop(12);

        // Search + filter + bulk actions row
        auto ctrl = area.removeFromTop(26);
        disableAllBtn.setBounds(ctrl.removeFromRight(82));
        ctrl.removeFromRight(6);
        enableAllBtn.setBounds(ctrl.removeFromRight(78));
        ctrl.removeFromRight(10);
        filterDisabledBtn.setBounds(ctrl.removeFromRight(66));
        ctrl.removeFromRight(4);
        filterEnabledBtn.setBounds(ctrl.removeFromRight(64));
        ctrl.removeFromRight(4);
        filterAllBtn.setBounds(ctrl.removeFromRight(42));
        ctrl.removeFromRight(10);
        searchBox.setBounds(ctrl);

        area.removeFromTop(8);
        pluginWellBounds = area;
        pluginList.setBounds(pluginWellBounds.reduced(3));
    }

    void mouseDown(const juce::MouseEvent& e) override {
        if (e.eventComponent == this && !cardBounds().contains(e.getPosition()))
            dismiss();
    }

    bool keyPressed(const juce::KeyPress& key) override {
        if (key == juce::KeyPress::escapeKey) {
            dismiss();
            return true;
        }
        return false;
    }

private:
    enum class FilterMode { All, Enabled, Disabled };

    struct FolderEntry {
        juce::File dir;
        bool isDefault = false;
    };

    class FolderListModel : public juce::ListBoxModel {
    public:
        explicit FolderListModel(PluginManagerOverlay& o) : owner(o) {}
        int getNumRows() override { return (int)owner.folderEntries.size(); }
        void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool selected) override {
            if (row < 0 || row >= (int)owner.folderEntries.size()) return;
            const auto& t = ThemeManager::getInstance().active();
            const auto& item = owner.folderEntries[(size_t)row];
            if (selected) {
                g.setColour(t.accent.withAlpha(0.16f));
                g.fillRect(0, 0, w, h);
            }
            const bool exists = item.dir.isDirectory();
            g.setColour(exists ? t.text : t.textFaint);
            g.setFont(BoutiqueLookAndFeel::monoFont(11.0f, false));
            const int badgeW = item.isDefault ? 64 : (exists ? 58 : 70);
            g.drawFittedText(item.dir.getFullPathName(), 8, 0, w - badgeW - 14, h,
                             juce::Justification::centredLeft, 1, 0.85f);

            const juce::String tag = item.isDefault ? "DEFAULT" : (exists ? "CUSTOM" : "MISSING");
            g.setColour(item.isDefault ? t.textFaint : (exists ? t.foh : t.danger));
            g.setFont(BoutiqueLookAndFeel::condensedFont(9.5f, 0.08f));
            g.drawText(tag, w - badgeW - 6, 0, badgeW, h, juce::Justification::centredRight, false);
        }
        void selectedRowsChanged(int) override { owner.updateRemoveFolderBtnState(); }
    private:
        PluginManagerOverlay& owner;
    };

    class PluginListModel : public juce::ListBoxModel {
    public:
        explicit PluginListModel(PluginManagerOverlay& o) : owner(o) {}
        static constexpr int kColGap = 10;

        int getNumRows() override {
            return ((int)owner.filteredIndices.size() + 1) / 2;
        }

        void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool) override {
            const int total = (int)owner.filteredIndices.size();
            const int leftPos = row * 2;
            if (leftPos < 0 || leftPos >= total) return;

            const int colW = (w - kColGap) / 2;
            paintPluginCell(g, 0, colW, h, owner.filteredIndices[(size_t)leftPos]);

            const int rightPos = leftPos + 1;
            if (rightPos < total) {
                const auto& t = ThemeManager::getInstance().active();
                g.setColour(t.hairline.withAlpha(0.35f));
                g.drawVerticalLine(colW + kColGap / 2, 3.0f, (float)(h - 3));
                paintPluginCell(g, colW + kColGap, w - (colW + kColGap), h,
                                owner.filteredIndices[(size_t)rightPos]);
            }
        }

        void listBoxItemClicked(int row, const juce::MouseEvent& e) override {
            const int total = (int)owner.filteredIndices.size();
            const int contentW = juce::jmax(1, owner.pluginList.getVisibleContentWidth());
            const int colW = (contentW - kColGap) / 2;
            const int col = (e.x >= colW + kColGap / 2) ? 1 : 0;
            const int pos = row * 2 + col;
            if (pos < 0 || pos >= total) return;
            const int idx = owner.filteredIndices[(size_t)pos];
            owner.engine.setPluginEnabled(idx, !owner.engine.isPluginEnabled(idx));
            owner.rebuildPluginRows();
        }
    private:
        void paintPluginCell(juce::Graphics& g, int cellX, int cellW, int h, int idx) {
            const auto& t = ThemeManager::getInstance().active();
            const bool en = owner.engine.isPluginEnabled(idx);
            const bool quar = owner.engine.isPluginQuarantined(idx);
            const juce::String name = owner.engine.getAvailablePluginName(idx);
            const juce::String mfg = owner.engine.getAvailablePluginManufacturer(idx);
            const juce::String path = owner.engine.getAvailablePluginPath(idx);
            juce::String fmt = FanfareConstants::pluginFormatTag(path)
                                   .removeCharacters("()")
                                   .trim();
            if (fmt.isEmpty())
                fmt = "VST3";

            // Checkbox
            const juce::Rectangle<float> cb((float)cellX + 8.0f, (h - 15.0f) * 0.5f, 15.0f, 15.0f);
            g.setColour(en ? t.accent.withAlpha(0.22f)
                           : (quar ? t.danger.withAlpha(0.18f) : t.panelAlt));
            g.fillRoundedRectangle(cb, 3.0f);
            g.setColour(en ? t.accent : (quar ? t.danger : t.borderStrong));
            g.drawRoundedRectangle(cb, 3.0f, 1.0f);
            if (en) {
                g.setColour(t.accent);
                g.setFont(BoutiqueLookAndFeel::uiFont(11.0f, true));
                g.drawText(juce::String::fromUTF8("\xe2\x9c\x93"), cb.toNearestInt(),
                           juce::Justification::centred, false);
            } else if (quar) {
                g.setColour(t.danger);
                g.setFont(BoutiqueLookAndFeel::monoFont(10.5f, true));
                g.drawText("!", cb.toNearestInt(), juce::Justification::centred, false);
            }

            // Format pill on cell right
            const int fmtW = 36;
            const juce::Rectangle<int> fmtRect(cellX + cellW - fmtW - 6, (h - 16) / 2, fmtW, 16);
            g.setColour(t.panelAlt);
            g.fillRoundedRectangle(fmtRect.toFloat(), 3.0f);
            g.setColour(t.textDim);
            g.setFont(BoutiqueLookAndFeel::monoFont(9.0f, false));
            g.drawText(fmt, fmtRect, juce::Justification::centred, false);

            int rightEdge = fmtRect.getX();

            // Quarantine badge (replaces manufacturer column when quarantined)
            if (quar) {
                const int qW = 74;
                const juce::Rectangle<int> qRect(rightEdge - qW - 6, (h - 16) / 2, qW, 16);
                g.setColour(t.danger.withAlpha(0.20f));
                g.fillRoundedRectangle(qRect.toFloat(), 3.0f);
                g.setColour(t.danger);
                g.drawRoundedRectangle(qRect.toFloat().reduced(0.5f), 3.0f, 1.0f);
                g.setFont(BoutiqueLookAndFeel::monoFont(8.5f, true));
                g.drawText("QUARANTINED", qRect, juce::Justification::centred, false);
                rightEdge = qRect.getX();
            } else {
                // Manufacturer column (compact in 2-col layout)
                const int mfgW = juce::jmin(95, cellW / 4);
                const juce::Rectangle<int> mfgRect(rightEdge - mfgW - 6, 0, mfgW, h);
                g.setColour(t.textDim);
                g.setFont(BoutiqueLookAndFeel::uiFont(10.5f, false));
                g.drawFittedText(mfg, mfgRect, juce::Justification::centredRight, 1, 0.85f);
                rightEdge = mfgRect.getX();
            }

            // Plugin name
            const int nameX = cellX + 30;
            const int nameW = juce::jmax(40, rightEdge - nameX - 6);
            g.setColour(en ? t.text : (quar ? t.danger.interpolatedWith(t.textDim, 0.45f) : t.textFaint));
            g.setFont(BoutiqueLookAndFeel::uiFont(12.0f, en));
            g.drawFittedText(name, nameX, 0, nameW, h, juce::Justification::centredLeft, 1, 0.85f);

            g.setColour(t.hairline.withAlpha(0.45f));
            g.drawHorizontalLine(h - 1, (float)(cellX + 6), (float)(cellX + cellW - 6));
        }

        PluginManagerOverlay& owner;
    };

    juce::Rectangle<int> cardBounds() const {
        const int w = juce::jmin(880, juce::jmax(460, getWidth() - 48));
        const int h = juce::jmin(640, juce::jmax(380, getHeight() - 48));
        return getLocalBounds().withSizeKeepingCentre(w, h);
    }

    void setFilterMode(FilterMode m) {
        filterMode = m;
        updateFilterButtonStyles();
        rebuildPluginRows();
    }

    void updateFilterButtonStyles() {
        setButtonRole(filterAllBtn, filterMode == FilterMode::All ? ButtonRole::Primary : ButtonRole::Subtle);
        setButtonRole(filterEnabledBtn, filterMode == FilterMode::Enabled ? ButtonRole::Primary : ButtonRole::Subtle);
        setButtonRole(filterDisabledBtn, filterMode == FilterMode::Disabled ? ButtonRole::Primary : ButtonRole::Subtle);
        repaint();
    }

    void updateRemoveFolderBtnState() {
        const int sel = folderList.getSelectedRow();
        const bool canRemove = sel >= 0 && sel < (int)folderEntries.size() &&
                               !folderEntries[(size_t)sel].isDefault;
        removeFolderBtn.setEnabled(canRemove);
    }

    void browseAndAddFolder() {
        folderChooser = std::make_unique<juce::FileChooser>(
            "Select VST3 Plugin Folder",
            FanfareConstants::getVst3Directory());
        juce::Component::SafePointer<PluginManagerOverlay> safe(this);
        folderChooser->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [safe](const juce::FileChooser& fc) {
                if (safe == nullptr) return;
                const auto chosen = fc.getResult();
                if (chosen.isDirectory()) {
                    safe->engine.addCustomPluginDirectory(chosen);
                    safe->refreshData();
                }
            });
    }

    void removeSelectedFolder() {
        const int sel = folderList.getSelectedRow();
        if (sel < 0 || sel >= (int)folderEntries.size()) return;
        if (folderEntries[(size_t)sel].isDefault) return;
        engine.removeCustomPluginDirectory(folderEntries[(size_t)sel].dir);
        refreshData();
    }

    void rebuildPluginRows() {
        filteredIndices.clear();
        const juce::String q = searchBox.getText().trim().toLowerCase();
        const int n = engine.getNumAvailablePlugins();
        for (int i = 0; i < n; ++i) {
            const bool en = engine.isPluginEnabled(i);
            if (filterMode == FilterMode::Enabled && !en) continue;
            if (filterMode == FilterMode::Disabled && en) continue;
            if (q.isNotEmpty()) {
                const juce::String hay =
                    (engine.getAvailablePluginName(i) + " " +
                     engine.getAvailablePluginManufacturer(i) + " " +
                     engine.getAvailablePluginPath(i)).toLowerCase();
                if (!hay.contains(q))
                    continue;
            }
            filteredIndices.push_back(i);
        }
        pluginList.updateContent();
        repaint();
    }

    void dismiss() {
        auto cb = onClose;
        juce::MessageManager::callAsync([cb = std::move(cb)]() {
            if (cb) cb();
        });
    }

    FanfareEngine& engine;
    std::function<void()> onScan;
    std::function<void()> onClose;

    FilterMode filterMode = FilterMode::All;
    std::vector<FolderEntry> folderEntries;
    std::vector<int> filteredIndices;

    FolderListModel folderModel;
    PluginListModel pluginModel;

    juce::TextButton rescanBtn, closeBtn;
    juce::TextButton addFolderBtn, removeFolderBtn;
    juce::ListBox folderList;
    juce::TextEditor searchBox;
    juce::TextButton filterAllBtn, filterEnabledBtn, filterDisabledBtn;
    juce::TextButton enableAllBtn, disableAllBtn;
    juce::ListBox pluginList;

    juce::Rectangle<int> folderWellBounds;
    juce::Rectangle<int> pluginWellBounds;
    std::unique_ptr<juce::FileChooser> folderChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginManagerOverlay)
};

} // namespace Fanfare
