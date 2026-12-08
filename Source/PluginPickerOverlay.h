#pragma once

#include <JuceHeader.h>
#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "FanfareConstants.h"
#include "FanfareEngine.h"
#include "ThemeManager.h"
#include <algorithm>
#include <set>
#include <vector>

namespace Fanfare {

//==============================================================================
// Searchable Plugin Picker Overlay for a Channel Strip Layer Slot:
// - Instant type-to-filter search (Enter loads top match, Esc closes)
// - Filter tabs: All / Built-in / External (VST3, VST2, CLAP, LV2, AU) + Manufacturer dropdown
// - Respects enabled/disabled state from Plugin Manager
// - Prominent "Remove / Clear Slot" button when a layer is occupied
// - Direct "Browse..." plugin file load, "Send MIDI OUT...", and "Plugin Manager..."
//==============================================================================
class PluginPickerOverlay : public juce::Component, private juce::ListBoxModel {
public:
    struct Callbacks {
        std::function<void(int)> onSelectBuiltin;     // -4 Hairspray, -5 Poloshirt FM, -6 Doo-B, -7 HotelBar, -8 Pedalboard
        std::function<void(int)> onSelectPluginIndex; // index into engine.availablePlugins
        std::function<void()> onClearSlot;
        std::function<void()> onMidiOut;
        std::function<void()> onOpenManager;
        std::function<void()> onClose;
    };

