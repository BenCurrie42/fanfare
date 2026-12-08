/*
  ==============================================================================

   Fanfare - CLAP instance: audio, parameters, state, transport

   Fanfare - GPL-3.0-or-later.

  ==============================================================================
*/

#include "ClapPluginInstanceDetail.h"

#if FANFARE_CLAP_HOSTING

#include <cstring>
#include <limits>

namespace FanfareClap
{

namespace
{
float normalisedOf (double plain, double minValue, double maxValue)
{
    const auto range = maxValue - minValue;

    if (range <= 0.0)
        return 0.0f;

    return (float) juce::jlimit (0.0, 1.0, (plain - minValue) / range);
}
} // namespace

//==============================================================================
PluginParameter::PluginParameter (PluginInstance& ownerToUse, const clap_param_info_t& infoToUse)
    : owner (ownerToUse), info (infoToUse)
{
    cached.store (normalisedOf (info.default_value, info.min_value, info.max_value),
                  std::memory_order_relaxed);
}

double PluginParameter::normalisedToPlain (float normalised) const noexcept
{
    const auto range = info.max_value - info.min_value;
    return info.min_value + juce::jlimit (0.0, 1.0, (double) normalised) * range;
}

float PluginParameter::plainToNormalised (double plain) const noexcept
{
    return normalisedOf (plain, info.min_value, info.max_value);
}

float PluginParameter::getValue() const
{
    return cached.load (std::memory_order_relaxed);
}

void PluginParameter::setValue (float newValue)
{
    if (updatingFromPlugin.load (std::memory_order_acquire))
        return;

    const auto clamped = juce::jlimit (0.0f, 1.0f, newValue);
    cached.store (clamped, std::memory_order_relaxed);
    owner.setParameterFromHost (info.id, normalisedToPlain (clamped));
}

void PluginParameter::setNormalisedFromPlugin (float newValue)
{
    const auto clamped = juce::jlimit (0.0f, 1.0f, newValue);
    updatingFromPlugin.store (true, std::memory_order_release);
    cached.store (clamped, std::memory_order_relaxed);
    setValueNotifyingHost (clamped);
    updatingFromPlugin.store (false, std::memory_order_release);
}

float PluginParameter::getDefaultValue() const
{
    return normalisedOf (info.default_value, info.min_value, info.max_value);
}

juce::String PluginParameter::getName (int maximumStringLength) const
{
    juce::String text = clapString (info.name);

    if (text.isEmpty())
        text = "Parameter " + juce::String ((juce::int64) info.id);

    return maximumStringLength > 0 ? text.substring (0, maximumStringLength) : text;
}

juce::String PluginParameter::getLabel() const
{
    return clapString (info.module);
}

juce::String PluginParameter::getText (float value, int maximumStringLength) const
{
    return owner.getParameterText (info.id, normalisedToPlain (value), maximumStringLength);
}

float PluginParameter::getValueForText (const juce::String& text) const
{
    double plain = info.default_value;
    owner.getParameterValueFromText (info.id, text, plain);
    return normalisedOf (plain, info.min_value, info.max_value);
}

juce::String PluginParameter::getParameterID() const
{
    return juce::String ((juce::int64) info.id);
}

bool PluginParameter::isAutomatable() const
{
    return (info.flags & CLAP_PARAM_IS_READONLY) == 0;
}

bool PluginParameter::isDiscrete() const
{
    return (info.flags & (CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM)) != 0;
}

int PluginParameter::getNumSteps() const
{
    if (! isDiscrete())
        return juce::AudioProcessorParameter::getNumSteps();

    const auto steps = (int) std::llround (info.max_value - info.min_value) + 1;
    return juce::jmax (2, steps);
}

//==============================================================================
PluginInstance::PluginInstance (const BusesProperties& busProperties,
                                std::unique_ptr<HostContext> context,
                                std::shared_ptr<Module> moduleToUse,
                                const clap_plugin_t* createdPlugin,
                                const clap_plugin_descriptor_t* descriptor,
                                double initialSampleRate,
                                int initialBufferSize)
    : juce::AudioPluginInstance (busProperties),
      hostContext (std::move (context)),
      module (std::move (moduleToUse)),
      plugin (createdPlugin)
{
    currentSampleRate = initialSampleRate > 0.0 ? initialSampleRate : 44100.0;
    currentBlockSize = juce::jmax (16, initialBufferSize);
    setRateAndBufferSizeDetails (currentSampleRate, currentBlockSize);

    mainThreadPump = std::make_unique<MainThreadPump> (*this);

    if (descriptor != nullptr)
    {
        pluginName = clapString (descriptor->name);

        if (pluginName.isEmpty())
            pluginName = "CLAP Plugin";

        vendorString = clapString (descriptor->vendor);
        versionString = clapString (descriptor->version);

        for (const char* const* feature = descriptor->features;
             feature != nullptr && *feature != nullptr; ++feature)
        {
            const juce::String text (*feature);

            if (text == CLAP_PLUGIN_FEATURE_INSTRUMENT || text == CLAP_PLUGIN_FEATURE_SYNTHESIZER)
                isInstrument = true;
        }
    }

    inputEventStorage.resize (kMaxInputEvents);
    inputEventPointers.resize (kMaxInputEvents);
    outputEventStorage.resize (kMaxOutputEvents);

    inputEventsInterface.ctx = this;
    inputEventsInterface.size = &inputEventsSize;
    inputEventsInterface.get = &inputEventsGet;
    outputEventsInterface.ctx = this;
    outputEventsInterface.try_push = &outputEventsTryPush;
}

PluginInstance::~PluginInstance()
{
    alive.store (false, std::memory_order_release);

    if (mainThreadPump != nullptr)
        mainThreadPump->cancelPendingUpdate();

    {
        const juce::SpinLock::ScopedLockType lock (processLock);
        deactivatePlugin();

        if (plugin != nullptr)
        {
            if (plugin->destroy != nullptr)
                plugin->destroy (plugin);

            plugin = nullptr;
        }
    }

    parameterById.clear();
}

void PluginInstance::finishSetup (const juce::String& pluginIdToUse, const juce::File& file)
{
    pluginIdString = pluginIdToUse;
    pluginFile = file;
    fileIdentifier = file.getFullPathName() + "#" + pluginIdToUse;

    if (plugin == nullptr)
        return;

    if (hostContext != nullptr)
    {
        hostContext->owner = this;
        hostContext->name = pluginName;
    }

    audioPortsExtension = static_cast<const clap_plugin_audio_ports_t*> (
        plugin->get_extension (plugin, CLAP_EXT_AUDIO_PORTS));
    notePortsExtension = static_cast<const clap_plugin_note_ports_t*> (
        plugin->get_extension (plugin, CLAP_EXT_NOTE_PORTS));
    paramsExtension = static_cast<const clap_plugin_params_t*> (
        plugin->get_extension (plugin, CLAP_EXT_PARAMS));
    stateExtension = static_cast<const clap_plugin_state_t*> (
        plugin->get_extension (plugin, CLAP_EXT_STATE));
    guiExtension = static_cast<const clap_plugin_gui_t*> (
        plugin->get_extension (plugin, CLAP_EXT_GUI));
    latencyExtension = static_cast<const clap_plugin_latency_t*> (
        plugin->get_extension (plugin, CLAP_EXT_LATENCY));
    tailExtension = static_cast<const clap_plugin_tail_t*> (
        plugin->get_extension (plugin, CLAP_EXT_TAIL));

    if (audioPortsExtension != nullptr && audioPortsExtension->count != nullptr)
    {
        const auto numIns = audioPortsExtension->count (plugin, true);

        for (uint32_t i = 0; i < numIns; ++i)
        {
            clap_audio_port_info_t info {};

            if (! audioPortsExtension->get (plugin, i, true, &info))
                continue;

            PortInfo port;
            port.id = info.id;
            port.channels = info.channel_count;
            port.flags = info.flags;
            port.inPlacePair = info.in_place_pair;
            inputPorts.push_back (port);
        }

        const auto numOuts = audioPortsExtension->count (plugin, false);

        for (uint32_t i = 0; i < numOuts; ++i)
        {
            clap_audio_port_info_t info {};

            if (! audioPortsExtension->get (plugin, i, false, &info))
                continue;

            PortInfo port;
            port.id = info.id;
            port.channels = info.channel_count;
            port.flags = info.flags;
            port.inPlacePair = info.in_place_pair;
            outputPorts.push_back (port);
        }
    }

    if (notePortsExtension != nullptr && notePortsExtension->count != nullptr)
    {
        const auto numIns = notePortsExtension->count (plugin, true);

        for (uint32_t i = 0; i < numIns; ++i)
        {
            clap_note_port_info_t info {};

            if (! notePortsExtension->get (plugin, i, true, &info))
                continue;

            inputPortDialects.push_back (info.supported_dialects);
            hasNoteInput = true;
        }

        const auto numOuts = notePortsExtension->count (plugin, false);

        for (uint32_t i = 0; i < numOuts; ++i)
        {
            clap_note_port_info_t info {};

            if (! notePortsExtension->get (plugin, i, false, &info))
                continue;

            outputPortDialects.push_back (info.supported_dialects);
            hasNoteOutput = true;
        }
    }

    if (paramsExtension != nullptr)
        rebuildParameterInfo();

    if (auto* descriptor = plugin->desc)
    {
        for (const char* const* feature = descriptor->features;
             feature != nullptr && *feature != nullptr; ++feature)
        {
            const juce::String text (*feature);

            if (text == CLAP_PLUGIN_FEATURE_ANALYZER)
                categoryString = "Analyzer";
            else if ((text == CLAP_PLUGIN_FEATURE_AUDIO_EFFECT || text == CLAP_PLUGIN_FEATURE_NOTE_EFFECT)
                     && categoryString.isEmpty())
                categoryString = "Fx";
        }
    }

    if (categoryString.isEmpty())
        categoryString = isInstrument ? "Instrument" : juce::String ("Fx");
}

float PluginInstance::normalisedFor (const clap_param_info_t& info, double plain) const
{
    return normalisedOf (plain, info.min_value, info.max_value);
}

void PluginInstance::rebuildParameterInfo()
{
    if (paramsExtension == nullptr || plugin == nullptr || paramsExtension->count == nullptr)
        return;

    const juce::ScopedLock sl (parameterLock);
    const auto count = paramsExtension->count (plugin);

    for (uint32_t i = 0; i < count; ++i)
    {
        clap_param_info_t info {};

        if (! paramsExtension->get_info (plugin, i, &info))
            continue;

        if (auto* existing = parameterById[info.id])
        {
            existing->updateCachedInfo (info);
            continue;
        }

        auto parameter = std::make_unique<PluginParameter> (*this, info);
        auto* raw = parameter.get();
        addHostedParameter (std::move (parameter));
        parameterById.set (info.id, raw);
    }

    seedParameterValues();
}

void PluginInstance::seedParameterValues()
{
    if (paramsExtension == nullptr || plugin == nullptr || paramsExtension->count == nullptr)
        return;

    const auto count = paramsExtension->count (plugin);

    for (uint32_t i = 0; i < count; ++i)
    {
        clap_param_info_t info {};

        if (! paramsExtension->get_info (plugin, i, &info))
            continue;

        auto* parameter = parameterById[info.id];

        if (parameter == nullptr)
            continue;

        double plain = 0.0;

        if (paramsExtension->get_value != nullptr && paramsExtension->get_value (plugin, info.id, &plain))
            parameter->setNormalisedFromPlugin (normalisedFor (info, plain));
    }
}

double PluginInstance::getPlainParameterValue (clap_id paramId) const
{
    if (paramsExtension != nullptr && plugin != nullptr && paramsExtension->get_value != nullptr)
    {
        double value = 0.0;

        if (paramsExtension->get_value (plugin, paramId, &value))
            return value;
    }

    return 0.0;
}

void PluginInstance::setParameterFromHost (clap_id paramId, double plainValue)
{
    {
        const juce::ScopedLock sl (pendingWriteLock);
        int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
        pendingParamFifo.prepareToWrite (1, start1, size1, start2, size2);
        if (size1 > 0)
        {
            pendingParamRing[start1] = { paramId, plainValue };
            pendingParamFifo.finishedWrite (1);
        }
    }

    if (! active)
        deliverPendingParameterChanges (true);
    else
        scheduleMainThreadWork();
}

juce::String PluginInstance::getParameterText (clap_id paramId, double plainValue, int maxChars) const
{
    juce::String result;

    if (paramsExtension != nullptr && paramsExtension->value_to_text != nullptr && plugin != nullptr)
    {
        char buffer[256] = {};

        if (paramsExtension->value_to_text (plugin, paramId, plainValue, buffer, sizeof (buffer)))
            result = clapString (buffer);
    }

    if (result.isEmpty())
        result = juce::String (plainValue, 3);

    return maxChars > 0 ? result.substring (0, maxChars) : result;
}

bool PluginInstance::getParameterValueFromText (clap_id paramId, const juce::String& text, double& out) const
{
    if (paramsExtension != nullptr && paramsExtension->text_to_value != nullptr && plugin != nullptr)
        return paramsExtension->text_to_value (plugin, paramId, text.toRawUTF8(), &out);

    out = text.getDoubleValue();
    return true;
}

//==============================================================================
void PluginInstance::activatePlugin (double sampleRate, int blockSize)
{
    if (plugin == nullptr || plugin->activate == nullptr)
        return;

    if (active)
        deactivatePlugin();

    const auto frames = (uint32_t) juce::jlimit (1, 65536, blockSize);

    if (! plugin->activate (plugin, sampleRate, 1, frames))
    {
        juce::Logger::writeToLog ("[CLAP] " + pluginName + ": activate() refused");
        return;
    }

    active = true;
    startedProcessing = false;
    steadyTime = 0;

    if (latencyExtension != nullptr && latencyExtension->get != nullptr)
        setLatencySamples ((int) latencyExtension->get (plugin));
}

void PluginInstance::deactivatePlugin()
{
    if (plugin == nullptr || ! active)
        return;

    if (startedProcessing && plugin->stop_processing != nullptr)
        plugin->stop_processing (plugin);

    startedProcessing = false;

    if (plugin->deactivate != nullptr)
        plugin->deactivate (plugin);

    active = false;
}

void PluginInstance::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 44100.0;
    currentBlockSize = juce::jmax (16, samplesPerBlock);
    setRateAndBufferSizeDetails (currentSampleRate, currentBlockSize);

