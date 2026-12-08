#include "StageKeyboardDock.h"
#include "BoutiqueLookAndFeel.h"
#include "ButtonRoles.h"
#include "PianoKeyGeometry.h"
#include "SamplerDragPayloads.h"
#include "ThemeManager.h"
#include <algorithm>
#include <cmath>

namespace Fanfare {

namespace {

using PianoKeyGeometry::blackKeyLeftX;
using PianoKeyGeometry::computeNoteXSpan;
using PianoKeyGeometry::countWhiteKeysBefore;
using PianoKeyGeometry::isBlackKey;
using PianoKeyGeometry::kBlackKeyWidthRatio;
using PianoKeyGeometry::kTotalWhiteKeys;
using PianoKeyGeometry::layerColour;
using PianoKeyGeometry::mapXToKeyboardNote;

constexpr int kToolbarHeight = 20;
constexpr int kModWellWidth = 62;
constexpr int kRibbonHeight = 9;
constexpr float kDockBlackKeyHeightRatio = 0.64f;
constexpr float kMaxWhiteKeyAspectWidth = 0.255f;
constexpr float kSamplerPadBandHeight = 21.0f;

juce::String formatNoteName(int midiNote) {
  return juce::MidiMessage::getMidiNoteName(juce::jlimit(0, 127, midiNote), true,
                                            true, 3);
}

int hitTestDockPianoKey(const juce::Rectangle<float> &bed, juce::Point<float> pos) {
  return PianoKeyGeometry::hitTestPianoKey(bed, pos, kDockBlackKeyHeightRatio);
}

} // namespace

//==============================================================================
StageKeyboardDock::StageKeyboardDock(FanfareEngine &engineRef,
                                     LiveMidiMonitorState &monitorRef,
                                     Callbacks cb)
    : engine(engineRef), midiMonitor(monitorRef), callbacks(std::move(cb)) {
  setOpaque(true);

  stripPickerBtn.setWantsKeyboardFocus(false);
  stripPickerBtn.setTooltip("Target strip for split range programming (click to choose, or click a strip header)");
  setButtonRole(stripPickerBtn, ButtonRole::Subtle);
  stripPickerBtn.onClick = [this] { showStripSelectorMenu(); };
  addAndMakeVisible(stripPickerBtn);

  for (int i = 0; i < kNumLayers; ++i) {
    layerBtns[(size_t)i].setButtonText("L" + juce::String(i + 1));
    layerBtns[(size_t)i].setWantsKeyboardFocus(false);
    layerBtns[(size_t)i].onClick = [this, i] {
      setActiveLayer(i);
      if (callbacks.onLayerSelected)
        callbacks.onLayerSelected(activeLayer);
    };
    addAndMakeVisible(layerBtns[(size_t)i]);
  }

  rangeLabel.setFont(BoutiqueLookAndFeel::monoFont(11.0f, true));
  rangeLabel.setJustificationType(juce::Justification::centredLeft);
  rangeLabel.setMinimumHorizontalScale(0.75f);
  addAndMakeVisible(rangeLabel);

  learnBtn.setWantsKeyboardFocus(false);
  learnBtn.setTooltip("Learn low/high split keys from your MIDI keyboard");
  setButtonRole(learnBtn, ButtonRole::Standard);
  learnBtn.onClick = [this] {
    if (learning) {
      stopLearning();
    } else {
      armRangeLearn();
    }
  };
  addAndMakeVisible(learnBtn);

  fullBtn.setWantsKeyboardFocus(false);
  fullBtn.setTooltip("Reset active layer note range to full range (0..127)");
  setButtonRole(fullBtn, ButtonRole::Standard);
  fullBtn.onClick = [this] {
    if (auto *slot = getTargetSlot()) {
      auto &cs = slot->getChainSlotSettings(activeLayer);
      cs.lowNote.store(0);
      cs.highNote.store(127);
      syncRangesAndNotify();
    }
  };
  addAndMakeVisible(fullBtn);

  hideBtn.setWantsKeyboardFocus(false);
  hideBtn.setTooltip("Minimize Stage Keyboard Dock");
  setButtonRole(hideBtn, ButtonRole::Subtle);
  hideBtn.onClick = [this] {
    releaseAuditionNotes();
    stopLearning();
    if (callbacks.onCollapseRequested)
      callbacks.onCollapseRequested();
  };
  addAndMakeVisible(hideBtn);

  autoPickOccupiedLayer(getTargetSlot());
  refreshToolbarState();
}

StageKeyboardDock::~StageKeyboardDock() {
  releaseAuditionNotes();
  stopLearning();
}

void StageKeyboardDock::setTargetSlotIndex(int slotIndex) {
  if (preferredSlotIndex == slotIndex)
    return;
  preferredSlotIndex = slotIndex;
  stopLearning();
  autoPickOccupiedLayer(getTargetSlot());
  refreshToolbarState();
  repaint();
}

void StageKeyboardDock::setActiveLayer(int layerIdx) {
  const int next = juce::jlimit(0, kNumLayers - 1, layerIdx);
  if (activeLayer != next) {
    activeLayer = next;
    stopLearning();
    refreshToolbarState();
    repaint();
  }
}

void StageKeyboardDock::setSelectedSamplerPad(int padIndex) {
  const int next = (padIndex >= 0 && padIndex < 8) ? padIndex : -1;
  if (selectedSamplerPad != next) {
    selectedSamplerPad = next;
    repaint();
  }
}

int StageKeyboardDock::resolvedSlotIndex() const {
  const int numSlots = engine.getNumSlots();
  if (preferredSlotIndex >= 0 && preferredSlotIndex < numSlots)
    return preferredSlotIndex;

  for (int i = 1; i < numSlots; ++i) {
    if (auto *s = engine.getSlot(i)) {
      for (int c = 0; c < kNumLayers; ++c) {
        if (isLayerOccupied(*s, c))
          return i;
      }
    }
  }
  return numSlots > 1 ? 1 : (numSlots > 0 ? 0 : -1);
}

RackSlot *StageKeyboardDock::getTargetSlot() const {
  const int idx = resolvedSlotIndex();
  if (idx < 0 || idx >= engine.getNumSlots())
    return nullptr;
  return engine.getSlot(idx);
}

bool StageKeyboardDock::isLayerOccupied(RackSlot &slot, int layer) const {
  if (layer < 0 || layer >= kNumLayers)
    return false;
  return slot.isChainSlotSynth(layer) || slot.isChainSlotFm(layer) ||
         slot.isChainSlotB3(layer) || slot.isChainSlotEp(layer) ||
         slot.isChainSlotMidiOut(layer) ||
         (slot.getPluginInstance(layer) != nullptr);
}

int StageKeyboardDock::findActiveB3Layer(const RackSlot &slot) const {
  if (slot.isChainSlotB3(activeLayer) &&
      slot.getB3Organ(activeLayer).presetKeysEnabled.load(std::memory_order_relaxed)) {
    return activeLayer;
  }
  for (int c = 0; c < kNumLayers; ++c) {
    if (slot.isChainSlotB3(c) &&
        slot.getB3Organ(c).presetKeysEnabled.load(std::memory_order_relaxed)) {
      return c;
    }
  }
  return -1;
}

void StageKeyboardDock::autoPickOccupiedLayer(RackSlot *slot) {
  if (slot == nullptr) {
    activeLayer = 0;
    return;
  }
  if (isLayerOccupied(*slot, activeLayer))
    return;
  for (int c = 0; c < kNumLayers; ++c) {
    if (isLayerOccupied(*slot, c)) {
      activeLayer = c;
      return;
    }
  }
  activeLayer = 0;
}

void StageKeyboardDock::refreshToolbarState() {
  const int idx = resolvedSlotIndex();
  RackSlot *slot = (idx >= 0 && idx < engine.getNumSlots()) ? engine.getSlot(idx) : nullptr;
  lastResolvedSlotIndex = idx;

  if (slot != nullptr) {
    const juce::String rawName = slot->getName().trim();
    const juce::String label =
        "S" + juce::String(idx + 1) + ": " +
        (rawName.isNotEmpty() ? rawName : "Strip " + juce::String(idx + 1));
    stripPickerBtn.setButtonText(label);
    stripPickerBtn.setEnabled(true);
  } else {
    stripPickerBtn.setButtonText("NO STRIP");
    stripPickerBtn.setEnabled(false);
  }

  for (int i = 0; i < kNumLayers; ++i) {
    const bool occ = slot != nullptr && isLayerOccupied(*slot, i);
    const bool selected = (i == activeLayer);
    auto &btn = layerBtns[(size_t)i];
    btn.setEnabled(slot != nullptr);

    juce::String tip = "Layer " + juce::String(i + 1);
    if (slot != nullptr && occ) {
      const juce::String lname = slot->getChainLayerShortName(i);
      if (lname.isNotEmpty())
        tip += " (" + lname + ")";
    } else {
      tip += " (Empty)";
    }
    btn.setTooltip(tip);

    btn.setColour(juce::TextButton::buttonColourId,
                  selected ? layerColour(i).withAlpha(0.32f)
                           : ThemeManager::get(Theme::Role::panelAlt));
    btn.setColour(juce::TextButton::textColourOffId,
                  selected ? ThemeManager::get(Theme::Role::text)
                           : (occ ? layerColour(i)
                                  : ThemeManager::get(Theme::Role::textDim)));
  }

  if (slot != nullptr) {
    const auto &cs = slot->getChainSlotSettings(activeLayer);
    const int lo = juce::jlimit(0, 127, cs.lowNote.load(std::memory_order_relaxed));
    const int hi = juce::jlimit(lo, 127, cs.highNote.load(std::memory_order_relaxed));

    if (learning) {
      rangeLabel.setText(learnedLow < 0 ? "PLAY LOW KEY..." : "PLAY HIGH KEY...",
                         juce::dontSendNotification);
      rangeLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::warn));
    } else if (lo == 0 && hi == 127) {
      rangeLabel.setText("L" + juce::String(activeLayer + 1) + ": FULL (C-1 - G9)",
                         juce::dontSendNotification);
      rangeLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textDim));
    } else {
      rangeLabel.setText("L" + juce::String(activeLayer + 1) + ": " +
                             formatNoteName(lo) + " - " + formatNoteName(hi),
                         juce::dontSendNotification);
      rangeLabel.setColour(juce::Label::textColourId, layerColour(activeLayer));
    }
  } else {
    rangeLabel.setText("NO INSTRUMENT STRIP SELECTED", juce::dontSendNotification);
    rangeLabel.setColour(juce::Label::textColourId, ThemeManager::get(Theme::Role::textFaint));
  }

  learnBtn.setEnabled(slot != nullptr);
  learnBtn.setButtonText(learning ? "ARMED" : "LEARN");
  setButtonRole(learnBtn, learning ? ButtonRole::Primary : ButtonRole::Standard);
  fullBtn.setEnabled(slot != nullptr);
}