    PluginPickerOverlay(FanfareEngine& eng,
                        int chainIdx,
                        bool allowBuiltins,
                        bool slotHasContent,
                        const juce::String& currentName,
                        Callbacks cbs)
        : engine(eng),
          chainIndex(chainIdx),
          showBuiltins(allowBuiltins),
          hasExisting(slotHasContent),
          currentLabel(currentName),
          callbacks(std::move(cbs)) {
        setWantsKeyboardFocus(true);

        closeBtn.setButtonText("Close");
        setButtonRole(closeBtn, ButtonRole::Subtle);
        closeBtn.onClick = [this] { dismiss(); };
        addAndMakeVisible(closeBtn);

        clearSlotBtn.setButtonText("Remove / Clear Slot");
        setButtonRole(clearSlotBtn, ButtonRole::Danger);
        clearSlotBtn.setVisible(hasExisting);
        clearSlotBtn.onClick = [this] { dismiss(callbacks.onClearSlot); };
        addChildComponent(clearSlotBtn);

        searchBox.setTextToShowWhenEmpty("Type to search instruments, effects, or manufacturer...",
                                         ThemeManager::getInstance().active().textFaint);
        searchBox.onTextChange = [this] { rebuildRows(); };
        searchBox.onReturnKey = [this] { activateRow(selectedItemIndex); };
        searchBox.onEscapeKey = [this] { dismiss(); };
        addAndMakeVisible(searchBox);

        tabAllBtn.setButtonText("All");
        tabBuiltinBtn.setButtonText("Built-in");
        tabExternalBtn.setButtonText("Plugins");
        for (auto* b : {&tabAllBtn, &tabBuiltinBtn, &tabExternalBtn}) {
            setButtonRole(*b, ButtonRole::Subtle);
            addAndMakeVisible(b);
        }
        tabBuiltinBtn.setVisible(showBuiltins);
        tabAllBtn.onClick = [this] { setTab(Tab::All); };
        tabBuiltinBtn.onClick = [this] { setTab(Tab::BuiltIn); };
        tabExternalBtn.onClick = [this] { setTab(Tab::External); };

        // Manufacturer filter combo
        populateManufacturers();
        mfgCombo.onChange = [this] { rebuildRows(); };
        addAndMakeVisible(mfgCombo);

        listBox.setModel(this);
        listBox.setRowHeight(28);
        listBox.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        listBox.setColour(juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
        addAndMakeVisible(listBox);

        browseBtn.setButtonText("Browse...");
        midiOutBtn.setButtonText("Send MIDI OUT...");
        managerBtn.setButtonText("Plugin Manager...");
        setButtonRole(browseBtn, ButtonRole::Standard);
        setButtonRole(midiOutBtn, ButtonRole::Subtle);
        setButtonRole(managerBtn, ButtonRole::Subtle);
        browseBtn.onClick = [this] { browseDirectVst3(); };
        midiOutBtn.onClick = [this] { dismiss(callbacks.onMidiOut); };
        managerBtn.onClick = [this] { dismiss(callbacks.onOpenManager); };
        addAndMakeVisible(browseBtn);
        addAndMakeVisible(midiOutBtn);
        addAndMakeVisible(managerBtn);

        updateTabStyles();
        rebuildRows();

        juce::Component::SafePointer<PluginPickerOverlay> safe(this);
        juce::MessageManager::callAsync([safe] {
            if (safe != nullptr)
                safe->searchBox.grabKeyboardFocus();
        });
    }

    void paint(juce::Graphics& g) override {
        const auto& t = ThemeManager::getInstance().active();
        g.fillAll(juce::Colours::black.withAlpha(0.52f));

        const auto card = cardBounds().toFloat();
        juce::DropShadow(juce::Colours::black.withAlpha(0.6f), 26, {0, 8})
            .drawForRectangle(g, card.toNearestInt());

        g.setColour(t.panel);
        g.fillRoundedRectangle(card, 6.0f);
        g.setColour(t.borderStrong);
        g.drawRoundedRectangle(card.reduced(0.5f), 6.0f, 1.0f);

        const int padX = (int)card.getX() + 18;
        const int topY = (int)card.getY() + 14;

        g.setColour(t.text);
        g.setFont(BoutiqueLookAndFeel::condensedFont(15.5f, 0.08f));
        g.drawText("SELECT INSTRUMENT / FX  -  LAYER " + juce::String(chainIndex + 1),
                   padX, topY, 340, 22, juce::Justification::centredLeft, false);

        if (hasExisting && currentLabel.isNotEmpty()) {
            g.setColour(t.textDim);
            g.setFont(BoutiqueLookAndFeel::monoFont(10.5f, false));
            g.drawFittedText("Current: " + currentLabel, padX, topY + 21, 340, 15,
                             juce::Justification::centredLeft, 1, 0.85f);
        }

        g.setColour(t.sunken);
        g.fillRoundedRectangle(listWellBounds.toFloat(), 4.0f);
        g.setColour(t.border);
        g.drawRoundedRectangle(listWellBounds.toFloat().reduced(0.5f), 4.0f, 1.0f);

        if (rows.empty()) {
            g.setColour(t.textFaint);
            g.setFont(BoutiqueLookAndFeel::uiFont(12.5f, false));
            g.drawFittedText("No matching plugins. Try clearing the search or open Plugin Manager to scan folders.",
                             listWellBounds.reduced(20), juce::Justification::centred, 2);
        }
    }

    void resized() override {
        const auto card = cardBounds();
        auto area = card.reduced(18, 14);

        auto hdr = area.removeFromTop(hasExisting ? 38 : 28);
        auto hdrTop = hdr.removeFromTop(26);
        closeBtn.setBounds(hdrTop.removeFromRight(62));
        if (hasExisting) {
            hdrTop.removeFromRight(8);
            clearSlotBtn.setBounds(hdrTop.removeFromRight(144));
        }

        area.removeFromTop(8);
        searchBox.setBounds(area.removeFromTop(28));
        area.removeFromTop(8);

        auto filterRow = area.removeFromTop(24);
        tabAllBtn.setBounds(filterRow.removeFromLeft(44));
        filterRow.removeFromLeft(4);
        if (showBuiltins) {
            tabBuiltinBtn.setBounds(filterRow.removeFromLeft(66));
            filterRow.removeFromLeft(4);
        }
        tabExternalBtn.setBounds(filterRow.removeFromLeft(76));
        filterRow.removeFromLeft(10);
        mfgCombo.setBounds(filterRow);

        area.removeFromTop(8);

        auto footer = area.removeFromBottom(28);
        browseBtn.setBounds(footer.removeFromLeft(116));
        footer.removeFromLeft(6);
        midiOutBtn.setBounds(footer.removeFromLeft(120));
        managerBtn.setBounds(footer.removeFromRight(128));

        area.removeFromBottom(8);
        listWellBounds = area;
        listBox.setBounds(listWellBounds.reduced(3));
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
    enum class Tab { All, BuiltIn, External };

    struct RowItem {
        juce::String title;
        juce::String subtitle;
        juce::String tag;
        bool isBuiltIn = false;
        int builtinId = 0;
        int pluginIndex = -1;
    };

    static constexpr int kColGap = 10;

    int getNumRows() override { return ((int)rows.size() + 1) / 2; }

    void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool) override {
        const int total = (int)rows.size();
        const int leftPos = row * 2;
        if (leftPos < 0 || leftPos >= total) return;

        const int colW = (w - kColGap) / 2;
        paintPickerCell(g, 0, colW, h, leftPos);

        const int rightPos = leftPos + 1;
        if (rightPos < total) {
            const auto& t = ThemeManager::getInstance().active();
            g.setColour(t.hairline.withAlpha(0.35f));
            g.drawVerticalLine(colW + kColGap / 2, 3.0f, (float)(h - 3));
            paintPickerCell(g, colW + kColGap, w - (colW + kColGap), h, rightPos);
        }
    }

    void paintPickerCell(juce::Graphics& g, int cellX, int cellW, int h, int pos) {
        const auto& t = ThemeManager::getInstance().active();
        const auto& r = rows[(size_t)pos];
        const bool isSel = (pos == selectedItemIndex);

        if (isSel) {
            g.setColour(t.accent.withAlpha(0.16f));
            g.fillRect(cellX, 0, cellW, h);
            g.setColour(t.accent);
            g.fillRect(cellX, 3, 2, h - 6);
        }

        const int tagW = 54;
        const juce::Rectangle<int> tagRect(cellX + cellW - tagW - 6, (h - 16) / 2, tagW, 16);
        g.setColour(r.isBuiltIn ? t.accent.withAlpha(0.18f) : t.panelAlt);
        g.fillRoundedRectangle(tagRect.toFloat(), 3.0f);
        g.setColour(r.isBuiltIn ? t.accent : t.textDim);
        g.setFont(BoutiqueLookAndFeel::monoFont(9.0f, r.isBuiltIn));
        g.drawText(r.tag, tagRect, juce::Justification::centred, false);

        const int subW = juce::jmin(110, cellW / 4);
        const juce::Rectangle<int> subRect(tagRect.getX() - subW - 6, 0, subW, h);
        g.setColour(t.textDim);
        g.setFont(BoutiqueLookAndFeel::uiFont(10.5f, false));
        g.drawFittedText(r.subtitle, subRect, juce::Justification::centredRight, 1, 0.85f);

        const int titleX = cellX + 8;
        const int titleW = juce::jmax(40, subRect.getX() - titleX - 6);
        g.setColour(t.text);
        g.setFont(BoutiqueLookAndFeel::uiFont(12.0f, r.isBuiltIn));
        g.drawFittedText(r.title, titleX, 0, titleW, h, juce::Justification::centredLeft, 1, 0.85f);

        g.setColour(t.hairline.withAlpha(0.45f));
        g.drawHorizontalLine(h - 1, (float)(cellX + 6), (float)(cellX + cellW - 6));
    }

    void listBoxItemClicked(int row, const juce::MouseEvent& e) override {
        const int total = (int)rows.size();
        const int contentW = juce::jmax(1, listBox.getVisibleContentWidth());
        const int colW = (contentW - kColGap) / 2;
        const int col = (e.x >= colW + kColGap / 2) ? 1 : 0;
        const int pos = row * 2 + col;
        if (pos < 0 || pos >= total) return;
        selectedItemIndex = pos;
        activateRow(pos);
    }

    void activateRow(int row) {
        if (row < 0 || row >= (int)rows.size()) return;
        const auto r = rows[(size_t)row];
        if (r.isBuiltIn) {
            auto cb = callbacks.onSelectBuiltin;
            const int id = r.builtinId;
            dismiss(cb ? [cb, id] { cb(id); } : std::function<void()>{});
        } else if (r.pluginIndex >= 0) {
            auto cb = callbacks.onSelectPluginIndex;
            const int idx = r.pluginIndex;
            dismiss(cb ? [cb, idx] { cb(idx); } : std::function<void()>{});
        }
    }

    void populateManufacturers() {
        mfgCombo.clear(juce::dontSendNotification);
        mfgCombo.addItem("All Manufacturers", 1);
        std::set<juce::String> mfgs;
        const int n = engine.getNumAvailablePlugins();
        for (int i = 0; i < n; ++i) {
            if (!engine.isPluginEnabled(i)) continue;
            const auto m = engine.getAvailablePluginManufacturer(i).trim();
            if (m.isNotEmpty())
                mfgs.insert(m);
        }
        int id = 2;
        for (const auto& m : mfgs)
            mfgCombo.addItem(m, id++);
        mfgCombo.setSelectedId(1, juce::dontSendNotification);
    }

    void setTab(Tab t) {
        activeTab = t;
        updateTabStyles();
        rebuildRows();
    }

    void updateTabStyles() {
        setButtonRole(tabAllBtn, activeTab == Tab::All ? ButtonRole::Primary : ButtonRole::Subtle);
        setButtonRole(tabBuiltinBtn, activeTab == Tab::BuiltIn ? ButtonRole::Primary : ButtonRole::Subtle);
        setButtonRole(tabExternalBtn, activeTab == Tab::External ? ButtonRole::Primary : ButtonRole::Subtle);
        repaint();
    }

    void rebuildRows() {
        rows.clear();
        const juce::String q = searchBox.getText().trim().toLowerCase();
        const bool filterMfg = mfgCombo.getSelectedId() > 1;
        const juce::String selectedMfg = filterMfg ? mfgCombo.getText() : juce::String();

        if (showBuiltins && !filterMfg && (activeTab == Tab::All || activeTab == Tab::BuiltIn)) {
            struct BuiltinSpec { int id; const char* title; const char* sub; };
            static constexpr BuiltinSpec kBuiltins[] = {
                {-6, "Doo-B Organ", "91-Tonewheel B3 + Dual Leslie"},
                {-7, "HotelBar Electric Piano", "Room 73 Rhodes & Room 200A Wurli"},
                {-4, "Hairspray Polysynth", "16-Voice Analog + Wavetable"},
                {-5, "Poloshirt FM", "16-Voice DX7 / DX21 / TX81Z"},
                {-8, "Pedalboard FX Chain", "12-Slot NAM / Stompbox Deck"},
            };
            for (const auto& b : kBuiltins) {
                if (q.isEmpty() ||
                    juce::String(b.title).toLowerCase().contains(q) ||
                    juce::String(b.sub).toLowerCase().contains(q)) {
                    rows.push_back({b.title, b.sub, "BUILT-IN", true, b.id, -1});
                }
            }
        }

        if (activeTab == Tab::All || activeTab == Tab::External) {
            const int n = engine.getNumAvailablePlugins();
            for (int i = 0; i < n; ++i) {
                if (!engine.isPluginEnabled(i))
                    continue;
                const juce::String name = engine.getAvailablePluginName(i);
                const juce::String mfg = engine.getAvailablePluginManufacturer(i);
                if (filterMfg && !mfg.equalsIgnoreCase(selectedMfg))
                    continue;
                if (q.isNotEmpty()) {
                    const juce::String hay = (name + " " + mfg).toLowerCase();
                    if (!hay.contains(q))
                        continue;
                }
                const juce::String path = engine.getAvailablePluginPath(i);
                // VST3 / VST2 / CLAP / LV2 / AU badges come from one helper so
                // the picker never mislabels a hosted format as VST3.
                juce::String tag = FanfareConstants::pluginFormatTag(path)
                                       .removeCharacters("()")
                                       .trim();
                if (tag.isEmpty())
                    tag = "VST3";
                rows.push_back({name, mfg, tag, false, 0, i});
            }
        }

        selectedItemIndex = rows.empty() ? -1 : 0;
        listBox.updateContent();
        if (!rows.empty())
            listBox.selectRow(0);
        repaint();
    }

    void browseDirectVst3() {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Select Plugin",
            FanfareConstants::getVst3Directory(),
            "*.vst3;*.clap;*.vst;*.dll");
        juce::Component::SafePointer<PluginPickerOverlay> safe(this);
        fileChooser->launchAsync(
            juce::FileBrowserComponent::openMode |
                juce::FileBrowserComponent::canSelectFiles |
                juce::FileBrowserComponent::canSelectDirectories,
            [safe](const juce::FileChooser& fc) {
                if (safe == nullptr) return;
                const auto chosen = fc.getResult();
                if (!chosen.exists() || FanfareConstants::pluginFormatTag(
                                            chosen.getFullPathName()).isEmpty())
                    return;
                const int idx = safe->engine.addOrFindPluginByFile(chosen);
                if (idx >= 0) {
                    auto cb = safe->callbacks.onSelectPluginIndex;
                    safe->dismiss(cb ? [cb, idx] { cb(idx); } : std::function<void()>{});
                }
            });
    }

