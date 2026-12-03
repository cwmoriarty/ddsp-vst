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

#include "audio/tflite/InferencePipeline.h"
#include "util/InputUtils.h"

#include <algorithm>
#include <cmath>

namespace ddsp
{

static void blendSynthesisControls (SynthesisControls& dst, const SynthesisControls& other, float morph)
{
    const float inv = 1.0f - morph;
    dst.amplitude = inv * dst.amplitude + morph * other.amplitude;

    const size_t numHarmonics = std::min (dst.harmonics.size(), other.harmonics.size());
    for (size_t i = 0; i < numHarmonics; ++i)
        dst.harmonics[i] = inv * dst.harmonics[i] + morph * other.harmonics[i];

    const size_t numNoise = std::min (dst.noiseAmps.size(), other.noiseAmps.size());
    for (size_t i = 0; i < numNoise; ++i)
        dst.noiseAmps[i] = inv * dst.noiseAmps[i] + morph * other.noiseAmps[i];
}

InferencePipeline::InferencePipeline (juce::AudioProcessorValueTreeState& t)
    : tree (t),
      inputRingBuffer (/*size=*/61440),
      outputRingBuffer (/*size=*/61440),
      noiseSynthesizer (kNoiseAmpsSize, kModelHopSize),
      harmonicSynthesizer (kHarmonicsSize, kModelHopSize, kModelSampleRate_Hz)
{
#if JucePlugin_IsSynth
    for (auto& voice : synthVoices)
        voice = std::make_unique<SynthVoiceDsp>();
#else
    featureExtractionModel = std::make_unique<FeatureExtractionModel>();
#endif
}

InferencePipeline::~InferencePipeline() { stopTimer(); }

void InferencePipeline::prepareToPlay (double sr, int samplesPerBlock)
{
    juce::ignoreUnused (samplesPerBlock);
    sampleRate = sr;

    // Synth mode does not run pitch extraction and only needs one hop (20 ms) of lookahead.
    const int modelFrameSize = JucePlugin_IsSynth ? kSynthFrameSize : kModelFrameSize;
    userFrameSize = static_cast<int> (ceil (sampleRate * modelFrameSize / kModelSampleRate_Hz));

    // Works cleanly with standard sample rates of 44.1k, 48k, 88.2k, 96k, 176.4k and 192k.
    userHopSize = static_cast<int> (sampleRate * kModelHopSize / kModelSampleRate_Hz);

    DBG ("User Sample Rate: " << sampleRate);
    DBG ("User Frame Size: " << userFrameSize);
    DBG ("User Hop Size: " << userHopSize);

    modelInputBuffer.setSize (1, userFrameSize);
    resampledModelInputBuffer.setSize (1, kModelFrameSize);
    synthesisBuffer.setSize (1, kModelHopSize);
    resampledModelOutputBuffer.setSize (1, userHopSize);

    midiInputProcessor.prepareToPlay (sampleRate, userHopSize);

    const double modelHopRate_Hz = static_cast<double> (kModelSampleRate_Hz) / static_cast<double> (kModelHopSize);
    smoothedHarmonicGain.reset (modelHopRate_Hz, 0.06);
    smoothedHarmonicGain.setCurrentAndTargetValue (tree.getRawParameterValue ("HarmonicGain")->load());
    smoothedNoiseGain.reset (modelHopRate_Hz, 0.06);
    smoothedNoiseGain.setCurrentAndTargetValue (tree.getRawParameterValue ("NoiseGain")->load());
    smoothedMorph.reset (modelHopRate_Hz, 0.06);
    if (auto* morphParam = tree.getRawParameterValue ("Morph"))
        smoothedMorph.setCurrentAndTargetValue (juce::jlimit (0.0f, 1.0f, morphParam->load() / 100.0f));
    else
        smoothedMorph.setCurrentAndTargetValue (0.0f);

    reset();
}

void InferencePipeline::reset()
{
    if (currentPredictControlsModel)
        currentPredictControlsModel->reset();
    if (currentMorphModel)
        currentMorphModel->reset();
    effectMorphWasActive = false;

    for (auto& voice : synthVoices)
    {
        if (voice != nullptr)
            voice->reset();
    }

    noiseSynthesizer.reset();
    harmonicSynthesizer.reset();

    modelInputBuffer.clear();
    synthesisBuffer.clear();
    resampledModelInputBuffer.clear();
    resampledModelOutputBuffer.clear();

    inputRingBuffer.clear();
    // Zero pad.
    if (userFrameSize > 0)
    {
        juce::AudioBuffer<float> zeroBuf (1, userFrameSize);
        zeroBuf.clear();
        inputRingBuffer.push (zeroBuf);
    }

    outputRingBuffer.clear();

    inputInterpolator.reset();
    outputInterpolator.reset();
}

void InferencePipeline::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    if (JucePlugin_IsSynth)
    {
        if (auto* voicesParam = tree.getRawParameterValue ("Voices"))
            midiInputProcessor.setMaxVoices (juce::roundToInt (voicesParam->load()));
        if (auto* mpeParam = tree.getRawParameterValue ("MPE"))
            midiInputProcessor.setMpeEnabled (mpeParam->load() >= 0.5f);
        if (auto* bendParam = tree.getRawParameterValue ("BendRange"))
            midiInputProcessor.setPitchBendRange (bendParam->load());
        if (auto* glideParam = tree.getRawParameterValue ("Glide"))
            midiInputProcessor.setGlideTime (glideParam->load());

        midiInputProcessor.setAdsrParameters (*tree.getRawParameterValue ("Attack"),
                                              *tree.getRawParameterValue ("Decay"),
                                              *tree.getRawParameterValue ("Sustain"),
                                              *tree.getRawParameterValue ("Release"));
        midiInputProcessor.processMidiMessages (midiMessages);
    }

