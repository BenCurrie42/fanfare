#pragma once

#include <JuceHeader.h>
#include <array>
#include <atomic>

#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "ControllerTemplateLibrary.h"
#include "FanfareConstants.h"
#include "FeedbackClient.h"
#include "MidiLearnBus.h"
#include "ThemeManager.h"

// ControllerProfile - "define your controller once".
//
// The player names the physical knobs / faders / pedals on their keyboard and
// the CC each one sends (type it or press Learn and move the control). Fanfare
// then uses that map everywhere: one click in a strip's CC manager allows the
// whole controller on that strip, and CC numbers are shown by control name
// ("Drawbar 8' (CC79)") instead of bare numbers.
//
// Replaces the hard-wired CK88 preset button: the default profile is seeded
// with the same Roland CK88 CCs, so nothing changes until the profile is edited.
// Stored in %APPDATA%/Fanfare/settings/controller_profile.json.
namespace Fanfare {

struct ControllerControl {
    juce::String name;
    int cc = -1;
};

class ControllerProfile : public juce::ChangeBroadcaster {
public:
    static ControllerProfile& get() {
        static ControllerProfile instance;
        return instance;
    }

    static juce::File file() {
        return FanfareConstants::getAppDirectory().getChildFile("settings")
            .getChildFile("controller_profile.json");
    }

    juce::String getName() const {
        const juce::SpinLock::ScopedLockType sl(profileLock);
        return name;
    }

    std::vector<ControllerControl> getControls() const {
        const juce::SpinLock::ScopedLockType sl(profileLock);
        return controls;
    }

    // --- Drawbar row (profile schema v2) ---
    // The 9 CCs, in Hammond slider order, that this controller's physical
    // drawbar/fader row sends. Set by loading a template that carries a
    // drawbars9 row; absent = no row and the B3's Auto mode falls back to
    // the built-in CC conventions. Exposed as atomics + a revision counter
    // so the B3 audio thread can pick the row up without locks or copies.
    static constexpr int kNumDrawbarCcs = 9;
    const std::atomic<uint32_t>& revisionRef() const { return revision; }
    bool drawbarRowValid() const {
        return drawbarRowValid_.load(std::memory_order_acquire);
    }
    int drawbarCcAt(int i) const {
        return drawbarRowAtomic_[(size_t) juce::jlimit(0, kNumDrawbarCcs - 1, i)]
            .load(std::memory_order_relaxed);
    }
    juce::String getDrawbarRowName() const {
        const juce::SpinLock::ScopedLockType sl(profileLock);
        return drawbarRowName;
    }

    void setProfile(const juce::String& newName,
                    const std::vector<ControllerControl>& newControls) {
        std::vector<ControllerControl> normalized;
        normalized.reserve(newControls.size());
        for (const auto& c : newControls) {
            ControllerControl clean;
            clean.name = c.name;
            clean.cc = (c.cc >= 0 && c.cc <= 127) ? c.cc : -1;
            normalized.push_back(std::move(clean));
        }
        const juce::SpinLock::ScopedLockType sl(profileLock);
        name = newName;
        controls = std::move(normalized);
        revision.fetch_add(1, std::memory_order_release);
    }

    void setProfile(const juce::String& newName,
                    const std::vector<ControllerControl>& newControls,
                    const std::array<int, kNumDrawbarCcs>& drawbarRow,
                    const juce::String& drawbarRowName) {
        setProfile(newName, newControls);
        publishDrawbarRow(drawbarRow, drawbarRowName);
    }

    void clearDrawbarRow() {
        {
            const juce::SpinLock::ScopedLockType sl(profileLock);
            drawbarRowName.clear();
        }
        drawbarRowValid_.store(false, std::memory_order_release);
        for (int i = 0; i < kNumDrawbarCcs; ++i)
            drawbarRowAtomic_[(size_t) i].store(-1, std::memory_order_relaxed);
        revision.fetch_add(1, std::memory_order_release);
    }

