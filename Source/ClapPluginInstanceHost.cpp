/*
  ==============================================================================

   Fanfare - CLAP instance: host callbacks, embedded editor, factory

   The clap_host_t bridge keeps CLAP's [main-thread] / [audio-thread] contract:
   every callback that must touch JUCE state hops to the message thread through
   an AsyncUpdater instead of running inline on the plug-in's thread.

   Fanfare - GPL-3.0-or-later.

  ==============================================================================
*/

#include "ClapPluginInstanceDetail.h"
#include "Logger.h"

#if FANFARE_CLAP_HOSTING

#include <cstring>
#if JUCE_WINDOWS
 #include <windows.h>
#endif

namespace FanfareClap
{

namespace
{
PluginInstance* ownerOf (const clap_host_t* host)
{
    if (host == nullptr || host->host_data == nullptr)
        return nullptr;

    return static_cast<HostContext*> (host->host_data)->owner;
}

const void* CLAP_ABI hostGetExtension (const clap_host_t* host, const char* extensionId)
{
    auto* context = static_cast<HostContext*> (host != nullptr ? host->host_data : nullptr);

    if (context == nullptr || extensionId == nullptr)
        return nullptr;

    if (std::strcmp (extensionId, CLAP_EXT_THREAD_CHECK) == 0) return &context->threadCheck;
    if (std::strcmp (extensionId, CLAP_EXT_LOG) == 0)          return &context->log;
    if (std::strcmp (extensionId, CLAP_EXT_PARAMS) == 0)       return &context->params;
    if (std::strcmp (extensionId, CLAP_EXT_NOTE_PORTS) == 0)   return &context->notePorts;
    if (std::strcmp (extensionId, CLAP_EXT_AUDIO_PORTS) == 0)  return &context->audioPorts;
    if (std::strcmp (extensionId, CLAP_EXT_GUI) == 0)          return &context->gui;
    if (std::strcmp (extensionId, CLAP_EXT_LATENCY) == 0)      return &context->latency;
    if (std::strcmp (extensionId, CLAP_EXT_TAIL) == 0)         return &context->tail;
    if (std::strcmp (extensionId, CLAP_EXT_STATE) == 0)        return &context->state;

    return nullptr;
}

void CLAP_ABI hostRequestRestart (const clap_host_t* host)
{
    if (auto* instance = ownerOf (host))
        instance->scheduleRestart();
}

void CLAP_ABI hostRequestProcess (const clap_host_t*) {}

void CLAP_ABI hostRequestCallback (const clap_host_t* host)
{
    if (auto* instance = ownerOf (host))
        instance->scheduleOnMainThread();
}

bool CLAP_ABI hostIsMainThread (const clap_host_t*)
{
    return juce::MessageManager::existsAndIsCurrentThread();
}

bool CLAP_ABI hostIsAudioThread (const clap_host_t*)
{
    return ! juce::MessageManager::existsAndIsCurrentThread();
}

void CLAP_ABI hostLog (const clap_host_t* host, clap_log_severity severity, const char* message)
{
    if (severity > CLAP_LOG_WARNING)
        return;

    auto* context = static_cast<HostContext*> (host != nullptr ? host->host_data : nullptr);

    juce::Logger::writeToLog ("[CLAP] "
                              + (context != nullptr && context->name.isNotEmpty()
                                     ? context->name
                                     : juce::String ("plugin"))
                              + ": " + clapString (message));
}

void CLAP_ABI hostParamsRescan (const clap_host_t* host, clap_param_rescan_flags)
{
    if (auto* instance = ownerOf (host))
        instance->scheduleParameterRescan();
}

void CLAP_ABI hostParamsClear (const clap_host_t*, clap_id, clap_param_clear_flags) {}

void CLAP_ABI hostParamsRequestFlush (const clap_host_t* host)
{
    if (auto* instance = ownerOf (host))
        instance->scheduleFlush();
}

uint32_t CLAP_ABI hostNotePortsSupportedDialects (const clap_host_t*)
{
    return CLAP_NOTE_DIALECT_MIDI | CLAP_NOTE_DIALECT_CLAP;
}

void CLAP_ABI hostNotePortsRescan (const clap_host_t*, uint32_t) {}

bool CLAP_ABI hostAudioPortsRescanFlagSupported (const clap_host_t*, uint32_t) { return false; }

void CLAP_ABI hostAudioPortsRescan (const clap_host_t*, uint32_t) {}

void CLAP_ABI hostGuiResizeHintsChanged (const clap_host_t* host)
{
    if (auto* instance = ownerOf (host))
        instance->scheduleGuiHintsChanged();
}

bool CLAP_ABI hostGuiRequestResize (const clap_host_t* host, uint32_t width, uint32_t height)
{
    auto* instance = ownerOf (host);

    if (instance == nullptr || width == 0 || height == 0)
        return false;

    if (juce::MessageManager::existsAndIsCurrentThread())
        return instance->resizeEditorTo (width, height);

    instance->requestedWidth.store (width, std::memory_order_release);
    instance->requestedHeight.store (height, std::memory_order_release);
    instance->scheduleGuiResize();
    return true;
}

bool CLAP_ABI hostGuiRequestShow (const clap_host_t* host)
{
    if (auto* instance = ownerOf (host))
        return instance->requestGuiShow (true);

    return false;
}

bool CLAP_ABI hostGuiRequestHide (const clap_host_t* host)
{
    if (auto* instance = ownerOf (host))
        return instance->requestGuiShow (false);

    return false;
}

void CLAP_ABI hostGuiClosed (const clap_host_t* host, bool wasDestroyed)
{
    if (auto* instance = ownerOf (host))
        instance->scheduleGuiClose (wasDestroyed);
}

void CLAP_ABI hostLatencyChanged (const clap_host_t* host)
{
    if (auto* instance = ownerOf (host))
        instance->scheduleLatencyUpdate();
}

void CLAP_ABI hostTailChanged (const clap_host_t* host)
{
    if (auto* instance = ownerOf (host))
        instance->scheduleTailUpdate();
}

void CLAP_ABI hostStateMarkDirty (const clap_host_t*) {}
} // namespace

//==============================================================================
// Event list / stream callbacks (declared in ClapPluginInstanceDetail.h)
uint32_t CLAP_ABI inputEventsSize (const clap_input_events_t* list)
{
    auto* instance = static_cast<PluginInstance*> (list != nullptr ? list->ctx : nullptr);
    return instance != nullptr ? instance->numInputEvents : 0;
}

const clap_event_header_t* CLAP_ABI inputEventsGet (const clap_input_events_t* list, uint32_t index)
{
    auto* instance = static_cast<PluginInstance*> (list != nullptr ? list->ctx : nullptr);

    if (instance == nullptr || index >= instance->numInputEvents
        || index >= (uint32_t) instance->inputEventPointers.size())
        return nullptr;

    return instance->inputEventPointers[index];
}

bool CLAP_ABI outputEventsTryPush (const clap_output_events_t* list, const clap_event_header_t* event)
{
    auto* instance = static_cast<PluginInstance*> (list != nullptr ? list->ctx : nullptr);

    if (instance == nullptr || event == nullptr || event->size == 0)
        return false;

    if (instance->numOutputEvents >= (uint32_t) instance->outputEventStorage.size())
        return false;

    auto& slot = instance->outputEventStorage[instance->numOutputEvents];
    std::memset (&slot, 0, sizeof (slot));
    std::memcpy (&slot, event, (size_t) juce::jmin ((uint32_t) sizeof (slot), event->size));
    ++instance->numOutputEvents;
    return true;
}

int64_t CLAP_ABI ostreamWrite (const clap_ostream_t* stream, const void* buffer, uint64_t size)
{
    auto* output = static_cast<juce::MemoryOutputStream*> (stream != nullptr ? stream->ctx : nullptr);

    if (output == nullptr || buffer == nullptr)
        return -1;

    if (size == 0)
        return 0;

    return output->write (buffer, (size_t) size) ? (int64_t) size : -1;
}

int64_t CLAP_ABI istreamRead (const clap_istream_t* stream, void* buffer, uint64_t size)
{
    auto* input = static_cast<juce::MemoryInputStream*> (stream != nullptr ? stream->ctx : nullptr);

    if (input == nullptr || buffer == nullptr)
        return -1;

    return (int64_t) input->read (buffer, (int) size);
}

//==============================================================================
HostContext::HostContext()
{
    host.clap_version = CLAP_VERSION;
    host.host_data = this;
    host.name = "Fanfare";
    host.vendor = "Fanfare";
    host.url = "https://openrig.dev";
    host.version = "1.8.80";
    host.get_extension = &hostGetExtension;
    host.request_restart = &hostRequestRestart;
    host.request_process = &hostRequestProcess;
    host.request_callback = &hostRequestCallback;

    threadCheck.is_main_thread = &hostIsMainThread;
    threadCheck.is_audio_thread = &hostIsAudioThread;

    log.log = &hostLog;

    params.rescan = &hostParamsRescan;
    params.clear = &hostParamsClear;
    params.request_flush = &hostParamsRequestFlush;

    notePorts.supported_dialects = &hostNotePortsSupportedDialects;
    notePorts.rescan = &hostNotePortsRescan;

    audioPorts.is_rescan_flag_supported = &hostAudioPortsRescanFlagSupported;
    audioPorts.rescan = &hostAudioPortsRescan;

    gui.resize_hints_changed = &hostGuiResizeHintsChanged;
    gui.request_resize = &hostGuiRequestResize;
    gui.request_show = &hostGuiRequestShow;
    gui.request_hide = &hostGuiRequestHide;
    gui.closed = &hostGuiClosed;

    latency.changed = &hostLatencyChanged;
    tail.changed = &hostTailChanged;
    state.mark_dirty = &hostStateMarkDirty;
}

//==============================================================================
class PluginInstance::Editor final : public juce::AudioProcessorEditor,
                                     private juce::ComponentBoundsConstrainer
{
public:
    explicit Editor (PluginInstance& instanceToUse)
        : juce::AudioProcessorEditor (&instanceToUse), instance (instanceToUse)
         #if ! JUCE_MAC
          , scaleNotifier (this, [this] (float newPlatformScale)
            {
                juce::MessageManager::callAsync ([ref = juce::Component::SafePointer<Editor> (this), newPlatformScale]
                {
                    if (auto* r = ref.getComponent())
                    {
                        if (newPlatformScale > 0.0f)
                            r->nativeScaleFactor = (double) newPlatformScale;
                        r->reapplyScaleAndSyncSize();
                    }
                });
            })
         #endif
    {
        setOpaque (true);
        setSize (480, 320);

       #if ! JUCE_MAC
        if (const auto* primary = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
        {
            const double desktopScale = juce::jmax (0.1, (double) juce::Desktop::getInstance().getGlobalScaleFactor());
            if (primary->scale > 0.0)
                nativeScaleFactor = primary->scale / desktopScale;
        }
       #endif

        auto* clapGui = instance.getGuiExtension();
        const auto* clapPlugin = instance.getClapPlugin();

        if (clapGui == nullptr || clapPlugin == nullptr)
            return;

       #if JUCE_WINDOWS
        windowApi = CLAP_WINDOW_API_WIN32;
       #elif JUCE_MAC
        windowApi = CLAP_WINDOW_API_COCOA;
       #else
        windowApi = CLAP_WINDOW_API_X11;
       #endif

        if (clapGui->is_api_supported != nullptr
            && ! clapGui->is_api_supported (clapPlugin, windowApi, false))
        {
            juce::Logger::writeToLog ("[CLAP] " + instance.getName()
                                      + ": embedded GUI unavailable for " + juce::String (windowApi));
            return;
        }

        if (clapGui->create == nullptr || ! clapGui->create (clapPlugin, windowApi, false))
            return;

        created = true;

        const double scale = getPhysicalToLogicalScale();

        uint32_t width = 480, height = 320;

        if (clapGui->get_size == nullptr
            || ! clapGui->get_size (clapPlugin, &width, &height)
            || width == 0 || height == 0)
        {
            width = (uint32_t) juce::roundToInt (480.0 * scale);
            height = (uint32_t) juce::roundToInt (320.0 * scale);
        }

        const int logicalW = juce::jlimit (160, 1600, juce::roundToInt ((double) width / scale));
        const int logicalH = juce::jlimit (120, 1000, juce::roundToInt ((double) height / scale));

        resizingFromPlugin = true;
        setSize (logicalW, logicalH);
        resizingFromPlugin = false;

        updateResizeCapabilities();

       #if JUCE_WINDOWS
        embedder = std::make_unique<Win32ViewComponent>();
        addAndMakeVisible (*embedder);
        embedder->setBounds (getLocalBounds());
       #elif JUCE_MAC
        embedder = createMacClapEmbedder (instance, cocoaView);
        if (embedder != nullptr)
        {
            addAndMakeVisible (*embedder);
            embedder->setBounds (getLocalBounds());
        }
       #endif
    }

    ~Editor() override
    {
        setConstrainer (nullptr);

        if (created)
        {
            created = false;

            if (auto* clapGui = instance.getGuiExtension())
            {
                if (clapGui->hide != nullptr)
                    clapGui->hide (instance.getClapPlugin());

                if (clapGui->destroy != nullptr)
                    clapGui->destroy (instance.getClapPlugin());
            }
        }

        embedder.reset();
    }

    void paint (juce::Graphics& g) override { g.fillAll (juce::Colours::black); }

    void parentHierarchyChanged() override
    {
        if (getPeer() != nullptr)
            attachIfNeeded();
    }

    void visibilityChanged() override
    {
        if (isVisible() && getPeer() != nullptr)
            attachIfNeeded();
    }

    void setScaleFactor (float newScale) override
    {
        AudioProcessorEditor::setScaleFactor (newScale);
        reapplyScaleAndSyncSize();
    }

    void resized() override
    {
        if (embedder != nullptr)
        {
            embedder->setBounds (getLocalBounds());
           #if JUCE_WINDOWS
            embedder->updateHWNDBounds();
           #endif
        }

        if (created && attached && ! resizingFromPlugin && ! attaching)
        {
            if (auto* clapGui = instance.getGuiExtension())
            {
                const auto* clapPlugin = instance.getClapPlugin();
                if (clapPlugin != nullptr && canPluginResize() && clapGui->set_size != nullptr)
                {
                    const double scale = getPhysicalToLogicalScale();
                    auto w = (uint32_t) juce::jmax (1, juce::roundToInt ((double) getWidth() * scale));
                    auto h = (uint32_t) juce::jmax (1, juce::roundToInt ((double) getHeight() * scale));
                    if (clapGui->adjust_size != nullptr)
                        clapGui->adjust_size (clapPlugin, &w, &h);
                    clapGui->set_size (clapPlugin, w, h);
                   #if JUCE_WINDOWS
                    if (embedder != nullptr)
                        embedder->updateHWNDBounds();
                   #endif
                }
            }
        }
    }

    void updateResizeCapabilities()
    {
        if (! created)
            return;

        const bool resizable = canPluginResize();
        setResizable (resizable, false);
        setConstrainer (resizable ? this : nullptr);
    }

    void applyPluginRequestedSize (uint32_t width, uint32_t height)
    {
        if (attaching)
        {
            pendingAttachWidth = width;
            pendingAttachHeight = height;
            return;
        }

        applyPhysicalSize (width, height, true);
    }

private:
    bool canPluginResize() const
    {
        auto* clapGui = instance.getGuiExtension();
        const auto* clapPlugin = instance.getClapPlugin();
        return clapGui != nullptr && clapPlugin != nullptr
            && clapGui->can_resize != nullptr && clapGui->can_resize (clapPlugin);
    }

    double getPlatformDpiScale() const
    {
       #if JUCE_MAC
        return 1.0;
       #else
        if (auto* top = getTopLevelComponent())
        {
            if (auto* peer = top->getPeer())
            {
                const double s = peer->getPlatformScaleFactor();
                if (s > 0.0)
                    return s;
            }
        }
        if (auto* peer = getPeer())
        {
            const double s = peer->getPlatformScaleFactor();
            if (s > 0.0)
                return s;
        }
        return nativeScaleFactor > 0.0 ? nativeScaleFactor : 1.0;
       #endif
    }

    double getPhysicalToLogicalScale() const
    {
       #if JUCE_MAC
        return 1.0;
       #else
        return getPlatformDpiScale() * juce::jmax (0.1, (double) getDesktopScaleFactor());
       #endif
    }

    void checkBounds (juce::Rectangle<int>& bounds,
                      const juce::Rectangle<int>&,
                      const juce::Rectangle<int>&,
                      bool, bool, bool, bool) override
    {
        if (! created || resizingFromPlugin)
            return;

        auto* clapGui = instance.getGuiExtension();
        const auto* clapPlugin = instance.getClapPlugin();
        if (clapGui == nullptr || clapPlugin == nullptr || clapGui->adjust_size == nullptr || ! canPluginResize())
            return;

        const double scale = getPhysicalToLogicalScale();
        const auto rawW = (uint32_t) juce::jmax (1, juce::roundToInt ((double) bounds.getWidth() * scale));
        const auto rawH = (uint32_t) juce::jmax (1, juce::roundToInt ((double) bounds.getHeight() * scale));
        uint32_t adjW = rawW;
        uint32_t adjH = rawH;

        if (clapGui->adjust_size (clapPlugin, &adjW, &adjH) && (adjW != rawW || adjH != rawH))
        {
            bounds.setSize (juce::jmax (100, juce::roundToInt ((double) adjW / scale)),
                            juce::jmax (80,  juce::roundToInt ((double) adjH / scale)));
        }
    }

    void clampPhysicalSizeToWorkArea (uint32_t& physW, uint32_t& physH, bool applyToPlugin)
    {
        if (physW == 0 || physH == 0)
            return;

        auto* clapGui = instance.getGuiExtension();
        const auto* clapPlugin = instance.getClapPlugin();
        if (clapGui == nullptr || clapPlugin == nullptr || ! canPluginResize() || clapGui->set_size == nullptr)
            return;

        const auto screenRect = getTopLevelComponent() != nullptr ? getTopLevelComponent()->getScreenBounds()
                                                                  : getScreenBounds();
        const auto* disp = juce::Desktop::getInstance().getDisplays().getDisplayForRect (screenRect);
        if (disp == nullptr)
            disp = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay();

        if (disp == nullptr || disp->scale <= 0.0)
            return;

        const double dispScale = disp->scale;
        const uint32_t maxPhysW = (uint32_t) juce::jmax (320, juce::roundToInt ((double) disp->userArea.getWidth() * dispScale * 0.92));
        const uint32_t maxPhysH = (uint32_t) juce::jmax (240, juce::roundToInt ((double) juce::jmax (240, disp->userArea.getHeight() - 48) * dispScale * 0.90));

        if (physW <= maxPhysW && physH <= maxPhysH)
            return;

        uint32_t fitW = juce::jmin (physW, maxPhysW);
        uint32_t fitH = juce::jmin (physH, maxPhysH);
        if (clapGui->adjust_size != nullptr)
            clapGui->adjust_size (clapPlugin, &fitW, &fitH);

        if (applyToPlugin && clapGui->set_size (clapPlugin, fitW, fitH))
        {
            physW = fitW;
            physH = fitH;
            if (clapGui->get_size != nullptr)
            {
                uint32_t queriedW = 0, queriedH = 0;
                if (clapGui->get_size (clapPlugin, &queriedW, &queriedH) && queriedW > 0 && queriedH > 0)
                {
                    physW = queriedW;
                    physH = queriedH;
                }
            }
        }
        else if (! applyToPlugin)
        {
            physW = fitW;
            physH = fitH;
        }
    }

    void applyPhysicalSize (uint32_t physW, uint32_t physH, bool allowClamp)
    {
        if (physW == 0 || physH == 0)
            return;

        if (allowClamp)
            clampPhysicalSizeToWorkArea (physW, physH, true);

        const double scale = getPhysicalToLogicalScale();
        const int logicalW = juce::jmax (100, juce::roundToInt ((double) physW / scale));
        const int logicalH = juce::jmax (80,  juce::roundToInt ((double) physH / scale));

        const juce::ScopedValueSetter<bool> guard (resizingFromPlugin, true);
        setSize (logicalW, logicalH);
        if (embedder != nullptr)
        {
            embedder->setBounds (getLocalBounds());
           #if JUCE_WINDOWS
            embedder->updateHWNDBounds();
           #endif
        }
    }

    void reapplyScaleAndSyncSize()
    {
        if (! created || ! attached || attaching)
            return;

        auto* clapGui = instance.getGuiExtension();
        const auto* clapPlugin = instance.getClapPlugin();
        if (clapGui == nullptr || clapPlugin == nullptr)
            return;

       #if ! JUCE_MAC
        if (clapGui->set_scale != nullptr)
            clapGui->set_scale (clapPlugin, getPlatformDpiScale());
       #endif

        uint32_t physW = 0, physH = 0;
        if (clapGui->get_size != nullptr && clapGui->get_size (clapPlugin, &physW, &physH) && physW > 0 && physH > 0)
            applyPhysicalSize (physW, physH, true);
        else if (embedder != nullptr)
        {
            embedder->setBounds (getLocalBounds());
           #if JUCE_WINDOWS
            embedder->updateHWNDBounds();
           #endif
        }
    }

    void attachIfNeeded()
    {
        if (! created || attached)
            return;

        auto* clapGui = instance.getGuiExtension();
        const auto* clapPlugin = instance.getClapPlugin();
        if (clapGui == nullptr || clapPlugin == nullptr)
            return;

        const juce::ScopedValueSetter<bool> attachingScope (attaching, true);
        pendingAttachWidth = 0;
        pendingAttachHeight = 0;

       #if JUCE_WINDOWS
        if (embedder != nullptr)
        {
            embedder->setBounds (getLocalBounds());
            embedder->updateHWNDBounds();
        }

        if (embedder != nullptr && embedder->getHWND() != nullptr && clapGui->set_parent != nullptr)
        {
            clap_window_t window {};
            window.api = windowApi;
            window.win32 = embedder->getHWND();
            clapGui->set_parent (clapPlugin, &window);
        }
       #elif JUCE_MAC
        if (cocoaView != nullptr && clapGui->set_parent != nullptr)
        {
            clap_window_t window {};
            window.api = windowApi;
            window.cocoa = cocoaView;
            clapGui->set_parent (clapPlugin, &window);
        }
       #endif

       #if ! JUCE_MAC
        if (clapGui->set_scale != nullptr)
            clapGui->set_scale (clapPlugin, getPlatformDpiScale());
       #endif

        attached = true;

        if (clapGui->show != nullptr)
            clapGui->show (clapPlugin);

        uint32_t physW = 0, physH = 0;
        if (clapGui->get_size != nullptr)
            clapGui->get_size (clapPlugin, &physW, &physH);

        if ((physW == 0 || physH == 0) && pendingAttachWidth > 0 && pendingAttachHeight > 0)
        {
            physW = pendingAttachWidth;
            physH = pendingAttachHeight;
        }

       #if JUCE_WINDOWS
        if ((physW == 0 || physH == 0) && embedder != nullptr)
        {
            if (HWND parentHwnd = (HWND) embedder->getHWND())
            {
                if (HWND childHwnd = ::GetWindow (parentHwnd, GW_CHILD))
                {
                    RECT rc {};
                    if (::GetWindowRect (childHwnd, &rc) && (rc.right > rc.left) && (rc.bottom > rc.top))
                    {
                        physW = (uint32_t) (rc.right - rc.left);
                        physH = (uint32_t) (rc.bottom - rc.top);
                    }
                }
            }
        }
       #endif

        clampPhysicalSizeToWorkArea (physW, physH, true);
        instance.clearPendingGuiResize();
        updateResizeCapabilities();

        if (physW > 0 && physH > 0)
            applyPhysicalSize (physW, physH, false);

        const double dpiScale = getPlatformDpiScale();
        const double desktopScale = juce::jmax (0.1, (double) getDesktopScaleFactor());
        logToFile ("[CLAP GUI] " + instance.getName()
                   + " dpiScale=" + juce::String (dpiScale, 2)
                   + " desktopScale=" + juce::String (desktopScale, 2)
                   + " combinedScale=" + juce::String (dpiScale * desktopScale, 2)
                   + " phys=" + juce::String ((int) physW) + "x" + juce::String ((int) physH)
                   + " logical=" + juce::String (getWidth()) + "x" + juce::String (getHeight()));

       #if JUCE_WINDOWS
        if (embedder != nullptr)
            embedder->updateHWNDBounds();
       #endif
    }

   #if JUCE_WINDOWS
    struct Win32ViewComponent final : public juce::HWNDComponent
    {
        Win32ViewComponent()
        {
            setOpaque (true);
            inner.addToDesktop (0);
            if (auto* peer = inner.getPeer())
                setHWND (peer->getNativeHandle());
        }

        ~Win32ViewComponent() override
        {
            setHWND (nullptr);
            inner.removeFromDesktop();
        }

        void paint (juce::Graphics& g) override { g.fillAll (juce::Colours::black); }

    private:
        struct Inner final : public juce::Component
        {
            Inner() { setOpaque (true); }
            void paint (juce::Graphics& g) override { g.fillAll (juce::Colours::black); }
        };
        Inner inner;
    };
   #endif

    PluginInstance& instance;
    const char* windowApi = nullptr;
    bool created = false;
    bool attached = false;
    bool attaching = false;
    bool resizingFromPlugin = false;
    uint32_t pendingAttachWidth = 0, pendingAttachHeight = 0;

   #if ! JUCE_MAC
    double nativeScaleFactor = 1.0;
    juce::NativeScaleFactorNotifier scaleNotifier;
   #endif

   #if JUCE_WINDOWS
    std::unique_ptr<Win32ViewComponent> embedder;
   #elif JUCE_MAC
    std::unique_ptr<juce::Component> embedder;
    void* cocoaView = nullptr;
   #endif
};

juce::AudioProcessorEditor* PluginInstance::createEditor()
{
    if (guiExtension == nullptr)
        return nullptr;

    return new Editor (*this);
}

void PluginInstance::refreshEditorResizeConstraints()
{
    if (auto* editor = dynamic_cast<Editor*> (getActiveEditor()))
        editor->updateResizeCapabilities();
}

bool PluginInstance::resizeEditorTo (uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0)
        return false;

    if (auto* editor = dynamic_cast<Editor*> (getActiveEditor()))
    {
        editor->applyPluginRequestedSize (width, height);
        return true;
    }

    if (auto* editor = getActiveEditor())
    {
        editor->setSize ((int) width, (int) height);
        return true;
    }

    return false;
}

//==============================================================================
std::unique_ptr<juce::AudioPluginInstance> createClapInstance (const juce::String& filePath,
                                                              const juce::String& pluginId,
                                                              double sampleRate,
                                                              int blockSize,
                                                              juce::String& errorMessage)
{
    const juce::File file (filePath);

    if (! file.exists())
    {
        errorMessage = "CLAP file not found: " + filePath;
        return nullptr;
    }

    auto module = acquireModule (file.getFullPathName());

    if (module == nullptr)
    {
        errorMessage = "Not a CLAP binary (clap_entry missing): " + filePath;
        return nullptr;
    }

    const auto* factory = module->getPluginFactory();

    if (factory == nullptr || factory->create_plugin == nullptr)
    {
        errorMessage = "CLAP factory missing: " + filePath;
        return nullptr;
    }

    auto context = std::make_unique<HostContext>();
    const auto* created = factory->create_plugin (factory, &context->host, pluginId.toRawUTF8());

    if (created == nullptr)
    {
        errorMessage = "CLAP plugin id not found: " + pluginId;
        return nullptr;
    }

    if (created->init == nullptr || ! created->init (created))
    {
        if (created->destroy != nullptr)
            created->destroy (created);

        errorMessage = "CLAP plugin init() failed: " + pluginId;
        return nullptr;
    }

    PluginInstance::BusesProperties buses;

    const auto* audioPorts = static_cast<const clap_plugin_audio_ports_t*> (
        created->get_extension (created, CLAP_EXT_AUDIO_PORTS));

    if (audioPorts != nullptr && audioPorts->count != nullptr)
    {
        const auto numIns = audioPorts->count (created, true);

        for (uint32_t i = 0; i < numIns; ++i)
        {
            clap_audio_port_info_t info {};

            if (! audioPorts->get (created, i, true, &info) || info.channel_count == 0)
                continue;

            const juce::String name = clapString (info.name).isNotEmpty()
                                          ? clapString (info.name)
                                          : "Input " + juce::String ((int) i + 1);

            buses = buses.withInput (name,
                                     juce::AudioChannelSet::canonicalChannelSet ((int) info.channel_count),
                                     (info.flags & CLAP_AUDIO_PORT_IS_MAIN) != 0);
        }

        const auto numOuts = audioPorts->count (created, false);

        for (uint32_t i = 0; i < numOuts; ++i)
        {
            clap_audio_port_info_t info {};

            if (! audioPorts->get (created, i, false, &info) || info.channel_count == 0)
                continue;

            const juce::String name = clapString (info.name).isNotEmpty()
                                          ? clapString (info.name)
                                          : "Output " + juce::String ((int) i + 1);

            buses = buses.withOutput (name,
                                      juce::AudioChannelSet::canonicalChannelSet ((int) info.channel_count),
                                      (info.flags & CLAP_AUDIO_PORT_IS_MAIN) != 0);
        }
    }

    auto instance = std::make_unique<PluginInstance> (buses, std::move (context), module,
                                                      created, created->desc,
                                                      sampleRate, blockSize);

    instance->finishSetup (pluginId, file);
    return instance;
}

} // namespace FanfareClap

#endif // FANFARE_CLAP_HOSTING
