// MainComponent_Setup.cpp - part of MainComponent (mechanical split, see
// nov8mistral.md) Windows MMCSS for real-time audio thread priority
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <dbt.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")
#endif
#include <limits>

#include "CCMappingComponent.h"
#include "FanfareLogoData.h"
#include "HelpLauncher.h"
#include "MainComponent.h"
#include "NoteRangeComponent.h"
#include "RackSlotComponent.h"
#include "SaveHistory.h"
#include "ThemeManager.h"
// Optional personal gig art. The file is deliberately gitignored - public
// checkouts build without it and fall back to the committed OpenRig logo.
#if defined(FANFARE_INCLUDE_LW_LOGO) && FANFARE_INCLUDE_LW_LOGO && __has_include("LastWaltzLogoData.h")
#include "LastWaltzLogoData.h"
#define OPENRIG_HAS_LW_LOGO 1
#else
#define OPENRIG_HAS_LW_LOGO 0
#endif

#include "MainComponentInternal.h"

void MainComponent::setupSlotComponents() {
  // Build input selector data: No Input (-1 -> id 1), Stereo pairs (1002 + hw), Mono (2 + hw)
  std::vector<std::pair<juce::String, int>> inputItems;
  inputItems.push_back({"No Input", 1});
  auto *device = deviceManager.getCurrentAudioDevice();
  if (device != nullptr) {
    auto inputs = device->getInputChannelNames();
    for (int hw = 0; hw + 1 < inputs.size(); hw += 2) {
      inputItems.push_back(
          {"In " + juce::String(hw + 1) + "+" + juce::String(hw + 2) + " (Stereo)",
           1002 + hw});
    }
    for (int hw = 0; hw < inputs.size(); ++hw) {
      inputItems.push_back(
          {"In " + juce::String(hw + 1) + ": " + inputs[hw] + " (Mono)",
           2 + hw});
    }
  }

  rackStripContainer.setOpaque(false);
  rackViewport.setViewedComponent(&rackStripContainer, false);
  rackViewport.setScrollBarsShown(false, false);
  rackViewport.onVisibleAreaChanged = [this](const juce::Rectangle<int> &vis) {
    rackHScrollBar.setCurrentRange((double)vis.getX(), (double)vis.getWidth(),
                                   juce::dontSendNotification);
    if (stripRulerBar.isVisible())
      stripRulerBar.repaint();
  };
  addAndMakeVisible(rackViewport);

  stripRulerBar.owner = this;
  addChildComponent(stripRulerBar);

  rackScrollListener.owner = this;
  rackHScrollBar.setAutoHide(false);
  rackHScrollBar.addListener(&rackScrollListener);
  addChildComponent(rackHScrollBar);

  Fanfare::setButtonRole(rackScrollLeftBtn, Fanfare::ButtonRole::Standard);
  rackScrollLeftBtn.setTooltip("Scroll channel strips left (Tip: mousewheel "
                               "over strip headers also pans horizontally)");
  rackScrollLeftBtn.setRepeatSpeed(280, 75);
  rackScrollLeftBtn.onClick = [this] {
    scrollRackBy(-juce::jmax(160, preferredExpandedWidth * 2));
  };
  addChildComponent(rackScrollLeftBtn);

  Fanfare::setButtonRole(rackScrollRightBtn, Fanfare::ButtonRole::Standard);
  rackScrollRightBtn.setTooltip("Scroll channel strips right (Tip: mousewheel "
                                "over strip headers also pans horizontally)");
  rackScrollRightBtn.setRepeatSpeed(280, 75);
  rackScrollRightBtn.onClick = [this] {
    scrollRackBy(juce::jmax(160, preferredExpandedWidth * 2));
  };
  addChildComponent(rackScrollRightBtn);

  for (int i = 0; i < engine.getNumSlots(); ++i) {
    auto *slot = engine.getSlot(i);
    auto *comp = new RackSlotComponent(*slot, i, boutiqueLookAndFeel);

    comp->getSlotName = [this](int idx) {
      if (auto *s = engine.getSlot(idx))
        return s->getName();
      return juce::String();
    };

    comp->onRename = [this]() {
      saveButtonMappings();
      for (auto *c : rackSlotComponents) {
        c->updateOutputSelector();
      }
    };

    // Populate Input Selector
    auto &selector = comp->getInputSelector();
    selector.clear();
    for (const auto &item : inputItems) {
      selector.addItem(item.first, item.second);
    }
    const int hwIdx = slot->getInputChannelIndex();
    const int initId = (hwIdx < 0) ? 1 : (slot->isInputStereo() ? (1002 + hwIdx) : (2 + hwIdx));
    selector.setSelectedId(initId, juce::dontSendNotification);

    // Specialized modes
    bool isMonitorIn = (i == 0); // First slot is Monitor In
    bool isAccordion = (slot->getName() == "Accordion");
    comp->setSpecialModes(isMonitorIn, isAccordion, false);

    auto wireB3Ext = [this, i, slot](int chIdx) {
      if (b3Overlay == nullptr || slot == nullptr)
        return;
      juce::Component::SafePointer<MainComponent> safeThis(this);
      b3Overlay->onPickExtPlugin = [safeThis, i, chIdx, slot](
                                       int extSlot,
                                       const juce::Rectangle<int> &anchor) {
        if (safeThis == nullptr)
          return;
        juce::PopupMenu menu;
        menu.addSectionHeader(extSlot == 0
                                  ? "External Sat / Comp VST3 (Pre-Leslie)"
                                  : "External Leslie / Rotary VST3");
        if (safeThis->engine.getNumAvailablePlugins() == 0) {
          menu.addItem(-3, "Scan for VST3 Plugins...");
        } else {
          const juce::String curPath =
              slot->getB3Organ(chIdx).getExtPluginPath(extSlot);
          for (int p = 0; p < safeThis->engine.getNumAvailablePlugins(); ++p) {
            const bool isCur =
                curPath.isNotEmpty() &&
                curPath == safeThis->engine.getAvailablePluginPath(p);
            menu.addItem(p + 1, safeThis->engine.getAvailablePluginName(p),
                         true, isCur);
          }
        }
        menu.addSeparator();
        menu.addItem(-1, "(None - Use Built-In)");
        menu.showMenuAsync(
            juce::PopupMenu::Options().withTargetScreenArea(anchor),
            [safeThis, i, chIdx, extSlot, slot](int result) {
              if (safeThis == nullptr || result == 0)
                return;
              if (result == -3) {
                if (safeThis->scanButton.onClick)
                  safeThis->scanButton.onClick();
                return;
              }
              if (auto *oldInst =
                      slot->getB3Organ(chIdx).getExtPluginInstance(extSlot)) {
                safeThis->closePluginWindowForInstance(oldInst);
              }
              if (result > 0) {
                safeThis->loadingOverlay.reset(new LoadingOverlay());
                safeThis->addAndMakeVisible(safeThis->loadingOverlay.get());
                safeThis->loadingOverlay->setBounds(safeThis->getLocalBounds());
              }
              safeThis->engine.loadPluginIntoB3ExtSlot(
                  i, chIdx, extSlot, result > 0 ? (result - 1) : -1,
                  [safeThis](bool ok, const juce::String &err) {
                    if (safeThis == nullptr)
                      return;
                    safeThis->loadingOverlay.reset();
                    if (!ok) {
                      juce::AlertWindow::showMessageBoxAsync(
                          juce::MessageBoxIconType::WarningIcon,
                          "Doo-B External VST3 Load Failed", err);
                    } else if (safeThis->b3Overlay != nullptr) {
                      safeThis->b3Overlay->refreshExtPluginLabels();
                    }
                  });
            });
      };

      b3Overlay->onOpenExtEditor = [safeThis, chIdx, slot](int extSlot) {
        if (safeThis == nullptr)
          return;
        if (auto *pi = slot->getB3Organ(chIdx).getExtPluginInstance(extSlot)) {
          safeThis->openExternalPluginEditor(
              pi, (extSlot == 0 ? "Doo-B Sat: " : "Doo-B Leslie: ") + pi->getName());
        }
      };
    };

    // Plugin selection menu callback
    comp->onShowPluginMenu = [this, i, slot, comp,
                              isMonitorIn, wireB3Ext](int chainIndex) {
      juce::PopupMenu menu;
      menu.addSectionHeader("Select Plugin for Chain " +
                            juce::String(chainIndex + 1));
      if (!isMonitorIn) {
        menu.addItem(-4, "Hairspray Polysynth (Built-in)", true,
                     slot != nullptr && slot->isChainSlotSynth(chainIndex));
        menu.addItem(-5, "Poloshirt FM (Built-in)", true,
                     slot != nullptr && slot->isChainSlotFm(chainIndex));
        menu.addItem(-6, "Doo-B Organ (Built-In)", true,
                     slot != nullptr && slot->isChainSlotB3(chainIndex));
        menu.addItem(-7, "HotelBar E-Piano (Built-in)", true,
                     slot != nullptr && slot->isChainSlotEp(chainIndex));
        menu.addItem(-8, "Pedalboard FX Chain (Built-in)", true,
                     slot != nullptr && slot->isChainSlotPedalboard(chainIndex));
        menu.addSeparator();
      }
      if (engine.getNumAvailablePlugins() == 0) {
        menu.addItem(-3, "Scan for VST3 Plugins...");
      } else {
        for (int p = 0; p < engine.getNumAvailablePlugins(); ++p)
          menu.addItem(p + 1, engine.getAvailablePluginName(p));
      }
      menu.addSeparator();
      menu.addItem(-2, "Send MIDI OUT...",
                   slot != nullptr && !slot->isChainSlotMidiOut(chainIndex));
      menu.addItem(-1, "(No Plugin)");

      juce::Component::SafePointer<MainComponent> safeThis(this);
      juce::Component::SafePointer<RackSlotComponent> safeComp(comp);
      menu.showMenuAsync(
          juce::PopupMenu::Options(),
          [safeThis, i, slot, safeComp, chainIndex, wireB3Ext](int result) {
            if (safeThis == nullptr)
              return;
            auto dismissBuiltinOverlays = [&]() {
              safeThis->synthOverlay.reset();
              safeThis->fmOverlay.reset();
              safeThis->b3Overlay.reset();
              safeThis->epOverlay.reset();
              safeThis->pedalboardOverlay.reset();
            };
            if (result == -4) {
              if (slot != nullptr) {
                dismissBuiltinOverlays();
                if (auto *oldInstance = slot->getPluginInstance(chainIndex))
                  safeThis->closePluginWindowForInstance(oldInstance);
                safeThis->engine.clearSlotChainMidiOut(i, chainIndex);
                slot->setChainSlotSynth(chainIndex, true);
                if (safeComp != nullptr) {
                  if (safeComp->getIsCollapsed()) {
                    safeComp->setCollapsed(false);
                    safeThis->resized();
                  }
                  safeComp->repaint();
                }
                safeThis->synthOverlay.reset(new FanfareSynthComponent(
                    *slot,
                    [safeThis] {
                      if (safeThis != nullptr) {
                        safeThis->synthOverlay.reset();
                        safeThis->resized();
                      }
                    },
                    chainIndex));
                safeThis->addAndMakeVisible(safeThis->synthOverlay.get());
                safeThis->synthOverlay->updateForHostBounds(
                    safeThis->getLocalBounds());
              }
              return;
            }
            if (result == -5) {
              if (slot != nullptr) {
                dismissBuiltinOverlays();
                if (auto *oldInstance = slot->getPluginInstance(chainIndex))
                  safeThis->closePluginWindowForInstance(oldInstance);
                safeThis->engine.clearSlotChainMidiOut(i, chainIndex);
                slot->setChainSlotFm(chainIndex, true);
                if (safeComp != nullptr) {
                  if (safeComp->getIsCollapsed()) {
                    safeComp->setCollapsed(false);
                    safeThis->resized();
                  }
                  safeComp->repaint();
                }
                safeThis->fmOverlay.reset(new FmSynthComponent(
                    *slot,
                    [safeThis] {
                      if (safeThis != nullptr) {
                        safeThis->fmOverlay.reset();
                        safeThis->resized();
                      }
                    },
                    chainIndex));
                safeThis->addAndMakeVisible(safeThis->fmOverlay.get());
                safeThis->fmOverlay->updateForHostBounds(
                    safeThis->getLocalBounds());
              }
              return;
            }
            if (result == -6) {
              if (slot != nullptr) {
                dismissBuiltinOverlays();
                if (auto *oldInstance = slot->getPluginInstance(chainIndex))
                  safeThis->closePluginWindowForInstance(oldInstance);
                safeThis->engine.clearSlotChainMidiOut(i, chainIndex);
                slot->setChainSlotB3(chainIndex, true);
                if (safeComp != nullptr) {
                  if (safeComp->getIsCollapsed()) {
                    safeComp->setCollapsed(false);
                    safeThis->resized();
                  }
                  safeComp->repaint();
                }
                safeThis->b3Overlay.reset(new B3OrganComponent(
                    *slot,
                    [safeThis] {
                      if (safeThis != nullptr) {
                        safeThis->b3Overlay.reset();
                        safeThis->resized();
                      }
                    },
                    chainIndex));
                safeThis->b3Overlay->onOpenNoteRange = [safeThis, slot, safeComp] {
                  if (safeThis == nullptr)
                    return;
                  auto *nrComp = new NoteRangeComponent(*slot);
                  nrComp->setSize(860, 358);
                  safeThis->setActiveMidiNoteLearner(nrComp);
                  auto targetArea = safeThis->b3Overlay != nullptr
                                        ? safeThis->b3Overlay->getMidiButtonScreenBounds()
                                        : (safeComp != nullptr ? safeComp->getScreenBounds()
                                                               : safeThis->getScreenBounds());
                  auto &box = juce::CallOutBox::launchAsynchronously(
                      std::unique_ptr<juce::Component>(nrComp), targetArea,
                      safeThis.getComponent());
                  box.setDismissalMouseClicksAreAlwaysConsumed(true);
                };
                safeThis->b3Overlay->onOpenCCDialog = [safeThis, slot, safeComp] {
                  if (safeThis == nullptr)
                    return;
                  auto *ccComp = new CCMappingComponent(*slot, 0);
                  ccComp->setSize(660, 510);
                  auto targetArea = safeThis->b3Overlay != nullptr
                                        ? safeThis->b3Overlay->getMidiButtonScreenBounds()
                                        : (safeComp != nullptr ? safeComp->getScreenBounds()
                                                               : safeThis->getScreenBounds());
                  auto &box = juce::CallOutBox::launchAsynchronously(
                      std::unique_ptr<juce::Component>(ccComp), targetArea,
                      safeThis.getComponent());
                  box.setDismissalMouseClicksAreAlwaysConsumed(true);
                };
                if (safeComp != nullptr)
                  safeThis->b3Overlay->onOpenMidiEffects = safeComp->onShowArpeggiator;
                wireB3Ext(chainIndex);
                safeThis->addAndMakeVisible(safeThis->b3Overlay.get());
                safeThis->b3Overlay->updateForHostBounds(
                    safeThis->getLocalBounds());
              }
              return;
            }
            if (result == -7) {
              if (slot != nullptr) {
                dismissBuiltinOverlays();
                if (auto *oldInstance = slot->getPluginInstance(chainIndex))
                  safeThis->closePluginWindowForInstance(oldInstance);
                safeThis->engine.clearSlotChainMidiOut(i, chainIndex);
                slot->setChainSlotEp(chainIndex, true);
                if (safeComp != nullptr) {
                  if (safeComp->getIsCollapsed()) {
                    safeComp->setCollapsed(false);
                    safeThis->resized();
                  }
                  safeComp->repaint();
                }
                safeThis->epOverlay.reset(new EpPianoComponent(
                    *slot,
                    [safeThis] {
                      if (safeThis != nullptr) {
                        safeThis->epOverlay.reset();
                        safeThis->resized();
                      }
                    },
                    chainIndex));
                safeThis->addAndMakeVisible(safeThis->epOverlay.get());
                safeThis->epOverlay->updateForHostBounds(
                    safeThis->getLocalBounds());
              }
              return;
            }
            if (result == -8) {
              if (slot != nullptr) {
                dismissBuiltinOverlays();
                if (auto *oldInstance = slot->getPluginInstance(chainIndex))
                  safeThis->closePluginWindowForInstance(oldInstance);
                safeThis->engine.clearSlotChainMidiOut(i, chainIndex);
                slot->setChainSlotPedalboard(chainIndex, true);
                if (safeComp != nullptr) {
                  if (safeComp->getIsCollapsed()) {
                    safeComp->setCollapsed(false);
                    safeThis->resized();
                  }
                  safeComp->repaint();
                }
                safeThis->openPedalboardOverlay(i, chainIndex);
              }
              return;
            }
            if (result == -3) {
              if (safeThis->scanButton.onClick)
                safeThis->scanButton.onClick();
              return;
            }
            if (result == -2) {
              dismissBuiltinOverlays();
              safeThis->showSlotMidiOutDialog(i, chainIndex);
              return;
            }
            if (result > 0 || result == -1) {
              dismissBuiltinOverlays();
              if (slot != nullptr) {
                if (auto *oldInstance = slot->getPluginInstance(chainIndex)) {
                  safeThis->closePluginWindowForInstance(oldInstance);
                }
              }
            }
            if (result > 0) {
              safeThis->loadingOverlay.reset(new LoadingOverlay());
              safeThis->addAndMakeVisible(safeThis->loadingOverlay.get());
              safeThis->loadingOverlay->setBounds(safeThis->getLocalBounds());

              safeThis->engine.loadPluginIntoSlot(
                  i, chainIndex, result - 1,
                  [safeThis, safeComp](bool success, const juce::String &err) {
                    if (safeThis == nullptr)
                      return;
                    safeThis->loadingOverlay.reset();
                    if (!success)
                      juce::AlertWindow::showMessageBoxAsync(
                          juce::MessageBoxIconType::WarningIcon,
                          "Plugin Load Failed", err);
                    else if (safeComp != nullptr) {
                      if (safeComp->getIsCollapsed()) {
                        safeComp->setCollapsed(false);
                        safeThis->resized();
                      }
                      safeComp->repaint();
                    }
                  });
            } else if (result == -1 && slot != nullptr) {
              safeThis->engine.clearSlotChainMidiOut(i, chainIndex);
              slot->clearChainSlotSynth(chainIndex);
              slot->clearChainSlotFm(chainIndex);
              slot->clearChainSlotB3(chainIndex);
              slot->clearChainSlotEp(chainIndex);
              slot->clearChainSlotPedalboard(chainIndex);
              std::vector<std::unique_ptr<juce::AudioPluginInstance>> displaced;
              {
                juce::ScopedLock sl(safeThis->engine.getCallbackLock());
                slot->setPluginInChain(chainIndex, nullptr, &displaced);
              }
              for (auto &oldPlug : displaced) {
                if (oldPlug) {
                  if (safeThis->engine.onBeforePluginDestroyed)
                    safeThis->engine.onBeforePluginDestroyed(oldPlug.get());
                  FanfareLog::safeExecutePluginCall([&]() {
                    oldPlug->releaseResources();
                    oldPlug.reset();
                  }, "unloaded plugin releaseResources/reset");
                }
              }
              if (safeComp != nullptr)
                safeComp->repaint();
            }
          });
    };

    // MIDI OUT destination editor (reuses the slot's chain config + dialog)
    comp->onEditMidiOut = [this, i](int chainIndex) {
      showSlotMidiOutDialog(i, chainIndex);
    };

    // Editor open callback
    comp->onOpenEditor = [this, i, slot, comp, wireB3Ext](int chainIndex) {
      if (slot != nullptr && slot->isChainSlotSynth(chainIndex)) {
        synthOverlay.reset(new FanfareSynthComponent(
            *slot,
            [this] {
              synthOverlay.reset();
              resized();
            },
            chainIndex));
        addAndMakeVisible(synthOverlay.get());
        synthOverlay->updateForHostBounds(getLocalBounds());
        return;
      }
      if (slot != nullptr && slot->isChainSlotFm(chainIndex)) {
        fmOverlay.reset(new FmSynthComponent(
            *slot,
            [this] {
              fmOverlay.reset();
              resized();
            },
            chainIndex));
        addAndMakeVisible(fmOverlay.get());
        fmOverlay->updateForHostBounds(getLocalBounds());
        return;
      }
      if (slot != nullptr && slot->isChainSlotB3(chainIndex)) {
        b3Overlay.reset(new B3OrganComponent(
            *slot,
            [this] {
              b3Overlay.reset();
              resized();
            },
            chainIndex));
        b3Overlay->onOpenNoteRange = [this, slot, comp] {
          auto *nrComp = new NoteRangeComponent(*slot);
          nrComp->setSize(860, 358);
          setActiveMidiNoteLearner(nrComp);
          auto targetArea = b3Overlay != nullptr
                                ? b3Overlay->getMidiButtonScreenBounds()
                                : comp->getScreenBounds();
          auto &box = juce::CallOutBox::launchAsynchronously(
              std::unique_ptr<juce::Component>(nrComp), targetArea, this);
          box.setDismissalMouseClicksAreAlwaysConsumed(true);
        };
        b3Overlay->onOpenCCDialog = [this, slot, comp] {
          auto *ccComp = new CCMappingComponent(*slot, 0);
          ccComp->setSize(660, 510);
          auto targetArea = b3Overlay != nullptr
                                ? b3Overlay->getMidiButtonScreenBounds()
                                : comp->getScreenBounds();
          auto &box = juce::CallOutBox::launchAsynchronously(
              std::unique_ptr<juce::Component>(ccComp), targetArea, this);
          box.setDismissalMouseClicksAreAlwaysConsumed(true);
        };
        b3Overlay->onOpenMidiEffects = comp->onShowArpeggiator;
        wireB3Ext(chainIndex);
        addAndMakeVisible(b3Overlay.get());
        b3Overlay->updateForHostBounds(getLocalBounds());
        return;
      }
      if (slot != nullptr && slot->isChainSlotEp(chainIndex)) {
        epOverlay.reset(new EpPianoComponent(
            *slot,
            [this] {
              epOverlay.reset();
              resized();
            },
            chainIndex));
        addAndMakeVisible(epOverlay.get());
        epOverlay->updateForHostBounds(getLocalBounds());
        return;
      }
      if (slot != nullptr && slot->isChainSlotPedalboard(chainIndex)) {
        openPedalboardOverlay(i, chainIndex);
        return;
      }
      auto *plugin = slot->getPluginInstance(chainIndex);
      if (!plugin || !plugin->hasEditor())
        return;
      for (auto *w : activePluginWindows) {
        if (auto *pw = dynamic_cast<PluginWindow *>(w)) {
          if (pw->pluginInstance == plugin) {
            pw->toFront(true);
            return;
          }
        }
      }
      showLoadingOverlay("OPENING EDITOR",
                         "Creating editor... (heavy plugins may take a while)");
      juce::Component::SafePointer<MainComponent> safeThis(this);
      juce::MessageManager::callAsync([safeThis, slot, chainIndex]() {
        if (safeThis == nullptr)
          return;
        auto *plugin = slot->getPluginInstance(chainIndex);
        if (!plugin) {
          safeThis->hideLoadingOverlay();
          return;
        }
        for (auto *existing : safeThis->activePluginWindows) {
          if (auto *pw = dynamic_cast<PluginWindow *>(existing)) {
            if (pw->pluginInstance == plugin) {
              safeThis->hideLoadingOverlay();
              pw->toFront(true);
              return;
            }
          }
        }
        juce::AudioProcessorEditor *editor = nullptr;
        bool ok = FanfareLog::safeExecutePluginCall(
            [&]() { editor = plugin->createEditor(); },
            "createEditor (" + plugin->getName() + ")");
        if (safeThis == nullptr)
          return;
        safeThis->hideLoadingOverlay();
        if (ok && editor != nullptr) {
          auto *w =
              new PluginWindow(slot->getPluginName(chainIndex), editor, plugin);
          juce::Component::SafePointer<PluginWindow> safeW(w);
          w->onWindowClosed = [safeThis, safeW] {
            if (safeThis != nullptr && safeW != nullptr &&
                safeThis->activePluginWindows.contains(safeW.getComponent())) {
              auto *rawW = safeW.getComponent();
              safeThis->activePluginWindows.removeObject(rawW, false);
              safeThis->openPluginWindowCount.store(
                  safeThis->activePluginWindows.size(),
                  std::memory_order_release);
              rawW->destroyEditorNow();
              juce::MessageManager::callAsync([safeW]() {
                if (safeW != nullptr)
                  delete safeW.getComponent();
              });
            } else if (safeW != nullptr) {
              safeW->destroyEditorNow();
              juce::MessageManager::callAsync([safeW]() {
                if (safeW != nullptr)
                  delete safeW.getComponent();
              });
            }
          };
          safeThis->activePluginWindows.add(w);
          safeThis->openPluginWindowCount.store(
              safeThis->activePluginWindows.size(), std::memory_order_release);
          void *nativeHandle =
              w->getPeer() ? w->getPeer()->getNativeHandle() : nullptr;
          w->onBeforeDestroyEditor = [safeThis, nativeHandle](
                                         juce::Component *editorComp,
                                         void *closingHandle) {
            if (safeThis != nullptr && safeThis->webServer != nullptr) {
              safeThis->webServer->unregisterPluginMirrorSource(
                  editorComp, closingHandle != nullptr ? closingHandle : nativeHandle);
            }
          };
          if (safeThis->webServer != nullptr)
            safeThis->webServer->registerPluginMirrorSource(
                editor, nativeHandle, slot->getPluginName(chainIndex));
        } else if (!ok) {
          juce::AlertWindow::showMessageBoxAsync(
              juce::MessageBoxIconType::WarningIcon, "Editor Error",
              "Plugin editor could not be created safely.");
        }
      });
    };

    // Customize Channel / Channel Strip Callback
    comp->onShowChannelStrip = [this, i, slot] {
      // Create overlay
      channelStripOverlay.reset(new ChannelStripComponent(*slot, [this] {
        // Close callback
        channelStripOverlay.reset();
        resized(); // Re-layout to remove gap
      }));
      addAndMakeVisible(channelStripOverlay.get());
      channelStripOverlay->centreWithSize(juce::jmin(getWidth() - 28, 980),
                                          juce::jmin(getHeight() - 28, 520));
    };

    // Arpeggiator Dialog
    comp->onShowArpeggiator = [this, i, slot] {
      juce::StringArray slotNames;
      for (int s = 0; s < engine.getNumSlots(); ++s)
        slotNames.add(engine.getSlot(s)->getName());
      midiEffectsOverlay.reset(new MidiEffectsComponent(
          slot->getArpeggiator(), slot->getHarmonizer(), slotNames, i, *slot,
          [this] {
            midiEffectsOverlay.reset();
            resized();
          }));
      addAndMakeVisible(midiEffectsOverlay.get());
      midiEffectsOverlay->centreWithSize(juce::jmin(getWidth() - 28, 620),
                                         juce::jmin(getHeight() - 28, 410));
    };

    // Sampler Dialog
    comp->onShowSampler = [this, slot] {
      samplerOverlay.reset(new SamplerComponent(*slot, [this] {
        samplerOverlayOpen.store(false, std::memory_order_release);
        samplerOverlay.reset();
        resized();
      }));
      samplerOverlayOpen.store(true, std::memory_order_release);
      addAndMakeVisible(samplerOverlay.get());
      samplerOverlay->centreWithSize(juce::jmin(getWidth() - 28, 720),
                                     juce::jmin(getHeight() - 28, 600));
    };

    // MP3 Player Dialog
    comp->onShowMp3Player = [this, slot] {
      mp3Overlay.reset(new Mp3PlayerComponent(slot->getMp3Player(), [this] {
        mp3Overlay.reset();
        resized();
      }));
      addAndMakeVisible(mp3Overlay.get());
      mp3Overlay->centreWithSize(juce::jmin(getWidth() - 28, 780),
                                 juce::jmin(getHeight() - 28, 580));
    };

    // Fanfare Synth Dialog (native instrument — opens active synth slot or
    // binds the first free chain slot so SYN-106 shows up in SLOT 1..3)
    comp->onShowSynth = [this, slot, comp] {
      int targetChain = slot->getFirstSynthChainSlot();
      if (targetChain < 0) {
        for (int c = 0; c < 3; ++c) {
          if (slot->isChainSlotFm(c) && comp->onShowFm) {
            comp->onShowFm();
            return;
          }
          if (slot->isChainSlotB3(c) && comp->onShowB3) {
            comp->onShowB3();
            return;
          }
          if (slot->isChainSlotEp(c) && comp->onShowEp) {
            comp->onShowEp();
            return;
          }
        }
        targetChain = 0;
        for (int c = 0; c < 3; ++c) {
          if (!slot->getPluginInstance(c) && !slot->isChainSlotMidiOut(c) &&
              !slot->isChainSlotSynth(c) && !slot->isChainSlotFm(c) &&
              !slot->isChainSlotB3(c) && !slot->isChainSlotEp(c)) {
            targetChain = c;
            break;
          }
        }
        if (auto *oldInstance = slot->getPluginInstance(targetChain))
          closePluginWindowForInstance(oldInstance);
        slot->setChainSlotSynth(targetChain, true);
        if (comp->getIsCollapsed()) {
          comp->setCollapsed(false);
          resized();
        }
        comp->repaint();
      } else if (!slot->isChainSlotSynth(targetChain) &&
                 !slot->getPluginInstance(targetChain) &&
                 !slot->isChainSlotMidiOut(targetChain)) {
        slot->setChainSlotSynth(targetChain, true);
        comp->repaint();
      }
      synthOverlay.reset(new FanfareSynthComponent(
          *slot,
          [this] {
            synthOverlay.reset();
            resized();
          },
          targetChain));

      synthOverlay->onOpenNoteRange = [this, slot, comp] {
        auto *nrComp = new NoteRangeComponent(*slot);
        nrComp->setSize(860, 358);
        setActiveMidiNoteLearner(nrComp);
        auto targetArea = synthOverlay != nullptr
                              ? synthOverlay->getMidiButtonScreenBounds()
                              : comp->getScreenBounds();
        auto &box = juce::CallOutBox::launchAsynchronously(
            std::unique_ptr<juce::Component>(nrComp), targetArea, this);
        box.setDismissalMouseClicksAreAlwaysConsumed(true);
      };

      synthOverlay->onOpenCCDialog = [this, slot, comp] {
        auto *ccComp = new CCMappingComponent(*slot, 0);
        ccComp->setSize(660, 510);
        auto targetArea = synthOverlay != nullptr
                              ? synthOverlay->getMidiButtonScreenBounds()
                              : comp->getScreenBounds();
        auto &box = juce::CallOutBox::launchAsynchronously(
            std::unique_ptr<juce::Component>(ccComp), targetArea, this);
        box.setDismissalMouseClicksAreAlwaysConsumed(true);
      };

      synthOverlay->onOpenMidiEffects = comp->onShowArpeggiator;

      addAndMakeVisible(synthOverlay.get());
      synthOverlay->updateForHostBounds(getLocalBounds());
    };

    // CoplanDX Dialog (native instrument — opens active FM slot or binds the
    // first free chain slot so CoplanDX shows up in SLOT 1..3)
    comp->onShowFm = [this, slot, comp] {
      int targetChain = -1;
      for (int c = 0; c < 3; ++c)
        if (slot->isChainSlotFm(c)) {
          targetChain = c;
          break;
        }
      if (targetChain < 0) {
        targetChain = 0;
        for (int c = 0; c < 3; ++c) {
          if (!slot->getPluginInstance(c) && !slot->isChainSlotMidiOut(c) &&
              !slot->isChainSlotSynth(c) && !slot->isChainSlotFm(c) &&
              !slot->isChainSlotB3(c) && !slot->isChainSlotEp(c)) {
            targetChain = c;
            break;
          }
        }
        if (auto *oldInstance = slot->getPluginInstance(targetChain))
          closePluginWindowForInstance(oldInstance);
        slot->setChainSlotFm(targetChain, true);
        if (comp->getIsCollapsed()) {
          comp->setCollapsed(false);
          resized();
        }
        comp->repaint();
      }
      fmOverlay.reset(new FmSynthComponent(
          *slot,
          [this] {
            fmOverlay.reset();
            resized();
          },
          targetChain));

      fmOverlay->onOpenNoteRange = [this, slot, comp] {
        auto *nrComp = new NoteRangeComponent(*slot);
        nrComp->setSize(860, 358);
        setActiveMidiNoteLearner(nrComp);
        auto targetArea = fmOverlay != nullptr
                              ? fmOverlay->getMidiButtonScreenBounds()
                              : comp->getScreenBounds();
        auto &box = juce::CallOutBox::launchAsynchronously(
            std::unique_ptr<juce::Component>(nrComp), targetArea, this);
        box.setDismissalMouseClicksAreAlwaysConsumed(true);
      };

      fmOverlay->onOpenCCDialog = [this, slot, comp] {
        auto *ccComp = new CCMappingComponent(*slot, 0);
        ccComp->setSize(660, 510);
        auto targetArea = fmOverlay != nullptr
                              ? fmOverlay->getMidiButtonScreenBounds()
                              : comp->getScreenBounds();
        auto &box = juce::CallOutBox::launchAsynchronously(
            std::unique_ptr<juce::Component>(ccComp), targetArea, this);
        box.setDismissalMouseClicksAreAlwaysConsumed(true);
      };

      fmOverlay->onOpenMidiEffects = comp->onShowArpeggiator;

      addAndMakeVisible(fmOverlay.get());
      fmOverlay->updateForHostBounds(getLocalBounds());
    };

    // Fanfare B3 Organ Dialog (native instrument — opens active B3 slot or binds
    // the first free chain slot so B3 shows up in SLOT 1..3)
    comp->onShowB3 = [this, slot, comp, wireB3Ext] {
      int targetChain = -1;
      for (int c = 0; c < 3; ++c)
        if (slot->isChainSlotB3(c)) {
          targetChain = c;
          break;
        }
      if (targetChain < 0) {
        targetChain = 0;
        for (int c = 0; c < 3; ++c) {
          if (!slot->getPluginInstance(c) && !slot->isChainSlotMidiOut(c) &&
              !slot->isChainSlotSynth(c) && !slot->isChainSlotFm(c) &&
              !slot->isChainSlotB3(c) && !slot->isChainSlotEp(c)) {
            targetChain = c;
            break;
          }
        }
        if (auto *oldInstance = slot->getPluginInstance(targetChain))
          closePluginWindowForInstance(oldInstance);
        slot->setChainSlotB3(targetChain, true);
        if (comp->getIsCollapsed()) {
          comp->setCollapsed(false);
          resized();
        }
        comp->repaint();
      }
      b3Overlay.reset(new B3OrganComponent(
          *slot,
          [this] {
            b3Overlay.reset();
            resized();
          },
          targetChain));

      b3Overlay->onOpenNoteRange = [this, slot, comp] {
        auto *nrComp = new NoteRangeComponent(*slot);
        nrComp->setSize(860, 358);
        setActiveMidiNoteLearner(nrComp);
        auto targetArea = b3Overlay != nullptr
                              ? b3Overlay->getMidiButtonScreenBounds()
                              : comp->getScreenBounds();
        auto &box = juce::CallOutBox::launchAsynchronously(
            std::unique_ptr<juce::Component>(nrComp), targetArea, this);
        box.setDismissalMouseClicksAreAlwaysConsumed(true);
      };

      b3Overlay->onOpenCCDialog = [this, slot, comp] {
        auto *ccComp = new CCMappingComponent(*slot, 0);
        ccComp->setSize(660, 510);
        auto targetArea = b3Overlay != nullptr
                              ? b3Overlay->getMidiButtonScreenBounds()
                              : comp->getScreenBounds();
        auto &box = juce::CallOutBox::launchAsynchronously(
            std::unique_ptr<juce::Component>(ccComp), targetArea, this);
        box.setDismissalMouseClicksAreAlwaysConsumed(true);
      };

      b3Overlay->onOpenMidiEffects = comp->onShowArpeggiator;

      wireB3Ext(targetChain);
      addAndMakeVisible(b3Overlay.get());
      b3Overlay->updateForHostBounds(getLocalBounds());
    };

    // HotelBar E-Piano Dialog (native instrument — opens active EP slot or binds
    // the first free chain slot so HotelBar shows up in SLOT 1..3)
    comp->onShowEp = [this, slot, comp] {
      int targetChain = -1;
      for (int c = 0; c < 3; ++c)
        if (slot->isChainSlotEp(c)) {
          targetChain = c;
          break;
        }
      if (targetChain < 0) {
        targetChain = 0;
        for (int c = 0; c < 3; ++c) {
          if (!slot->getPluginInstance(c) && !slot->isChainSlotMidiOut(c) &&
              !slot->isChainSlotSynth(c) && !slot->isChainSlotFm(c) &&
              !slot->isChainSlotB3(c) && !slot->isChainSlotEp(c)) {
            targetChain = c;
            break;
          }
        }
        if (auto *oldInstance = slot->getPluginInstance(targetChain))
          closePluginWindowForInstance(oldInstance);
        slot->setChainSlotEp(targetChain, true);
        if (comp->getIsCollapsed()) {
          comp->setCollapsed(false);
          resized();
        }
        comp->repaint();
      }
      epOverlay.reset(new EpPianoComponent(
          *slot,
          [this] {
            epOverlay.reset();
            resized();
          },
          targetChain));
      addAndMakeVisible(epOverlay.get());
      epOverlay->updateForHostBounds(getLocalBounds());
    };

    // Note Range Dialog (CallOutBox)
    comp->onShowNoteRangeDialog = [this, slot, comp] {
      auto *nrComp = new NoteRangeComponent(*slot);
      nrComp->setSize(860, 358);
      setActiveMidiNoteLearner(nrComp);
      auto &box = juce::CallOutBox::launchAsynchronously(
          std::unique_ptr<juce::Component>(nrComp),
          getLocalArea(comp, comp->getNoteRangeButtonBounds()), this);
      box.setDismissalMouseClicksAreAlwaysConsumed(true);
    };

    // MIDI CC Dialog Callback (Advanced UI with Learn). autoArmLearn:
    // 0 = none, 1 = FOH fader, 2 = IEM fader, 3 = mute toggle (long-press).
    comp->onShowCCDialog = [this, slot, comp](int autoArmLearn) {
      auto *ccComp = new CCMappingComponent(*slot, autoArmLearn);
      ccComp->setSize(660, 510);
      auto &box = juce::CallOutBox::launchAsynchronously(
          std::unique_ptr<juce::Component>(ccComp),
          getLocalArea(comp, comp->getNoteRangeButtonBounds()), this);
      box.setDismissalMouseClicksAreAlwaysConsumed(true);
    };

    // Save Strip to File
    comp->onSaveStrip = [this, i] {
      fileChooser = std::make_unique<juce::FileChooser>(
          "Save Strip As...",
          FanfareConstants::getAppDirectory().getChildFile("strips"),
          "*.orstrip");
      juce::Component::SafePointer<MainComponent> safeThis(this);
      fileChooser->launchAsync(juce::FileBrowserComponent::saveMode |
                                   juce::FileBrowserComponent::canSelectFiles,
                               [safeThis, i](const juce::FileChooser &fc) {
                                 if (safeThis == nullptr)
                                   return;
                                 auto file = fc.getResult();
                                 if (file == juce::File{})
                                   return;
                                 file.getParentDirectory().createDirectory();
                                 safeThis->engine.saveStripToFile(i, file);
                               });
    };

    // Save Multi-Strip Preset (.orstrip with multiple linked strips)
    comp->onSaveMultiStrip = [this, i, comp] {
      struct MultiStripPickerComp : public juce::Component {
        struct Row { int idx; std::unique_ptr<juce::ToggleButton> btn; };
        std::vector<Row> rows;
        juce::Label titleLbl;
        juce::TextButton saveBtn{"SAVE MULTI..."};
        juce::TextButton cancelBtn{"CANCEL"};
        std::function<void(std::vector<int>)> onConfirm;

        MultiStripPickerComp(FanfareEngine &eng, int defaultIdx,
                             std::function<void(std::vector<int>)> cb)
            : onConfirm(std::move(cb)) {
          titleLbl.setText("Select strips to bundle into a Multi-Strip preset:",
                           juce::dontSendNotification);
          titleLbl.setFont(BoutiqueLookAndFeel::uiFont(12.5f, true));
          titleLbl.setColour(juce::Label::textColourId,
                             ThemeManager::get(Theme::Role::text));
          addAndMakeVisible(titleLbl);

          for (int sIdx = 0; sIdx < eng.getNumSlots(); ++sIdx) {
            auto *s = eng.getSlot(sIdx);
            if (!s) continue;
            bool hasAnything = (sIdx == defaultIdx);
            for (int c = 0; c < 3 && !hasAnything; ++c) {
              if (s->getPluginInstance(c) != nullptr ||
                  s->isChainSlotMidiOut(c) || s->isChainSlotSynth(c) ||
                  s->isChainSlotFm(c) || s->isChainSlotB3(c) ||
                  s->isChainSlotEp(c))
                hasAnything = true;
            }
            if (!hasAnything) continue;
            auto tb = std::make_unique<juce::ToggleButton>(
                "Strip " + juce::String(sIdx + 1) + ": " + s->getName());
            tb->setToggleState(sIdx == defaultIdx, juce::dontSendNotification);
            addAndMakeVisible(*tb);
            rows.push_back({sIdx, std::move(tb)});
          }

          Fanfare::setButtonRole(saveBtn, Fanfare::ButtonRole::Primary);
          saveBtn.onClick = [this] {
            std::vector<int> chosen;
            for (const auto &r : rows)
              if (r.btn->getToggleState())
                chosen.push_back(r.idx);
            if (auto *co = findParentComponentOfClass<juce::CallOutBox>())
              co->dismiss();
            if (!chosen.empty() && onConfirm)
              onConfirm(std::move(chosen));
          };
          addAndMakeVisible(saveBtn);

          cancelBtn.onClick = [this] {
            if (auto *co = findParentComponentOfClass<juce::CallOutBox>())
              co->dismiss();
          };
          addAndMakeVisible(cancelBtn);

          const int h = juce::jlimit(160, 460, 80 + (int)rows.size() * 26);
          setSize(310, h);
        }

        void paint(juce::Graphics &g) override {
          g.fillAll(ThemeManager::get(Theme::Role::panel));
        }

        void resized() override {
          auto b = getLocalBounds().reduced(10);
          titleLbl.setBounds(b.removeFromTop(22));
          b.removeFromTop(4);
          auto footer = b.removeFromBottom(28);
          cancelBtn.setBounds(footer.removeFromRight(80).reduced(2));
          saveBtn.setBounds(footer.reduced(2));
          b.removeFromBottom(6);
          for (auto &r : rows)
            r.btn->setBounds(b.removeFromTop(24));
        }
      };

      juce::Component::SafePointer<MainComponent> safeThis(this);
      auto *picker = new MultiStripPickerComp(
          engine, i, [safeThis](std::vector<int> chosen) {
            if (safeThis == nullptr || chosen.empty())
              return;
            safeThis->fileChooser = std::make_unique<juce::FileChooser>(
                "Save Multi-Strip Preset As...",
                FanfareConstants::getAppDirectory().getChildFile("strips"),
                "*.orstrip");
            safeThis->fileChooser->launchAsync(
                juce::FileBrowserComponent::saveMode |
                    juce::FileBrowserComponent::canSelectFiles,
                [safeThis, chosen](const juce::FileChooser &fc) {
                  if (safeThis == nullptr)
                    return;
                  auto file = fc.getResult();
                  if (file == juce::File{})
                    return;
                  if (!file.hasFileExtension(".orstrip"))
                    file = file.withFileExtension(".orstrip");
                  file.getParentDirectory().createDirectory();
                  safeThis->engine.saveMultiStripToFile(chosen, file);
                  if (safeThis->libraryPanel)
                    safeThis->libraryPanel->refreshAll();
                });
          });
      auto &box = juce::CallOutBox::launchAsynchronously(
          std::unique_ptr<juce::Component>(picker),
          getLocalArea(comp, comp->getLocalBounds().removeFromBottom(30)), this);
      box.setDismissalMouseClicksAreAlwaysConsumed(true);
    };

    // Helper: load single or multi-strip .orstrip starting at strip i
    auto loadStripOrMultiAt = [this](int startIdx, const juce::File &file) {
      std::vector<Fanfare::SongSlot> preview;
      if (!Fanfare::RigSerializer::readStripsFromFile(file, preview) || preview.empty())
        return;
      const int n = (int)preview.size();
      for (int k = 0; k < n; ++k) {
        const int dst = startIdx + k;
        if (dst >= 0 && dst < engine.getNumSlots())
          closePluginWindowsForSlot(engine.getSlot(dst));
      }
      int loadedCount = 0;
      if (engine.loadStripFromFile(startIdx, file, &loadedCount)) {
        for (int k = 0; k < loadedCount; ++k) {
          const int dst = startIdx + k;
          if (dst >= 0 && dst < rackSlotComponents.size()) {
            if (rackSlotComponents[dst]->getIsCollapsed())
              rackSlotComponents[dst]->setCollapsed(false);
            rackSlotComponents[dst]->repaint();
          }
        }
        resized();
      }
    };

    // Load Strip from File
    comp->onLoadStrip = [this, i, slot, loadStripOrMultiAt] {
      juce::File selectedFile =
          libraryPanel ? libraryPanel->getSelectedPresetFile() : juce::File{};
      juce::Component::SafePointer<MainComponent> safeThis(this);
      if (selectedFile.existsAsFile()) {
        bool isSlotEmpty = true;
        for (int chainIdx = 0; chainIdx < 3; ++chainIdx) {
          if (slot->getPluginInstance(chainIdx) != nullptr ||
              slot->isChainSlotMidiOut(chainIdx) ||
              slot->isChainSlotSynth(chainIdx) ||
              slot->isChainSlotFm(chainIdx) ||
              slot->isChainSlotB3(chainIdx) ||
              slot->isChainSlotEp(chainIdx)) {
            isSlotEmpty = false;
            break;
          }
        }
        auto loadPreset = [safeThis, i, selectedFile, loadStripOrMultiAt] {
          if (safeThis == nullptr)
            return;
          loadStripOrMultiAt(i, selectedFile);
        };
        if (isSlotEmpty) {
          loadPreset();
        } else {
          juce::AlertWindow::showOkCancelBox(
              juce::MessageBoxIconType::QuestionIcon, "Overwrite Strip?",
              "This strip already has plugins loaded. Do you want to overwrite "
              "it with the selected strip?",
              "Overwrite", "Cancel", nullptr,
              juce::ModalCallbackFunction::create([loadPreset](int result) {
                if (result == 1) {
                  loadPreset();
                }
              }));
        }
      } else {
        fileChooser = std::make_unique<juce::FileChooser>(
            "Load Strip...",
            FanfareConstants::getAppDirectory().getChildFile("strips"),
            "*.orstrip");
        fileChooser->launchAsync(
            juce::FileBrowserComponent::openMode |
                juce::FileBrowserComponent::canSelectFiles,
            [safeThis, i, loadStripOrMultiAt](const juce::FileChooser &fc) {
              if (safeThis == nullptr)
                return;
              auto file = fc.getResult();
              if (file == juce::File{})
                return;
              loadStripOrMultiAt(i, file);
            });
      }
    };

    // Quick-load a specific strip file (from right-click submenu)
    comp->onLoadStripFile = [loadStripOrMultiAt, i](const juce::File &file) {
      loadStripOrMultiAt(i, file);
    };

    // Drag-and-drop strip preset from the library sidebar
    comp->onLoadPresetFile = [loadStripOrMultiAt, i](const juce::File &file) {
      loadStripOrMultiAt(i, file);
    };

    // Scene-aware collapse, horizontal scroll & resize callbacks
    comp->onCollapseChanged = [this, comp](bool collapsed) {
      resized();
      if (!collapsed)
        ensureStripVisibleInRack(comp);
    };
    comp->onHorizontalScroll = [this](int deltaPx) { scrollRackBy(deltaPx); };
    comp->onRightClickUnusedEmpty = [this, comp] {
      juce::PopupMenu m;
      m.addSectionHeader("Expand Empty Strip");
      for (int sIdx = 1; sIdx < rackSlotComponents.size(); ++sIdx) {
        auto *sc = rackSlotComponents[sIdx];
        if (sc != nullptr && sc->getIsCollapsed() && sc->isUnusedEmptyStrip()) {
          m.addItem(sIdx, "Expand Strip " + juce::String(sIdx + 1) +
                              (sc == comp ? " (Next)" : ""));
        }
      }
      m.addSeparator();
      m.addItem(1000, "Expand All Unused Strips (Disable Stage Compact)");
      juce::Component::SafePointer<MainComponent> safeThis(this);
      juce::Component::SafePointer<RackSlotComponent> safeComp(comp);
      m.showMenuAsync(juce::PopupMenu::Options(), [safeThis, safeComp](int res) {
        if (safeThis == nullptr)
          return;
        if (res >= 1 && res < safeThis->rackSlotComponents.size()) {
          auto *sc = safeThis->rackSlotComponents[res];
          if (sc != nullptr) {
            sc->setCollapsed(false);
            safeThis->resized();
            safeThis->ensureStripVisibleInRack(sc);
          }
        } else if (res == 1000) {
          safeThis->autoCollapseToggle.setToggleState(false, juce::dontSendNotification);
          for (auto *sc : safeThis->rackSlotComponents)
            sc->setCollapsed(false);
          safeThis->resized();
        }
        juce::ignoreUnused(safeComp);
      });
    };
    comp->onBypassChanged = [this](bool) {
      if (autoCollapseToggle.getToggleState())
        updateStripCollapseStates();
    };
    comp->onStartDragWidth = [this]() {
      dragBaseExpandedWidth = preferredExpandedWidth;
    };
    comp->onDragWidth = [this](int deltaX) {
      preferredExpandedWidth = juce::jlimit(
          kMinExpandedWidth, kMaxExpandedWidth, dragBaseExpandedWidth + deltaX);
      stripWidthSlider.setValue(preferredExpandedWidth,
                                juce::dontSendNotification);
      resized();
      stripWidthSavePending = true;
      stripWidthSaveTicks = 0;
    };

    comp->onFocusRequested = [this, i]() {
      setFocusedStrip((focusedStripIndex == i) ? -1 : i);
    };

    rackSlotComponents.add(comp);
    rackStripContainer.addAndMakeVisible(comp);
  }

  // Setup Aux Returns
  for (int i = 0; i < engine.getNumAuxReturns(); ++i) {
    auto *slot = engine.getAuxReturn(i);
    auto *comp = new RackSlotComponent(*slot, 100 + i, boutiqueLookAndFeel);

    comp->setSpecialModes(false, false, true);

    comp->onShowPluginMenu = [this, i, slot, comp](int chainIndex) {
      juce::PopupMenu menu;
      for (int p = 0; p < engine.getNumAvailablePlugins(); ++p)
        menu.addItem(p + 1, engine.getAvailablePluginName(p));
      menu.addSeparator();
      menu.addItem(-1, "(No Plugin)");

      juce::Component::SafePointer<MainComponent> safeThis(this);
      juce::Component::SafePointer<RackSlotComponent> safeComp(comp);
      menu.showMenuAsync(juce::PopupMenu::Options(), [safeThis, safeComp, i, slot,
                                                      chainIndex](int result) {
        if (safeThis == nullptr || safeComp == nullptr)
          return;
        if (result > 0 || result == -1) {
          if (auto *oldInstance = slot->getPluginInstance(chainIndex))
            safeThis->closePluginWindowForInstance(oldInstance);
        }
        if (result > 0) {
          safeThis->loadingOverlay.reset(new LoadingOverlay());
          safeThis->addAndMakeVisible(safeThis->loadingOverlay.get());
          safeThis->loadingOverlay->setBounds(safeThis->getLocalBounds());
          safeThis->engine.loadPluginIntoSlot(
              (100 + i), chainIndex, result - 1,
              [safeThis, safeComp](bool s, const juce::String &e) {
                juce::ignoreUnused(s, e);
                if (safeThis == nullptr)
                  return;
                safeThis->loadingOverlay.reset();
                if (safeComp != nullptr)
                  safeComp->repaint();
              });
        } else if (result == -1) {
          if (slot != nullptr) {
            std::vector<std::unique_ptr<juce::AudioPluginInstance>> displaced;
            {
              juce::ScopedLock sl(safeThis->engine.getCallbackLock());
              slot->setPluginInChain(chainIndex, nullptr, &displaced);
            }
            for (auto &oldPlug : displaced) {
              if (oldPlug) {
                if (safeThis->engine.onBeforePluginDestroyed)
                  safeThis->engine.onBeforePluginDestroyed(oldPlug.get());
                FanfareLog::safeExecutePluginCall([&]() {
                  oldPlug->releaseResources();
                  oldPlug.reset();
                }, "unloaded aux plugin releaseResources/reset");
              }
            }
          }
          if (safeComp != nullptr)
            safeComp->repaint();
        }
      });
    };

    // Editor open callback
    comp->onOpenEditor = [this, slot](int chainIndex) {
      auto *plugin = slot->getPluginInstance(chainIndex);
      if (!plugin || !plugin->hasEditor())
        return;
      for (auto *w : activePluginWindows) {
        if (auto *pw = dynamic_cast<PluginWindow *>(w)) {
          if (pw->pluginInstance == plugin) {
            pw->toFront(true);
            return;
          }
        }
      }
      showLoadingOverlay("OPENING EDITOR",
                         "Creating editor... (heavy plugins may take a while)");
      juce::Component::SafePointer<MainComponent> safeThis(this);
      juce::MessageManager::callAsync([safeThis, slot, chainIndex]() {
        if (safeThis == nullptr)
          return;
        auto *plugin = slot->getPluginInstance(chainIndex);
        if (!plugin) {
          safeThis->hideLoadingOverlay();
          return;
        }
        for (auto *existing : safeThis->activePluginWindows) {
          if (auto *pw = dynamic_cast<PluginWindow *>(existing)) {
            if (pw->pluginInstance == plugin) {
              safeThis->hideLoadingOverlay();
              pw->toFront(true);
              return;
            }
          }
        }
        juce::AudioProcessorEditor *editor = nullptr;
        bool ok = FanfareLog::safeExecutePluginCall(
            [&]() { editor = plugin->createEditor(); },
            "createEditor (" + plugin->getName() + ")");
        if (safeThis == nullptr)
          return;
        safeThis->hideLoadingOverlay();
        if (ok && editor != nullptr) {
          auto *w =
              new PluginWindow(slot->getPluginName(chainIndex), editor, plugin);
          juce::Component::SafePointer<PluginWindow> safeW(w);
          w->onWindowClosed = [safeThis, safeW] {
            if (safeThis != nullptr && safeW != nullptr &&
                safeThis->activePluginWindows.contains(safeW.getComponent())) {
              auto *rawW = safeW.getComponent();
              safeThis->activePluginWindows.removeObject(rawW, false);
              safeThis->openPluginWindowCount.store(
                  safeThis->activePluginWindows.size(),
                  std::memory_order_release);
              rawW->destroyEditorNow();
              juce::MessageManager::callAsync([safeW]() {
                if (safeW != nullptr)
                  delete safeW.getComponent();
              });
            } else if (safeW != nullptr) {
              safeW->destroyEditorNow();
              juce::MessageManager::callAsync([safeW]() {
                if (safeW != nullptr)
                  delete safeW.getComponent();
              });
            }
          };
          safeThis->activePluginWindows.add(w);
          safeThis->openPluginWindowCount.store(
              safeThis->activePluginWindows.size(), std::memory_order_release);
          void *nativeHandle =
              w->getPeer() ? w->getPeer()->getNativeHandle() : nullptr;
          w->onBeforeDestroyEditor = [safeThis, nativeHandle](
                                         juce::Component *editorComp,
                                         void *closingHandle) {
            if (safeThis != nullptr && safeThis->webServer != nullptr) {
              safeThis->webServer->unregisterPluginMirrorSource(
                  editorComp, closingHandle != nullptr ? closingHandle : nativeHandle);
            }
          };
          if (safeThis->webServer != nullptr)
            safeThis->webServer->registerPluginMirrorSource(
                editor, nativeHandle, slot->getPluginName(chainIndex));
        } else if (!ok) {
          juce::AlertWindow::showMessageBoxAsync(
              juce::MessageBoxIconType::WarningIcon, "Editor Error",
              "Plugin editor could not be created safely.");
        }
      });
    };

    // Note Range Dialog (CallOutBox)
    comp->onShowNoteRangeDialog = [this, slot, comp] {
      auto *nrComp = new NoteRangeComponent(*slot);
      nrComp->setSize(860, 358);
      setActiveMidiNoteLearner(nrComp);
      auto &box = juce::CallOutBox::launchAsynchronously(
          std::unique_ptr<juce::Component>(nrComp),
          getLocalArea(comp, comp->getNoteRangeButtonBounds()), this);
      box.setDismissalMouseClicksAreAlwaysConsumed(true);
    };

    comp->onCollapseChanged = [this](bool) { resized(); };
    comp->onHorizontalScroll = [this](int deltaPx) { scrollRackBy(deltaPx); };

    comp->setCollapsed(true);
    auxReturnComponents.add(comp);
    addAndMakeVisible(comp);
  }
}

