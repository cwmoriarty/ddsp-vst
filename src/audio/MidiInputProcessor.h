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

#include "audio/tflite/ModelBase.h"
#include "audio/tflite/ModelTypes.h"
#include "util/InputUtils.h"

#include <array>

namespace ddsp
{

class MidiInputProcessor
{
public:
    void prepareToPlay (double sampleRate, int blockSize);
    void processMidiMessages (juce::MidiBuffer& midiMessages);
    // Threadsafe call to fetch audio-related features for further processing.
    ddsp::AudioFeatures getCurrentPredictControlsInput();

    // ADSR setters/getters. Modifies the amplitude envelope of each set midi note.
    void setAdsrParameters (float attackTimeSeconds,
                            float decayTimeSeconds,
                            float sustainLevel,
                            float releaseTimeSeconds);
    void setAttack (float attackTimeSeconds);
    void setDecay (float decayTimeSeconds);
    void setSustain (float sustainLevel);
    void setRelease (float releaseTimeSeconds);
    void setGlideTime (float glideTimeSeconds);

private:
    struct HeldNote
    {
        int noteNumber = 0;
        float velocity = 0.0f;
    };

    static constexpr size_t kMaxHeldNotes = 16;
    static constexpr float kVibratoRate_Hz = 5.5f;
    static constexpr float kVibratoMaxDepthSemitones = 0.5f;

    // User-provided hop-size and sample rate, set in prepareToPlay().
    int userHopSize = 0;
    double currentSampleRate = 48000.0;

    // Fixed-size mono legato note stack (audio thread only, zero allocations).
    std::array<HeldNote, kMaxHeldNotes> noteStack {};
    size_t noteStackSize = 0;

    std::atomic<int> currentPitchBend = { static_cast<int> (ddsp::kPitchBendBase) };
    std::atomic<float> currentMidiNote = { ddsp::kMidiNoteA4 };
    std::atomic<float> currentMidiVelocity = { 0.0f };
    std::atomic<float> glideTimeSeconds = { 0.0f };
    std::atomic<float> modWheelDepth = { 0.0f };
    std::atomic<float> expressionGain = { 1.0f };
    std::atomic<float> breathGain = { 1.0f };
    std::atomic<bool> snapGlideToTarget = { true };

    float smoothedMidiNote = ddsp::kMidiNoteA4;
    bool pitchInitialized = false;
    float vibratoPhaseRad = 0.0f;

    juce::ADSR adsr;
    juce::ADSR::Parameters adsrParams;
    bool adsrInitialized = false;
};

} // namespace ddsp