void StageKeyboardDock::armRangeLearn() {
  if (getTargetSlot() == nullptr)
    return;
  learning = true;
  learnedLow = -1;
  learnedHigh = -1;
  if (callbacks.onArmNoteLearner)
    callbacks.onArmNoteLearner(this);
  refreshToolbarState();
  repaint();
}

void StageKeyboardDock::disarmRangeLearn() {
  stopLearning();
  repaint();
}

void StageKeyboardDock::stopLearning() {
  if (!learning)
    return;
  learning = false;
  learnedLow = -1;
  learnedHigh = -1;
  if (callbacks.onArmNoteLearner)
    callbacks.onArmNoteLearner(nullptr);
  refreshToolbarState();
}

void StageKeyboardDock::syncRangesAndNotify() {
  if (auto *slot = getTargetSlot()) {
    slot->syncStripNoteRangeFromLayers();
    refreshToolbarState();
    repaint();
    if (callbacks.onRangeEdited)
      callbacks.onRangeEdited();
  }
}

void StageKeyboardDock::showStripSelectorMenu() {
  juce::PopupMenu menu;
  const int cur = resolvedSlotIndex();
  const int numSlots = engine.getNumSlots();
  for (int i = 0; i < numSlots; ++i) {
    auto *s = engine.getSlot(i);
    if (s == nullptr)
      continue;
    if (s->getInputChannelIndex() >= 0 && i == 0)
      continue; // skip Monitor In unless desired
    juce::String name = s->getName().trim();
    if (name.isEmpty())
      name = "Strip " + juce::String(i + 1);
    menu.addItem(i + 1, "S" + juce::String(i + 1) + " - " + name, true, i == cur);
  }
  juce::Component::SafePointer<StageKeyboardDock> safeThis(this);
  menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&stripPickerBtn),
                     [safeThis](int res) {
                       if (safeThis != nullptr && res > 0)
                         safeThis->setTargetSlotIndex(res - 1);
                     });
}

void StageKeyboardDock::handleMidiNote(int noteNumber) {
  if (!learning)
    return;
  auto *slot = getTargetSlot();
  if (slot == nullptr) {
    stopLearning();
    return;
  }

  const int clamped = juce::jlimit(0, 127, noteNumber);
  if (learnedLow < 0) {
    learnedLow = clamped;
    learnedHigh = clamped;
    auto &cs = slot->getChainSlotSettings(activeLayer);
    cs.lowNote.store(learnedLow);
    cs.highNote.store(learnedHigh);
    syncRangesAndNotify();
  } else {
    learnedHigh = clamped;
    const int lo = std::min(learnedLow, learnedHigh);
    const int hi = std::max(learnedLow, learnedHigh);
    auto &cs = slot->getChainSlotSettings(activeLayer);
    cs.lowNote.store(lo);
    cs.highNote.store(hi);
    learning = false;
    learnedLow = -1;
    learnedHigh = -1;
    if (callbacks.onArmNoteLearner)
      callbacks.onArmNoteLearner(nullptr);
    syncRangesAndNotify();
  }
}

void StageKeyboardDock::tickFromTimer() {
  uint64_t lo = 0, hi = 0;
  int pb = 8192, mw = 0;
  bool sus = false;
  midiMonitor.getSnapshot(lo, hi, pb, mw, sus);

  const int idx = resolvedSlotIndex();
  RackSlot *slot = (idx >= 0 && idx < engine.getNumSlots()) ? engine.getSlot(idx) : nullptr;
  int b3Reg = -2;
  bool b3PKeys = false;
  bool b3Store = false;
  int rangeHash = idx * 1000003 + activeLayer * 97 + (learning ? 1 : 0);

  if (slot != nullptr) {
    for (int c = 0; c < kNumLayers; ++c) {
      const auto &cs = slot->getChainSlotSettings(c);
      rangeHash = rangeHash * 131 + cs.lowNote.load(std::memory_order_relaxed);
      rangeHash = rangeHash * 131 + cs.highNote.load(std::memory_order_relaxed);
      rangeHash = rangeHash * 31 + (cs.enabled.load(std::memory_order_relaxed) ? 1 : 0);
      rangeHash = rangeHash * 17 + (isLayerOccupied(*slot, c) ? 1 : 0);
    }
    const auto &sampler = slot->getSampler();
    rangeHash = rangeHash * 17 + (sampler.enabled.load(std::memory_order_relaxed) ? 1 : 0);
    for (int p = 0; p < 8; ++p) {
      const auto cfg = sampler.getSlotConfig(p);
      rangeHash = rangeHash * 37 + cfg.wavPath.hashCode();
      rangeHash = rangeHash * 131 + cfg.keyLow;
      rangeHash = rangeHash * 131 + cfg.keyHigh;
      rangeHash = rangeHash * 131 + cfg.rootNote;
    }
    const int b3Layer = findActiveB3Layer(*slot);
    if (b3Layer >= 0) {
      const auto &b3 = slot->getB3Organ(b3Layer);
      b3PKeys = true;
      b3Reg = b3.activePresetKey.load(std::memory_order_relaxed);
      b3Store = b3.presetKeyStoreArmed.load(std::memory_order_relaxed);
    }
  }

  const bool changed = (lo != cachedLo) || (hi != cachedHi) || (pb != cachedPb) ||
                       (mw != cachedMw) || (sus != cachedSus) ||
                       (b3Reg != cachedB3Reg) || (b3PKeys != cachedB3PKeys) ||
                       (b3Store != cachedB3StoreArmed) || (rangeHash != cachedRangeHash);
  if (!changed)
    return;

  if (rangeHash != cachedRangeHash)
    refreshToolbarState();

  cachedLo = lo;
  cachedHi = hi;
  cachedPb = pb;
  cachedMw = mw;
  cachedSus = sus;
  cachedB3Reg = b3Reg;
  cachedB3PKeys = b3PKeys;
  cachedB3StoreArmed = b3Store;
  cachedRangeHash = rangeHash;
  repaint();
}