    void seedDefaults() {
        {
            const juce::SpinLock::ScopedLockType sl(profileLock);
            name = "Yamaha CK88";   // (CK88 is a Yamaha; earlier builds said Roland)
            controls = {
                {"Mod wheel", 1}, {"Sustain pedal", 64}, {"Chorus / delay knob", 93},
                {"Reverb knob", 92}, {"Drawbar 16'", 77}, {"Drawbar 5-1/3'", 78},
                {"Drawbar 8'", 79}, {"Drawbar 4'", 80}, {"Drawbar 2-2/3'", 81},
                {"Drawbar 2'", 82}, {"Drawbar 1-3/5'", 83}, {"Drawbar 1-1/3'", 85},
                {"Drawbar 1'", 86},
            };
        }
        // Organ section B drawbar row (CC 84 intentionally unused by Yamaha).
        publishDrawbarRow({77, 78, 79, 80, 81, 82, 83, 85, 86}, "CK88");
    }

    void load() {
        auto f = file();
        if (!f.existsAsFile()) {
            seedDefaults();
            return;
        }
        auto parsed = juce::JSON::parse(f);
        auto* obj = parsed.getDynamicObject();
        if (obj == nullptr) {
            seedDefaults();
            return;
        }
        juce::String loadedName = obj->getProperty("name").toString();
        std::vector<ControllerControl> loadedControls;
        if (auto* arr = obj->getProperty("controls").getArray()) {
            for (auto& v : *arr) {
                if (auto* c = v.getDynamicObject()) {
                    ControllerControl cc;
                    cc.name = c->getProperty("name").toString();
                    if (c->hasProperty("cc")) {
                        const int raw = (int)c->getProperty("cc");
                        cc.cc = (raw >= 0 && raw <= 127) ? raw : -1;
                    } else {
                        cc.cc = -1;
                    }
                    loadedControls.push_back(std::move(cc));
                }
            }
        }
        {
            const juce::SpinLock::ScopedLockType sl(profileLock);
            name = std::move(loadedName);
            controls = std::move(loadedControls);
        }
        bool loadedDrawbarRow = false;
        if (auto* row = obj->getProperty("drawbars9").getArray();
            row != nullptr && row->size() == 9) {
            std::array<int, 9> parsed{};
            bool ok = true;
            for (int i = 0; i < 9; ++i) {
                const auto& cell = row->getUnchecked(i);
                if (!cell.isInt() && !cell.isInt64()) { ok = false; break; }
                const int cc = (int) cell;
                if (cc < 0 || cc > 127) { ok = false; break; }
                parsed[(size_t) i] = cc;
            }
            if (ok) {
                publishDrawbarRow(
                    parsed, obj->getProperty("drawbarRowName").toString());
                loadedDrawbarRow = true;
            }
        }
        if (!loadedDrawbarRow)
            clearDrawbarRow();
        revision.fetch_add(1, std::memory_order_release);
    }

    bool save() {
        juce::String snapshotName;
        std::vector<ControllerControl> snapshotControls;
        std::array<int, kNumDrawbarCcs> snapshotRow{};
        bool snapshotRowValid = false;
        juce::String snapshotRowName;
        {
            const juce::SpinLock::ScopedLockType sl(profileLock);
            snapshotName = name;
            snapshotControls = controls;
            snapshotRowValid = drawbarRowValid_.load(std::memory_order_acquire);
            for (int i = 0; i < kNumDrawbarCcs; ++i)
                snapshotRow[(size_t) i] =
                    drawbarRowAtomic_[(size_t) i].load(std::memory_order_relaxed);
            snapshotRowName = drawbarRowName;
        }

        juce::DynamicObject::Ptr obj = new juce::DynamicObject();
        obj->setProperty("version", 2);
        obj->setProperty("name", snapshotName);
        juce::Array<juce::var> arr;
        for (const auto& c : snapshotControls) {
            juce::DynamicObject::Ptr co = new juce::DynamicObject();
            co->setProperty("name", c.name);
            co->setProperty("cc", (c.cc >= 0 && c.cc <= 127) ? c.cc : -1);
            arr.add(juce::var(co.get()));
        }
        obj->setProperty("controls", arr);
        if (snapshotRowValid) {
            juce::Array<juce::var> row;
            for (int cc : snapshotRow)
                row.add(cc);
            obj->setProperty("drawbars9", row);
            obj->setProperty("drawbarRowName", snapshotRowName);
        }

        auto f = file();
        f.getParentDirectory().createDirectory();
        juce::TemporaryFile tmp(f);
        bool ok = false;
        {
            juce::FileOutputStream fos(tmp.getFile());
            if (fos.openedOk()) {
                ok = fos.writeText(juce::JSON::toString(juce::var(obj.get())), false, false, nullptr);
                fos.flush();
                ok = ok && !fos.getStatus().failed();
            }
        }
        if (!ok || !tmp.overwriteTargetFileWithTemporary())
            return false;

        sendChangeMessage();
        return true;
    }