    const int totalIn = juce::jmax (0, getTotalNumInputChannels());
    const int totalOut = juce::jmax (0, getTotalNumOutputChannels());

    outputScratch.setSize (juce::jmax (1, totalOut), currentBlockSize, false, true, true);
    outputScratch.clear();
    silenceBuffer.setSize (1, currentBlockSize, false, true, true);
    silenceBuffer.clear();
    fallbackBuffer.setSize (juce::jmax (1, juce::jmax (totalIn, totalOut)),
                            currentBlockSize, false, true, true);

    clapInputs.assign (inputPorts.size(), {});
    clapOutputs.assign (outputPorts.size(), {});
    inputChannelPointers.assign (inputPorts.size(), {});
    outputChannelPointers.assign (outputPorts.size(), {});

    for (size_t i = 0; i < inputPorts.size(); ++i)
        inputChannelPointers[i].assign (inputPorts[i].channels, nullptr);

    for (size_t i = 0; i < outputPorts.size(); ++i)
        outputChannelPointers[i].assign (outputPorts[i].channels, nullptr);

    numInputEvents = 0;
    numOutputEvents = 0;

    {
        const juce::SpinLock::ScopedLockType lock (processLock);
        activatePlugin (currentSampleRate, currentBlockSize);
    }
    seedParameterValues();
}