juce::Rectangle<int> StageKeyboardDock::modWellBounds() const {
  auto b = getLocalBounds();
  b.removeFromTop(kToolbarHeight);
  return b.removeFromLeft(kModWellWidth).reduced(3, 2);
}

juce::Rectangle<int> StageKeyboardDock::keyBedBounds() const {
  auto b = getLocalBounds();
  b.removeFromTop(kToolbarHeight + kRibbonHeight);
  b.removeFromLeft(kModWellWidth);
  return b.reduced(2, 1);
}

juce::Rectangle<float> StageKeyboardDock::activeKeyBedRect() const {
  const auto raw = keyBedBounds().toFloat();
  if (raw.isEmpty())
    return raw;
  const float maxTotalW =
      (float)kTotalWhiteKeys * juce::jmax(10.0f, raw.getHeight() * kMaxWhiteKeyAspectWidth);
  if (raw.getWidth() <= maxTotalW)
    return raw;
  const float w = std::floor(maxTotalW);
  const float x = std::floor(raw.getX() + (raw.getWidth() - w) * 0.5f);
  return {x, raw.getY(), w, raw.getHeight()};
}

juce::Rectangle<int> StageKeyboardDock::ribbonBounds() const {
  auto b = getLocalBounds();
  b.removeFromTop(kToolbarHeight);
  b.removeFromLeft(kModWellWidth);
  const auto ribArea = b.removeFromTop(kRibbonHeight).reduced(2, 0);
  const auto bed = activeKeyBedRect();
  if (bed.isEmpty())
    return ribArea;
  return juce::Rectangle<int>((int)std::floor(bed.getX()), ribArea.getY(),
                              (int)std::ceil(bed.getWidth()), ribArea.getHeight());
}

void StageKeyboardDock::resized() {
  auto top = getLocalBounds().removeFromTop(kToolbarHeight).reduced(4, 1);

  hideBtn.setBounds(top.removeFromRight(46));
  top.removeFromRight(4);
  fullBtn.setBounds(top.removeFromRight(44));
  top.removeFromRight(4);
  learnBtn.setBounds(top.removeFromRight(58));
  top.removeFromRight(6);

  stripPickerBtn.setBounds(top.removeFromLeft(juce::jmin(180, juce::jmax(110, top.getWidth() / 3))));
  top.removeFromLeft(6);

  for (int i = 0; i < kNumLayers; ++i) {
    layerBtns[(size_t)i].setBounds(top.removeFromLeft(28));
    top.removeFromLeft(3);
  }
  top.removeFromLeft(4);
  rangeLabel.setBounds(top);
}

void StageKeyboardDock::visibilityChanged() {
  if (!isVisible()) {
    releaseAuditionNotes();
    stopLearning();
  }
}