void MainComponent::setupHeaderButtons() {
  // Scan button
  addAndMakeVisible(scanButton);
  Fanfare::setButtonRole(scanButton, Fanfare::ButtonRole::Primary);
  scanButton.onClick = [this] {
    scanButton.setButtonText("SCANNING...");
    scanButton.setEnabled(false);
    engine.scanForPlugins();
  };
  engine.onScanFinished = [this](FanfareEngine::ScanResults results) {
    scanButton.setButtonText("SCAN FOR PLUGINS");
    scanButton.setEnabled(true);
    engine.applyScanResults(results.newPlugins, results.missingPlugins);
    showScanResultsDialog(results);
  };

  // Panic button
  addAndMakeVisible(panicBtn);
  Fanfare::setButtonRole(panicBtn, Fanfare::ButtonRole::Panic);
  panicBtn.setTooltip("PANIC: Stage emergency button. Instantly silences all "
                      "stuck MIDI notes & flushes audio buffers.");
  panicBtn.onClick = [this] {
    engine.triggerPanic();
    LOG_INFO("PANIC: All notes silenced and audio buffers flushed.");
  };

  // Reset Audio button
  addAndMakeVisible(resetAudioBtn);
  Fanfare::setButtonRole(resetAudioBtn, Fanfare::ButtonRole::Danger);
  resetAudioBtn.setTooltip("Reset Audio: Re-initializes audio driver threads & "
                           "clears sample-rate locks mid-gig.");
  resetAudioBtn.onClick = [this] { resetAudioDevice(); };

  // Exit button
  addAndMakeVisible(exitBtn);
  Fanfare::setButtonRole(exitBtn, Fanfare::ButtonRole::Subtle);
  exitBtn.setTooltip("Quit Fanfare");
  exitBtn.onClick = [] { juce::JUCEApplication::quit(); };

  // Audio Settings button
  addAndMakeVisible(audioSettingsBtn);
  Fanfare::setButtonRole(audioSettingsBtn, Fanfare::ButtonRole::Primary);
  audioSettingsBtn.setTooltip("Audio & MIDI Setup: Low-latency driver "
                              "configuration, sample rates & MIDI routing.");
  audioSettingsBtn.onClick = [this] {
    auto *selector = new juce::AudioDeviceSelectorComponent(
        deviceManager, 0, FanfareConstants::kDefaultInputChannels, 0,
        FanfareConstants::kDefaultOutputChannels, true, true, true, false);
    selector->setSize(500, 400);
    activeAudioSelector = selector;
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(selector);
    options.dialogTitle = "Audio & MIDI Settings";
    options.dialogBackgroundColour = ThemeManager::get(Theme::Role::panel);
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.launchAsync();
  };

  // MIDI Monitor
  addAndMakeVisible(midiMonitorLabel);
  midiMonitorLabel.setFont(BoutiqueLookAndFeel::monoFont(11.5f, true));
  midiMonitorLabel.setJustificationType(juce::Justification::centredLeft);

  // Legacy midiMonitorToggle hidden by Studio shell; route via
  // setSidebarContext
  midiMonitorToggle.setVisible(false);
  midiMonitorToggle.onClick = [this] {
    setSidebarContext(sidebarContext == Fanfare::ToolRail::Midi
                          ? -1
                          : Fanfare::ToolRail::Midi);
  };

  // Legacy aboutBtn replaced by clickable Fanfare logo
  aboutBtn.setVisible(false);
  aboutBtn.onClick = [this] { showAboutDialog(); };

  // Settings gear button — centralizes the settings buttons into one overlay
  addAndMakeVisible(settingsGearBtn);
  auto gearImg = createGearImage(28, ThemeManager::get(Theme::Role::accent));
  settingsGearBtn.setImages(false, true, true, gearImg, 1.0f,
                            juce::Colours::transparentBlack, gearImg, 1.0f,
                            juce::Colours::white.withAlpha(0.25f), gearImg,
                            1.0f, juce::Colours::white.withAlpha(0.5f));
  settingsGearBtn.onClick = [this] { showConfigOverlay(); };
  settingsGearBtn.setTooltip("Settings");

  // The individual settings buttons are now surfaced through the gear overlay.
  // Their handlers are retained so the overlay can invoke them.
  scanButton.setVisible(false);
  audioSettingsBtn.setVisible(false);
  busRoutingBtn.setVisible(false);
  resetAudioBtn.setVisible(false);

  // Bus Routing button
  addAndMakeVisible(busRoutingBtn);
  Fanfare::setButtonRole(busRoutingBtn, Fanfare::ButtonRole::Standard);
  busRoutingBtn.onClick = [this] {
    juce::PopupMenu menu;
    menu.addSectionHeader("FOH Output Channels");
    menu.addItem(1, "Outputs 1+2", true, engine.getFohOutputOffset() == 0);
    menu.addItem(2, "Outputs 3+4", true, engine.getFohOutputOffset() == 2);
    menu.addItem(3, "Outputs 5+6", true, engine.getFohOutputOffset() == 4);
    menu.addItem(4, "Outputs 7+8", true, engine.getFohOutputOffset() == 6);
    menu.addSeparator();
    menu.addSectionHeader("IEM Output Channels");
    menu.addItem(11, "Outputs 1+2", true, engine.getIemOutputOffset() == 0);
    menu.addItem(12, "Outputs 3+4", true, engine.getIemOutputOffset() == 2);
    menu.addItem(13, "Outputs 5+6", true, engine.getIemOutputOffset() == 4);
    menu.addItem(14, "Outputs 7+8", true, engine.getIemOutputOffset() == 6);

    menu.addSeparator();
    menu.addSectionHeader("MIDI Channel (Global Default)");
    int curCh = engine.getDefaultMidiChannel();
    menu.addItem(100, "Omni (all channels)", true, curCh == 0);
    for (int ch = 1; ch <= 16; ++ch)
      menu.addItem(100 + ch, "Channel " + juce::String(ch), true, curCh == ch);

    juce::Component::SafePointer<MainComponent> safeThis(this);
    menu.showMenuAsync(juce::PopupMenu::Options(), [safeThis](int result) {
      if (safeThis == nullptr)
        return;
      if (result >= 1 && result <= 4) {
        safeThis->engine.setFohOutputOffset((result - 1) * 2);
      } else if (result >= 11 && result <= 14) {
        safeThis->engine.setIemOutputOffset((result - 11) * 2);
      } else if (result == 100) {
        safeThis->engine.setDefaultMidiChannel(0);
      } else if (result >= 101 && result <= 116) {
        safeThis->engine.setDefaultMidiChannel(result - 100);
      }
    });
  };

  // IEM-only Click / Count-In button in header
  Fanfare::BackupKeyboardMap::getInstance().load();
  addAndMakeVisible(clickBtn);
  Fanfare::setButtonRole(clickBtn, Fanfare::ButtonRole::Standard);
  clickBtn.setTooltip(
      "IEM-Only Click / Count-In (never sent to FOH). Left-click: Start/Stop | Shift-click or Tools menu: BPM & Count-In");
  clickBtn.onClick = [this] {
    if (juce::ModifierKeys::currentModifiers.isShiftDown() ||
        juce::ModifierKeys::currentModifiers.isPopupMenu()) {
      showClickPopover();
      return;
    }
    auto &clk = engine.getClickTrack();
    clk.setEnabled(!clk.isEnabled());
    const bool on = clk.isEnabled();
    clickBtn.setToggleState(on, juce::dontSendNotification);
    clickBtn.setButtonText(
        on ? ("CLK " + juce::String(juce::roundToInt(clk.getBpm()))) : "CLICK");
    Fanfare::setButtonRole(clickBtn, on ? Fanfare::ButtonRole::Iem
                                        : Fanfare::ButtonRole::Standard);
  };

  // Save/Load buttons
  addAndMakeVisible(saveBtn);
  Fanfare::setButtonRole(saveBtn, Fanfare::ButtonRole::Standard);
  saveBtn.onClick = [this] { saveCurrentSong(); };

  addAndMakeVisible(loadBtn);
  Fanfare::setButtonRole(loadBtn, Fanfare::ButtonRole::Standard);
  loadBtn.onClick = [this] {
    auto chooser = std::make_shared<juce::FileChooser>(
        "Load Song Configuration", Fanfare::RigLibrary::getSongsDirectory(),
        "*.json");

    juce::Component::SafePointer<MainComponent> safeThis(this);
    chooser->launchAsync(juce::FileBrowserComponent::openMode |
                             juce::FileBrowserComponent::canSelectFiles,
                         [safeThis, chooser](const juce::FileChooser &fc) {
                           if (safeThis == nullptr)
                             return;
                           auto file = fc.getResult();
                           if (file.existsAsFile())
                             safeThis->loadRigAsync(file);
                         });
  };

  // Gig Notepad & Stage Notes button
  addAndMakeVisible(gigNotepadBtn);
  Fanfare::setButtonRole(gigNotepadBtn, Fanfare::ButtonRole::Standard);
  gigNotepadBtn.setTooltip(
      "Open Gig Notepad & Stage Notes for Current Song (Ctrl+N)");
  gigNotepadBtn.onClick = [this] { showGigNotepadWindow(); };

  // Web Remote HUD button
  addAndMakeVisible(webRemoteBtn);
  Fanfare::setButtonRole(webRemoteBtn, Fanfare::ButtonRole::Standard);
  webRemoteBtn.setTooltip(
      "Open Web Remote HUD Settings & Tablet Connection URL");
  webRemoteBtn.onClick = [this] { showWebRemoteDialog(); };

  // Quick-Start [?] First Steps button
  addAndMakeVisible(quickStartBtn);
  quickStartBtn.setButtonText("?");
  Fanfare::setButtonRole(quickStartBtn, Fanfare::ButtonRole::Primary);
  quickStartBtn.setTooltip(
      "First Steps: Quick-Start Checklist & VST3 Plugin Scan");
  quickStartBtn.onClick = [this] { showQuickStartDialog(false); };

  Fanfare::styleHelpButton(mainHelpBtn, "#main-mixer",
                           "Open the Fanfare User's Manual");
  addAndMakeVisible(mainHelpBtn);

  addChildComponent(updateBadgeBtn);
  Fanfare::setButtonRole(updateBadgeBtn, Fanfare::ButtonRole::Primary);
  updateBadgeBtn.onClick = [this] {
    if (latestReleaseUrl.isNotEmpty())
      juce::URL(latestReleaseUrl).launchInDefaultBrowser();
  };

  // Prev / Next Setlist buttons
  addAndMakeVisible(prevSetlistBtn);
  Fanfare::setButtonRole(prevSetlistBtn, Fanfare::ButtonRole::Standard);
  prevSetlistBtn.setTooltip("Previous Song in Setlist");
  prevSetlistBtn.onClick = [this] {
    auto &sm = Fanfare::SetlistManager::getInstance();
    if (sm.hasPrev()) {
      auto setups = sm.getSetupsSnapshot();
      int idx = sm.getActiveIndex() - 1;
      if (idx >= 0 && idx < setups.size())
        loadRigFromFile(setups[idx], idx);
    }
  };

  addAndMakeVisible(nextSetlistBtn);
  Fanfare::setButtonRole(nextSetlistBtn, Fanfare::ButtonRole::Standard);
  nextSetlistBtn.setTooltip("Next Song in Setlist (Background Preloaded)");
  nextSetlistBtn.onClick = [this] {
    auto &sm = Fanfare::SetlistManager::getInstance();
    if (sm.hasNext()) {
      auto setups = sm.getSetupsSnapshot();
      int idx = sm.getActiveIndex() + 1;
      if (idx >= 0 && idx < setups.size())
        loadRigFromFile(setups[idx], idx);
    }
  };

  // CPU/RAM/Latency/XRUNS monitors (monospace hardware LCD telemetry)
  addAndMakeVisible(cpuLabel);
  cpuLabel.setFont(BoutiqueLookAndFeel::monoFont(11.0f, true));
  cpuLabel.setJustificationType(juce::Justification::centred);
  cpuLabel.setTooltip("Click to view Per-VST Memory & Resource Inspector");
  cpuLabel.addMouseListener(this, false);

  addAndMakeVisible(ramLabel);
  ramLabel.setFont(BoutiqueLookAndFeel::monoFont(11.0f, true));
  ramLabel.setJustificationType(juce::Justification::centred);
  ramLabel.setTooltip("Click to view Per-VST Memory & Resource Inspector");
  ramLabel.addMouseListener(this, false);

  addAndMakeVisible(latencyLabel);
  latencyLabel.setFont(BoutiqueLookAndFeel::monoFont(11.0f, true));
  latencyLabel.setJustificationType(juce::Justification::centred);
  latencyLabel.setTooltip(
      "Round-trip audio interface latency (Input + Output)");

  addAndMakeVisible(xrunsLabel);
  xrunsLabel.setFont(BoutiqueLookAndFeel::monoFont(11.0f, true));
  xrunsLabel.setJustificationType(juce::Justification::centred);
  xrunsLabel.setTooltip("Audio Glitch / Underrun Counter (Click to view log)");
  xrunsLabel.addMouseListener(this, false);

  addChildComponent(thermalLabel);
  thermalLabel.setFont(BoutiqueLookAndFeel::monoFont(10.5f, true));
  thermalLabel.setJustificationType(juce::Justification::centred);
  thermalLabel.setColour(juce::Label::textColourId, juce::Colours::white);
  thermalLabel.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  thermalLabel.setTooltip(
      "CPU Thermal / Firmware Throttle Alert (Click for details)");
  thermalLabel.addMouseListener(this, false);

  addAndMakeVisible(setupNameLabel);
  setupNameLabel.setFont(BoutiqueLookAndFeel::condensedFont(20.0f, 0.04f));
  setupNameLabel.setJustificationType(juce::Justification::centredLeft);

  addAndMakeVisible(freshBuildToggle);
  freshBuildToggle.setColour(juce::ToggleButton::textColourId,
                             ThemeManager::get(Theme::Role::accent));
  freshBuildToggle.setTooltip(
      "Clean Slate: When enabled, loading this song unloads all prior plugins "
      "first and builds from the ground up.");
  freshBuildToggle.onClick = [this] {
    bool isFresh = freshBuildToggle.getToggleState();
    engine.setCurrentRigFreshBuild(isFresh);

    juce::File targetFile = currentRigFile;
    if (!targetFile.existsAsFile()) {
      targetFile = Fanfare::RigLibrary::getSongsDirectory().getChildFile(
          setupNameLabel.getText() + ".json");
    }

    if (targetFile.existsAsFile()) {
      SaveHistory::recordSave(targetFile);
      auto parsed = juce::JSON::parse(targetFile);
      if (auto *obj = parsed.getDynamicObject()) {
        obj->setProperty("freshBuild", isFresh);
        if (Fanfare::RigSerializer::save(targetFile,
                                         juce::JSON::toString(parsed)))
          SaveHistory::recordSave(targetFile);
        LOG_INFO("Setup flagged on disk: " + targetFile.getFileName() +
                 " -> freshBuild=" + juce::String((int)isFresh));
      }
    }
  };

  addAndMakeVisible(autoCollapseToggle);
  autoCollapseToggle.setToggleState(false, juce::dontSendNotification);
  autoCollapseToggle.setColour(juce::ToggleButton::textColourId,
                               ThemeManager::get(Theme::Role::accent));
  autoCollapseToggle.setTooltip(
      "Stage Compact: Automatically collapses muted/inactive strips to save "
      "screen space, expanding active channels.");
  autoCollapseToggle.onClick = [this] {
    if (autoCollapseToggle.getToggleState()) {
      updateStripCollapseStates();
    } else {
      for (auto *c : rackSlotComponents)
        c->setCollapsed(false);
      resized();
    }
  };

  addAndMakeVisible(stripWidthLabel);
  stripWidthLabel.setFont(BoutiqueLookAndFeel::condensedFont(10.5f, 0.06f));
  stripWidthLabel.setJustificationType(juce::Justification::centredRight);

  addAndMakeVisible(stripWidthSlider);
  stripWidthSlider.setRange(kMinExpandedWidth, kMaxExpandedWidth, 2);
  stripWidthSlider.setValue(preferredExpandedWidth, juce::dontSendNotification);
  stripWidthSlider.setSliderStyle(juce::Slider::LinearHorizontal);
  stripWidthSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
  stripWidthSlider.setTooltip(
      "Adjust expanded channel strip width (85px - 260px). You can also drag "
      "the right edge of any strip directly!");
  stripWidthSlider.onValueChange = [this] {
    preferredExpandedWidth = (int)stripWidthSlider.getValue();
    resized();
    stripWidthSavePending = true;
    stripWidthSaveTicks = 0;
  };

  // Load embedded Fanfare white logo (for dark stage UI)
  logoImage =
      juce::ImageFileFormat::loadFrom(fanfare_logo_png, fanfare_logo_png_size);
  if (logoImage.isValid()) {
    logoComponent.setImage(logoImage,
                           juce::RectanglePlacement::onlyReduceInSize |
                               juce::RectanglePlacement::xLeft |
                               juce::RectanglePlacement::yMid);
    logoComponent.setMouseCursor(juce::MouseCursor::PointingHandCursor);
    logoComponent.setTooltip("About Fanfare (v" OPENRIG_VERSION_STRING ")");
    logoComponent.addMouseListener(this, false);
    addAndMakeVisible(logoComponent);
  }

  // Load The Last Waltz gig logo (shown beneath the aux return strips).
  // Click the area to fly in a custom image; right-click restores this one.
  lastWaltzLogoComponent.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  lastWaltzLogoComponent.setTooltip(
      "Click: fly in your own logo image (PNG/JPG). Right-click: restore the "
      "Last Waltz logo.");
  lastWaltzLogoComponent.addMouseListener(this, false);
  lastWaltzLogoComponent.setInterceptsMouseClicks(true, false);
  addAndMakeVisible(lastWaltzLogoComponent);
  lastWaltzLogoComponent.setVisible(false);
  {
    juce::Image embedded;
#if OPENRIG_HAS_LW_LOGO
    embedded = juce::ImageFileFormat::loadFrom(last_waltz_logo_png,
                                               last_waltz_logo_png_size);
#endif
    if (!embedded.isValid())
      embedded = juce::ImageFileFormat::loadFrom(fanfare_logo_png,
                                                 fanfare_logo_png_size);
    if (embedded.isValid())
      setAuxLogoImage(embedded, false);
  }
  loadAuxLogoPreference();

  addAndMakeVisible(clockLabel);
  clockLabel.setFont(BoutiqueLookAndFeel::monoFont(11.5f, true));
  clockLabel.setJustificationType(juce::Justification::centred);

  addAndMakeVisible(preloadStatusLabel);
  preloadStatusLabel.setFont(BoutiqueLookAndFeel::condensedFont(12.5f, 0.04f));
  preloadStatusLabel.setJustificationType(juce::Justification::centredRight);
  preloadStatusLabel.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  preloadStatusLabel.setTooltip(
      "Next song in setlist/queue - click to load it now");
  preloadStatusLabel.addMouseListener(this, false);

  // Next-up capsule for the empty center of the top bar (nov8mistral.md 1.1)
  addAndMakeVisible(nextUpLabel);
  nextUpLabel.setFont(BoutiqueLookAndFeel::condensedFont(13.0f, 0.04f));
  nextUpLabel.setJustificationType(juce::Justification::centred);
  nextUpLabel.setTooltip("Next song in setlist/queue - click to load it now");
  nextUpLabel.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  nextUpLabel.addMouseListener(this, false);

  // Audio device / sample rate / buffer readout in the status bar
  // (nov8mistral.md 1.6)
  addAndMakeVisible(audioDeviceLabel);
  audioDeviceLabel.setFont(BoutiqueLookAndFeel::monoFont(11.0f, true));
  audioDeviceLabel.setJustificationType(juce::Justification::centredLeft);
  audioDeviceLabel.setTooltip("Audio device, sample rate and buffer size - "
                              "click for Audio & MIDI settings");
  audioDeviceLabel.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  audioDeviceLabel.addMouseListener(this, false);

  midiMonitorLabel.setMouseCursor(juce::MouseCursor::PointingHandCursor);
  midiMonitorLabel.setTooltip("Click to open the MIDI monitor in the sidebar");
  midiMonitorLabel.addMouseListener(this, false);

  updatePreloadStatus();
}