void PluginInstance::releaseResources()
{
    const juce::SpinLock::ScopedLockType lock (processLock);
    deactivatePlugin();
}

void PluginInstance::buildParameterEvents()
{
    int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
    const int available = pendingParamFifo.getNumReady();
    if (available <= 0)
        return;

    const int toRead = juce::jmin (available, (int) (kMaxInputEvents - numInputEvents));
    if (toRead <= 0)
        return;

    pendingParamFifo.prepareToRead (toRead, start1, size1, start2, size2);

    auto pushPending = [this] (const PendingParameter& pending)
    {
        if (numInputEvents >= kMaxInputEvents)
            return;

        auto& slot = inputEventStorage[numInputEvents];
        std::memset (&slot, 0, sizeof (slot));
        slot.paramValue.header.size = sizeof (clap_event_param_value_t);
        slot.paramValue.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
        slot.paramValue.header.type = CLAP_EVENT_PARAM_VALUE;
        slot.paramValue.header.flags = CLAP_EVENT_IS_LIVE;
        slot.paramValue.param_id = pending.id;
        slot.paramValue.note_id = -1;
        slot.paramValue.port_index = -1;
        slot.paramValue.channel = -1;
        slot.paramValue.key = -1;
        slot.paramValue.value = pending.value;
        inputEventPointers[numInputEvents++] = &slot.header;
    };

    for (int i = 0; i < size1; ++i)
        pushPending (pendingParamRing[start1 + i]);
    for (int i = 0; i < size2; ++i)
        pushPending (pendingParamRing[start2 + i]);

    pendingParamFifo.finishedRead (size1 + size2);
}