void StageKeyboardDock::paint(juce::Graphics &g) {
  const auto bounds = getLocalBounds().toFloat();
  g.setColour(ThemeManager::get(Theme::Role::panel));
  g.fillRect(bounds);

  g.setColour(ThemeManager::get(Theme::Role::border));
  g.fillRect(0.0f, 0.0f, bounds.getWidth(), 1.0f);
  g.fillRect(0.0f, (float)kToolbarHeight - 1.0f, bounds.getWidth(), 1.0f);

  uint64_t loMask = 0, hiMask = 0;
  int pb = 8192, mw = 0;
  bool sus = false;
  midiMonitor.getSnapshot(loMask, hiMask, pb, mw, sus);

  // 1. Left Modulation Well (PB / MW / SUS)
  {
    const auto mwArea = modWellBounds().toFloat();
    g.setColour(ThemeManager::get(Theme::Role::panelAlt).darker(0.35f));
    g.fillRoundedRectangle(mwArea, 3.0f);
    g.setColour(ThemeManager::get(Theme::Role::border));
    g.drawRoundedRectangle(mwArea, 3.0f, 1.0f);

    auto inner = mwArea.reduced(3.0f, 2.0f);
    auto susRow = inner.removeFromBottom(14.0f);
    g.setColour(sus ? ThemeManager::get(Theme::Role::accent)
                    : ThemeManager::get(Theme::Role::panelAlt));
    g.fillRoundedRectangle(susRow, 2.0f);
    g.setColour(sus ? ThemeManager::get(Theme::Role::text)
                    : ThemeManager::get(Theme::Role::textFaint));
    g.setFont(BoutiqueLookAndFeel::monoFont(9.0f, true));
    g.drawText("SUS", susRow, juce::Justification::centred, false);

    inner.removeFromBottom(2.0f);
    auto pbCol = inner.removeFromLeft(inner.getWidth() * 0.5f).reduced(2.0f, 0.0f);
    auto mwCol = inner.reduced(2.0f, 0.0f);

    auto pbLbl = pbCol.removeFromBottom(10.0f);
    auto mwLbl = mwCol.removeFromBottom(10.0f);
    g.setFont(BoutiqueLookAndFeel::monoFont(8.0f, false));
    g.setColour(ThemeManager::get(Theme::Role::textDim));
    g.drawText("PB", pbLbl, juce::Justification::centred, false);
    g.drawText("MW", mwLbl, juce::Justification::centred, false);

    // Pitch bend center-zero gauge
    g.setColour(ThemeManager::get(Theme::Role::panel));
    g.fillRoundedRectangle(pbCol, 1.5f);
    const float pbNorm = ((float)pb - 8192.0f) / 8192.0f;
    const float midY = pbCol.getCentreY();
    const float barH = std::abs(pbNorm) * (pbCol.getHeight() * 0.5f);
    if (barH > 0.5f) {
      g.setColour(ThemeManager::get(Theme::Role::accent));
      g.fillRect(pbCol.getX() + 1.0f,
                 pbNorm >= 0.0f ? (midY - barH) : midY,
                 pbCol.getWidth() - 2.0f, barH);
    }
    g.setColour(ThemeManager::get(Theme::Role::border));
    g.fillRect(pbCol.getX(), midY - 0.5f, pbCol.getWidth(), 1.0f);

    // Mod wheel gauge
    g.setColour(ThemeManager::get(Theme::Role::panel));
    g.fillRoundedRectangle(mwCol, 1.5f);
    const float mwFrac = (float)mw / 127.0f;
    const float mwH = mwFrac * mwCol.getHeight();
    if (mwH > 0.5f) {
      g.setColour(ThemeManager::get(Theme::Role::ok));
      g.fillRect(mwCol.getX() + 1.0f, mwCol.getBottom() - mwH,
                 mwCol.getWidth() - 2.0f, mwH);
    }
  }

  // Target slot & layer state
  RackSlot *slot = getTargetSlot();
  const int b3Layer = (slot != nullptr) ? findActiveB3Layer(*slot) : -1;
  const int b3ActivePreset =
      (slot != nullptr && b3Layer >= 0)
          ? slot->getB3Organ(b3Layer).activePresetKey.load(std::memory_order_relaxed)
          : -1;
  const bool b3StoreArmed =
      (slot != nullptr && b3Layer >= 0)
          ? slot->getB3Organ(b3Layer).presetKeyStoreArmed.load(std::memory_order_relaxed)
          : false;

  const auto outerBed = keyBedBounds().toFloat();
  const auto rib = ribbonBounds().toFloat();
  const auto bed = activeKeyBedRect();

  // Dark recessed keybed housing & cheek blocks when capped on wide screens
  g.setColour(ThemeManager::get(Theme::Role::background).darker(0.35f));
  g.fillRect(outerBed.getX(), rib.getY(), outerBed.getWidth(),
             outerBed.getBottom() - rib.getY());
  if (bed.getX() > outerBed.getX() + 1.0f) {
    g.setColour(ThemeManager::get(Theme::Role::border).withAlpha(0.55f));
    g.fillRect(bed.getX() - 1.0f, bed.getY(), 1.0f, bed.getHeight());
    g.fillRect(bed.getRight(), bed.getY(), 1.0f, bed.getHeight());
  }

  // 2. Range Ribbon Track
  g.setColour(ThemeManager::get(Theme::Role::panelAlt).darker(0.35f));
  g.fillRect(rib);

  if (slot != nullptr) {
    for (int pass = 0; pass < 2; ++pass) {
      for (int c = 0; c < kNumLayers; ++c) {
        const bool isActive = (c == activeLayer);
        if ((pass == 0) == isActive)
          continue;
        if (!isLayerOccupied(*slot, c) && !isActive)
          continue;

        const auto &cs = slot->getChainSlotSettings(c);
        const int lo = juce::jlimit(0, 127, cs.lowNote.load(std::memory_order_relaxed));
        const int hi = juce::jlimit(lo, 127, cs.highNote.load(std::memory_order_relaxed));
        const bool enabled = cs.enabled.load(std::memory_order_relaxed);

        float x1 = bed.getX(), dummy = 0.0f, x2 = bed.getRight();
        computeNoteXSpan(bed, lo, x1, dummy);
        computeNoteXSpan(bed, hi, dummy, x2);
        if (x2 <= x1 + 2.0f)
          x2 = juce::jmin(bed.getRight(), x1 + 4.0f);

        const float yOff = isActive ? 1.0f : (float)(1.0f + (float)c * 1.6f);
        const float h = isActive ? (rib.getHeight() - 2.0f) : 2.0f;
        const juce::Colour col = layerColour(c).withAlpha(
            enabled ? (isActive ? 0.85f : 0.48f) : 0.25f);
        g.setColour(col);
        g.fillRoundedRectangle(x1, rib.getY() + yOff, x2 - x1, h, 1.5f);

        if (isActive) {
          // Crisp draggable edge ticks for active layer
          g.setColour(ThemeManager::get(Theme::Role::text));
          g.fillRect(x1, rib.getY(), 2.5f, rib.getHeight());
          g.fillRect(x2 - 2.5f, rib.getY(), 2.5f, rib.getHeight());
        }
      }
    }
  }

  // 3. 128-Key Piano Bed (C-1..G9)
  const float whiteW = bed.getWidth() / (float)kTotalWhiteKeys;
  const float blackW = whiteW * kBlackKeyWidthRatio;
  const float blackH = bed.getHeight() * kDockBlackKeyHeightRatio;

  int activeLo = 0, activeHi = 127;
  if (slot != nullptr) {
    const auto &cs = slot->getChainSlotSettings(activeLayer);
    activeLo = juce::jlimit(0, 127, cs.lowNote.load(std::memory_order_relaxed));
    activeHi = juce::jlimit(activeLo, 127, cs.highNote.load(std::memory_order_relaxed));
  }

  const juce::Colour activeNoteCol = ThemeManager::get(Theme::Role::accent);
  const juce::Colour outOfRangeCol = ThemeManager::get(Theme::Role::textDim);
  const juce::Colour ivoryCol(0xFFEFECE4);
  const juce::Colour extIvoryCol(0xFFDAD7CF);
  const juce::Colour outIvoryCol(0xFF8E8C86);
  const juce::Colour ebonyCol(0xFF171A1F);
  const juce::Colour b3InvNaturalCol(0xFF232220);
  const juce::Colour b3InvSharpCol(0xFFE6DEC8);

  auto isNoteLit = [&](int n) noexcept -> bool {
    if (mouseHeldNote == n)
      return true;
    return n < 64 ? ((loMask & (uint64_t{1} << n)) != 0)
                  : ((hiMask & (uint64_t{1} << (n - 64))) != 0);
  };

  // White keys
  int whiteIdx = 0;
  for (int n = kMinNote; n <= kMaxNote; ++n) {
    if (isBlackKey(n))
      continue;
    const juce::Rectangle<float> kr(bed.getX() + (float)whiteIdx * whiteW,
                                    bed.getY(), juce::jmax(1.0f, whiteW - 0.9f),
                                    bed.getHeight());
    const bool inRange = (slot == nullptr) || (n >= activeLo && n <= activeHi);
    const bool inStandard88 = (n >= 21 && n <= 108);
    const bool lit = isNoteLit(n);
    const bool isPKey = (b3Layer >= 0 && n >= 24 && n <= 35);
    const bool isLatchedPKey = isPKey && ((n - 24) == b3ActivePreset);

    juce::Colour keyCol = ivoryCol;
    if (isPKey) {
      keyCol = isLatchedPKey ? juce::Colour(0xFFE6A23C)
                             : (lit ? activeNoteCol : b3InvNaturalCol);
    } else if (lit) {
      keyCol = inRange ? activeNoteCol : outOfRangeCol;
    } else {
      keyCol = inRange ? (inStandard88 ? ivoryCol : extIvoryCol) : outIvoryCol;
    }
    g.setColour(keyCol);
    g.fillRect(kr);

    // Subtle key-front lip shadow
    g.setColour(keyCol.darker(0.10f));
    g.fillRect(kr.getX(), kr.getBottom() - 2.0f, kr.getWidth(), 2.0f);

    if (isPKey && b3StoreArmed && n != 24 && n != 35) {
      g.setColour(juce::Colour(0x99FFB347));
      g.drawRect(kr.reduced(0.5f), 1.0f);
    }

    if (n % 12 == 0) {
      const int oct = n / 12 - 1;
      if (oct >= 0 || whiteW >= 12.0f) {
        g.setColour(isPKey ? juce::Colours::white.withAlpha(0.75f)
                           : juce::Colour(0xAA20242A));
        g.setFont(BoutiqueLookAndFeel::condensedFont(7.5f, 0.01f));
        g.drawText("C" + juce::String(oct),
                   kr.withTrimmedTop(bed.getHeight() * 0.68f).withTrimmedBottom(2.0f),
                   juce::Justification::centredBottom, false);
      }
    } else if (n == 21 && whiteW >= 12.0f) {
      g.setColour(juce::Colour(0x8820242A));
      g.setFont(BoutiqueLookAndFeel::condensedFont(7.0f, 0.01f));
      g.drawText("A0", kr.withTrimmedTop(bed.getHeight() * 0.68f).withTrimmedBottom(2.0f),
                 juce::Justification::centredBottom, false);
    }
    ++whiteIdx;
  }

  // Black keys
  for (int n = kMinNote; n <= kMaxNote; ++n) {
    if (!isBlackKey(n))
      continue;
    const float bx = blackKeyLeftX(bed.getX(), countWhiteKeysBefore(n), whiteW, n);
    const juce::Rectangle<float> kr(bx, bed.getY(), blackW, blackH);
    const bool inRange = (slot == nullptr) || (n >= activeLo && n <= activeHi);
    const bool lit = isNoteLit(n);
    const bool isPKey = (b3Layer >= 0 && n >= 24 && n <= 35);
    const bool isLatchedPKey = isPKey && ((n - 24) == b3ActivePreset);

    if (isPKey) {
      g.setColour(isLatchedPKey ? juce::Colour(0xFFE6A23C)
                                : (lit ? activeNoteCol : b3InvSharpCol));
    } else if (lit) {
      g.setColour(inRange ? activeNoteCol.brighter(0.2f) : outOfRangeCol);
    } else {
      g.setColour(inRange ? ebonyCol : ebonyCol.brighter(0.18f));
    }
    g.fillRect(kr);
    g.setColour(juce::Colour(0x26FFFFFF));
    g.fillRect(kr.getX() + 0.5f, kr.getBottom() - 2.0f,
               juce::jmax(1.0f, kr.getWidth() - 1.0f), 1.0f);
    g.setColour(juce::Colour(0x66000000));
    g.drawRect(kr, 0.6f);
  }

  // Felt rail along the top keybed edge
  g.setColour(ThemeManager::get(Theme::Role::accent).darker(0.55f));
  g.fillRect(bed.getX(), bed.getY(), bed.getWidth(), 1.5f);

  // Sampler pad zone markers, draggable left/right bracket handles & micro-pills
  if (slot != nullptr) {
    const auto &sampler = slot->getSampler();
    const bool samplerOn = sampler.enabled.load(std::memory_order_relaxed);
    const juce::Colour baseZoneCol = samplerOn
        ? ThemeManager::get(Theme::Role::ok)
        : ThemeManager::get(Theme::Role::textDim);

    for (int pass = 0; pass < 2; ++pass) {
      for (int p = 0; p < 8; ++p) {
        const bool isFocused =
            (p == selectedSamplerPad || p == hoverPadIndex || p == dragPadIndex);
        if ((pass == 0) == isFocused)
          continue;

        const auto cfg = sampler.getSlotConfig(p);
        if (cfg.wavPath.isEmpty())
          continue;
        if (cfg.keyLow == 0 && cfg.keyHigh == 127)
          continue;

        float rawX1 = bed.getX(), dummy = 0.0f, rawX2 = bed.getRight();
        computeNoteXSpan(bed, cfg.keyLow, rawX1, dummy);
        computeNoteXSpan(bed, cfg.keyHigh, dummy, rawX2);
        const float x1 = rawX1 + 0.5f;
        const float x2 = juce::jmax(x1 + 7.0f, rawX2 - 0.5f);
        const float spanW = x2 - x1;

        const juce::Colour padCol = isFocused ? baseZoneCol.brighter(0.28f) : baseZoneCol;
        const float topY = bed.getY() + 2.0f;
        const float bandH = 16.5f;

        // Subtle translucent zone wash across [x1..x2] in the top pad band
        g.setColour(padCol.withAlpha(isFocused ? 0.28f : 0.16f));
        g.fillRect(x1, topY, spanW, bandH);

        // Top connecting range bar
        g.setColour(padCol.withAlpha(0.92f));
        g.fillRect(x1, topY, spanW, 3.0f);

        // Centered P1..P8 pill fitted strictly inside [x1..x2] so adjacent pads never overlap
        const float maxPillW = juce::jmax(8.0f, spanW - 3.6f);
        const float pillW = juce::jmin(maxPillW, 24.0f);
        const float pillX = x1 + (spanW - pillW) * 0.5f;
        const juce::Rectangle<float> pillRect(pillX, topY + 4.0f, pillW, 11.5f);
        g.setColour(ThemeManager::get(Theme::Role::panel).withAlpha(0.94f));
        g.fillRoundedRectangle(pillRect, 2.0f);
        g.setColour(padCol);
        g.drawRoundedRectangle(pillRect, 2.0f, isFocused ? 1.2f : 0.85f);
        g.setFont(BoutiqueLookAndFeel::condensedFont(7.2f, 0.01f));
        g.setColour(ThemeManager::get(Theme::Role::text));
        g.drawText("P" + juce::String(p + 1), pillRect, juce::Justification::centred, false);

        // Explicit left & right draggable bracket handles on every pad indicator
        const bool leftHot = (p == dragPadIndex && padDragMode == PadDragMode::ResizeLow) ||
                             (p == hoverPadIndex && hoverPadMode == PadDragMode::ResizeLow);
        const bool rightHot = (p == dragPadIndex && padDragMode == PadDragMode::ResizeHigh) ||
                              (p == hoverPadIndex && hoverPadMode == PadDragMode::ResizeHigh);
        const juce::Colour leftCol = leftHot
            ? ThemeManager::get(Theme::Role::text)
            : (isFocused ? padCol.brighter(0.45f) : padCol.brighter(0.20f));
        const juce::Colour rightCol = rightHot
            ? ThemeManager::get(Theme::Role::text)
            : (isFocused ? padCol.brighter(0.45f) : padCol.brighter(0.20f));

        g.setColour(leftCol);
        g.fillRect(x1, topY, 2.0f, bandH);
        g.fillRect(x1, topY + bandH - 1.6f, juce::jmin(4.0f, spanW * 0.35f), 1.6f);

        g.setColour(rightCol);
        g.fillRect(x2 - 2.0f, topY, 2.0f, bandH);
        const float rCapW = juce::jmin(4.0f, spanW * 0.35f);
        g.fillRect(x2 - rCapW, topY + bandH - 1.6f, rCapW, 1.6f);
      }
    }

    // Live readout badge while actively dragging a pad's range handles or moving a pad
    if (padDragMode != PadDragMode::None && dragPadIndex >= 0 && dragPadIndex < 8) {
      const auto cfg = sampler.getSlotConfig(dragPadIndex);
      float x1 = bed.getX(), dummy = 0.0f, x2 = bed.getRight();
      computeNoteXSpan(bed, cfg.keyLow, x1, dummy);
      computeNoteXSpan(bed, cfg.keyHigh, dummy, x2);
      const juce::String rangeTxt = (cfg.keyLow == cfg.keyHigh)
          ? formatNoteName(cfg.keyLow)
          : (formatNoteName(cfg.keyLow) + " - " + formatNoteName(cfg.keyHigh));
      const juce::String callout = "P" + juce::String(dragPadIndex + 1) + ": " + rangeTxt;
      const float bw = juce::jlimit(64.0f, 160.0f, (float)callout.length() * 6.5f + 14.0f);
      const float bx = juce::jlimit(bed.getX() + 2.0f, bed.getRight() - bw - 2.0f,
                                    (x1 + x2) * 0.5f - bw * 0.5f);
      const juce::Rectangle<float> calloutRect(bx, bed.getY() + 21.0f, bw, 15.5f);
      g.setColour(ThemeManager::get(Theme::Role::panel).withAlpha(0.95f));
      g.fillRoundedRectangle(calloutRect, 3.0f);
      g.setColour(ThemeManager::get(Theme::Role::ok));
      g.drawRoundedRectangle(calloutRect, 3.0f, 1.0f);
      g.setFont(BoutiqueLookAndFeel::monoFont(9.5f, true));
      g.setColour(ThemeManager::get(Theme::Role::text));
      g.drawText(callout, calloutRect, juce::Justification::centred, false);
    }
  }

  // Live drag-and-drop key/range preview overlay
  if (dragHoverNote >= kMinNote && dragHoverNote <= kMaxNote) {
    int spanLo = dragHoverNote;
    int spanHi = dragHoverNote;
    if (dragHoverExtend && slot != nullptr && dragHoverPadIndex >= 0 && dragHoverPadIndex < 8) {
      const auto cfg = slot->getSampler().getSlotConfig(dragHoverPadIndex);
      if (!(cfg.keyLow == 0 && cfg.keyHigh == 127)) {
        spanLo = juce::jmin(cfg.keyLow, dragHoverNote);
        spanHi = juce::jmax(cfg.keyHigh, dragHoverNote);
      }
    }

    float hx1 = bed.getX(), dummy = 0.0f, hx2 = bed.getRight();
    computeNoteXSpan(bed, spanLo, hx1, dummy);
    computeNoteXSpan(bed, spanHi, dummy, hx2);
    const juce::Rectangle<float> highlightRect(
        hx1, bed.getY(), juce::jmax(6.0f, hx2 - hx1), bed.getHeight());
    const juce::Colour dropCol = ThemeManager::get(Theme::Role::ok);
    g.setColour(dropCol.withAlpha(0.32f));
    g.fillRect(highlightRect);
    g.setColour(dropCol);
    g.drawRect(highlightRect, 1.5f);

    const juce::String noteTag = (spanLo == spanHi)
        ? formatNoteName(spanLo)
        : (formatNoteName(spanLo) + ".." + formatNoteName(spanHi));
    const juce::String badgeText =
        (dragHoverLabel.isNotEmpty() ? (dragHoverLabel + " -> ") : juce::String()) + noteTag;
    const float badgeW = juce::jlimit(64.0f, 190.0f, (float)badgeText.length() * 6.5f + 16.0f);
    const float badgeX = juce::jlimit(bed.getX() + 2.0f, bed.getRight() - badgeW - 2.0f,
                                      highlightRect.getCentreX() - badgeW * 0.5f);
    const juce::Rectangle<float> badgeRect(badgeX, bed.getY() + 4.0f, badgeW, 17.0f);
    g.setColour(ThemeManager::get(Theme::Role::panel).withAlpha(0.95f));
    g.fillRoundedRectangle(badgeRect, 3.0f);
    g.setColour(dropCol);
    g.drawRoundedRectangle(badgeRect, 3.0f, 1.1f);
    g.setFont(BoutiqueLookAndFeel::monoFont(10.0f, true));
    g.setColour(ThemeManager::get(Theme::Role::text));
    g.drawText(badgeText, badgeRect, juce::Justification::centred, true);
  }

  // B3 P-KEYS callout badge above C1..B1 when active
  if (b3Layer >= 0) {
    float c1x = 0.0f, dummy = 0.0f, b1x = 0.0f;
    computeNoteXSpan(bed, 24, c1x, dummy);
    computeNoteXSpan(bed, 35, dummy, b1x);
    g.setColour(ThemeManager::get(Theme::Role::warn).withAlpha(0.9f));
    g.drawRect(c1x, bed.getY(), b1x - c1x, bed.getHeight(), 1.0f);
    g.setFont(BoutiqueLookAndFeel::monoFont(7.5f, true));
    g.drawText(b3StoreArmed ? "SET P-KEY" : "P-KEYS",
               juce::Rectangle<float>(c1x + 2.0f, bed.getBottom() - 20.0f,
                                      b1x - c1x - 4.0f, 10.0f),
               juce::Justification::centredLeft, false);
  }
}

