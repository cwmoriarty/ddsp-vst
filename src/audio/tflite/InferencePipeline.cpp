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
#include <cstring>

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
      inputRingBuffer (/*size=*/61440, JucePlugin_IsSynth ? 1 : kNumStereoChannels),
      outputRingBuffer (/*size=*/61440, kNumStereoChannels)
{
#if JucePlugin_IsSynth
    for (auto& voice : synthVoices)
        voice = std::make_unique<SynthVoiceDsp>();
#else
    auto sharedFeatureResources = FeatureExtractionModel::createSharedResources (true);
    for (auto& ch : effectChannels)
    {
        ch = std::make_unique<EffectChannelDsp>();
        ch->featureModel = std::make_unique<FeatureExtractionModel> (sharedFeatureResources);
    }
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

    modelInputBuffer.setSize (JucePlugin_IsSynth ? 1 : kNumStereoChannels, userFrameSize);
    effectMonoInputBuffer.setSize (1, userFrameSize);
    resampledModelInputBuffer.setSize (1, kModelFrameSize);
    synthesisBuffer.setSize (kNumStereoChannels, kModelHopSize);
    resampledModelOutputBuffer.setSize (kNumStereoChannels, userHopSize);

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

    smoothedStereo.reset (modelHopRate_Hz, 0.06);
#if JucePlugin_IsSynth
    if (auto* spreadParam = tree.getRawParameterValue ("StereoSpread"))
        smoothedStereo.setCurrentAndTargetValue (juce::jlimit (0.0f, 1.0f, spreadParam->load() / 100.0f));
    else
        smoothedStereo.setCurrentAndTargetValue (0.35f);
#else
    if (auto* widthParam = tree.getRawParameterValue ("StereoWidth"))
        smoothedStereo.setCurrentAndTargetValue (juce::jlimit (0.0f, 1.0f, widthParam->load() / 100.0f));
    else
        smoothedStereo.setCurrentAndTargetValue (0.0f);
#endif

    reset();
}

void InferencePipeline::reset()
{
    for (auto& ch : effectChannels)
    {
        if (ch != nullptr)
            ch->reset();
    }

    for (auto& voice : synthVoices)
    {
        if (voice != nullptr)
            voice->reset();
    }

    modelInputBuffer.clear();
    effectMonoInputBuffer.clear();
    synthesisBuffer.clear();
    resampledModelInputBuffer.clear();
    resampledModelOutputBuffer.clear();

    inputRingBuffer.clear();
    // Zero pad.
    if (userFrameSize > 0)
    {
        juce::AudioBuffer<float> zeroBuf (inputRingBuffer.getNumChannels(), userFrameSize);
        zeroBuf.clear();
        inputRingBuffer.push (zeroBuf);
    }

    outputRingBuffer.clear();

    for (auto& interp : outputInterpolators)
        interp.reset();
}

void InferencePipeline::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages)
{
    inputIsStereo.store (buffer.getNumChannels() > 1, std::memory_order_relaxed);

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
                                        float stereoSpread,
                                        int pitchShift,
                                        float inputPitch,
                                        float inputGain)
{
    static constexpr std::array<float, kMaxSynthVoices> kVoicePanPositions = {
        -0.65f, 0.65f, -0.35f, 0.35f, -1.0f, 1.0f
    };

    midiInputProcessor.getVoiceControlFeatures (voiceFeatures);
    synthesisBuffer.clear();

    const int configuredVoices = midiInputProcessor.getMaxVoices();
    const float polyScale =
        (configuredVoices > 1) ? (1.0f / std::pow (static_cast<float> (configuredVoices), 0.35f)) : 1.0f;
    const float effectiveSpread = (configuredVoices > 1) ? stereoSpread : 0.0f;

    float dominantPitch = 0.0f;
    float dominantLoudness = 0.0f;
    uint64_t latestOrder = 0;
    bool hasActiveVoice = false;

    float* outL = synthesisBuffer.getWritePointer (0);
    float* outR = synthesisBuffer.getWritePointer (1);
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

        const float pan = kVoicePanPositions[static_cast<size_t> (v)] * effectiveSpread;
        const float panAngle = (pan + 1.0f) * (juce::MathConstants<float>::pi * 0.25f);
        const float gainL = std::cos (panAngle) * juce::MathConstants<float>::sqrt2 * polyScale;
        const float gainR = std::sin (panAngle) * juce::MathConstants<float>::sqrt2 * polyScale;

        for (int i = 0; i < numOutSamples; ++i)
        {
            const auto idx = static_cast<size_t> (i);
            const float sample = harmonicOutput[idx] + noiseOutput[idx];
            outL[i] += sample * gainL;
            outR[i] += sample * gainR;
        }
    }

    currentPitch.store (dominantPitch);
    currentRMS.store (dominantLoudness);
}