void PluginInstance::deliverPendingParameterChanges (bool viaFlush)
{
    const juce::SpinLock::ScopedTryLockType tryLock (processLock);
    if (! tryLock.isLocked())
        return;

    if (paramsExtension == nullptr || plugin == nullptr)
    {
        pendingParamFifo.reset();
        return;
    }

    if (active && startedProcessing)
        return; // the next processBlock delivers them

    numInputEvents = 0;
    numOutputEvents = 0;
    buildParameterEvents();

    if (numInputEvents == 0)
        return;

    if (viaFlush && paramsExtension->flush != nullptr)
        paramsExtension->flush (plugin, &inputEventsInterface, &outputEventsInterface);

    numInputEvents = 0;
    numOutputEvents = 0;
}

void PluginInstance::updateTransportEvent()
{
    transportValid = false;

    auto* playHead = getPlayHead();

    if (playHead == nullptr)
        return;

    const auto position = playHead->getPosition();

    if (! position.hasValue())
        return;

    std::memset (&transportEvent, 0, sizeof (transportEvent));
    transportEvent.header.size = sizeof (clap_event_transport_t);
    transportEvent.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
    transportEvent.header.type = CLAP_EVENT_TRANSPORT;

    if (const auto bpm = position->getBpm())
    {
        transportEvent.tempo = *bpm;
        transportEvent.flags |= CLAP_TRANSPORT_HAS_TEMPO;
    }

    if (const auto beats = position->getPpqPosition())
    {
        transportEvent.song_pos_beats = (clap_beattime) std::llround (*beats * 2147483648.0);
        transportEvent.flags |= CLAP_TRANSPORT_HAS_BEATS_TIMELINE;
    }

    if (const auto seconds = position->getTimeInSeconds())
    {
        transportEvent.song_pos_seconds = (clap_sectime) std::llround (*seconds * 2147483648.0);
        transportEvent.flags |= CLAP_TRANSPORT_HAS_SECONDS_TIMELINE;
    }

    if (const auto barStart = position->getPpqPositionOfLastBarStart())
        transportEvent.bar_start = (clap_beattime) std::llround (*barStart * 2147483648.0);

    if (const auto signature = position->getTimeSignature())
    {
        transportEvent.tsig_num = (uint16_t) juce::jmax (0, signature->numerator);
        transportEvent.tsig_denom = (uint16_t) juce::jmax (0, signature->denominator);
        transportEvent.flags |= CLAP_TRANSPORT_HAS_TIME_SIGNATURE;
    }

    if (const auto loop = position->getLoopPoints())
    {
        transportEvent.loop_start_beats = (clap_beattime) std::llround (loop->ppqStart * 2147483648.0);
        transportEvent.loop_end_beats = (clap_beattime) std::llround (loop->ppqEnd * 2147483648.0);
        transportEvent.flags |= CLAP_TRANSPORT_IS_LOOP_ACTIVE;
    }

    if (position->getIsPlaying())
        transportEvent.flags |= CLAP_TRANSPORT_IS_PLAYING;

    if (position->getIsRecording())
        transportEvent.flags |= CLAP_TRANSPORT_IS_RECORDING;

    transportValid = true;
}