    // CCs that are actually assigned (0..127), de-duplicated
    std::vector<int> assignedCCs() const {
        const juce::SpinLock::ScopedLockType sl(profileLock);
        std::vector<int> out;
        for (const auto& c : controls)
            if (c.cc >= 0 && c.cc <= 127 &&
                std::find(out.begin(), out.end(), c.cc) == out.end())
                out.push_back(c.cc);
        return out;
    }

    // "Drawbar 8' (CC79)" if the CC is in the profile, else "CC79"
    juce::String describeCC(int cc) const {
        const juce::SpinLock::ScopedLockType sl(profileLock);
        for (const auto& c : controls)
            if (c.cc == cc && c.name.isNotEmpty())
                return c.name + " (CC" + juce::String(cc) + ")";
        return "CC" + juce::String(cc);
    }

private:
    ControllerProfile() { load(); }

    // Lock-free drawbar-row snapshot for the B3 audio thread (message-thread
    // writers publish here; readers copy the atomics without locks).
    void publishDrawbarRow(const std::array<int, kNumDrawbarCcs>& row,
                           const juce::String& rowName) {
        {
            const juce::SpinLock::ScopedLockType sl(profileLock);
            drawbarRowName = rowName;
        }
        for (int i = 0; i < kNumDrawbarCcs; ++i) {
            const int cc = row[(size_t) i];
            drawbarRowAtomic_[(size_t) i].store(
                (cc >= 0 && cc <= 127) ? cc : -1, std::memory_order_relaxed);
        }
        drawbarRowValid_.store(true, std::memory_order_release);
        revision.fetch_add(1, std::memory_order_release);
    }

    mutable juce::SpinLock profileLock;
    juce::String name;
    std::vector<ControllerControl> controls;
    std::atomic<uint32_t> revision{1};
    std::array<std::atomic<int>, kNumDrawbarCcs> drawbarRowAtomic_{};
    std::atomic<bool> drawbarRowValid_{false};
    juce::String drawbarRowName;
};

//==============================================================================
// Editor overlay: name the controller, list its controls, learn each CC.
class ControllerProfileEditor : public juce::Component, private juce::ListBoxModel {
public:
    std::function<void()> onClose;

    ControllerProfileEditor() {
        auto& p = ControllerProfile::get();
        working = p.getControls();

        addAndMakeVisible(nameEditor);
        nameEditor.setText(p.getName(), false);
        nameEditor.setTextToShowWhenEmpty("Controller name (e.g. Yamaha CK88)",
                                          ThemeManager::get(Theme::Role::textFaint));

        addAndMakeVisible(hintLabel);
        hintLabel.setText("Name each knob, fader or pedal and the CC it sends. Press Learn, "
                          "then move the control.",
                          juce::dontSendNotification);
        hintLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textDim));
        hintLabel.setFont(BoutiqueLookAndFeel::uiFont(12.5f));

        addAndMakeVisible(templateLabel);
        templateLabel.setText("Pick your manufacturer, then your keyboard:",
                              juce::dontSendNotification);
        templateLabel.setColour(juce::Label::textColourId,
                                ThemeManager::get(Theme::Role::textDim));
        templateLabel.setFont(BoutiqueLookAndFeel::uiFont(12.5f));

        makerListModel.owner = this;
        modelListModel.owner = this;
        makerNames = ControllerTemplateLibrary::makers();