int StageKeyboardDock::hitTestRangeHandle(juce::Point<float> pos,
                                          bool &outIsLow) const {
  auto *slot = getTargetSlot();
  if (slot == nullptr)
    return -1;
  const auto rib = ribbonBounds().toFloat();
  const auto bed = activeKeyBedRect();
  if (pos.y < rib.getY() - 2.0f || pos.y > rib.getBottom() + 6.0f)
    return -1;

  const auto &cs = slot->getChainSlotSettings(activeLayer);
  const int lo = juce::jlimit(0, 127, cs.lowNote.load(std::memory_order_relaxed));
  const int hi = juce::jlimit(lo, 127, cs.highNote.load(std::memory_order_relaxed));

  float x1 = 0.0f, dummy = 0.0f, x2 = 0.0f;
  computeNoteXSpan(bed, lo, x1, dummy);
  computeNoteXSpan(bed, hi, dummy, x2);

  if (std::abs(pos.x - x1) <= 8.0f) {
    outIsLow = true;
    return activeLayer;
  }
  if (std::abs(pos.x - x2) <= 8.0f) {
    outIsLow = false;
    return activeLayer;
  }
  return -1;
}

StageKeyboardDock::PadDragMode StageKeyboardDock::hitTestSamplerPadIndicator(
    juce::Point<float> pos, int &outPadIndex) const {
  outPadIndex = -1;
  auto *slot = getTargetSlot();
  if (slot == nullptr)
    return PadDragMode::None;

  const auto bed = activeKeyBedRect();
  if (pos.y < bed.getY() || pos.y > bed.getY() + kSamplerPadBandHeight)
    return PadDragMode::None;

  const auto &sampler = slot->getSampler();
  auto testPad = [&](int p) -> PadDragMode {
    if (p < 0 || p >= 8)
      return PadDragMode::None;
    const auto cfg = sampler.getSlotConfig(p);
    if (cfg.wavPath.isEmpty() || (cfg.keyLow == 0 && cfg.keyHigh == 127))
      return PadDragMode::None;

    float rawX1 = bed.getX(), dummy = 0.0f, rawX2 = bed.getRight();
    computeNoteXSpan(bed, cfg.keyLow, rawX1, dummy);
    computeNoteXSpan(bed, cfg.keyHigh, dummy, rawX2);
    const float x1 = rawX1 + 0.5f;
    const float x2 = juce::jmax(x1 + 7.0f, rawX2 - 0.5f);
    if (pos.x < x1 - 2.5f || pos.x > x2 + 2.5f)
      return PadDragMode::None;

    const float spanW = x2 - x1;
    const float edgeGrab = juce::jlimit(3.2f, 5.5f, spanW * 0.30f);
    if (pos.x <= x1 + edgeGrab)
      return PadDragMode::ResizeLow;
    if (pos.x >= x2 - edgeGrab)
      return PadDragMode::ResizeHigh;
    return PadDragMode::MoveRange;
  };

  if (selectedSamplerPad >= 0 && selectedSamplerPad < 8) {
    const auto mode = testPad(selectedSamplerPad);
    if (mode != PadDragMode::None) {
      outPadIndex = selectedSamplerPad;
      return mode;
    }
  }
  for (int p = 7; p >= 0; --p) {
    if (p == selectedSamplerPad)
      continue;
    const auto mode = testPad(p);
    if (mode != PadDragMode::None) {
      outPadIndex = p;
      return mode;
    }
  }
  return PadDragMode::None;
}