void PluginInstance::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    const juce::SpinLock::ScopedTryLockType tryLock (processLock);
    if (! tryLock.isLocked())
    {
        buffer.clear();
        return;
    }

    if (plugin == nullptr || plugin->process == nullptr || ! active)
        return;

    const int numSamples = buffer.getNumSamples();

    if (numSamples <= 0)
        return;

    const int totalIn = juce::jmax (0, getTotalNumInputChannels());
    const int totalOut = juce::jmax (0, getTotalNumOutputChannels());
    const int needed = juce::jmax (1, juce::jmax (totalIn, totalOut));

    auto* activeBuffer = &buffer;
    bool usingFallback = false;

    if (buffer.getNumChannels() < needed)
    {
        usingFallback = true;
        fallbackBuffer.setSize (needed, numSamples, false, true, true);
        fallbackBuffer.clear();

        const int copyChannels = juce::jmin (buffer.getNumChannels(), needed);

        for (int ch = 0; ch < copyChannels; ++ch)
            fallbackBuffer.copyFrom (ch, 0, buffer, ch, 0, numSamples);

        activeBuffer = &fallbackBuffer;
    }

    if (silenceBuffer.getNumSamples() < numSamples)
    {
        silenceBuffer.setSize (1, numSamples, false, true, true);
        silenceBuffer.clear();
    }

    if (! startedProcessing && plugin->start_processing != nullptr)
        startedProcessing = plugin->start_processing (plugin);

    int offset = 0;

    for (size_t portIndex = 0; portIndex < inputPorts.size(); ++portIndex)
    {
        auto& pointers = inputChannelPointers[portIndex];
        const auto channels = (int) inputPorts[portIndex].channels;

        for (int ch = 0; ch < channels; ++ch)
        {
            const int source = offset + ch;
            pointers[(size_t) ch] = source < activeBuffer->getNumChannels()
                                        ? activeBuffer->getWritePointer (source)
                                        : silenceBuffer.getWritePointer (0);
        }

        clapInputs[portIndex].data32 = pointers.empty() ? nullptr : pointers.data();
        clapInputs[portIndex].data64 = nullptr;
        clapInputs[portIndex].channel_count = (uint32_t) channels;
        clapInputs[portIndex].latency = 0;
        clapInputs[portIndex].constant_mask = 0;

        offset += channels;
    }

    int outOffset = 0;

    for (size_t portIndex = 0; portIndex < outputPorts.size(); ++portIndex)
    {
        auto& pointers = outputChannelPointers[portIndex];
        const auto channels = (int) outputPorts[portIndex].channels;

        const bool inPlace = portIndex < inputPorts.size()
                             && outputPorts[portIndex].inPlacePair != CLAP_INVALID_ID
                             && outputPorts[portIndex].inPlacePair == inputPorts[portIndex].id
                             && (int) inputPorts[portIndex].channels == channels;

        for (int ch = 0; ch < channels; ++ch)
        {
            const int destination = outOffset + ch;

            if (inPlace && destination < activeBuffer->getNumChannels())
            {
                pointers[(size_t) ch] = activeBuffer->getWritePointer (destination);
            }
            else if (destination < outputScratch.getNumChannels()
                     && outputScratch.getNumSamples() >= numSamples)
            {
                auto* target = outputScratch.getWritePointer (destination);
                juce::FloatVectorOperations::clear (target, numSamples);
                pointers[(size_t) ch] = target;
            }
            else
            {
                pointers[(size_t) ch] = silenceBuffer.getWritePointer (0);
            }
        }

        clapOutputs[portIndex].data32 = pointers.empty() ? nullptr : pointers.data();
        clapOutputs[portIndex].data64 = nullptr;
        clapOutputs[portIndex].channel_count = (uint32_t) channels;
        clapOutputs[portIndex].latency = 0;
        clapOutputs[portIndex].constant_mask = 0;

        outOffset += channels;
    }

    numInputEvents = 0;
    numOutputEvents = 0;
    buildParameterEvents();
    updateTransportEvent();

    if (hasNoteInput && ! midiMessages.isEmpty())
    {
        uint32_t dialect = 0;

        for (auto supported : inputPortDialects)
            dialect |= supported;

        if (dialect == 0)
            dialect = CLAP_NOTE_DIALECT_MIDI;

        const bool wantsMidi = (dialect & (CLAP_NOTE_DIALECT_MIDI | CLAP_NOTE_DIALECT_MIDI_MPE)) != 0;
        const bool wantsNotes = (dialect & CLAP_NOTE_DIALECT_CLAP) != 0;

        for (const auto metadata : midiMessages)
        {
            if (numInputEvents >= kMaxInputEvents)
                break;

            const auto message = metadata.getMessage();
            const auto time = (uint32_t) juce::jlimit (0, numSamples - 1, metadata.samplePosition);

            if (wantsMidi && message.isSysEx() && message.getSysExDataSize() > 0)
            {
                auto& slot = inputEventStorage[numInputEvents];
                std::memset (&slot, 0, sizeof (slot));
                slot.midiSysex.header.size = sizeof (clap_event_midi_sysex_t);
                slot.midiSysex.header.time = time;
                slot.midiSysex.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
                slot.midiSysex.header.type = CLAP_EVENT_MIDI_SYSEX;
                slot.midiSysex.buffer = message.getSysExData();
                slot.midiSysex.size = (uint32_t) message.getSysExDataSize();
                inputEventPointers[numInputEvents++] = &slot.header;
                continue;
            }

            if (wantsMidi && message.getRawDataSize() >= 2)
            {
                auto& slot = inputEventStorage[numInputEvents];
                std::memset (&slot, 0, sizeof (slot));
                slot.midi.header.size = sizeof (clap_event_midi_t);
                slot.midi.header.time = time;
                slot.midi.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
                slot.midi.header.type = CLAP_EVENT_MIDI;
                slot.midi.header.flags = CLAP_EVENT_IS_LIVE;
                slot.midi.data[0] = message.getRawData()[0];
                slot.midi.data[1] = message.getRawData()[1];
                slot.midi.data[2] = message.getRawDataSize() > 2 ? message.getRawData()[2] : (uint8_t) 0;
                inputEventPointers[numInputEvents++] = &slot.header;
                continue;
            }

            if (! wantsNotes)
                continue;

            if (message.isNoteOnOrOff())
            {
                auto& slot = inputEventStorage[numInputEvents];
                std::memset (&slot, 0, sizeof (slot));
                slot.note.header.size = sizeof (clap_event_note_t);
                slot.note.header.time = time;
                slot.note.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
                slot.note.header.type = message.isNoteOn() ? CLAP_EVENT_NOTE_ON : CLAP_EVENT_NOTE_OFF;
                slot.note.header.flags = CLAP_EVENT_IS_LIVE;
                slot.note.note_id = -1;
                slot.note.channel = (int16_t) (message.getChannel() - 1);
                slot.note.key = (int16_t) message.getNoteNumber();
                slot.note.velocity = (double) message.getFloatVelocity();
                inputEventPointers[numInputEvents++] = &slot.header;
            }
            else if (message.isAftertouch())
            {
                auto& slot = inputEventStorage[numInputEvents];
                std::memset (&slot, 0, sizeof (slot));
                slot.noteExpression.header.size = sizeof (clap_event_note_expression_t);
                slot.noteExpression.header.time = time;
                slot.noteExpression.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
                slot.noteExpression.header.type = CLAP_EVENT_NOTE_EXPRESSION;
                slot.noteExpression.expression_id = CLAP_NOTE_EXPRESSION_PRESSURE;
                slot.noteExpression.note_id = -1;
                slot.noteExpression.channel = (int16_t) (message.getChannel() - 1);
                slot.noteExpression.key = (int16_t) message.getNoteNumber();
                slot.noteExpression.value = (double) message.getAfterTouchValue() / 127.0;
                inputEventPointers[numInputEvents++] = &slot.header;
            }
        }
    }

    clap_process_t process {};
    process.steady_time = steadyTime;
    process.frames_count = (uint32_t) numSamples;
    process.transport = transportValid ? &transportEvent : nullptr;
    process.audio_inputs = clapInputs.empty() ? nullptr : clapInputs.data();
    process.audio_outputs = clapOutputs.empty() ? nullptr : clapOutputs.data();
    process.audio_inputs_count = (uint32_t) clapInputs.size();
    process.audio_outputs_count = (uint32_t) clapOutputs.size();
    process.in_events = &inputEventsInterface;
    process.out_events = &outputEventsInterface;

    plugin->process (plugin, &process);

    steadyTime += numSamples;

    outOffset = 0;

    for (size_t portIndex = 0; portIndex < outputPorts.size(); ++portIndex)
    {
        const auto channels = (int) outputPorts[portIndex].channels;

        const bool inPlace = portIndex < inputPorts.size()
                             && outputPorts[portIndex].inPlacePair != CLAP_INVALID_ID
                             && outputPorts[portIndex].inPlacePair == inputPorts[portIndex].id
                             && (int) inputPorts[portIndex].channels == channels;

        if (! inPlace)
        {
            for (int ch = 0; ch < channels; ++ch)
            {
                const int destination = outOffset + ch;

                if (destination < outputScratch.getNumChannels()
                    && destination < activeBuffer->getNumChannels())
                {
                    activeBuffer->copyFrom (destination, 0, outputScratch, destination, 0, numSamples);
                }
            }
        }

        outOffset += channels;
    }

    handleOutputEvents (midiMessages, numSamples);

    if (usingFallback)
    {
        const int copyChannels = juce::jmin (buffer.getNumChannels(), activeBuffer->getNumChannels());

        for (int ch = 0; ch < copyChannels; ++ch)
            buffer.copyFrom (ch, 0, *activeBuffer, ch, 0, numSamples);
    }
}