void InferencePipeline::processEffectChannel (EffectChannelDsp& ch,
                                              const float* inputSamples,
                                              float* outputSamples,
                                              float harmonicGain,
                                              float noiseGain,
                                              float morphAmount,
                                              int pitchShift,
                                              float inputPitch,
                                              float inputGain)
{
    ch.wasActive = true;
    ch.inputInterpolator.process (sampleRate / kModelSampleRate_Hz,
                                  inputSamples,
                                  resampledModelInputBuffer.getWritePointer (0),
                                  resampledModelInputBuffer.getNumSamples());
    jassert (resampledModelInputBuffer.getNumSamples() == kModelFrameSize);

    ch.featureModel->call (resampledModelInputBuffer, ch.features);

    ch.features.f0_hz = offsetPitch (ch.features.f0_hz, pitchShift);
    ch.features.f0_norm = normalizedPitch (ch.features.f0_hz);

    AudioFeatures shiftedFeatures = ch.features;
    shiftedFeatures.f0_norm -= inputPitch;
    shiftedFeatures.loudness_norm -= inputGain;

    const bool useMorph = (morphAmount > 1e-4f && ch.morphModel != nullptr);
    if (useMorph && morphAmount >= 1.0f - 1e-4f)
    {
        if (! ch.morphWasActive)
            ch.morphModel->reset();
        ch.morphWasActive = true;
        ch.morphModel->call (shiftedFeatures, ch.synthesisInput);
    }
    else
    {
        ch.model->call (shiftedFeatures, ch.synthesisInput);
        if (useMorph)
        {
            if (! ch.morphWasActive)
                ch.morphModel->reset();
            ch.morphWasActive = true;
            ch.morphModel->call (shiftedFeatures, ch.morphSynthesisInput);
            blendSynthesisControls (ch.synthesisInput, ch.morphSynthesisInput, morphAmount);
        }
        else if (ch.morphWasActive && ch.morphModel != nullptr)
        {
            ch.morphModel->reset();
            ch.morphWasActive = false;
        }
    }

    ch.synthesisInput.amplitude *= harmonicGain;
    juce::FloatVectorOperations::multiply (
        ch.synthesisInput.noiseAmps.data(), noiseGain, static_cast<int> (ch.synthesisInput.noiseAmps.size()));

    auto& synth = ch.synthesisInput;
    const auto& harmonicOutput = ch.harmonicSynthesizer.render (synth.harmonics, synth.amplitude, synth.f0_hz);
    const auto& noiseOutput = ch.noiseSynthesizer.render (synth.noiseAmps);

    for (int i = 0; i < kModelHopSize; ++i)
    {
        const auto idx = static_cast<size_t> (i);
        outputSamples[i] = harmonicOutput[idx] + noiseOutput[idx];
    }
}

