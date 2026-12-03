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

#pragma once

#include "JuceHeader.h"

#include "audio/AudioRingBuffer.h"
#include "audio/HarmonicSynthesizer.h"
#include "audio/MidiInputProcessor.h"
#include "audio/NoiseSynthesizer.h"
#include "audio/tflite/FeatureExtractionModel.h"
#include "audio/tflite/ModelBase.h"
#include "audio/tflite/ModelLibrary.h"
#include "audio/tflite/PredictControlsModel.h"

#include <array>
#include <memory>

namespace ddsp
{

class InferencePipeline : public juce::HighResolutionTimer
{
public:
    InferencePipeline (juce::AudioProcessorValueTreeState& t);
    ~InferencePipeline() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock);
    void reset();

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiMessages);
    void getNextBlock (juce::AudioBuffer<float>& bufferToFill);
    void render();
    void hiResTimerCallback() override;

    void loadModel (const ModelInfo& mi);
    void loadMorphModel (const ModelInfo& mi);

    float getRMS() const;
    float getPitch() const;

private:
    struct SynthVoiceDsp
    {
        SynthVoiceDsp()
            : noiseSynthesizer (kNoiseAmpsSize, kModelHopSize),
              harmonicSynthesizer (kHarmonicsSize, kModelHopSize, kModelSampleRate_Hz)
        {
        }

        void reset()
        {
            if (model != nullptr)
                model->reset();
            if (morphModel != nullptr)
                morphModel->reset();
            noiseSynthesizer.reset();
            harmonicSynthesizer.reset();
            wasActive = false;
            morphWasActive = false;
        }

        std::unique_ptr<PredictControlsModel> model;
        std::unique_ptr<PredictControlsModel> morphModel;
        NoiseSynthesizer noiseSynthesizer;
        HarmonicSynthesizer harmonicSynthesizer;
        SynthesisControls synthesisInput;
        SynthesisControls morphSynthesisInput;
        bool wasActive = false;
        bool morphWasActive = false;
    };

    struct EffectChannelDsp
    {
        EffectChannelDsp()
            : noiseSynthesizer (kNoiseAmpsSize, kModelHopSize),
              harmonicSynthesizer (kHarmonicsSize, kModelHopSize, kModelSampleRate_Hz)
        {
        }

        void reset()
        {
            if (model != nullptr)
                model->reset();
            if (morphModel != nullptr)
                morphModel->reset();
            noiseSynthesizer.reset();
            harmonicSynthesizer.reset();
            inputInterpolator.reset();
            wasActive = false;
            morphWasActive = false;
            gateOpen = true;
            gateEnvelope = 1.0f;
        }

        std::unique_ptr<FeatureExtractionModel> featureModel;
        std::unique_ptr<PredictControlsModel> model;
        std::unique_ptr<PredictControlsModel> morphModel;
        NoiseSynthesizer noiseSynthesizer;
        HarmonicSynthesizer harmonicSynthesizer;
        juce::WindowedSincInterpolator inputInterpolator;
        AudioFeatures features;
        SynthesisControls synthesisInput;
        SynthesisControls morphSynthesisInput;
        bool wasActive = false;
        bool morphWasActive = false;
        bool gateOpen = true;
        float gateEnvelope = 1.0f;
    };

    struct EffectHopParams
    {
        float harmonicGain = 1.0f;
        float noiseGain = 1.0f;
        float morphAmount = 0.0f;
        float stereoWidth = 0.0f;
        int pitchShift = 0;
        float inputPitch = 0.0f;
        float inputGain = 0.0f;
        float gateThresholdDb = -80.0f;
        float pitchSnap = 0.0f;
        int scaleIndex = 0;
        int rootKey = 0;
    };

    static constexpr int kNumStereoChannels = 2;

    int userFrameSize = 0;
    int userHopSize = 0;
    double sampleRate = 0.0;

    std::atomic<float> currentPitch = { 0.0f };
    std::atomic<float> currentRMS = { 0.0f };
    std::atomic<bool> swappingModel = false;
    std::atomic<bool> swappingMorphModel = false;
    std::atomic<bool> inputIsStereo = false;
    juce::SpinLock modelSwapLock;

    void renderSynthHop (float harmonicGain,
                         float noiseGain,
                         float morphAmount,
                         float stereoSpread,
                         int pitchShift,
                         float inputPitch,
                         float inputGain);
    void renderEffectHop (const EffectHopParams& params);
    void processEffectChannel (EffectChannelDsp& ch,
                               const float* inputSamples,
                               float* outputSamples,
                               const EffectHopParams& params);

    // Param state.
    juce::AudioProcessorValueTreeState& tree;

    // Output stereo interpolators.
    std::array<juce::WindowedSincInterpolator, kNumStereoChannels> outputInterpolators;

    // Scratch buffers.
    juce::AudioBuffer<float> modelInputBuffer;
    juce::AudioBuffer<float> effectMonoInputBuffer;
    juce::AudioBuffer<float> synthesisBuffer;
    juce::AudioBuffer<float> resampledModelInputBuffer;
    juce::AudioBuffer<float> resampledModelOutputBuffer;

    // FIFOs.
    AudioRingBuffer inputRingBuffer;
    AudioRingBuffer outputRingBuffer;

    // Effect mode per-channel models & DSP (2 channels sharing weights).
    std::array<std::unique_ptr<EffectChannelDsp>, kNumStereoChannels> effectChannels;
    std::array<std::unique_ptr<PredictControlsModel>, kNumStereoChannels> nextEffectModels;
    std::array<std::unique_ptr<PredictControlsModel>, kNumStereoChannels> nextEffectMorphModels;

    // Synth mode per-voice models & DSP (6 voices sharing weights).
    std::array<std::unique_ptr<SynthVoiceDsp>, kMaxSynthVoices> synthVoices;
    std::array<std::unique_ptr<PredictControlsModel>, kMaxSynthVoices> nextSynthModels;
    std::array<std::unique_ptr<PredictControlsModel>, kMaxSynthVoices> nextSynthMorphModels;
    std::array<VoiceControlFeatures, kMaxSynthVoices> voiceFeatures {};

    juce::SmoothedValue<float> smoothedHarmonicGain { 1.0f };
    juce::SmoothedValue<float> smoothedNoiseGain { 1.0f };
    juce::SmoothedValue<float> smoothedMorph { 0.0f };
    juce::SmoothedValue<float> smoothedStereo { 0.0f };

    // MIDI input.
    MidiInputProcessor midiInputProcessor;
};

} // namespace ddsp
