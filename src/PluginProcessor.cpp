/*
Copyright 2022 The DDSP-VST Authors.

Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

     http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
*/

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "ui/ParamInfo.h"
#include "util/InputUtils.h"

using namespace ddsp;

//==============================================================================
DDSPAudioProcessor::DDSPAudioProcessor (bool st)
#ifndef JucePlugin_PreferredChannelConfigurations
    : AudioProcessor (BusesProperties()
#if ! JucePlugin_IsMidiEffect
#if ! JucePlugin_IsSynth
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
#endif
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)
#endif
                          ),
#endif
      singleThreaded (st),
      tree (*this, nullptr, "PARAMETERS", createParameterLayout()),
      ddspPipeline (tree),
      presetManager (
          tree,
          modelLibrary,
          [this] (int modelIdx) { loadModel (modelIdx); },
          [this] { return getCurrentModel(); },
          [this] (int modelIdx) { loadMorphModel (modelIdx); },
          [this] { return getMorphModel(); })
{
    if (modelLibrary.getModelList().size() < 2)
        morphModel.store (0);
    ddspPipeline.reset();
}

DDSPAudioProcessor::~DDSPAudioProcessor() {}

//==============================================================================
const juce::String DDSPAudioProcessor::getName() const { return JucePlugin_Name; }

bool DDSPAudioProcessor::acceptsMidi() const
{
#if JucePlugin_WantsMidiInput
    return true;
#else
    return false;
#endif
}

bool DDSPAudioProcessor::producesMidi() const
{
#if JucePlugin_ProducesMidiOutput
    return true;
#else
    return false;
#endif
}

bool DDSPAudioProcessor::isMidiEffect() const
{
#if JucePlugin_IsMidiEffect
    return true;
#else
    return false;
#endif
}

double DDSPAudioProcessor::getTailLengthSeconds() const { return 0.0; }

int DDSPAudioProcessor::getNumPrograms()
{
    const auto count = static_cast<int> (presetManager.getPresets().size());
    return std::max (1, count);
}

int DDSPAudioProcessor::getCurrentProgram() { return std::max (0, presetManager.getCurrentPresetIndex()); }

void DDSPAudioProcessor::setCurrentProgram (int index)
{
    if (presetManager.loadPreset (index))
        sendChangeMessage();
}

const juce::String DDSPAudioProcessor::getProgramName (int index)
{
    const auto& presets = presetManager.getPresets();
    if (index >= 0 && static_cast<size_t> (index) < presets.size())
        return presets[static_cast<size_t> (index)].name;
    return {};
}

void DDSPAudioProcessor::changeProgramName (int index, const juce::String& newName)
{
    juce::ignoreUnused (index, newName);
}

//==============================================================================
void DDSPAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    // Stop any active background timer before reconfiguring or resetting the pipeline.
    if (ddspPipeline.isTimerRunning())
    {
        ddspPipeline.stopTimer();
    }

    // Effect mode needs a 64 ms frame for pitch detection; Synth mode runs on 20 ms hops.
    const double latencyMs = JucePlugin_IsSynth ? kSynthInferenceLatency_ms : kTotalInferenceLatency_ms;
    const int latencySamples = juce::roundToInt ((latencyMs / 1000.0) * sampleRate);
    setLatencySamples (latencySamples);

    dryDelayLength = std::max (0, latencySamples);
    const int dryDelayCapacity = dryDelayLength + std::max (samplesPerBlock, 8192);
    dryDelayBuffer.setSize (2, dryDelayCapacity);
    dryDelayBuffer.clear();
    dryDelayWritePos = 0;

    smoothedOutputGain.reset (sampleRate, 0.02);
    smoothedOutputGain.setCurrentAndTargetValue (
        juce::Decibels::decibelsToGain (tree.getRawParameterValue ("OutputGain")->load()));

    smoothedDryWet.reset (sampleRate, 0.02);
#if ! JucePlugin_IsSynth
    if (auto* dryWetParam = tree.getRawParameterValue ("DryWet"))
        smoothedDryWet.setCurrentAndTargetValue (dryWetParam->load() / 100.0f);
    else
        smoothedDryWet.setCurrentAndTargetValue (1.0f);