void MainComponent::setupSetupButtons() {
  addAndMakeVisible(saveSetBtn);
  addAndMakeVisible(loadSetBtn);
  addAndMakeVisible(setupBuilderBtn);

  Fanfare::setButtonRole(saveSetBtn, Fanfare::ButtonRole::Standard);
  Fanfare::setButtonRole(loadSetBtn, Fanfare::ButtonRole::Standard);
  Fanfare::setButtonRole(setupBuilderBtn, Fanfare::ButtonRole::Primary);

  saveSetBtn.onClick = [this] { saveSetToFile(); };
  loadSetBtn.onClick = [this] { loadSetFromFile(); };
  setupBuilderBtn.onClick = [this] { showSetupBuilderOverlay(); };

  queueButtons.clear();
  for (int i = 0; i < numSetupButtons; ++i) {
    auto *btn = new Fanfare::QueueButtonComponent(i);
    btn->onClick = [this, i] { loadRigFile(i); };
    btn->onFileDropped = [this](int slotIdx, const juce::File &file) {
      if (slotIdx >= 0 && slotIdx < numSetupButtons) {
        setupFilePaths[slotIdx] = file.getFullPathName();
        saveButtonMappings();
        auto &sm = Fanfare::SetlistManager::getInstance();
        sm.setSlotSetup(slotIdx, file);
        updatePreloadStatus();
      }
    };
    btn->onAssignRequested = [this](int slotIdx) {
      assignJsonToButton(slotIdx);
    };
    btn->onClearRequested = [this](int slotIdx) {
      if (slotIdx >= 0 && slotIdx < numSetupButtons) {
        setupFilePaths[slotIdx] = "";
        saveButtonMappings();
        auto &sm = Fanfare::SetlistManager::getInstance();
        sm.setSlotSetup(slotIdx, juce::File{});
        updatePreloadStatus();
      }
    };
    addAndMakeVisible(btn);
    queueButtons.add(btn);
  }

  // Top bar "+ Slot" adds a permanent song slot to the top Setlist bar
  addAndMakeVisible(addSceneBtn);
  addAndMakeVisible(saveSceneBtn);
  addAndMakeVisible(renameSceneBtn);
  addAndMakeVisible(deleteSceneBtn);

  Fanfare::setButtonRole(addSceneBtn, Fanfare::ButtonRole::Standard);
  Fanfare::setButtonRole(saveSceneBtn, Fanfare::ButtonRole::Standard);
  Fanfare::setButtonRole(renameSceneBtn, Fanfare::ButtonRole::Standard);
  Fanfare::setButtonRole(deleteSceneBtn, Fanfare::ButtonRole::Danger);

  addSceneBtn.onClick = [this] {
    sceneSetupFilePaths.add("");
    saveButtonMappings();
    refreshSceneButtons();
  };

  saveSceneBtn.onClick = [this] {
    engine.saveCurrentStateToScene(engine.getCurrentSceneIndex());
  };

  renameSceneBtn.onClick = [this] {
    int idx = engine.getCurrentSceneIndex();
    if (idx < 0 || idx >= engine.getNumScenes())
      return;
    auto *alert = new juce::AlertWindow(
        "Rename Scene", "Enter new name:", juce::AlertWindow::QuestionIcon);
    alert->addTextEditor("name", engine.getSceneName(idx));
    alert->addButton("Rename", 1, juce::KeyPress(juce::KeyPress::returnKey));
    alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::Component::SafePointer<juce::AlertWindow> safeAlert(alert);
    alert->enterModalState(
        true,
        juce::ModalCallbackFunction::create(
            [safeThis, idx, safeAlert](int result) {
              if (safeThis != nullptr && safeAlert != nullptr && result == 1) {
                juce::String newName = safeAlert->getTextEditorContents("name");
                if (newName.isNotEmpty()) {
                  safeThis->engine.renameScene(idx, newName);
                  safeThis->refreshSnapshotRail();
                }
              }
            }),
        true);
  };

  deleteSceneBtn.onClick = [this] {
    int idx = engine.getCurrentSceneIndex();
    if (idx >= 0 && idx < engine.getNumScenes()) {
      if (engine.getNumScenes() <= 1) {
        juce::AlertWindow::showMessageBoxAsync(
            juce::MessageBoxIconType::InfoIcon, "Delete Snapshot",
            "Cannot delete the last remaining snapshot.");
        return;
      }
      engine.deleteScene(idx);
      refreshSnapshotRail();
    }
  };

  loadButtonMappings();
}