        auto stylePickerList = [](juce::ListBox& lb, juce::ListBoxModel* m) {
            lb.setModel(m);
            lb.setRowHeight(24);
            lb.setColour(juce::ListBox::backgroundColourId,
                         ThemeManager::get(Theme::Role::sunken));
            lb.setColour(juce::ListBox::outlineColourId,
                         ThemeManager::get(Theme::Role::border));
            lb.setOutlineThickness(1);
        };
        stylePickerList(makerList, &makerListModel);
        stylePickerList(modelList, &modelListModel);
        addAndMakeVisible(makerList);
        addAndMakeVisible(modelList);

        // Pre-select the manufacturer/model matching the active profile, if any.
        int initMakerRow = 0;
        int initModelRow = -1;
        const juce::String curName = p.getName().trim();
        const auto& allTemplates = ControllerTemplateLibrary::all();
        for (size_t mi = 0; mi < makerNames.size() && initModelRow < 0; ++mi) {
            auto indices = ControllerTemplateLibrary::indicesForMaker(makerNames[mi]);
            for (size_t ki = 0; ki < indices.size(); ++ki) {
                if (allTemplates[indices[ki]].fullName().equalsIgnoreCase(curName)) {
                    initMakerRow = (int) mi;
                    initModelRow = (int) ki;
                    break;
                }
            }
        }
        if (!makerNames.empty()) {
            makerList.selectRow(initMakerRow, true, true);
            refreshModelsForSelectedMaker();
            if (initModelRow >= 0 && initModelRow < (int) filteredIndices.size())
                modelList.selectRow(initModelRow, true, true);
        }

        addAndMakeVisible(suggestBtn);
        suggestBtn.setButtonText("Request...");
        Fanfare::setButtonRole(suggestBtn, Fanfare::ButtonRole::Subtle);
        suggestBtn.setTooltip(
            "Keyboard not in the list? Tell the developer (sends maker/model "
            "over the internet; see the privacy policy).");
        suggestBtn.onClick = [this] { showSuggestDialog(); };

        addAndMakeVisible(saveTemplateBtn);
        saveTemplateBtn.setButtonText("Save as template...");
        Fanfare::setButtonRole(saveTemplateBtn, Fanfare::ButtonRole::Standard);
        saveTemplateBtn.setTooltip(
            "Save your learned controls as a reusable template in the "
            "Manufacturer -> Keyboard picker");
        saveTemplateBtn.onClick = [this] { promptSaveAsTemplate(); };