void StageKeyboardDock::mouseMove(const juce::MouseEvent &e) {
  bool isLow = false;
  if (hitTestRangeHandle(e.position, isLow) >= 0) {
    if (hoverPadIndex != -1 || hoverPadMode != PadDragMode::None) {
      hoverPadIndex = -1;
      hoverPadMode = PadDragMode::None;
      repaint();
    }
    setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    return;
  }

  int hitPad = -1;
  const auto padMode = hitTestSamplerPadIndicator(e.position, hitPad);
  if (hitPad != hoverPadIndex || padMode != hoverPadMode) {
    hoverPadIndex = hitPad;
    hoverPadMode = padMode;
    repaint();
  }
  if (padMode == PadDragMode::ResizeLow || padMode == PadDragMode::ResizeHigh) {
    setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
    return;
  }
  if (padMode == PadDragMode::MoveRange) {
    setMouseCursor(juce::MouseCursor::DraggingHandCursor);
    return;
  }

  const auto bed = activeKeyBedRect();
  setMouseCursor(bed.contains(e.position) ? juce::MouseCursor::PointingHandCursor
                                          : juce::MouseCursor::NormalCursor);
}

void StageKeyboardDock::mouseExit(const juce::MouseEvent &) {
  if (hoverPadIndex != -1 || hoverPadMode != PadDragMode::None) {
    hoverPadIndex = -1;
    hoverPadMode = PadDragMode::None;
    repaint();
  }
  setMouseCursor(juce::MouseCursor::NormalCursor);
}