void MainComponent::setupMasterSection() {
  // Master FOH slider
  addAndMakeVisible(masterFohSlider);
  masterFohSlider.setComponentID("master_foh");
  masterFohSlider.setSliderStyle(juce::Slider::LinearVertical);
  masterFohSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
  masterFohSlider.setRange(0.0, 1.0);
  masterFohSlider.setValue(1.0);
  masterFohSlider.onValueChange = [this] {
    engine.setFohMasterLevel((float)masterFohSlider.getValue());
  };

  // Master IEM slider
  addAndMakeVisible(masterIemSlider);
  masterIemSlider.setComponentID("master_iem");
  masterIemSlider.setSliderStyle(juce::Slider::LinearVertical);
  masterIemSlider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
  masterIemSlider.setRange(0.0, 1.0);
  masterIemSlider.setValue(1.0);
  masterIemSlider.onValueChange = [this] {
    engine.setIemMasterLevel((float)masterIemSlider.getValue());
  };

  // Labels & VU Meters
  addAndMakeVisible(fohLabel);
  fohLabel.setFont(BoutiqueLookAndFeel::condensedFont(13.0f, 0.08f));
  fohLabel.setJustificationType(juce::Justification::centred);

  addAndMakeVisible(iemLabel);
  iemLabel.setFont(BoutiqueLookAndFeel::condensedFont(13.0f, 0.08f));
  iemLabel.setJustificationType(juce::Justification::centred);

  addAndMakeVisible(masterVuMeterL);
  addAndMakeVisible(masterVuMeterR);

  // FX Slots for FOH / IEM masters
  for (int i = 0; i < 3; ++i) {
    addAndMakeVisible(fohFxBtns[i]);
    bool fohHas = !engine.getMasterPluginName(true, i).isEmpty();
    Fanfare::setButtonRole(fohFxBtns[i], Fanfare::ButtonRole::PluginSlot);
    fohFxBtns[i].getProperties().set("isPluginSlot", true);
    fohFxBtns[i].getProperties().set("hasPlugin", fohHas);
    fohFxBtns[i].getProperties().set(
        "slotAccent", (int)ThemeManager::get(Theme::Role::foh).getARGB());
    fohFxBtns[i].setButtonText(fohHas ? engine.getMasterPluginName(true, i)
                                      : ("FOH " + juce::String(i + 1)));
    fohFxBtns[i].onClick = [this, i] { showMasterPluginMenu(true, i); };

    addAndMakeVisible(fohEditGuiBtns[i]);
    fohEditGuiBtns[i].setButtonText("E");
    Fanfare::setButtonRole(fohEditGuiBtns[i], Fanfare::ButtonRole::Subtle);
    fohEditGuiBtns[i].onClick = [this, i] { openMasterPluginEditor(true, i); };

    addAndMakeVisible(iemFxBtns[i]);
    bool iemHas = !engine.getMasterPluginName(false, i).isEmpty();
    Fanfare::setButtonRole(iemFxBtns[i], Fanfare::ButtonRole::PluginSlot);
    iemFxBtns[i].getProperties().set("isPluginSlot", true);
    iemFxBtns[i].getProperties().set("hasPlugin", iemHas);
    iemFxBtns[i].getProperties().set(
        "slotAccent", (int)ThemeManager::get(Theme::Role::iem).getARGB());
    iemFxBtns[i].setButtonText(iemHas ? engine.getMasterPluginName(false, i)
                                      : ("IEM " + juce::String(i + 1)));
    iemFxBtns[i].onClick = [this, i] { showMasterPluginMenu(false, i); };

    addAndMakeVisible(iemEditGuiBtns[i]);
    iemEditGuiBtns[i].setButtonText("E");
    Fanfare::setButtonRole(iemEditGuiBtns[i], Fanfare::ButtonRole::Subtle);
    iemEditGuiBtns[i].onClick = [this, i] { openMasterPluginEditor(false, i); };
  }

  // Main Output WAV Recorder buttons (quick REC + WAV manager/player modal)
  addAndMakeVisible(masterRecBtn);
  masterRecBtn.setButtonText("REC");
  masterRecBtn.setTooltip("Record Main L/R output to 24-bit WAV (click again to stop)");
  masterRecBtn.setColour(juce::TextButton::buttonColourId, juce::Colour(0xFF6E2020));
  masterRecBtn.onClick = [this] {
    auto &rec = engine.getMasterWavRecorder();
    if (rec.isRecording()) {
      auto saved = rec.stopRecording();
      if (saved.existsAsFile())
        rec.loadFileForPlayback(saved);
    } else {
      rec.stopPlayback();
      rec.startRecording();
    }
  };

  addAndMakeVisible(masterWavBtn);
  masterWavBtn.setButtonText("WAV");
  masterWavBtn.setTooltip("Open Main WAV Recorder (name, save, load & play recordings)");
  Fanfare::setButtonRole(masterWavBtn, Fanfare::ButtonRole::Subtle);
  masterWavBtn.onClick = [this] { openMasterWavRecorderModal(); };
}

