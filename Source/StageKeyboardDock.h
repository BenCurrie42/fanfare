#pragma once

#include <JuceHeader.h>
#include "FanfareEngine.h"
#include "IMidiNoteLearner.h"
#include "LiveMidiMonitorState.h"

namespace Fanfare {

/**
 * Minimizable bottom Stage Keyboard Dock:
 *  - Left modulation well showing live Pitch Bend, Mod Wheel (CC 1), and Sustain (CC 64)
 *  - Full 128-key (C-1..G9) acoustic-proportioned live incoming MIDI monitor + mouse auditioning
 *  - Interactive strip / layer (L1..L4) note-range programming via drag handles or LEARN
 *  - Interactive Sampler pad (P1..P8) drop target + draggable on-key range/move handles
 *  - Doo-B Organ (B3) inverted C1-B1 registration keys (P-KEYS) when active on selected strip
 */
class StageKeyboardDock final : public juce::Component,
                                public IMidiNoteLearner,
                                public juce::DragAndDropTarget,
                                public juce::FileDragAndDropTarget {
public:
  static constexpr int kExpandedHeight = 100;
  static constexpr int kMinNote = 0;   // C-1
  static constexpr int kMaxNote = 127; // G9
  static constexpr int kNumLayers = RackSlot::kMaxChainSlots;

  enum class PadDragMode { None = 0, ResizeLow, ResizeHigh, MoveRange };

  struct Callbacks {
    std::function<void(const juce::MidiMessage &)> onAuditionMidi;
    std::function<void(juce::Component *)> onArmNoteLearner;
    std::function<void()> onCollapseRequested;
    std::function<void()> onRangeEdited;
    std::function<void(int)> onLayerSelected;
    std::function<void(int slotIndex, int padIndex)> onSamplerEdited;
  };

  StageKeyboardDock(FanfareEngine &engineRef, LiveMidiMonitorState &monitorRef,
                    Callbacks cb);
  ~StageKeyboardDock() override;

  void setTargetSlotIndex(int slotIndex);
  int getTargetSlotIndex() const noexcept { return resolvedSlotIndex(); }
  int getActiveLayer() const noexcept { return activeLayer; }
  void setActiveLayer(int layerIdx);
  void setSelectedSamplerPad(int padIndex);
  int getSelectedSamplerPad() const noexcept { return selectedSamplerPad; }

  void tickFromTimer();
  void releaseAuditionNotes();

  bool assignSamplerPadToNote(int slotIndex, int padIndex, int noteNumber, bool extendRange);
  bool assignAudioFileToNote(const juce::File &file, int noteNumber);

  // IMidiNoteLearner
  void armRangeLearn();
  void disarmRangeLearn();
  void handleMidiNote(int noteNumber) override;
  bool isLearning() const override { return learning; }

  // juce::DragAndDropTarget (Sampler Pad -> Stage Key)
  bool isInterestedInDragSource(const SourceDetails &dragSourceDetails) override;
  void itemDragEnter(const SourceDetails &dragSourceDetails) override;
  void itemDragMove(const SourceDetails &dragSourceDetails) override;
  void itemDragExit(const SourceDetails &dragSourceDetails) override;
  void itemDropped(const SourceDetails &dragSourceDetails) override;

  // juce::FileDragAndDropTarget (External audio file -> Stage Key)
  bool isInterestedInFileDrag(const juce::StringArray &files) override;
  void fileDragEnter(const juce::StringArray &files, int x, int y) override;
  void fileDragMove(const juce::StringArray &files, int x, int y) override;
  void fileDragExit(const juce::StringArray &files) override;
  void filesDropped(const juce::StringArray &files, int x, int y) override;

  void paint(juce::Graphics &g) override;
  void resized() override;
  void visibilityChanged() override;
  void mouseMove(const juce::MouseEvent &e) override;
  void mouseExit(const juce::MouseEvent &e) override;
  void mouseDown(const juce::MouseEvent &e) override;
  void mouseDrag(const juce::MouseEvent &e) override;
  void mouseUp(const juce::MouseEvent &e) override;

private:
  int resolvedSlotIndex() const;
  RackSlot *getTargetSlot() const;
  bool isLayerOccupied(RackSlot &slot, int layer) const;
  int findActiveB3Layer(const RackSlot &slot) const;
  void autoPickOccupiedLayer(RackSlot *slot);
  void refreshToolbarState();

  void stopLearning();
  void syncRangesAndNotify();
  void showStripSelectorMenu();

  juce::Rectangle<int> modWellBounds() const;
  juce::Rectangle<int> ribbonBounds() const;
  juce::Rectangle<int> keyBedBounds() const;
  juce::Rectangle<float> activeKeyBedRect() const;

  void sendNoteOff(int note);
  void playNoteAt(juce::Point<float> pos, bool isMouseDown);
  int hitTestRangeHandle(juce::Point<float> pos, bool &outIsLow) const;
  PadDragMode hitTestSamplerPadIndicator(juce::Point<float> pos, int &outPadIndex) const;
  int noteAtDropPosition(juce::Point<float> pos) const;
  void clearDragHover();

  FanfareEngine &engine;
  LiveMidiMonitorState &midiMonitor;
  Callbacks callbacks;

  int preferredSlotIndex = -1;
  int lastResolvedSlotIndex = -1;
  int activeLayer = 0;

  bool learning = false;
  int learnedLow = -1;
  int learnedHigh = -1;

  int dragHandleLayer = -1;
  bool dragHandleIsLow = false;
  int mouseHeldNote = -1;
  int mouseHeldChannel = 1;

  uint64_t cachedLo = 0;
  uint64_t cachedHi = 0;
  int cachedPb = 8192;
  int cachedMw = 0;
  bool cachedSus = false;
  int cachedB3Reg = -2;
  bool cachedB3PKeys = false;
  bool cachedB3StoreArmed = false;
  int cachedRangeHash = 0;

  int dragHoverNote = -1;
  int dragHoverPadIndex = -1;
  bool dragHoverExtend = false;
  juce::String dragHoverLabel;

  int selectedSamplerPad = -1;
  int hoverPadIndex = -1;
  PadDragMode hoverPadMode = PadDragMode::None;
  PadDragMode padDragMode = PadDragMode::None;
  int dragPadIndex = -1;
  int dragPadAnchorNote = 0;
  int dragPadOrigLow = 0;
  int dragPadOrigHigh = 0;
  int dragPadOrigRoot = 60;

  juce::TextButton stripPickerBtn{"STRIP"};
  std::array<juce::TextButton, kNumLayers> layerBtns;
  juce::Label rangeLabel{"rangeLabel", ""};
  juce::TextButton learnBtn{"LEARN"};
  juce::TextButton fullBtn{"FULL"};
  juce::TextButton hideBtn{"HIDE"};

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(StageKeyboardDock)
};

} // namespace Fanfare