void StageKeyboardDock::sendNoteOff(int note) {
  if (note < 0)
    return;
  const auto off = juce::MidiMessage::noteOff(mouseHeldChannel, note);
  midiMonitor.handleMessage(off);
  if (callbacks.onAuditionMidi)
    callbacks.onAuditionMidi(off);
}

void StageKeyboardDock::releaseAuditionNotes() {
  if (mouseHeldNote >= 0) {
    sendNoteOff(mouseHeldNote);
    mouseHeldNote = -1;
    repaint();
  }
}

void StageKeyboardDock::playNoteAt(juce::Point<float> pos, bool isMouseDown) {
  const auto bed = activeKeyBedRect();
  if (!bed.contains(pos))
    return;

  const int note = hitTestDockPianoKey(bed, pos);

  // If Doo-B Organ P-KEYS is active on C1-B1 (MIDI 24-35), click triggers/stores
  // the registration key instead of playing an audible note.
  if (auto *slot = getTargetSlot()) {
    const int b3Layer = findActiveB3Layer(*slot);
    if (b3Layer >= 0 && note >= 24 && note <= 35) {
      if (isMouseDown) {
        slot->getB3Organ(b3Layer).triggerPresetKey(note - 24);
        repaint();
      }
      return;
    }
  }

  if (!isMouseDown && note == mouseHeldNote)
    return;

  if (mouseHeldNote >= 0) {
    sendNoteOff(mouseHeldNote);
    mouseHeldNote = -1;
  }

  int ch = engine.getDefaultMidiChannel();
  if (auto *slot = getTargetSlot()) {
    const int ov = slot->getMidiChannelOverride();
    if (ov > 0)
      ch = ov;
  }
  mouseHeldChannel = juce::jlimit(1, 16, ch);

  const float frac = juce::jlimit(0.0f, 1.0f,
                                  (pos.y - bed.getY()) / juce::jmax(1.0f, bed.getHeight()));
  const float vel = juce::jlimit(0.35f, 1.0f, 0.45f + 0.55f * frac);
  mouseHeldNote = note;

  const auto on = juce::MidiMessage::noteOn(mouseHeldChannel, note, vel);
  midiMonitor.handleMessage(on);
  if (callbacks.onAuditionMidi)
    callbacks.onAuditionMidi(on);
  repaint();
}

void StageKeyboardDock::mouseDown(const juce::MouseEvent &e) {
  dragHandleLayer = -1;
  padDragMode = PadDragMode::None;
  dragPadIndex = -1;

  bool isLow = false;
  const int handleLayer = hitTestRangeHandle(e.position, isLow);
  if (handleLayer >= 0) {
    dragHandleLayer = handleLayer;
    dragHandleIsLow = isLow;
    stopLearning();
    return;
  }

  const auto rib = ribbonBounds().toFloat();
  if (rib.contains(e.position)) {
    // Allow clicking directly in the ribbon to snap the nearest edge
    if (auto *slot = getTargetSlot()) {
      const auto &cs = slot->getChainSlotSettings(activeLayer);
      const int clickedNote = mapXToKeyboardNote(activeKeyBedRect(), e.position.x);
      const int lo = cs.lowNote.load(std::memory_order_relaxed);
      const int hi = cs.highNote.load(std::memory_order_relaxed);
      dragHandleLayer = activeLayer;
      dragHandleIsLow = std::abs(clickedNote - lo) <= std::abs(clickedNote - hi);
      mouseDrag(e);
      return;
    }
  }

  int hitPad = -1;
  const auto pMode = hitTestSamplerPadIndicator(e.position, hitPad);
  if (pMode != PadDragMode::None && hitPad >= 0) {
    if (auto *slot = getTargetSlot()) {
      const auto cfg = slot->getSampler().getSlotConfig(hitPad);
      padDragMode = pMode;
      dragPadIndex = hitPad;
      selectedSamplerPad = hitPad;
      dragPadAnchorNote = noteAtDropPosition(e.position);
      dragPadOrigLow = cfg.keyLow;
      dragPadOrigHigh = cfg.keyHigh;
      dragPadOrigRoot = cfg.rootNote;
      stopLearning();
      repaint();
      if (callbacks.onSamplerEdited)
        callbacks.onSamplerEdited(resolvedSlotIndex(), hitPad);
      return;
    }
  }

  playNoteAt(e.position, true);
}

void StageKeyboardDock::mouseDrag(const juce::MouseEvent &e) {
  if (dragHandleLayer >= 0) {
    auto *slot = getTargetSlot();
    if (slot == nullptr)
      return;
    const auto bed = activeKeyBedRect();
    int note = mapXToKeyboardNote(bed, e.position.x);
    if (e.position.x <= bed.getX() + 1.0f && dragHandleIsLow)
      note = 0;
    else if (e.position.x >= bed.getRight() - 1.0f && !dragHandleIsLow)
      note = 127;

    auto &cs = slot->getChainSlotSettings(dragHandleLayer);
    int lo = juce::jlimit(0, 127, cs.lowNote.load(std::memory_order_relaxed));
    int hi = juce::jlimit(lo, 127, cs.highNote.load(std::memory_order_relaxed));
    if (dragHandleIsLow)
      lo = juce::jmin(note, hi);
    else
      hi = juce::jmax(note, lo);
    cs.lowNote.store(lo);
    cs.highNote.store(hi);
    syncRangesAndNotify();
    return;
  }

  if (padDragMode != PadDragMode::None && dragPadIndex >= 0) {
    auto *slot = getTargetSlot();
    if (slot == nullptr)
      return;
    const auto bed = activeKeyBedRect();
    const float clampedY = juce::jlimit(bed.getY(), bed.getBottom(), e.position.y);
    int curNote = hitTestDockPianoKey(bed, {e.position.x, clampedY});
    if (e.position.x <= bed.getX() + 0.5f)
      curNote = 0;
    else if (e.position.x >= bed.getRight() - 0.5f)
      curNote = 127;

    auto &sampler = slot->getSampler();
    auto cfg = sampler.getSlotConfig(dragPadIndex);
    int nextLo = cfg.keyLow;
    int nextHi = cfg.keyHigh;
    int nextRoot = cfg.rootNote;

    if (padDragMode == PadDragMode::ResizeLow) {
      nextLo = juce::jlimit(0, nextHi, curNote);
      nextRoot = juce::jlimit(nextLo, nextHi, nextRoot);
    } else if (padDragMode == PadDragMode::ResizeHigh) {
      nextHi = juce::jlimit(nextLo, 127, curNote);
      nextRoot = juce::jlimit(nextLo, nextHi, nextRoot);
    } else if (padDragMode == PadDragMode::MoveRange) {
      const int span = juce::jmax(0, dragPadOrigHigh - dragPadOrigLow);
      const int rawDelta = curNote - dragPadAnchorNote;
      const int clampedLo = juce::jlimit(0, 127 - span, dragPadOrigLow + rawDelta);
      const int actualDelta = clampedLo - dragPadOrigLow;
      nextLo = clampedLo;
      nextHi = clampedLo + span;
      nextRoot = juce::jlimit(nextLo, nextHi, dragPadOrigRoot + actualDelta);
    }

    if (nextLo != cfg.keyLow || nextHi != cfg.keyHigh || nextRoot != cfg.rootNote) {
      cfg.keyLow = nextLo;
      cfg.keyHigh = nextHi;
      cfg.rootNote = nextRoot;
      sampler.setSlotConfig(dragPadIndex, cfg);
      repaint();
      if (callbacks.onSamplerEdited)
        callbacks.onSamplerEdited(resolvedSlotIndex(), dragPadIndex);
    }
    return;
  }

  playNoteAt(e.position, false);
}