    inputRingBuffer.push (buffer);
}

void InferencePipeline::getNextBlock (juce::AudioBuffer<float>& bufferToFill)
{
    if (outputRingBuffer.getNumReady() >= bufferToFill.getNumSamples())
    {
        outputRingBuffer.copy (bufferToFill);
        outputRingBuffer.pop (bufferToFill.getNumSamples());
    }
    else
    {
        DBG ("Not enough samples (this rarely happens)");
    }
}

void InferencePipeline::renderSynthHop (float harmonicGain,
                                        float noiseGain,
                                        float morphAmount,
                                        int pitchShift,
                                        float inputPitch,
                                        float inputGain)
{
    midiInputProcessor.getVoiceControlFeatures (voiceFeatures);
    synthesisBuffer.clear();

    const int configuredVoices = midiInputProcessor.getMaxVoices();
    const float polyScale =
        (configuredVoices > 1) ? (1.0f / std::pow (static_cast<float> (configuredVoices), 0.35f)) : 1.0f;

    float dominantPitch = 0.0f;
    float dominantLoudness = 0.0f;
    uint64_t latestOrder = 0;
    bool hasActiveVoice = false;

    float* outSamples = synthesisBuffer.getWritePointer (0);
    const int numOutSamples = synthesisBuffer.getNumSamples();

    for (int v = 0; v < kMaxSynthVoices; ++v)
    {
        auto& voiceDsp = *synthVoices[static_cast<size_t> (v)];
        const auto& vf = voiceFeatures[static_cast<size_t> (v)];

        if (! vf.active || voiceDsp.model == nullptr)
        {
            if (voiceDsp.wasActive)
                voiceDsp.reset();
            continue;
        }

        voiceDsp.wasActive = true;
        AudioFeatures input = vf.features;
        input.f0_hz = offsetPitch (input.f0_hz, pitchShift);
        input.f0_norm = normalizedPitch (input.f0_hz);

        if (! hasActiveVoice || vf.triggerOrder >= latestOrder)
        {
            hasActiveVoice = true;
            latestOrder = vf.triggerOrder;
            dominantPitch = input.f0_norm;
            dominantLoudness = input.loudness_norm;
        }

        input.f0_norm -= inputPitch;
        input.loudness_norm -= inputGain;

        const bool useMorph = (morphAmount > 1e-4f && voiceDsp.morphModel != nullptr);
        if (useMorph && morphAmount >= 1.0f - 1e-4f)
        {
            if (! voiceDsp.morphWasActive)
                voiceDsp.morphModel->reset();
            voiceDsp.morphWasActive = true;
            voiceDsp.morphModel->call (input, voiceDsp.synthesisInput);
        }
        else
        {
            voiceDsp.model->call (input, voiceDsp.synthesisInput);
            if (useMorph)
            {
                if (! voiceDsp.morphWasActive)
                    voiceDsp.morphModel->reset();
                voiceDsp.morphWasActive = true;
                voiceDsp.morphModel->call (input, voiceDsp.morphSynthesisInput);
                blendSynthesisControls (voiceDsp.synthesisInput, voiceDsp.morphSynthesisInput, morphAmount);
            }
            else if (voiceDsp.morphWasActive && voiceDsp.morphModel != nullptr)
            {
                voiceDsp.morphModel->reset();
                voiceDsp.morphWasActive = false;
            }
        }

        // MPE CC74 slide tilts harmonic vs noise balance per voice.
        const float timbreHarmonicScale = juce::jlimit (0.1f, 1.5f, 1.0f + 0.35f * vf.timbreOffset);
        const float timbreNoiseScale = juce::jlimit (0.1f, 1.5f, 1.0f - 0.35f * vf.timbreOffset);

        voiceDsp.synthesisInput.amplitude *= harmonicGain * timbreHarmonicScale;
        juce::FloatVectorOperations::multiply (voiceDsp.synthesisInput.noiseAmps.data(),
                                               noiseGain * timbreNoiseScale,
                                               static_cast<int> (voiceDsp.synthesisInput.noiseAmps.size()));

        const auto& harmonicOutput = voiceDsp.harmonicSynthesizer.render (
            voiceDsp.synthesisInput.harmonics, voiceDsp.synthesisInput.amplitude, voiceDsp.synthesisInput.f0_hz);
        const auto& noiseOutput = voiceDsp.noiseSynthesizer.render (voiceDsp.synthesisInput.noiseAmps);

        for (int i = 0; i < numOutSamples; ++i)
        {
            const auto idx = static_cast<size_t> (i);
            outSamples[i] += (harmonicOutput[idx] + noiseOutput[idx]) * polyScale;
        }
    }

    currentPitch.store (dominantPitch);
    currentRMS.store (dominantLoudness);
}