        addAndMakeVisible(list);
        list.setModel(this);
        list.setRowHeight(30);
        list.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);

        addBtn.setButtonText("+ Add control");
        setButtonRole(addBtn, ButtonRole::Subtle);
        addBtn.onClick = [this] {
            working.push_back({"Control " + juce::String((int)working.size() + 1), -1});
            list.updateContent();
            list.scrollToEnsureRowIsOnscreen((int)working.size() - 1);
        };
        addAndMakeVisible(addBtn);

        saveBtn.setButtonText("Save");
        setButtonRole(saveBtn, ButtonRole::Primary);
        saveBtn.setToggleState(true, juce::dontSendNotification);
        saveBtn.onClick = [this] {
            auto& prof = ControllerProfile::get();
            if (pendingRowValid) {
                prof.setProfile(nameEditor.getText().trim(), working,
                                pendingRow, pendingRowName);
            } else {
                prof.setProfile(nameEditor.getText().trim(), working);
                if (templateApplied)
                    prof.clearDrawbarRow();
            }
            if (prof.save()) {
                close();
            } else {
                juce::AlertWindow::showMessageBoxAsync(
                    juce::MessageBoxIconType::WarningIcon, "Save Failed",
                    "Could not write controller_profile.json. Check disk space and folder permissions.");
            }
        };
        addAndMakeVisible(saveBtn);

        cancelBtn.setButtonText("Cancel");
        setButtonRole(cancelBtn, ButtonRole::Subtle);
        cancelBtn.onClick = [this] { close(); };
        addAndMakeVisible(cancelBtn);
    }

    ~ControllerProfileEditor() override {
        MidiLearnBus::getInstance().disarmIfOwner(this);
    }

    void paint(juce::Graphics& g) override {
        ModalFrame::paintOverlayScrimAndPanel(g, getLocalBounds(), panelBounds(),
                                              "Controller profile", 44);
    }

    void resized() override {
      auto b = panelBounds().reduced(16);
      b.removeFromTop(40);
      nameEditor.setBounds(b.removeFromTop(28));
      b.removeFromTop(6);
      templateLabel.setBounds(b.removeFromTop(18));
      b.removeFromTop(4);
      auto pickerRow = b.removeFromTop(134);
      const int makerW = juce::jmax(160, pickerRow.getWidth() * 38 / 100);
      makerList.setBounds(pickerRow.removeFromLeft(makerW));
      pickerRow.removeFromLeft(8);
      modelList.setBounds(pickerRow);
      b.removeFromTop(8);
      hintLabel.setBounds(b.removeFromTop(20));
      b.removeFromTop(6);
      auto bottom = b.removeFromBottom(30);
      saveBtn.setBounds(bottom.removeFromRight(80));
      bottom.removeFromRight(6);
      cancelBtn.setBounds(bottom.removeFromRight(80));
      addBtn.setBounds(bottom.removeFromLeft(112));
      bottom.removeFromLeft(6);
      saveTemplateBtn.setBounds(bottom.removeFromLeft(146));
      bottom.removeFromLeft(6);
      suggestBtn.setBounds(bottom.removeFromLeft(88));
      b.removeFromBottom(8);
      list.setBounds(b);
    }

    void mouseDown(const juce::MouseEvent& e) override {
        if (!panelBounds().contains(e.getPosition()))
            close();
    }

