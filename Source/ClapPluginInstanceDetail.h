/*
  ==============================================================================

   Fanfare - CLAP instance internals

   Private header shared by ClapPluginInstance.cpp (audio, parameters, state)
   and ClapPluginInstanceHost.cpp (host callbacks, editor, factory). Not part of
   any public surface.

   Fanfare - GPL-3.0-or-later.

  ==============================================================================
*/

#pragma once

#include <JuceHeader.h>

#if FANFARE_CLAP_HOSTING

#include "ClapHostModule.h"

#include <atomic>
#include <memory>
#include <vector>

#if JUCE_MAC
 #include "ClapMacGuiHelper.h"
#endif

namespace FanfareClap
{

//==============================================================================
union EventSlot
{
    clap_event_header_t header;
    clap_event_note_t note;
    clap_event_note_expression_t noteExpression;
    clap_event_midi_t midi;
    clap_event_midi_sysex_t midiSysex;
    clap_event_param_value_t paramValue;
    clap_event_param_mod_t paramMod;
    clap_event_param_gesture_t paramGesture;
    clap_event_transport_t transport;
};

struct PortInfo
{
    clap_id id = CLAP_INVALID_ID;
    uint32_t channels = 0;
    uint32_t flags = 0;
    clap_id inPlacePair = CLAP_INVALID_ID;
};

constexpr uint32_t kMaxInputEvents  = 2048;
constexpr uint32_t kMaxOutputEvents = 512;

//==============================================================================
class PluginInstance;

/** Everything a plug-in can reach back into; lives as long as the instance. */
struct HostContext
{
    HostContext();

    clap_host_t host {};
    PluginInstance* owner = nullptr;

    clap_host_thread_check_t threadCheck {};
    clap_host_log_t log {};
    clap_host_params_t params {};
    clap_host_note_ports_t notePorts {};
    clap_host_audio_ports_t audioPorts {};
    clap_host_gui_t gui {};
    clap_host_latency_t latency {};
    clap_host_tail_t tail {};
    clap_host_state_t state {};

    juce::String name, url;
};

//==============================================================================
class PluginParameter final : public juce::HostedAudioProcessorParameter
{
public:
    PluginParameter (PluginInstance& ownerToUse, const clap_param_info_t& infoToUse);

    float getValue() const override;
    void setValue (float newValue) override;
    float getDefaultValue() const override;
    juce::String getName (int maximumStringLength) const override;
    juce::String getLabel() const override;
    juce::String getText (float value, int maximumStringLength) const override;
    float getValueForText (const juce::String& text) const override;
    juce::String getParameterID() const override;
    bool isAutomatable() const override;
    bool isDiscrete() const override;
    int getNumSteps() const override;

    void setNormalisedFromPlugin (float newValue);
    void updateCachedInfo (const clap_param_info_t& newInfo) { info = newInfo; }
    double normalisedToPlain (float normalised) const noexcept;
    float plainToNormalised (double plain) const noexcept;

    clap_id getClapId() const noexcept { return info.id; }

private:
    PluginInstance& owner;
    clap_param_info_t info {};
    std::atomic<float> cached { 0.0f };
    std::atomic<bool> updatingFromPlugin { false };
};

//==============================================================================
/** juce::AudioPluginInstance driving one clap_plugin_t. */
class PluginInstance final : public juce::AudioPluginInstance
{
public:
    // juce::AudioProcessor::BusesProperties is protected, so re-publish it here
    // for the free factory function in ClapPluginInstanceHost.cpp.
    using BusesProperties = juce::AudioProcessor::BusesProperties;

    PluginInstance (const BusesProperties& busProperties,
                    std::unique_ptr<HostContext> context,
                    std::shared_ptr<Module> moduleToUse,
                    const clap_plugin_t* createdPlugin,
                    const clap_plugin_descriptor_t* descriptor,
                    double initialSampleRate,
                    int initialBufferSize);

    ~PluginInstance() override;

    /** Ports, parameters and metadata are only queryable once we exist. */
    void finishSetup (const juce::String& pluginIdToUse, const juce::File& file);

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;
    void processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages) override;