void InferencePipeline::renderEffectHop (float harmonicGain,
                                         float noiseGain,
                                         float morphAmount,
                                         int pitchShift,
                                         float inputPitch,
                                         float inputGain)
{
    // 2a: Downsample user frame's worth of input buffer.
    jassert (modelInputBuffer.getNumSamples() == userFrameSize);
    inputRingBuffer.copy (modelInputBuffer);
    inputInterpolator.process (sampleRate / kModelSampleRate_Hz,
                               modelInputBuffer.getReadPointer (0),
                               resampledModelInputBuffer.getWritePointer (0),
                               resampledModelInputBuffer.getNumSamples());
    jassert (resampledModelInputBuffer.getNumSamples() == kModelFrameSize);

    // 2b: Run through the pitch/loudness extraction model.
    featureExtractionModel->call (resampledModelInputBuffer, predictControlsInput);

    // Shift the pitch before the UI and model.
    predictControlsInput.f0_hz = offsetPitch (predictControlsInput.f0_hz, pitchShift);
    predictControlsInput.f0_norm = normalizedPitch (predictControlsInput.f0_hz);

    // Store and scale the normalized pitch and loudness.
    currentPitch.store (predictControlsInput.f0_norm);
    currentRMS.store (predictControlsInput.loudness_norm);
    predictControlsInput.f0_norm -= inputPitch;
    predictControlsInput.loudness_norm -= inputGain;

    const bool useMorph = (morphAmount > 1e-4f && currentMorphModel != nullptr);
    if (useMorph && morphAmount >= 1.0f - 1e-4f)
    {
        if (! effectMorphWasActive)
            currentMorphModel->reset();
        effectMorphWasActive = true;
        currentMorphModel->call (predictControlsInput, synthesisInput);
    }
    else
    {
        currentPredictControlsModel->call (predictControlsInput, synthesisInput);
        if (useMorph)
        {
            if (! effectMorphWasActive)
                currentMorphModel->reset();
            effectMorphWasActive = true;
            currentMorphModel->call (predictControlsInput, morphSynthesisInput);
            blendSynthesisControls (synthesisInput, morphSynthesisInput, morphAmount);
        }
        else if (effectMorphWasActive && currentMorphModel != nullptr)
        {
            currentMorphModel->reset();
            effectMorphWasActive = false;
        }
    }

    synthesisInput.amplitude *= harmonicGain;
    juce::FloatVectorOperations::multiply (
        synthesisInput.noiseAmps.data(), noiseGain, static_cast<int> (synthesisInput.noiseAmps.size()));

    const auto& harmonicOutput =
        harmonicSynthesizer.render (synthesisInput.harmonics, synthesisInput.amplitude, synthesisInput.f0_hz);
    const auto& noiseOutput = noiseSynthesizer.render (synthesisInput.noiseAmps);

    float* outSamples = synthesisBuffer.getWritePointer (0);
    for (int i = 0; i < synthesisBuffer.getNumSamples(); ++i)
        outSamples[i] = harmonicOutput[static_cast<size_t> (i)] + noiseOutput[static_cast<size_t> (i)];
}