void PluginInstance::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    processBlock (buffer, midiMessages);
}

void PluginInstance::handleOutputEvents (juce::MidiBuffer& midiMessages, int numSamples)
{
    const int clampedSamples = juce::jmax (1, numSamples);

    for (uint32_t i = 0; i < numOutputEvents; ++i)
    {
        const auto& slot = outputEventStorage[i];
        const auto* header = &slot.header;

        if (header->space_id != CLAP_CORE_EVENT_SPACE_ID)
            continue;

        if (header->type == CLAP_EVENT_PARAM_VALUE)
        {
            // Never call [main-thread] params->count/get_info or JUCE host notifications
            // on the audio thread; queue for drainMainThreadWork() instead.
            int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
            outputParamFifo.prepareToWrite (1, start1, size1, start2, size2);
            if (size1 > 0)
            {
                outputParamRing[start1] = { slot.paramValue.param_id, slot.paramValue.value };
                outputParamFifo.finishedWrite (1);
                scheduleMainThreadWork();
            }

            continue;
        }

        if (! producesMidi())
            continue;

        const int position = (int) juce::jlimit ((uint32_t) 0, (uint32_t) (clampedSamples - 1),
                                                header->time);

        if (header->type == CLAP_EVENT_MIDI)
        {
            const auto& event = slot.midi;
            const int size = (event.data[0] & 0xf0) == 0xc0 || (event.data[0] & 0xf0) == 0xd0 ? 2 : 3;
            midiMessages.addEvent (event.data, size, position);
        }
        else if (header->type == CLAP_EVENT_NOTE_ON || header->type == CLAP_EVENT_NOTE_OFF)
        {
            const auto& event = slot.note;
            const int channel = juce::jlimit (1, 16, (int) event.channel + 1);
            const int key = juce::jlimit (0, 127, (int) event.key);

            if (header->type == CLAP_EVENT_NOTE_ON)
            {
                const auto velocity = (juce::uint8) juce::jlimit (0, 127,
                                                                 (int) std::lround (event.velocity * 127.0));
                midiMessages.addEvent (juce::MidiMessage::noteOn (channel, key, velocity), position);
            }
            else
            {
                midiMessages.addEvent (juce::MidiMessage::noteOff (channel, key), position);
            }
        }
    }

    numOutputEvents = 0;
}