private:
  juce::Rectangle<int> panelBounds() const {
      if (findParentComponentOfClass<juce::DialogWindow>() != nullptr)
          return getLocalBounds();
      return getLocalBounds().withSizeKeepingCentre(juce::jmin(560, getWidth() - 40),
                                                    juce::jmin(660, getHeight() - 40));
  }

    void close() {
        MidiLearnBus::getInstance().disarmIfOwner(this);
        if (onClose)
            onClose();
        else if (auto* dw = findParentComponentOfClass<juce::DialogWindow>())
            dw->exitModalState(0);
    }

    // One editable row per control
    struct Row : public juce::Component {
        ControllerProfileEditor& owner;
        int index = -1;
        juce::TextEditor nameEd, ccEd;
        juce::TextButton learnBtn{"Learn"}, removeBtn{"x"};

        explicit Row(ControllerProfileEditor& o) : owner(o) {
            addAndMakeVisible(nameEd);
            addAndMakeVisible(ccEd);
            ccEd.setInputRestrictions(3, "0123456789");
            ccEd.setJustification(juce::Justification::centred);
            ccEd.setFont(BoutiqueLookAndFeel::monoFont(12.5f));
            addAndMakeVisible(learnBtn);
            addAndMakeVisible(removeBtn);
            setButtonRole(removeBtn, ButtonRole::Subtle);
            removeBtn.setTooltip("Remove this control");
            nameEd.onTextChange = [this] {
                if (valid()) owner.working[(size_t)index].name = nameEd.getText();
            };
            ccEd.onTextChange = [this] {
                if (valid()) owner.working[(size_t)index].cc =
                    ccEd.getText().isEmpty() ? -1 : juce::jlimit(0, 127, ccEd.getText().getIntValue());
            };
            learnBtn.onClick = [this] { owner.armLearn(index); };
            removeBtn.onClick = [this] { owner.removeControl(index); };
        }
        bool valid() const { return index >= 0 && index < (int)owner.working.size(); }
        void update(int newIndex) {
            index = newIndex;
            if (!valid()) { setVisible(false); return; }
            setVisible(true);
            const auto& c = owner.working[(size_t)index];
            nameEd.setText(c.name, juce::dontSendNotification);
            ccEd.setText(c.cc >= 0 ? juce::String(c.cc) : juce::String(), juce::dontSendNotification);
            const bool armed = owner.learningIndex == index;
            learnBtn.setToggleState(armed, juce::dontSendNotification);
            learnBtn.setButtonText(armed ? "Move it..." : "Learn");
        }
        void resized() override {
            auto b = getLocalBounds().reduced(2, 3);
            removeBtn.setBounds(b.removeFromRight(26));
            b.removeFromRight(6);
            learnBtn.setBounds(b.removeFromRight(84));
            b.removeFromRight(6);
            ccEd.setBounds(b.removeFromRight(56));
            b.removeFromRight(6);
            nameEd.setBounds(b);
        }
    };

    int getNumRows() override { return (int)working.size(); }
    void paintListBoxItem(int, juce::Graphics&, int, int, bool) override {}
    juce::Component* refreshComponentForRow(int row, bool, juce::Component* existing) override {
        auto* r = dynamic_cast<Row*>(existing);
        if (r == nullptr) {
            delete existing;
            r = new Row(*this);
        }
        r->update(row);
        return r;
    }

    void armLearn(int index) {
        learningIndex = index;
        list.updateContent();
        list.repaint();
        juce::Component::SafePointer<ControllerProfileEditor> safeThis(this);
        MidiLearnBus::Target t;
        t.label = "Controller profile: " + (index < (int)working.size() ? working[(size_t)index].name : juce::String());
        t.onBind = [safeThis, index](int cc) {
            if (safeThis == nullptr) return;
            if (index >= 0 && index < (int)safeThis->working.size())
                safeThis->working[(size_t)index].cc = cc;
            safeThis->learningIndex = -1;
            safeThis->list.updateContent();
            safeThis->list.repaint();
        };
        MidiLearnBus::getInstance().arm(std::move(t), this);
    }

    void removeControl(int index) {
        if (index < 0 || index >= (int)working.size()) return;
        MidiLearnBus::getInstance().disarmIfOwner(this);
        working.erase(working.begin() + index);
        learningIndex = -1;
        list.updateContent();
        list.repaint();
    }

    struct MakerListModel final : public juce::ListBoxModel {
        ControllerProfileEditor* owner = nullptr;
        int getNumRows() override {
            return owner ? (int) owner->makerNames.size() : 0;
        }
        void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool sel) override {
            if (!owner || row < 0 || row >= (int) owner->makerNames.size())
                return;
            if (sel) {
                g.setColour(ThemeManager::get(Theme::Role::accent).withAlpha(0.24f));
                g.fillRect(0, 0, w, h);
            }
            g.setColour(sel ? ThemeManager::get(Theme::Role::text)
                            : ThemeManager::get(Theme::Role::textDim));
            g.setFont(BoutiqueLookAndFeel::uiFont(12.5f, sel));
            g.drawText(owner->makerNames[(size_t) row], 8, 0, w - 16, h,
                       juce::Justification::centredLeft, true);
        }
        void selectedRowsChanged(int lastRowSelected) override {
            if (owner && lastRowSelected >= 0)
                owner->refreshModelsForSelectedMaker();
        }
    };

    struct ModelListModel final : public juce::ListBoxModel {
        ControllerProfileEditor* owner = nullptr;
        int getNumRows() override {
            return owner ? (int) owner->filteredIndices.size() : 0;
        }
        void paintListBoxItem(int row, juce::Graphics& g, int w, int h, bool sel) override {
            if (!owner || row < 0 || row >= (int) owner->filteredIndices.size())
                return;
            const auto& t = ControllerTemplateLibrary::all()[owner->filteredIndices[(size_t) row]];
            if (sel) {
                g.setColour(ThemeManager::get(Theme::Role::accent).withAlpha(0.24f));
                g.fillRect(0, 0, w, h);
            }
            g.setColour(sel ? ThemeManager::get(Theme::Role::text)
                            : ThemeManager::get(Theme::Role::textDim));
            g.setFont(BoutiqueLookAndFeel::uiFont(12.5f, sel));
            g.drawText(t.modelAndModeDisplay(), 8, 0, w - 16, h,
                       juce::Justification::centredLeft, true);
        }
        void listBoxItemClicked(int row, const juce::MouseEvent&) override {
            if (owner && row >= 0 && row < (int) owner->filteredIndices.size())
                owner->applyTemplateAtIndex(owner->filteredIndices[(size_t) row]);
        }
    };

    void refreshModelsForSelectedMaker() {
        const int r = makerList.getSelectedRow();
        if (r < 0 || r >= (int) makerNames.size()) {
            filteredIndices.clear();
        } else {
            filteredIndices =
                ControllerTemplateLibrary::indicesForMaker(makerNames[(size_t) r]);
        }
        modelList.deselectAllRows();
        modelList.updateContent();
        modelList.repaint();
    }

    // Fill the working list from the template the user picked in the right pane.
    void applyTemplateAtIndex(size_t idx) {
        const auto& templates = ControllerTemplateLibrary::all();
        if (idx >= templates.size())
            return;
        const auto& t = templates[idx];
        working.clear();
        for (const auto& c : t.controls)
            working.push_back({c.name, c.cc});
        nameEditor.setText(t.fullName(), juce::dontSendNotification);
        templateApplied = true;
        pendingRowValid = t.hasDrawbarRow;
        pendingRow = t.drawbars9;
        pendingRowName = t.drawbarRowName.isNotEmpty()
                             ? t.drawbarRowName
                             : t.fullName();
        list.updateContent();
        hintLabel.setText(juce::String((int) working.size()) +
                              " controls loaded from " + t.displayName() +
                              (t.verified ? ". Review, Learn any remapped CCs, then Save."
                                          : " (unverified - verify CCs with Learn, then Save)."),
                          juce::dontSendNotification);
    }

    void promptSaveAsTemplate() {
        auto* aw = new juce::AlertWindow(
            "Save as reusable template",
            "Save your learned CC map into your local template library so it "
            "stays available in Manufacturer -> Keyboard forever.",
            juce::MessageBoxIconType::NoIcon);
        juce::String defaultMaker = "Custom";
        if (makerList.getSelectedRow() >= 0 &&
            makerList.getSelectedRow() < (int) makerNames.size()) {
            defaultMaker = makerNames[(size_t) makerList.getSelectedRow()];
        } else {
            const auto raw = nameEditor.getText().trim();
            if (raw.containsChar(' '))
                defaultMaker = raw.upToFirstOccurrenceOf(" ", false, false);
        }
        juce::String defaultModel = nameEditor.getText().trim();
        if (defaultModel.startsWithIgnoreCase(defaultMaker + " "))
            defaultModel = defaultModel.substring(defaultMaker.length() + 1).trim();
        if (defaultModel.isEmpty())
            defaultModel = "My Controller";

        aw->addTextEditor("maker", defaultMaker, "Manufacturer:");
        aw->addTextEditor("model", defaultModel, "Keyboard / Model:");
        aw->addButton("Save Template", 1, juce::KeyPress(juce::KeyPress::returnKey));
        aw->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));

        juce::Component::SafePointer<ControllerProfileEditor> safeThis(this);
        aw->enterModalState(
            true,
            juce::ModalCallbackFunction::create([safeThis, aw](int res) {
                if (res != 1 || safeThis == nullptr)
                    return;
                const juce::String maker = aw->getTextEditorContents("maker").trim();
                const juce::String model = aw->getTextEditorContents("model").trim();
                if (model.isEmpty())
                    return;

                auto slugify = [](const juce::String& s) {
                    juce::String out;
                    for (int i = 0; i < s.length(); ++i) {
                        const auto ch = juce::CharacterFunctions::toLowerCase(s[i]);
                        if (juce::CharacterFunctions::isLetterOrDigit(ch))
                            out += ch;
                        else if (!out.endsWithChar('-'))
                            out += '-';
                    }
                    return out.trimCharactersAtEnd("-");
                };
                const juce::String id =
                    slugify((maker.isNotEmpty() ? maker + "-" : juce::String()) + model);
                if (id.isEmpty())
                    return;

                juce::DynamicObject::Ptr obj = new juce::DynamicObject();
                obj->setProperty("schema", 1);
                obj->setProperty("id", id);
                obj->setProperty("make", maker.isNotEmpty() ? maker : juce::String("Custom"));
                obj->setProperty("model", model);
                obj->setProperty("kind", "controller");
                obj->setProperty("mode", "User learned");
                obj->setProperty("verified", true);
                juce::Array<juce::var> arr;
                for (const auto& c : safeThis->working) {
                    if (c.name.trim().isEmpty() || c.cc < 0 || c.cc > 127)
                        continue;
                    juce::DynamicObject::Ptr co = new juce::DynamicObject();
                    co->setProperty("name", c.name.trim());
                    co->setProperty("type", "control");
                    co->setProperty("cc", c.cc);
                    arr.add(juce::var(co.get()));
                }
                obj->setProperty("controls", arr);
                if (safeThis->pendingRowValid) {
                    juce::Array<juce::var> row;
                    for (int cc : safeThis->pendingRow)
                        row.add(cc);
                    obj->setProperty("drawbars9", row);
                    obj->setProperty("drawbarRowName", safeThis->pendingRowName);
                }

                auto dir = ControllerTemplateLibrary::userTemplatesDirectory();
                dir.createDirectory();
                auto f = dir.getChildFile(id + ".json");
                if (!f.replaceWithText(juce::JSON::toString(juce::var(obj.get()))))
                    return;

                ControllerTemplateLibrary::rescan();
                safeThis->makerNames = ControllerTemplateLibrary::makers();
                safeThis->makerList.updateContent();

                const juce::String full =
                    (maker.isNotEmpty() ? maker + " " : juce::String()) + model;
                safeThis->nameEditor.setText(full, juce::dontSendNotification);

                for (size_t mi = 0; mi < safeThis->makerNames.size(); ++mi) {
                    if (safeThis->makerNames[mi].equalsIgnoreCase(
                            maker.isNotEmpty() ? maker : juce::String("Custom"))) {
                        safeThis->makerList.selectRow((int) mi, true, true);
                        safeThis->refreshModelsForSelectedMaker();
                        const auto& allT = ControllerTemplateLibrary::all();
                        for (size_t ki = 0; ki < safeThis->filteredIndices.size(); ++ki) {
                            if (allT[safeThis->filteredIndices[ki]].id == id) {
                                safeThis->modelList.selectRow((int) ki, true, true);
                                break;
                            }
                        }
                        break;
                    }
                }
                safeThis->hintLabel.setText(
                    "Saved template \"" + full + "\" to " + f.getFileName() + ".",
                    juce::dontSendNotification);
            }),
            true);
    }

    void showSuggestDialog() {
        if (!FeedbackClient::enabled()) {
            juce::AlertWindow::showMessageBoxAsync(
                juce::MessageBoxIconType::InfoIcon, "Feedback unavailable",
                "This build was compiled without the feedback feature. "
                "Suggestions are always welcome on the project's GitHub "
                "Discussions page.");
            return;
        }
        showControllerSuggestDialog();
    }

    std::vector<ControllerControl> working;
    int learningIndex = -1;
    std::array<int, 9> pendingRow{};
    juce::String pendingRowName;
    bool pendingRowValid = false;
    bool templateApplied = false;
    std::vector<juce::String> makerNames;
    std::vector<size_t> filteredIndices;
    MakerListModel makerListModel;
    ModelListModel modelListModel;
    juce::TextEditor nameEditor;
    juce::Label hintLabel;
    juce::ListBox makerList, modelList;
    juce::Label templateLabel;
    juce::TextButton suggestBtn, saveTemplateBtn;
    juce::ListBox list;
    juce::TextButton addBtn, saveBtn, cancelBtn;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ControllerProfileEditor)
};

// Opens the editor in its own dialog window (works from modals and callouts).
inline void showControllerProfileEditor() {
    juce::DialogWindow::LaunchOptions o;
    auto* ed = new ControllerProfileEditor();
    ed->setSize(620, 680);
    o.content.setOwned(ed);
    o.dialogTitle = "Controller profile";
    o.dialogBackgroundColour = ThemeManager::get(Theme::Role::panel);
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    o.launchAsync();
}

} // namespace Fanfare