void MainComponent::openMasterWavRecorderModal() {
  if (wavRecorderOverlay != nullptr) {
    wavRecorderOverlay.reset();
    return;
  }
  wavRecorderOverlay = std::make_unique<MasterWavRecorderModal>(
      engine.getMasterWavRecorder(), [this] { wavRecorderOverlay.reset(); });
  addAndMakeVisible(wavRecorderOverlay.get());
  wavRecorderOverlay->updateForHostBounds(getLocalBounds());
  wavRecorderOverlay->toFront(true);
}

void MainComponent::setupStudioShell() {
  for (juce::Component *c : std::initializer_list<juce::Component *>{
           &saveBtn, &loadBtn, &exitBtn, &gigNotepadBtn, &webRemoteBtn,
           &quickStartBtn, &mainHelpBtn, &midiMonitorToggle, &settingsGearBtn,
           &toggleLibraryBtn, &setupBuilderBtn, &saveSceneBtn, &renameSceneBtn,
           &deleteSceneBtn, &freshBuildToggle, &autoCollapseToggle,
           &stripWidthLabel, &stripWidthSlider})
    c->setVisible(false);

  menuBar = std::make_unique<juce::MenuBarComponent>(this);
  addAndMakeVisible(menuBar.get());

  addAndMakeVisible(toolRail);
  toolRail.onTool = [this](int t) { onToolRail(t); };

  // The queue row moves into the Queue sidebar context.
  juce::Array<Fanfare::QueueButtonComponent *> tiles;
  for (auto *q : queueButtons)
    tiles.add(q);
  saveSetBtn.setButtonText("Save map");
  loadSetBtn.setButtonText("Load map");
  saveSetBtn.setTooltip(
      "Save the queue tile assignments as a queue map (.orset)");
  loadSetBtn.setTooltip("Load a saved queue map");
  Fanfare::setButtonRole(saveSetBtn, Fanfare::ButtonRole::Subtle);
  Fanfare::setButtonRole(loadSetBtn, Fanfare::ButtonRole::Subtle);
  queueTilesPanel.setContent(tiles, {&loadSetBtn, &saveSetBtn});
  libraryPanel->setQueueContent(&queueTilesPanel);

  addSceneBtn.setButtonText("+ Slot");
  addSceneBtn.setTooltip(
      "Add another permanent song slot to the top Setlist bar");
  Fanfare::setButtonRole(addSceneBtn, Fanfare::ButtonRole::Subtle);
  addAndMakeVisible(sceneMenuBtn);
  Fanfare::setButtonRole(sceneMenuBtn, Fanfare::ButtonRole::Subtle);
  sceneMenuBtn.setTooltip(
      "Top-bar Setlist actions (or right-click any song tile)");
  sceneMenuBtn.onClick = [this] { showSceneMenu(); };

  // Overflow button: lists song slots that no longer fit in the top Setlist bar
  addAndMakeVisible(sceneOverflowBtn);
  Fanfare::setButtonRole(sceneOverflowBtn, Fanfare::ButtonRole::Subtle);
  sceneOverflowBtn.setTooltip(
      "Setlist songs hidden by a narrow window - click to load one");
  sceneOverflowBtn.onClick = [this] {
    juce::PopupMenu m;
    m.addSectionHeader("More Setlist Songs");
    for (int idx : hiddenSceneIndices) {
      juce::File f(idx >= 0 && idx < sceneSetupFilePaths.size() ? sceneSetupFilePaths[idx]
                                                                : juce::String());
      juce::String name = f.existsAsFile()
                              ? f.getFileNameWithoutExtension()
                              : ("Slot " + juce::String(idx + 1) + " (Empty)");
      m.addItem(idx + 1, juce::String(idx + 1) + "  " + name);
    }
    juce::Component::SafePointer<MainComponent> safeThis(this);
    m.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(&sceneOverflowBtn),
        [safeThis](int result) {
          if (safeThis == nullptr || result <= 0)
            return;
          const int slotIdx = result - 1;
          juce::File f(slotIdx < safeThis->sceneSetupFilePaths.size()
                           ? safeThis->sceneSetupFilePaths[slotIdx]
                           : juce::String());
          if (f.existsAsFile()) {
            safeThis->syncSetlistFromTopBar();
            safeThis->loadRigAsync(f, -1, slotIdx);
          } else {
            safeThis->assignSongToTopBarSlot(slotIdx);
          }
        });
  };

  // Far-right vertical Snapshots rail (instant strip mutes/levels/ranges/DSP, zero VST reload)
  addAndMakeVisible(snapshotRail);
  snapshotRail.onRecall = [this](int idx) { recallSnapshot(idx); };
  snapshotRail.onRightClick = [this](int idx, juce::Component* src) {
    showSnapshotContextMenu(idx, src);
  };
  snapshotRail.onAdd = [this]() {
    const int nextNum = engine.getNumScenes() + 1;
    auto *alert = new juce::AlertWindow(
        "New Snapshot",
        "Capture current strip mutes, levels, key ranges & DSP.\nShort name (~8 chars fits best):",
        juce::AlertWindow::QuestionIcon);
    alert->addTextEditor("name", "SNAP " + juce::String(nextNum));
    alert->addButton("Capture", 1, juce::KeyPress(juce::KeyPress::returnKey));
    alert->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    juce::Component::SafePointer<MainComponent> safeThis(this);
    juce::Component::SafePointer<juce::AlertWindow> safeAlert(alert);
    alert->enterModalState(
        true,
        juce::ModalCallbackFunction::create([safeThis, safeAlert](int result) {
          if (safeThis != nullptr && safeAlert != nullptr && result == 1) {
            juce::String snapName = safeAlert->getTextEditorContents("name").trim();
            if (snapName.isEmpty())
              snapName = "SNAP " + juce::String(safeThis->engine.getNumScenes() + 1);
            safeThis->engine.createNewScene(snapName);
            const int newIdx = safeThis->engine.getNumScenes() - 1;
            safeThis->engine.setCurrentSceneIndex(newIdx);
            safeThis->refreshSnapshotRail();
            safeThis->showSongStatus("SNAP CAPTURED: " + snapName);
          }
        }),
        true);
  };
  snapshotRail.onUpdateActive = [this]() {
    const int idx = engine.getCurrentSceneIndex();
    if (idx >= 0 && idx < engine.getNumScenes()) {
      engine.saveCurrentStateToScene(idx);
      showSongStatus("SNAP UPDATED: " + engine.getSceneName(idx));
    }
  };
  snapshotRail.onCollapsedChanged = [this]() {
    resized();
    repaint();
  };
  refreshSnapshotRail();

  panicBtn.setButtonText("Panic");
  panicBtn.setTooltip(
      "Panic (P): silences all stuck notes and flushes audio buffers.");
  resetAudioBtn.setVisible(true);
  resetAudioBtn.setButtonText("Reset Audio");
  Fanfare::setButtonRole(resetAudioBtn, Fanfare::ButtonRole::Subtle);
  resetAudioBtn.setTooltip(
      "Reset Audio: closes and re-opens the ASIO driver (~1s) if output drops out mid-gig.");
  prevSetlistBtn.setButtonText("<");
  nextSetlistBtn.setButtonText(">");
  prevSetlistBtn.setTooltip("Previous song in the setlist");
  nextSetlistBtn.setTooltip("Next song in the setlist (Space)");
  Fanfare::setButtonRole(prevSetlistBtn, Fanfare::ButtonRole::Subtle);
  Fanfare::setButtonRole(nextSetlistBtn, Fanfare::ButtonRole::Subtle);
  setupNameLabel.setFont(BoutiqueLookAndFeel::uiFont(17.0f, true));
  setupNameLabel.setJustificationType(juce::Justification::centred);
  midiMonitorLabel.setFont(BoutiqueLookAndFeel::monoFont(11.0f));
  for (auto *l :
       {&cpuLabel, &ramLabel, &latencyLabel, &xrunsLabel, &clockLabel})
    l->setFont(BoutiqueLookAndFeel::monoFont(11.0f));
  preloadStatusLabel.setFont(BoutiqueLookAndFeel::uiFont(12.0f));

  setSidebarContext(Fanfare::ToolRail::Songs);
}