void InferencePipeline::renderEffectHop (float harmonicGain,
                                         float noiseGain,
                                         float morphAmount,
                                         float stereoWidth,
                                         int pitchShift,
                                         float inputPitch,
                                         float inputGain)
{
    jassert (modelInputBuffer.getNumSamples() == userFrameSize);
    inputRingBuffer.copy (modelInputBuffer);

    float* outL = synthesisBuffer.getWritePointer (0);
    float* outR = synthesisBuffer.getWritePointer (1);

    const bool dualMonoStereo = (stereoWidth > 1e-4f && inputIsStereo.load (std::memory_order_relaxed)
                                 && effectChannels[1] != nullptr && effectChannels[1]->model != nullptr);

    if (dualMonoStereo)
    {
        processEffectChannel (*effectChannels[0],
                              modelInputBuffer.getReadPointer (0),
                              outL,
                              harmonicGain,
                              noiseGain,
                              morphAmount,
                              pitchShift,
                              inputPitch,
                              inputGain);
        processEffectChannel (*effectChannels[1],
                              modelInputBuffer.getReadPointer (1),
                              outR,
                              harmonicGain,
                              noiseGain,
                              morphAmount,
                              pitchShift,
                              inputPitch,
                              inputGain);

        for (int i = 0; i < kModelHopSize; ++i)
        {
            const float mid = 0.5f * (outL[i] + outR[i]);
            const float side = 0.5f * (outL[i] - outR[i]) * stereoWidth;
            outL[i] = mid + side;
            outR[i] = mid - side;
        }

        const auto& dominant =
            (effectChannels[1]->features.loudness_norm > effectChannels[0]->features.loudness_norm)
                ? effectChannels[1]->features
                : effectChannels[0]->features;
        currentPitch.store (dominant.f0_norm);
        currentRMS.store (dominant.loudness_norm);
    }
    else
    {
        if (effectChannels[1] != nullptr && effectChannels[1]->wasActive)
            effectChannels[1]->reset();

        float* monoDst = effectMonoInputBuffer.getWritePointer (0);
        const float* inL = modelInputBuffer.getReadPointer (0);
        if (modelInputBuffer.getNumChannels() > 1)
        {
            const float* inR = modelInputBuffer.getReadPointer (1);
            for (int i = 0; i < userFrameSize; ++i)
                monoDst[i] = 0.5f * (inL[i] + inR[i]);
        }
        else
        {
            std::memcpy (monoDst, inL, static_cast<size_t> (userFrameSize) * sizeof (float));
        }

        processEffectChannel (*effectChannels[0],
                              monoDst,
                              outL,
                              harmonicGain,
                              noiseGain,
                              morphAmount,
                              pitchShift,
                              inputPitch,
                              inputGain);
        std::memcpy (outR, outL, static_cast<size_t> (kModelHopSize) * sizeof (float));

        currentPitch.store (effectChannels[0]->features.f0_norm);
        currentRMS.store (effectChannels[0]->features.loudness_norm);
    }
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
        for (size_t c = 0; c < effectChannels.size(); ++c)
        {
            if (nextEffectModels[c] != nullptr)
            {
                effectChannels[c]->model = std::move (nextEffectModels[c]);
                effectChannels[c]->model->reset();
            }
        }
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
        for (size_t c = 0; c < effectChannels.size(); ++c)
        {
            if (nextEffectMorphModels[c] != nullptr)
            {
                effectChannels[c]->morphModel = std::move (nextEffectMorphModels[c]);
                effectChannels[c]->morphWasActive = false;
            }
        }
#endif
        swappingMorphModel.store (false);
    }

#if JucePlugin_IsSynth
    if (synthVoices[0] == nullptr || synthVoices[0]->model == nullptr)
        return;
#else
    if (effectChannels[0] == nullptr || effectChannels[0]->model == nullptr)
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

        float targetStereo = 0.0f;
#if JucePlugin_IsSynth
        if (auto* spreadParam = tree.getRawParameterValue ("StereoSpread"))
            targetStereo = juce::jlimit (0.0f, 1.0f, spreadParam->load() / 100.0f);