void InferencePipeline::render()
{
    if (swappingModel.load())
    {
        const juce::SpinLock::ScopedLockType lock (modelSwapLock);
#if JucePlugin_IsSynth
        for (size_t v = 0; v < synthVoices.size(); ++v)
        {
            if (nextSynthModels[v] != nullptr)
            {
                synthVoices[v]->model = std::move (nextSynthModels[v]);
                synthVoices[v]->reset();
            }
        }
#else
        if (nextPredictControlsModel != nullptr)
            currentPredictControlsModel = std::move (nextPredictControlsModel);
#endif
        swappingModel.store (false);
    }

    if (swappingMorphModel.load())
    {
        const juce::SpinLock::ScopedLockType lock (modelSwapLock);
#if JucePlugin_IsSynth
        for (size_t v = 0; v < synthVoices.size(); ++v)
        {
            if (nextSynthMorphModels[v] != nullptr)
            {
                synthVoices[v]->morphModel = std::move (nextSynthMorphModels[v]);
                synthVoices[v]->morphWasActive = false;
            }
        }
#else
        if (nextMorphModel != nullptr)
        {
            currentMorphModel = std::move (nextMorphModel);
            effectMorphWasActive = false;
        }
#endif
        swappingMorphModel.store (false);
    }

#if JucePlugin_IsSynth
    if (synthVoices[0] == nullptr || synthVoices[0]->model == nullptr)
        return;
#else
    if (currentPredictControlsModel == nullptr)
        return;
#endif

    while (inputRingBuffer.getNumReady() >= userFrameSize)
    {
        smoothedHarmonicGain.setTargetValue (tree.getRawParameterValue ("HarmonicGain")->load());
        smoothedNoiseGain.setTargetValue (tree.getRawParameterValue ("NoiseGain")->load());
        float targetMorph = 0.0f;
        if (auto* morphParam = tree.getRawParameterValue ("Morph"))
            targetMorph = juce::jlimit (0.0f, 1.0f, morphParam->load() / 100.0f);
        smoothedMorph.setTargetValue (targetMorph);

        const float harmonicGain = smoothedHarmonicGain.getNextValue();
        const float noiseGain = smoothedNoiseGain.getNextValue();
        const float morphAmount = smoothedMorph.getNextValue();
        const int pitchShift = juce::roundToInt (tree.getRawParameterValue ("PitchShift")->load());
        const float inputPitch = tree.getRawParameterValue ("InputPitch")->load();
        const float inputGain = tree.getRawParameterValue ("InputGain")->load();

#if JucePlugin_IsSynth
        renderSynthHop (harmonicGain, noiseGain, morphAmount, pitchShift, inputPitch, inputGain);
#else
        renderEffectHop (harmonicGain, noiseGain, morphAmount, pitchShift, inputPitch, inputGain);
#endif

        outputInterpolator.process (kModelSampleRate_Hz / sampleRate,
                                    synthesisBuffer.getReadPointer (0),
                                    resampledModelOutputBuffer.getWritePointer (0),
                                    resampledModelOutputBuffer.getNumSamples());
        outputRingBuffer.push (resampledModelOutputBuffer);
        inputRingBuffer.pop (userHopSize);
    }
}

void InferencePipeline::hiResTimerCallback() { render(); }

void InferencePipeline::loadModel (const ModelInfo& mi)
{
#if JucePlugin_IsSynth
    auto sharedResources = PredictControlsModel::createSharedResources (mi, true);
    std::array<std::unique_ptr<PredictControlsModel>, kMaxSynthVoices> newModels;
    for (auto& modelSlot : newModels)
        modelSlot = std::make_unique<PredictControlsModel> (sharedResources);

    const juce::SpinLock::ScopedLockType lock (modelSwapLock);
    nextSynthModels = std::move (newModels);
    swappingModel.store (true);
#else
    auto newModel = std::make_unique<PredictControlsModel> (mi);
    const juce::SpinLock::ScopedLockType lock (modelSwapLock);
    nextPredictControlsModel = std::move (newModel);
    swappingModel.store (true);
#endif
}

void InferencePipeline::loadMorphModel (const ModelInfo& mi)
{
#if JucePlugin_IsSynth
    auto sharedResources = PredictControlsModel::createSharedResources (mi, true);
    std::array<std::unique_ptr<PredictControlsModel>, kMaxSynthVoices> newModels;
    for (auto& modelSlot : newModels)
        modelSlot = std::make_unique<PredictControlsModel> (sharedResources);

    const juce::SpinLock::ScopedLockType lock (modelSwapLock);
    nextSynthMorphModels = std::move (newModels);
    swappingMorphModel.store (true);
#else
    auto newModel = std::make_unique<PredictControlsModel> (mi);
    const juce::SpinLock::ScopedLockType lock (modelSwapLock);
    nextMorphModel = std::move (newModel);
    swappingMorphModel.store (true);
#endif
}

float InferencePipeline::getRMS() const { return currentRMS.load(); }

float InferencePipeline::getPitch() const { return currentPitch.load(); }

} // namespace ddsp