void MainComponent::openPedalboardOverlay(int slotIndex, int chainIndex) {
  auto *slot = engine.getSlot(slotIndex);
  if (!slot)
    return;
  juce::Component::SafePointer<MainComponent> safeThis(this);
  Fanfare::PedalboardComponent::Callbacks cbs;
  cbs.onPickPlugin = [safeThis, slotIndex, chainIndex](int pedalIdx, juce::Component *anchor,
                                                       std::function<void()> onUpdated) {
    if (safeThis == nullptr)
      return;
    juce::PopupMenu m;
    m.addSectionHeader("Built-In Native FX");
    for (int nt = 1; nt < (int)Fanfare::PedalboardProcessor::NativeFxType::kNumTypes; ++nt) {
      auto type = (Fanfare::PedalboardProcessor::NativeFxType)nt;
      m.addItem(1000 + nt, Fanfare::PedalboardProcessor::nativeFxDisplayName(type));
    }
    m.addSeparator();
    m.addSectionHeader("VST3 / AU Effects");
    const int nPlug = safeThis->engine.getNumAvailablePlugins();
    for (int p = 0; p < nPlug; ++p)
      m.addItem(p + 1, safeThis->engine.getAvailablePluginName(p));
    m.addSeparator();
    m.addItem(-1, "(Clear Pedal)");

    m.showMenuAsync(
        juce::PopupMenu::Options().withTargetComponent(anchor),
        [safeThis, slotIndex, chainIndex, pedalIdx, onUpdated](int res) {
          if (safeThis == nullptr || res == 0)
            return;
          auto *s = safeThis->engine.getSlot(slotIndex);
          if (!s) return;
          auto &pb = s->getPedalboard(chainIndex);
          if (res >= 1001 && res < 1000 + (int)Fanfare::PedalboardProcessor::NativeFxType::kNumTypes) {
            if (auto *oldP = pb.getPedalPlugin(pedalIdx))
              safeThis->closePluginWindowForInstance(oldP);
            auto old = pb.setPedalNativeFx(pedalIdx, (Fanfare::PedalboardProcessor::NativeFxType)(res - 1000));
            if (old) {
              FanfareLog::safeExecutePluginCall([&]() {
                old->releaseResources();
                old.reset();
              }, "Pedalboard replace with native FX");
            }
            if (onUpdated) onUpdated();
            return;
          }
          if (res == -1) {
            if (auto *oldP = pb.getPedalPlugin(pedalIdx))
              safeThis->closePluginWindowForInstance(oldP);
            safeThis->engine.loadPluginIntoPedalboardSlot(
                slotIndex, chainIndex, pedalIdx, -1,
                [onUpdated](bool, const juce::String &) {
                  if (onUpdated) onUpdated();
                });
            return;
          }
          if (res > 0) {
            if (auto *oldP = pb.getPedalPlugin(pedalIdx))
              safeThis->closePluginWindowForInstance(oldP);
            safeThis->engine.loadPluginIntoPedalboardSlot(
                slotIndex, chainIndex, pedalIdx, res - 1,
                [onUpdated](bool ok, const juce::String &err) {
                  if (!ok && err.isNotEmpty())
                    juce::AlertWindow::showMessageBoxAsync(
                        juce::MessageBoxIconType::WarningIcon,
                        "Pedal Load Failed", err);
                  if (onUpdated) onUpdated();
                });
          }
        });
  };
  cbs.onOpenPedalGui = [safeThis, slotIndex, chainIndex](int pedalIdx) {
    if (safeThis == nullptr) return;
    auto *s = safeThis->engine.getSlot(slotIndex);
    if (!s) return;
    auto *plugin = s->getPedalboard(chainIndex).getPedalPlugin(pedalIdx);
    if (!plugin || !plugin->hasEditor()) return;
    for (auto *w : safeThis->activePluginWindows) {
      if (auto *pw = dynamic_cast<PluginWindow *>(w)) {
        if (pw->pluginInstance == plugin) {
          pw->toFront(true);
          return;
        }
      }
    }
    if (auto *ed = plugin->createEditorIfNeeded()) {
      auto *win = new PluginWindow(plugin->getName(), ed, plugin);
      win->centreWithSize(ed->getWidth(), ed->getHeight());
      win->setVisible(true);
      safeThis->activePluginWindows.add(win);
    }
  };
  cbs.onBeforeDestroyPlugin = [safeThis](juce::AudioPluginInstance *p) {
    if (safeThis != nullptr && p != nullptr)
      safeThis->closePluginWindowForInstance(p);
  };
  cbs.onApplyBoardState = [safeThis, slotIndex, chainIndex](const juce::var &st,
                                                            std::function<void()> onDone) {
    if (safeThis == nullptr) return;
    auto *s = safeThis->engine.getSlot(slotIndex);
    if (s) {
      auto &pb = s->getPedalboard(chainIndex);
      for (int k = 0; k < Fanfare::PedalboardProcessor::kMaxPedals; ++k) {
        if (auto *p = pb.getPedalPlugin(k))
          safeThis->closePluginWindowForInstance(p);
      }
    }
    safeThis->engine.applyPedalboardState(slotIndex, chainIndex, st, std::move(onDone));
  };
  cbs.onClose = [safeThis] {
    if (safeThis != nullptr) {
      safeThis->pedalboardOverlay.reset();
      safeThis->resized();
    }
  };
  pedalboardOverlay.reset(new Fanfare::PedalboardComponent(*slot, chainIndex, std::move(cbs)));
  addAndMakeVisible(pedalboardOverlay.get());
  pedalboardOverlay->updateForHostBounds(getLocalBounds());
}