#else
        if (auto* widthParam = tree.getRawParameterValue ("StereoWidth"))
            targetStereo = juce::jlimit (0.0f, 1.0f, widthParam->load() / 100.0f);
#endif
        smoothedStereo.setTargetValue (targetStereo);

        const float harmonicGain = smoothedHarmonicGain.getNextValue();
        const float noiseGain = smoothedNoiseGain.getNextValue();
        const float morphAmount = smoothedMorph.getNextValue();
        const float stereoAmount = smoothedStereo.getNextValue();
        const int pitchShift = juce::roundToInt (tree.getRawParameterValue ("PitchShift")->load());
        const float inputPitch = tree.getRawParameterValue ("InputPitch")->load();
        const float inputGain = tree.getRawParameterValue ("InputGain")->load();

#if JucePlugin_IsSynth
        renderSynthHop (harmonicGain, noiseGain, morphAmount, stereoAmount, pitchShift, inputPitch, inputGain);
#else
        renderEffectHop (harmonicGain, noiseGain, morphAmount, stereoAmount, pitchShift, inputPitch, inputGain);
#endif

        for (int c = 0; c < kNumStereoChannels; ++c)
        {
            outputInterpolators[static_cast<size_t> (c)].process (kModelSampleRate_Hz / sampleRate,
                                                                  synthesisBuffer.getReadPointer (c),
                                                                  resampledModelOutputBuffer.getWritePointer (c),
                                                                  resampledModelOutputBuffer.getNumSamples());
        }
        outputRingBuffer.push (resampledModelOutputBuffer);
        inputRingBuffer.pop (userHopSize);
    }
}

void InferencePipeline::hiResTimerCallback() { render(); }

void InferencePipeline::loadModel (const ModelInfo& mi)
{
    auto sharedResources = PredictControlsModel::createSharedResources (mi, true);
#if JucePlugin_IsSynth
    std::array<std::unique_ptr<PredictControlsModel>, kMaxSynthVoices> newModels;
    for (auto& modelSlot : newModels)
        modelSlot = std::make_unique<PredictControlsModel> (sharedResources);

    const juce::SpinLock::ScopedLockType lock (modelSwapLock);
    nextSynthModels = std::move (newModels);
    swappingModel.store (true);
#else
    std::array<std::unique_ptr<PredictControlsModel>, kNumStereoChannels> newModels;
    for (auto& modelSlot : newModels)
        modelSlot = std::make_unique<PredictControlsModel> (sharedResources);

    const juce::SpinLock::ScopedLockType lock (modelSwapLock);
    nextEffectModels = std::move (newModels);
    swappingModel.store (true);
#endif
}

void InferencePipeline::loadMorphModel (const ModelInfo& mi)
{
    auto sharedResources = PredictControlsModel::createSharedResources (mi, true);
#if JucePlugin_IsSynth
    std::array<std::unique_ptr<PredictControlsModel>, kMaxSynthVoices> newModels;
    for (auto& modelSlot : newModels)
        modelSlot = std::make_unique<PredictControlsModel> (sharedResources);

    const juce::SpinLock::ScopedLockType lock (modelSwapLock);
    nextSynthMorphModels = std::move (newModels);
    swappingMorphModel.store (true);
#else
    std::array<std::unique_ptr<PredictControlsModel>, kNumStereoChannels> newModels;
    for (auto& modelSlot : newModels)
        modelSlot = std::make_unique<PredictControlsModel> (sharedResources);

    const juce::SpinLock::ScopedLockType lock (modelSwapLock);
    nextEffectMorphModels = std::move (newModels);
    swappingMorphModel.store (true);
#endif
}

float InferencePipeline::getRMS() const { return currentRMS.load(); }

float InferencePipeline::getPitch() const { return currentPitch.load(); }

} // namespace ddsp
