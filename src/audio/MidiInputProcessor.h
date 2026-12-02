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
#include "util/Constants.h"
#include "util/InputUtils.h"

#include <array>
#include <cstdint>

namespace ddsp
{

struct VoiceControlFeatures
{
    AudioFeatures features {};
    bool active = false;
    float timbreOffset = 0.0f;
    uint64_t triggerOrder = 0;
};

class MidiInputProcessor
{
public:
    static constexpr int kMaxVoices = kMaxSynthVoices;

    void prepareToPlay (double sampleRate, int blockSize);
    void processMidiMessages (juce::MidiBuffer& midiMessages);

    // Threadsafe call to fetch primary voice audio features (backward-compatible mono view).
    ddsp::AudioFeatures getCurrentPredictControlsInput();

    // Threadsafe call to advance and fetch all voice features; returns active voice count.
    int getVoiceControlFeatures (std::array<VoiceControlFeatures, kMaxVoices>& outVoices);

    // ADSR setters. Modifies the amplitude envelope of all voices.
    void setAdsrParameters (float attackTimeSeconds,
                            float decayTimeSeconds,
                            float sustainLevel,
                            float releaseTimeSeconds);
    void setAttack (float attackTimeSeconds);
    void setDecay (float decayTimeSeconds);
    void setSustain (float sustainLevel);
    void setRelease (float releaseTimeSeconds);
    void setGlideTime (float glideTimeSeconds);
    void setMaxVoices (int voices);
    void setMpeEnabled (bool enabled);
    void setPitchBendRange (float semitones);
    void setMpePitchBendRange (float semitones);

    int getMaxVoices() const;
    bool isMpeEnabled() const;

private:
    struct HeldNote
    {
        int noteNumber = 0;
        float velocity = 0.0f;
    };

    struct VoiceState
    {
        int noteNumber = static_cast<int> (ddsp::kMidiNoteA4);
        int channel = 1;
        float velocity = 0.0f;
        float smoothedMidiNote = ddsp::kMidiNoteA4;
        float polyAftertouch = 0.0f;
        bool hasPolyAftertouch = false;
        bool pitchInitialized = false;
        bool snapGlideToTarget = true;
        bool keyHeld = false;
        bool sustainedByPedal = false;
        uint64_t triggerOrder = 0;
        juce::ADSR adsr;
    };

    static constexpr size_t kMaxHeldNotes = 16;
    static constexpr size_t kNumMidiChannels = 16;
    static constexpr float kVibratoRate_Hz = 5.5f;
    static constexpr float kVibratoMaxDepthSemitones = 0.5f;

    void handleNoteOnMono (int midiNoteNumber, float velocity, int channel);
    void handleNoteOffMono (int midiNoteNumber);
    void handleNoteOnPoly (int midiNoteNumber, float velocity, int channel);
    void handleNoteOffPoly (int midiNoteNumber, int channel);
    int allocatePolyVoice (int midiNoteNumber, int channel) const;
    void applyAdsrToAllVoices();

    juce::SpinLock stateLock;

    // User-provided hop-size and sample rate, set in prepareToPlay().
    int userHopSize = 0;
    double currentSampleRate = 48000.0;

    // Fixed-size mono legato note stack (zero allocations).
    std::array<HeldNote, kMaxHeldNotes> noteStack {};
    size_t noteStackSize = 0;

    // Fixed-size voice pool (voice 0 is also used in mono mode).
    std::array<VoiceState, kMaxVoices> voices {};
    uint64_t triggerCounter = 0;
    float lastPolyNote = ddsp::kMidiNoteA4;
    bool hasLastPolyNote = false;

    // Per-channel MIDI/MPE state (indexed 0..15 for MIDI channels 1..16).
    std::array<int, kNumMidiChannels> channelPitchBend {};
    std::array<float, kNumMidiChannels> channelPressure {};
    std::array<bool, kNumMidiChannels> channelHasPressure {};
    std::array<float, kNumMidiChannels> channelTimbre {};

    int globalPitchBend = static_cast<int> (ddsp::kPitchBendBase);
    float glideTimeSeconds = 0.0f;
    float modWheelDepth = 0.0f;
    float expressionGain = 1.0f;
    float breathGain = 1.0f;
    bool sustainPedalDown = false;
    float vibratoPhaseRad = 0.0f;

    int maxVoices = 1;
    bool mpeEnabled = false;
    float pitchBendRangeSemitones = 2.0f;
    float mpePitchBendRangeSemitones = 48.0f;

    juce::ADSR::Parameters adsrParams;
    bool adsrInitialized = false;
};

} // namespace ddsp