    juce::Rectangle<int> cardBounds() const {
        const int w = juce::jmin(880, juce::jmax(460, getWidth() - 48));
        const int h = juce::jmin(580, juce::jmax(340, getHeight() - 48));
        return getLocalBounds().withSizeKeepingCentre(w, h);
    }

    void dismiss(std::function<void()> after = {}) {
        if (isDismissing) return;
        isDismissing = true;
        auto closeCb = callbacks.onClose;
        juce::MessageManager::callAsync([closeCb = std::move(closeCb), afterCb = std::move(after)]() {
            if (closeCb) closeCb();
            if (afterCb) afterCb();
        });
    }

    FanfareEngine& engine;
    int chainIndex = 0;
    bool showBuiltins = true;
    bool hasExisting = false;
    bool isDismissing = false;
    juce::String currentLabel;
    Callbacks callbacks;

    Tab activeTab = Tab::All;
    std::vector<RowItem> rows;
    int selectedItemIndex = 0;

    juce::TextButton closeBtn, clearSlotBtn;
    juce::TextEditor searchBox;
    juce::TextButton tabAllBtn, tabBuiltinBtn, tabExternalBtn;
    juce::ComboBox mfgCombo;
    juce::ListBox listBox;
    juce::TextButton browseBtn, midiOutBtn, managerBtn;
    juce::Rectangle<int> listWellBounds;
    std::unique_ptr<juce::FileChooser> fileChooser;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(PluginPickerOverlay)
};

} // namespace Fanfare