#else
    smoothedDryWet.setCurrentAndTargetValue (1.0f);
#endif

    reverb.setSampleRate (sampleRate);

    ddspPipeline.prepareToPlay (sampleRate, samplesPerBlock);

    // Always ensure the active model (and morph target model) are loaded.
    if (! modelLoaded.load() || ! isNonRealtime())
    {
        loadModel (currentModel.load());
    }
    if (! morphModelLoaded.load() || ! isNonRealtime())
    {
        loadMorphModel (morphModel.load());
    }

    if (isNonRealtime())
    {
        DBG ("PrepareToPlay non real time");
        ddspPipeline.reset();
    }
    else
    {
        DBG ("PrepareToPlay realtime");
        if (! singleThreaded)
        {
            ddspPipeline.startTimer (kModelInferenceTimerCallbackInterval_ms);
        }
    }
}

void DDSPAudioProcessor::releaseResources()
{
    // When playback stops, you can use this as an opportunity to free up any
    // spare memory, etc.

    // Only engage timer thread if not in single-threaded mode.
    if (! singleThreaded)
    {
        ddspPipeline.stopTimer();
    }
}

#ifndef JucePlugin_PreferredChannelConfigurations
bool DDSPAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
#if JucePlugin_IsMidiEffect
    juce::ignoreUnused (layouts);
    return true;
#else
    // This is the place where you check if the layout is supported.
    // In this template code we only support mono or stereo.
    if (layouts.getMainOutputChannelSet() != juce::AudioChannelSet::mono()
        && layouts.getMainOutputChannelSet() != juce::AudioChannelSet::stereo())
        return false;

        // This checks if the input layout matches the output layout
#if ! JucePlugin_IsSynth
    if (layouts.getMainOutputChannelSet() != layouts.getMainInputChannelSet())
        return false;
#endif

    return true;
#endif
}
#endif

void DDSPAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    if (! modelLoaded.load())
    {
        buffer.clear();
        return;
    }

    juce::ScopedNoDenormals noDenormals;

    const int numChannels = buffer.getNumChannels();
    const int numSamples = buffer.getNumSamples();

#if ! JucePlugin_IsSynth
    const int dryCapacity = dryDelayBuffer.getNumSamples();
    const bool canBlendDry = (dryCapacity > dryDelayLength + numSamples) && (numChannels > 0);
    const int blockDryWriteStart = dryDelayWritePos;
    if (canBlendDry)
    {
        const int dryChannels = std::min (numChannels, dryDelayBuffer.getNumChannels());
        for (int ch = 0; ch < dryChannels; ++ch)
        {
            const float* src = buffer.getReadPointer (ch);
            float* dst = dryDelayBuffer.getWritePointer (ch);
            int writePos = blockDryWriteStart;
            for (int i = 0; i < numSamples; ++i)
            {
                dst[writePos] = src[i];
                if (++writePos >= dryCapacity)
                    writePos = 0;
            }
        }
        dryDelayWritePos = (blockDryWriteStart + numSamples) % dryCapacity;
    }