    const juce::String getName() const override { return pluginName; }
    bool acceptsMidi() const override { return hasNoteInput; }
    bool producesMidi() const override { return hasNoteOutput; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override;
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return pluginName; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;
    bool hasEditor() const override { return guiExtension != nullptr; }
    juce::AudioProcessorEditor* createEditor() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void fillInPluginDescription (juce::PluginDescription& description) const override;

    //==========================================================================
    // Used by PluginParameter and the host callbacks.
    double getPlainParameterValue (clap_id paramId) const;
    void setParameterFromHost (clap_id paramId, double plainValue);
    juce::String getParameterText (clap_id paramId, double plainValue, int maxChars) const;
    bool getParameterValueFromText (clap_id paramId, const juce::String& text, double& out) const;

    void scheduleMainThreadWork();
    void scheduleOnMainThread();
    void drainMainThreadWork();
    bool isAlive() const noexcept { return alive.load (std::memory_order_acquire); }

    void restartPlugin();
    void scheduleRestart();
    void scheduleFlush();
    void scheduleParameterRescan();
    void scheduleLatencyUpdate();
    void scheduleTailUpdate();
    void scheduleGuiResize();
    void clearPendingGuiResize() noexcept;
    void scheduleGuiHintsChanged();
    void scheduleGuiClose (bool destroyed);
    bool requestGuiShow (bool shouldShow);
    bool resizeEditorTo (uint32_t width, uint32_t height);
    void refreshEditorResizeConstraints();

    const clap_plugin_t* getClapPlugin() const noexcept { return plugin; }
    const clap_plugin_gui_t* getGuiExtension() const noexcept { return guiExtension; }

    /** Host bridge state, touched by the C callbacks in ClapPluginInstanceHost.cpp. */
    uint32_t numInputEvents = 0;
    uint32_t numOutputEvents = 0;
    std::vector<const clap_event_header_t*> inputEventPointers;
    std::vector<EventSlot> outputEventStorage;

    std::atomic<bool> pendingGuiClosed { false };
    std::atomic<uint32_t> requestedWidth { 0 }, requestedHeight { 0 };

   #if JUCE_WINDOWS
   #endif

    class Editor;

private:
    void activatePlugin (double sampleRate, int blockSize);
    void deactivatePlugin();
    void rebuildParameterInfo();
    void seedParameterValues();
    void buildParameterEvents();
    void deliverPendingParameterChanges (bool viaFlush);
    void handleOutputEvents (juce::MidiBuffer& midiMessages, int numSamples);
    void updateTransportEvent();
    float normalisedFor (const clap_param_info_t& info, double plain) const;
    bool showEditor (bool shouldShow);

    std::unique_ptr<HostContext> hostContext;
    std::shared_ptr<Module> module;
    const clap_plugin_t* plugin = nullptr;

    const clap_plugin_audio_ports_t* audioPortsExtension = nullptr;
    const clap_plugin_note_ports_t* notePortsExtension = nullptr;
    const clap_plugin_params_t* paramsExtension = nullptr;
    const clap_plugin_state_t* stateExtension = nullptr;
    const clap_plugin_gui_t* guiExtension = nullptr;
    const clap_plugin_latency_t* latencyExtension = nullptr;
    const clap_plugin_tail_t* tailExtension = nullptr;

    juce::String pluginName, pluginIdString, fileIdentifier, vendorString, versionString;
    juce::String categoryString;
    juce::File pluginFile;
    bool isInstrument = false;
    bool hasNoteInput = false;
    bool hasNoteOutput = false;

    std::vector<PortInfo> inputPorts, outputPorts;
    std::vector<uint32_t> inputPortDialects, outputPortDialects;

    juce::HashMap<clap_id, PluginParameter*> parameterById;
    juce::CriticalSection parameterLock;

    juce::AudioBuffer<float> fallbackBuffer, outputScratch, silenceBuffer;
    std::vector<clap_audio_buffer_t> clapInputs, clapOutputs;
    std::vector<std::vector<float*>> inputChannelPointers, outputChannelPointers;

    std::vector<EventSlot> inputEventStorage;
    clap_input_events_t inputEventsInterface {};
    clap_output_events_t outputEventsInterface {};

    struct PendingParameter
    {
        clap_id id = 0;
        double value = 0.0;
    };
    static constexpr int kParamFifoCapacity = 512;
    juce::AbstractFifo pendingParamFifo { kParamFifoCapacity };
    PendingParameter pendingParamRing[kParamFifoCapacity] {};
    juce::CriticalSection pendingWriteLock;

    juce::AbstractFifo outputParamFifo { kParamFifoCapacity };
    PendingParameter outputParamRing[kParamFifoCapacity] {};

    juce::SpinLock processLock;

    clap_event_transport_t transportEvent {};
    bool transportValid = false;

    double currentSampleRate = 44100.0;
    int currentBlockSize = 512;
    int64_t steadyTime = 0;
    bool active = false;
    bool startedProcessing = false;
    std::atomic<bool> alive { true };

    struct MainThreadPump final : public juce::AsyncUpdater
    {
        explicit MainThreadPump (PluginInstance& instanceToUse) : instance (instanceToUse) {}
        ~MainThreadPump() override { cancelPendingUpdate(); }
        void handleAsyncUpdate() override { instance.drainMainThreadWork(); }
        PluginInstance& instance;
    };
    std::unique_ptr<MainThreadPump> mainThreadPump;

    std::atomic<bool> pendingOnMainThread { false };
    std::atomic<bool> pendingRestart { false };
    std::atomic<bool> pendingFlush { false };
    std::atomic<bool> pendingParameterRescan { false };
    std::atomic<bool> pendingLatencyUpdate { false };
    std::atomic<bool> pendingTailUpdate { false };
    std::atomic<bool> pendingGuiResize { false };
    std::atomic<bool> pendingGuiHintsChanged { false };
    std::atomic<bool> pendingGuiShow { false };
    std::atomic<bool> pendingGuiShouldShow { false };
    std::atomic<bool> pendingGuiDestroyed { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginInstance)
};

/** Creates a live instance of one plug-in inside a .clap binary. */
std::unique_ptr<juce::AudioPluginInstance> createClapInstance (const juce::String& filePath,
                                                               const juce::String& pluginId,
                                                               double sampleRate,
                                                               int blockSize,
                                                               juce::String& errorMessage);

//==============================================================================
// Event list / stream callbacks handed to the plug-in. Defined in
// ClapPluginInstanceHost.cpp, declared here because the instance constructor
// wires them up.
uint32_t CLAP_ABI inputEventsSize (const clap_input_events_t* list);
const clap_event_header_t* CLAP_ABI inputEventsGet (const clap_input_events_t* list, uint32_t index);
bool CLAP_ABI outputEventsTryPush (const clap_output_events_t* list, const clap_event_header_t* event);
int64_t CLAP_ABI ostreamWrite (const clap_ostream_t* stream, const void* buffer, uint64_t size);
int64_t CLAP_ABI istreamRead (const clap_istream_t* stream, void* buffer, uint64_t size);

} // namespace FanfareClap

#endif // FANFARE_CLAP_HOSTING