//==============================================================================
double PluginInstance::getTailLengthSeconds() const
{
    if (tailExtension != nullptr && tailExtension->get != nullptr && plugin != nullptr)
    {
        const auto tail = tailExtension->get (plugin);

        if (tail >= (uint32_t) INT32_MAX)
            return 1.0e9;

        return currentSampleRate > 0.0 ? (double) tail / currentSampleRate : 0.0;
    }

    return 0.0;
}

void PluginInstance::getStateInformation (juce::MemoryBlock& destData)
{
    destData.reset();

    if (stateExtension == nullptr || plugin == nullptr || stateExtension->save == nullptr)
        return;

    juce::MemoryOutputStream stream (destData, false);

    clap_ostream_t clapStream {};
    clapStream.ctx = &stream;
    clapStream.write = &ostreamWrite;

    if (! stateExtension->save (plugin, &clapStream))
        destData.reset();
}

void PluginInstance::setStateInformation (const void* data, int sizeInBytes)
{
    if (stateExtension == nullptr || plugin == nullptr || stateExtension->load == nullptr)
        return;

    if (data == nullptr || sizeInBytes <= 0)
        return;

    juce::MemoryInputStream stream (data, (size_t) sizeInBytes, false);

    clap_istream_t clapStream {};
    clapStream.ctx = &stream;
    clapStream.read = &istreamRead;

    if (! stateExtension->load (plugin, &clapStream))
        juce::Logger::writeToLog ("[CLAP] " + pluginName + ": state load failed");

    seedParameterValues();
}

bool PluginInstance::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    if (inputPorts.empty() && outputPorts.empty())
        return true;

    bool anyChannel = false;

    for (int i = 0; i < layouts.inputBuses.size(); ++i)
    {
        const auto& set = layouts.inputBuses.getReference (i);

        if (set.isDisabled())
            continue;

        anyChannel = true;

        if (i < (int) inputPorts.size() && inputPorts[(size_t) i].channels > 0
            && set.size() != (int) inputPorts[(size_t) i].channels)
            return false;
    }

    for (int i = 0; i < layouts.outputBuses.size(); ++i)
    {
        const auto& set = layouts.outputBuses.getReference (i);

        if (set.isDisabled())
            continue;

        anyChannel = true;

        if (i < (int) outputPorts.size() && outputPorts[(size_t) i].channels > 0
            && set.size() != (int) outputPorts[(size_t) i].channels)
            return false;
    }

    return anyChannel;
}

void PluginInstance::fillInPluginDescription (juce::PluginDescription& description) const
{
    description.name = pluginName;
    description.descriptiveName = pluginName;
    description.fileOrIdentifier = fileIdentifier;
    description.uniqueId = clapIdToUniqueId (pluginIdString);
    description.deprecatedUid = description.uniqueId;
    description.pluginFormatName = "CLAP";
    description.category = categoryString;
    description.manufacturerName = vendorString;
    description.version = versionString;
    description.lastFileModTime = pluginFile.getLastModificationTime();
    description.lastInfoUpdateTime = juce::Time::getCurrentTime();
    description.numInputChannels = juce::jmax (0, getTotalNumInputChannels());
    description.numOutputChannels = juce::jmax (0, getTotalNumOutputChannels());
    description.isInstrument = isInstrument;
}

//==============================================================================
void PluginInstance::scheduleMainThreadWork()
{
    if (! isAlive())
        return;

    if (mainThreadPump != nullptr)
        mainThreadPump->triggerAsyncUpdate();
}

void PluginInstance::scheduleOnMainThread()
{
    pendingOnMainThread.store (true, std::memory_order_release);
    scheduleMainThreadWork();
}