void StageKeyboardDock::mouseUp(const juce::MouseEvent &) {
  dragHandleLayer = -1;
  if (padDragMode != PadDragMode::None) {
    padDragMode = PadDragMode::None;
    dragPadIndex = -1;
    repaint();
  }
  releaseAuditionNotes();
}

int StageKeyboardDock::noteAtDropPosition(juce::Point<float> pos) const {
  const auto bed = activeKeyBedRect();
  if (bed.isEmpty())
    return 60;
  const float clampedX = juce::jlimit(bed.getX(), bed.getRight() - 0.1f, pos.x);
  if (pos.y >= bed.getY() && pos.y <= bed.getBottom())
    return juce::jlimit(kMinNote, kMaxNote, hitTestDockPianoKey(bed, {clampedX, pos.y}));
  return juce::jlimit(kMinNote, kMaxNote, mapXToKeyboardNote(bed, clampedX));
}

void StageKeyboardDock::clearDragHover() {
  if (dragHoverNote >= 0 || dragHoverPadIndex >= 0 || dragHoverLabel.isNotEmpty()) {
    dragHoverNote = -1;
    dragHoverPadIndex = -1;
    dragHoverExtend = false;
    dragHoverLabel.clear();
    repaint();
  }
}

bool StageKeyboardDock::assignSamplerPadToNote(int slotIndex, int padIndex,
                                               int noteNumber, bool extendRange) {
  const int safePad = juce::jlimit(0, 7, padIndex);
  const int safeNote = juce::jlimit(0, 127, noteNumber);
  int targetIdx = slotIndex;
  if (targetIdx >= 0 && targetIdx < engine.getNumSlots())
    setTargetSlotIndex(targetIdx);
  else
    targetIdx = resolvedSlotIndex();

  RackSlot *slot = (targetIdx >= 0 && targetIdx < engine.getNumSlots())
                       ? engine.getSlot(targetIdx)
                       : nullptr;
  if (slot == nullptr)
    return false;

  auto &sampler = slot->getSampler();
  auto cfg = sampler.getSlotConfig(safePad);
  const bool hadCustomRange = !(cfg.keyLow == 0 && cfg.keyHigh == 127);

  if (extendRange && hadCustomRange) {
    cfg.keyLow = std::min(cfg.keyLow, safeNote);
    cfg.keyHigh = std::max(cfg.keyHigh, safeNote);
    cfg.rootNote = juce::jlimit(cfg.keyLow, cfg.keyHigh, cfg.rootNote);
  } else {
    cfg.keyLow = safeNote;
    cfg.keyHigh = safeNote;
    cfg.rootNote = safeNote;
  }

  sampler.setSlotConfig(safePad, cfg);
  sampler.enabled.store(true, std::memory_order_release);
  refreshToolbarState();
  repaint();

  if (callbacks.onSamplerEdited)
    callbacks.onSamplerEdited(targetIdx, safePad);
  return true;
}

bool StageKeyboardDock::assignAudioFileToNote(const juce::File &file, int noteNumber) {
  if (!file.existsAsFile() || !SamplerPadDragPayload::isSupportedAudioFile(file))
    return false;

  const int targetIdx = resolvedSlotIndex();
  RackSlot *slot = (targetIdx >= 0 && targetIdx < engine.getNumSlots())
                       ? engine.getSlot(targetIdx)
                       : nullptr;
  if (slot == nullptr)
    return false;

  auto &sampler = slot->getSampler();
  int padIdx = 0;
  bool foundEmpty = false;
  for (int i = 0; i < 8; ++i) {
    if (sampler.getSlotConfig(i).wavPath.isEmpty()) {
      padIdx = i;
      foundEmpty = true;
      break;
    }
  }
  juce::ignoreUnused(foundEmpty);

  const int safeNote = juce::jlimit(0, 127, noteNumber);
  auto cfg = sampler.getSlotConfig(padIdx);
  cfg.wavPath = file.getFullPathName();
  cfg.keyLow = safeNote;
  cfg.keyHigh = safeNote;
  cfg.rootNote = safeNote;
  sampler.setSlotConfig(padIdx, cfg);
  sampler.enabled.store(true, std::memory_order_release);
  refreshToolbarState();
  repaint();

  if (callbacks.onSamplerEdited)
    callbacks.onSamplerEdited(targetIdx, padIdx);
  return true;
}

bool StageKeyboardDock::isInterestedInDragSource(
    const SourceDetails &dragSourceDetails) {
  SamplerPadDragPayload payload;
  return SamplerPadDragPayload::fromVar(dragSourceDetails.description, payload);
}

void StageKeyboardDock::itemDragEnter(const SourceDetails &dragSourceDetails) {
  itemDragMove(dragSourceDetails);
}

void StageKeyboardDock::itemDragMove(const SourceDetails &dragSourceDetails) {
  SamplerPadDragPayload payload;
  if (!SamplerPadDragPayload::fromVar(dragSourceDetails.description, payload))
    return;

  if (payload.slotIndex >= 0 && payload.slotIndex != resolvedSlotIndex())
    setTargetSlotIndex(payload.slotIndex);

  dragHoverNote = noteAtDropPosition(dragSourceDetails.localPosition.toFloat());
  dragHoverPadIndex = payload.padIndex;
  dragHoverExtend = juce::ModifierKeys::currentModifiers.isShiftDown();
  dragHoverLabel = "PAD " + juce::String(payload.padIndex + 1);
  repaint();
}

void StageKeyboardDock::itemDragExit(const SourceDetails &) {
  clearDragHover();
}

void StageKeyboardDock::itemDropped(const SourceDetails &dragSourceDetails) {
  SamplerPadDragPayload payload;
  const bool valid = SamplerPadDragPayload::fromVar(dragSourceDetails.description, payload);
  const int dropNote = noteAtDropPosition(dragSourceDetails.localPosition.toFloat());
  const bool extendRange = juce::ModifierKeys::currentModifiers.isShiftDown();
  clearDragHover();

  if (!valid)
    return;

  assignSamplerPadToNote(payload.slotIndex, payload.padIndex, dropNote, extendRange);
}

bool StageKeyboardDock::isInterestedInFileDrag(const juce::StringArray &files) {
  for (const auto &path : files) {
    if (SamplerPadDragPayload::isSupportedAudioFile(juce::File(path)))
      return true;
  }
  return false;
}

void StageKeyboardDock::fileDragEnter(const juce::StringArray &files, int x, int y) {
  fileDragMove(files, x, y);
}

void StageKeyboardDock::fileDragMove(const juce::StringArray &files, int x, int y) {
  juce::String firstAudio;
  for (const auto &path : files) {
    const juce::File f(path);
    if (SamplerPadDragPayload::isSupportedAudioFile(f)) {
      firstAudio = f.getFileNameWithoutExtension();
      break;
    }
  }
  if (firstAudio.isEmpty())
    return;

  dragHoverNote = noteAtDropPosition({(float)x, (float)y});
  dragHoverPadIndex = -1;
  dragHoverExtend = false;
  dragHoverLabel = firstAudio;
  repaint();
}

void StageKeyboardDock::fileDragExit(const juce::StringArray &) {
  clearDragHover();
}

void StageKeyboardDock::filesDropped(const juce::StringArray &files, int x, int y) {
  const int dropNote = noteAtDropPosition({(float)x, (float)y});
  clearDragHover();

  for (const auto &path : files) {
    const juce::File f(path);
    if (SamplerPadDragPayload::isSupportedAudioFile(f)) {
      assignAudioFileToNote(f, dropNote);
      break;
    }
  }
}

} // namespace Fanfare