#endif

    // Mono mixdown.
    if (numChannels > 1)
    {
        buffer.applyGain (0.5f);
        buffer.addFrom (0, 0, buffer, 1, 0, numSamples);
    }

    // Enqueue input.
    ddspPipeline.processBlock (buffer, midiMessages);
    buffer.clear();

    // Synchronous model inference block.
    if (singleThreaded || isNonRealtime())
    {
        if (ddspPipeline.isTimerRunning())
        {
            ddspPipeline.stopTimer();
        }
        ddspPipeline.render();
    }

    ddspPipeline.getNextBlock (buffer);

    // Convert to stereo.
    if (numChannels > 1)
    {
        buffer.copyFrom (1, 0, buffer, 0, 0, numSamples);
    }

    // Post-processing: smoothed output gain, reverb, delay-compensated dry/wet mix, and safety limiter.
    {
        const float targetGain = juce::Decibels::decibelsToGain (tree.getRawParameterValue ("OutputGain")->load());
        smoothedOutputGain.setTargetValue (targetGain);

        for (int i = 0; i < numSamples; ++i)
        {
            const float gain = smoothedOutputGain.getNextValue();
            for (int ch = 0; ch < numChannels; ++ch)
                buffer.getWritePointer (ch)[i] *= gain;
        }

        if (kEnableReverb)
        {
            juce::Reverb::Parameters reverbParams;
            reverbParams.roomSize = *tree.getRawParameterValue ("ReverbSize");
            reverbParams.damping = *tree.getRawParameterValue ("ReverbDamping");
            reverbParams.wetLevel = *tree.getRawParameterValue ("ReverbWet");
            reverbParams.dryLevel = 1.0f;
            reverb.setParameters (reverbParams);

            if (numChannels == 1)
                reverb.processMono (buffer.getWritePointer (0), numSamples);
            else if (numChannels == 2)
                reverb.processStereo (buffer.getWritePointer (0), buffer.getWritePointer (1), numSamples);
        }

#if ! JucePlugin_IsSynth
        float targetWet = 1.0f;
        if (auto* dryWetParam = tree.getRawParameterValue ("DryWet"))
            targetWet = juce::jlimit (0.0f, 1.0f, dryWetParam->load() / 100.0f);
        smoothedDryWet.setTargetValue (targetWet);

        if (canBlendDry)
        {
            int readPos = blockDryWriteStart - dryDelayLength;
            while (readPos < 0)
                readPos += dryCapacity;

            for (int i = 0; i < numSamples; ++i)
            {
                const float wet = smoothedDryWet.getNextValue();
                const float dry = 1.0f - wet;
                for (int ch = 0; ch < numChannels; ++ch)
                {
                    const int dryCh = std::min (ch, dryDelayBuffer.getNumChannels() - 1);
                    const float drySample = dryDelayBuffer.getReadPointer (dryCh)[readPos];
                    float* out = buffer.getWritePointer (ch);
                    out[i] = applySafetyLimiter (dry * drySample + wet * out[i]);
                }
                if (++readPos >= dryCapacity)
                    readPos = 0;
            }
        }
        else
        {
            smoothedDryWet.skip (numSamples);
            for (int ch = 0; ch < numChannels; ++ch)
            {
                float* out = buffer.getWritePointer (ch);
                for (int i = 0; i < numSamples; ++i)
                    out[i] = applySafetyLimiter (out[i]);
            }
        }
#else
        for (int ch = 0; ch < numChannels; ++ch)
        {
            float* out = buffer.getWritePointer (ch);
            for (int i = 0; i < numSamples; ++i)
                out[i] = applySafetyLimiter (out[i]);
        }
#endif
    }
}

//==============================================================================
bool DDSPAudioProcessor::hasEditor() const
{
    return true; // (change this to false if you choose to not supply an editor)
}

juce::AudioProcessorEditor* DDSPAudioProcessor::createEditor() { return new DDSPAudioProcessorEditor (*this); }

//==============================================================================
void DDSPAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    juce::XmlElement parentXML ("Parent");
    // Add plugin params to XML.
    auto state = tree.copyState();
    std::unique_ptr<juce::XmlElement> xml (state.createXml());
    parentXML.addChildElement (xml.release());

    // Add model timestamps and preset name to XML.
    juce::XmlElement* modelTimestamp = parentXML.createNewChildElement ("modelTimestamp");
    modelTimestamp->setAttribute ("timestamp", modelLibrary.getModelTimestamp (currentModel.load()));
    juce::XmlElement* morphModelTimestamp = parentXML.createNewChildElement ("morphModelTimestamp");
    morphModelTimestamp->setAttribute ("timestamp", modelLibrary.getModelTimestamp (morphModel.load()));
    juce::XmlElement* presetXml = parentXML.createNewChildElement ("presetState");
    presetXml->setAttribute ("name", presetManager.getCurrentPresetName());
    DBG ("Parameter count: " + juce::String (parentXML.getNumChildElements()));
    DBG (parentXML.toString());

    copyXmlToBinary (parentXML, destData);
}

void DDSPAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    if (data == nullptr || sizeInBytes <= 0)
        return;

    std::unique_ptr<juce::XmlElement> xmlState (getXmlFromBinary (data, sizeInBytes));
    if (xmlState == nullptr)
        return;

    juce::XmlElement* paramsXML = xmlState->getChildByName (tree.state.getType());
    juce::XmlElement* modelTimestampXML = xmlState->getChildByName ("modelTimestamp");
    juce::XmlElement* morphTimestampXML = xmlState->getChildByName ("morphModelTimestamp");
    juce::XmlElement* presetXML = xmlState->getChildByName ("presetState");

    DBG ("Parameter count: " + juce::String (xmlState->getNumChildElements()));
    DBG (xmlState->toString());

    if (paramsXML != nullptr)
    {
        tree.replaceState (juce::ValueTree::fromXml (*paramsXML));
    }
    else if (xmlState->hasTagName (tree.state.getType()))
    {
        // Backward compatibility with state saved from an earlier version.
        tree.replaceState (juce::ValueTree::fromXml (*xmlState));
    }

    if (modelTimestampXML != nullptr)
    {
        auto currentModelTimestamp = modelTimestampXML->getStringAttribute ("timestamp");
        const int modelIdx = modelLibrary.getModelIdx (currentModelTimestamp);
        loadModel (modelIdx);
    }

    if (morphTimestampXML != nullptr)
    {
        auto morphTs = morphTimestampXML->getStringAttribute ("timestamp");
        const int morphIdx = modelLibrary.getModelIdx (morphTs);
        loadMorphModel (morphIdx);
    }

    if (presetXML != nullptr)
        presetManager.setCurrentPresetByName (presetXML->getStringAttribute ("name"));

    sendChangeMessage();
}

//==============================================================================
// This creates new instances of the plugin..
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new DDSPAudioProcessor (kInferenceOnAudioThread); }

// ----------------------------------------- PUBLIC METHODS ----------------------------------------

void DDSPAudioProcessor::loadModel (int modelIdx)
{
    const auto& models = modelLibrary.getModelList();
    if (modelIdx < 0 || static_cast<size_t> (modelIdx) >= models.size())
        return;

    if (modelLoaded.load() && currentModel.load() == modelIdx)
        return;

    modelLoaded.store (false);
    ddspPipeline.loadModel (models[static_cast<size_t> (modelIdx)]);
    currentModel.store (modelIdx);
    modelLoaded.store (true);
    sendChangeMessage();
}

void DDSPAudioProcessor::loadMorphModel (int modelIdx)
{
    const auto& models = modelLibrary.getModelList();
    if (modelIdx < 0 || static_cast<size_t> (modelIdx) >= models.size())
        return;

    if (morphModelLoaded.load() && morphModel.load() == modelIdx)
        return;

    ddspPipeline.loadMorphModel (models[static_cast<size_t> (modelIdx)]);
    morphModel.store (modelIdx);
    morphModelLoaded.store (true);
    sendChangeMessage();
}

// ----------------------------------------- GETTER METHODS ----------------------------------------

int DDSPAudioProcessor::getCurrentModel() const { return currentModel.load(); }

int DDSPAudioProcessor::getMorphModel() const { return morphModel.load(); }

float DDSPAudioProcessor::getRMS() const { return ddspPipeline.getRMS(); }

float DDSPAudioProcessor::getPitch() const { return ddspPipeline.getPitch(); }

float DDSPAudioProcessor::getPitchOffset() const { return *tree.getRawParameterValue ("InputPitch"); }

float DDSPAudioProcessor::getLoudnessOffset() const { return *tree.getRawParameterValue ("InputGain"); }

const PredictControlsModel::Metadata DDSPAudioProcessor::getPredictControlsModelMetadata() const
{
    const auto& models = modelLibrary.getModelList();
    if (models.empty())
        return {};
    const int idx = juce::jlimit (0, static_cast<int> (models.size()) - 1, currentModel.load());
    return PredictControlsModel::getMetadata (models[static_cast<size_t> (idx)]);
}

juce::AudioProcessorValueTreeState& DDSPAudioProcessor::getValueTree() { return tree; }

ModelLibrary& DDSPAudioProcessor::getModelLibrary() { return modelLibrary; }

PresetManager& DDSPAudioProcessor::getPresetManager() { return presetManager; }