void PluginInstance::drainMainThreadWork()
{
    if (! isAlive())
        return;

    if (pendingOnMainThread.exchange (false, std::memory_order_acq_rel))
    {
        if (plugin != nullptr && plugin->on_main_thread != nullptr)
            plugin->on_main_thread (plugin);
    }

    if (pendingRestart.exchange (false, std::memory_order_acq_rel))
        restartPlugin();

    if (pendingParameterRescan.exchange (false, std::memory_order_acq_rel))
    {
        rebuildParameterInfo();

        if (auto* editor = getActiveEditor())
            editor->repaint();
    }

    // Deliver any plugin-originated parameter changes captured on the audio thread.
    {
        const int ready = outputParamFifo.getNumReady();
        if (ready > 0)
        {
            int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
            outputParamFifo.prepareToRead (ready, start1, size1, start2, size2);
            const juce::ScopedLock sl (parameterLock);

            auto applyOutputParam = [this] (const PendingParameter& item)
            {
                if (auto* parameter = parameterById[item.id])
                {
                    const float normalised = parameter->plainToNormalised (item.value);
                    if (std::abs (normalised - parameter->getValue()) > 1.0e-4f)
                        parameter->setNormalisedFromPlugin (normalised);
                }
            };

            for (int i = 0; i < size1; ++i)
                applyOutputParam (outputParamRing[start1 + i]);
            for (int i = 0; i < size2; ++i)
                applyOutputParam (outputParamRing[start2 + i]);

            outputParamFifo.finishedRead (size1 + size2);
        }
    }

    if (pendingLatencyUpdate.exchange (false, std::memory_order_acq_rel))
    {
        if (latencyExtension != nullptr && latencyExtension->get != nullptr && plugin != nullptr)
            setLatencySamples ((int) latencyExtension->get (plugin));
    }

    if (pendingTailUpdate.exchange (false, std::memory_order_acq_rel))
        updateHostDisplay();

    if (pendingGuiResize.exchange (false, std::memory_order_acq_rel))
        resizeEditorTo (requestedWidth.load (std::memory_order_acquire),
                        requestedHeight.load (std::memory_order_acquire));

    if (pendingGuiHintsChanged.exchange (false, std::memory_order_acq_rel))
        refreshEditorResizeConstraints();

    if (pendingGuiShow.exchange (false, std::memory_order_acq_rel))
        showEditor (pendingGuiShouldShow.load());

    if (pendingGuiClosed.exchange (false, std::memory_order_acq_rel))
    {
        if (auto* editor = getActiveEditor())
            editor->setVisible (false);
    }

    if (pendingFlush.exchange (false, std::memory_order_acq_rel))
        deliverPendingParameterChanges (true);
}

void PluginInstance::restartPlugin()
{
    const juce::SpinLock::ScopedLockType lock (processLock);

    if (! active || plugin == nullptr)
        return;

    const auto sampleRate = currentSampleRate;
    const auto blockSize = currentBlockSize;

    deactivatePlugin();
    activatePlugin (sampleRate, blockSize);
}

void PluginInstance::scheduleRestart()
{
    pendingRestart.store (true, std::memory_order_release);
    scheduleMainThreadWork();
}

void PluginInstance::scheduleFlush()
{
    pendingFlush.store (true, std::memory_order_release);
    scheduleMainThreadWork();
}

void PluginInstance::scheduleParameterRescan()
{
    pendingParameterRescan.store (true, std::memory_order_release);
    scheduleMainThreadWork();
}

void PluginInstance::scheduleLatencyUpdate()
{
    pendingLatencyUpdate.store (true, std::memory_order_release);
    scheduleMainThreadWork();
}

void PluginInstance::scheduleTailUpdate()
{
    pendingTailUpdate.store (true, std::memory_order_release);
    scheduleMainThreadWork();
}

void PluginInstance::scheduleGuiResize()
{
    pendingGuiResize.store (true, std::memory_order_release);
    scheduleMainThreadWork();
}

void PluginInstance::clearPendingGuiResize() noexcept
{
    pendingGuiResize.store (false, std::memory_order_release);
    requestedWidth.store (0, std::memory_order_release);
    requestedHeight.store (0, std::memory_order_release);
}

void PluginInstance::scheduleGuiHintsChanged()
{
    pendingGuiHintsChanged.store (true, std::memory_order_release);
    scheduleMainThreadWork();
}

void PluginInstance::scheduleGuiClose (bool destroyed)
{
    pendingGuiDestroyed.store (destroyed, std::memory_order_release);
    pendingGuiClosed.store (true, std::memory_order_release);
    scheduleMainThreadWork();
}

bool PluginInstance::requestGuiShow (bool shouldShow)
{
    pendingGuiShouldShow.store (shouldShow, std::memory_order_release);
    pendingGuiShow.store (true, std::memory_order_release);
    scheduleMainThreadWork();
    return true;
}

bool PluginInstance::showEditor (bool shouldShow)
{
    if (auto* editor = getActiveEditor())
    {
        editor->setVisible (shouldShow);
        return true;
    }

    return false;
}

} // namespace FanfareClap

#endif // FANFARE_CLAP_HOSTING
