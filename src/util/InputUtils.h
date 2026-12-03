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

#include "Constants.h"
#include "JuceHeader.h"

#include <cmath>
#include <cstdint>

namespace ddsp
{

// Midi-related magic numbers.
static constexpr float kSemitonesPerOctave = 12.0f;
static constexpr float kMidiNoteA4 = 69.0f;
static constexpr float kFreqA4_Hz = 440.f;
// Midi pitch bend messages instruct the synthesizer to shift by a small interval.
// They range from [0,16383], and 8192 represents no pitch bending.
static constexpr float kPitchBendRange = 16384.0f;
static constexpr float kPitchBendBase = kPitchBendRange / 2;
// Most synthesizers are calibrated by default to bend +-2 semitones for this given range.
static constexpr float kPitchRangePerSemitone = kPitchBendRange / 4;

// Remapping methods.
// Maps pitch_Hz to [0,1] based on predefined pitch ranges.
static inline float normalizedPitch (float pitch_Hz)
{
    // Convert to MIDI scale.
    pitch_Hz = juce::jlimit<float> (kPitchRangeMin_Hz, kPitchRangeMax_Hz, pitch_Hz);
    float midi = kSemitonesPerOctave * (std::log2 (pitch_Hz) - std::log2 (kFreqA4_Hz)) + kMidiNoteA4;
    // Normalize.
    return juce::jmap (midi, 0.0f, 127.0f, 0.0f, 1.0f);
}

// Linear maps loudness to [0,1].
// Using 80dB for parity with DDSP-based normalization (github.com/magenta/ddsp/blob/main/ddsp/core.py#L27).
static inline float normalizedLoudness (float dB) { return (dB / 80.0f) + 1.0f; }

// Helper methods.
static inline float offsetPitch (float pitch, int semitoneOffset)
{
    return pitch * std::pow (2, semitoneOffset / kSemitonesPerOctave);
}

static inline std::pair<int, int> pitchLoudnessToMidi (float pitch_Hz, float normalizedLoudness)
{
    pitch_Hz = juce::jlimit<float> (kPitchRangeMin_Hz, kPitchRangeMax_Hz, pitch_Hz);
    int midiPitch =
        static_cast<int> (kSemitonesPerOctave * (std::log2 (pitch_Hz) - std::log2 (kFreqA4_Hz)) + kMidiNoteA4);
    // ensure loudness is between 0 and 1
    normalizedLoudness = juce::jlimit<float> (0.0f, 1.0f, normalizedLoudness);
    int midiVelocity = juce::roundToInt (juce::jmap (normalizedLoudness, 0.0f, 127.0f));

    return std::make_pair (midiPitch, midiVelocity);
}

// Given a midiNote (fractional for glide/vibrato), pitchBend [0,16383], and bend range in semitones, return Hz.
static inline float getFreqFromNoteAndBend (float midiNote, int pitchBend, float bendRangeSemitones = 2.0f)
{
    const float bendNormalized = (static_cast<float> (pitchBend) - kPitchBendBase) / kPitchBendBase;
    const float effectiveNote = midiNote + bendNormalized * bendRangeSemitones;
    const float f0_Hz = std::pow (2.0f, (effectiveNote - kMidiNoteA4) / kSemitonesPerOctave) * kFreqA4_Hz;

    return f0_Hz;
}

// Transparent soft-knee safety limiter: linear below threshold (0.9),
// smoothly saturating peaks toward ceiling (0.99) and zeroing non-finite samples.
static inline float applySafetyLimiter (float sample)
{
    if (! std::isfinite (sample))
        return 0.0f;

    constexpr float kThreshold = 0.9f;
    constexpr float kCeiling = 0.99f;
    constexpr float kHeadroom = kCeiling - kThreshold;

    const float absSample = std::abs (sample);
    if (absSample <= kThreshold)
        return sample;

    const float shaped = kThreshold + kHeadroom * std::tanh ((absSample - kThreshold) / kHeadroom);
    return sample >= 0.0f ? shaped : -shaped;
}

// Quantizes a pitch in Hz toward the nearest note in the chosen musical scale.
// scaleIndex: 0=Chromatic, 1=Major, 2=Minor, 3=Pentatonic. rootKey: 0=C .. 11=B.
static inline float quantizePitchToScale (float f0_hz, float snapAmount, int scaleIndex, int rootKey)
{
    if (snapAmount <= 1e-4f || f0_hz <= 1.0f || ! std::isfinite (f0_hz))
        return f0_hz;

    static constexpr uint16_t kScaleMasks[4] = {
        0x0FFF, // Chromatic
        0x0AB5, // Major:      0, 2, 4, 5, 7, 9, 11
        0x05AD, // Minor:      0, 2, 3, 5, 7, 8, 10
        0x0295, // Pentatonic: 0, 2, 4, 7, 9
    };

    const int safeScale = juce::jlimit (0, 3, scaleIndex);
    const int safeRoot = ((rootKey % 12) + 12) % 12;
    const uint16_t mask = kScaleMasks[safeScale];

    const float midiNote = kSemitonesPerOctave * (std::log2 (f0_hz) - std::log2 (kFreqA4_Hz)) + kMidiNoteA4;
    const int centerNote = juce::roundToInt (midiNote);

    int bestNote = centerNote;
    float bestDist = 1e9f;
    for (int delta = -6; delta <= 6; ++delta)
    {
        const int candidate = centerNote + delta;
        const int pitchClass = ((candidate - safeRoot) % 12 + 12) % 12;
        if ((mask & (1u << pitchClass)) != 0u)
        {
            const float dist = std::abs (static_cast<float> (candidate) - midiNote);
            if (dist < bestDist)
            {
                bestDist = dist;
                bestNote = candidate;
            }
        }
    }

    const float clampedSnap = juce::jlimit (0.0f, 1.0f, snapAmount);
    const float quantizedMidi = midiNote + clampedSnap * (static_cast<float> (bestNote) - midiNote);
    return std::pow (2.0f, (quantizedMidi - kMidiNoteA4) / kSemitonesPerOctave) * kFreqA4_Hz;
}

// Smooth hop-rate hysteresis noise gate. Disabled when thresholdDb <= -79.5 dB.
static inline float updateNoiseGateEnvelope (float loudnessDb, float thresholdDb, bool& gateOpen, float& envelope)
{
    if (thresholdDb <= -79.5f)
    {
        gateOpen = true;
        envelope = 1.0f;
        return 1.0f;
    }

    constexpr float kHysteresisDb = 4.0f;
    if (! gateOpen && loudnessDb >= thresholdDb)
        gateOpen = true;
    else if (gateOpen && loudnessDb < (thresholdDb - kHysteresisDb))
        gateOpen = false;

    if (gateOpen)
        envelope = std::min (1.0f, envelope + 0.5f);
    else
        envelope = (envelope < 1e-3f) ? 0.0f : (envelope * 0.72f);

    return envelope;
}

} // namespace ddsp
