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

#include "audio/MidiInputProcessor.h"

#include <cmath>

namespace ddsp
{

void MidiInputProcessor::prepareToPlay (double sampleRate, int blockSize)
{
    jassert (blockSize > 0);
    userHopSize = blockSize;
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;

    noteStackSize = 0;
    pitchInitialized = false;
    vibratoPhaseRad = 0.0f;
    snapGlideToTarget.store (true, std::memory_order_release);

    // ADSR.
    adsr.setSampleRate (currentSampleRate);
    adsr.reset();
    adsrInitialized = false;
}

void MidiInputProcessor::processMidiMessages (juce::MidiBuffer& midiMessages)
{
    for (const auto metadata : midiMessages)
    {
        const auto message = metadata.getMessage();

        if (message.isNoteOn())
        {
            const int midiNoteNumber = message.getNoteNumber();
            const float velocity = message.getFloatVelocity();
            const bool wasEmpty = (noteStackSize == 0);

            // Remove existing entry for this note to move it to the top of the stack.
            for (size_t i = 0; i < noteStackSize; ++i)
            {
                if (noteStack[i].noteNumber == midiNoteNumber)
                {
                    for (size_t j = i; j + 1 < noteStackSize; ++j)
                        noteStack[j] = noteStack[j + 1];
                    --noteStackSize;
                    break;
                }
            }

            if (noteStackSize == kMaxHeldNotes)
            {
                for (size_t j = 0; j + 1 < noteStackSize; ++j)
                    noteStack[j] = noteStack[j + 1];
                --noteStackSize;
            }

            noteStack[noteStackSize++] = HeldNote { midiNoteNumber, velocity };
            currentMidiNote.store (static_cast<float> (midiNoteNumber), std::memory_order_release);
            currentMidiVelocity.store (velocity, std::memory_order_release);

            if (wasEmpty)
            {
                snapGlideToTarget.store (true, std::memory_order_release);
                adsr.noteOn();
            }
        }
        else if (message.isNoteOff())
        {
            const int midiNoteNumber = message.getNoteNumber();
            for (size_t i = 0; i < noteStackSize; ++i)
            {
                if (noteStack[i].noteNumber == midiNoteNumber)
                {
                    for (size_t j = i; j + 1 < noteStackSize; ++j)
                        noteStack[j] = noteStack[j + 1];
                    --noteStackSize;
                    break;
                }
            }

            if (noteStackSize > 0)
            {
                const auto& prevNote = noteStack[noteStackSize - 1];
                currentMidiNote.store (static_cast<float> (prevNote.noteNumber), std::memory_order_release);
                currentMidiVelocity.store (prevNote.velocity, std::memory_order_release);
            }
            else
            {
                adsr.noteOff();
            }
        }
        else if (message.isPitchWheel())
        {
            currentPitchBend.store (message.getPitchWheelValue(), std::memory_order_release);
        }
        else if (message.isAllNotesOff() || message.isAllSoundOff())
        {
            noteStackSize = 0;
            adsr.noteOff();
            if (message.isAllSoundOff())
                adsr.reset();
        }
        else if (message.isController())
        {
            const int cc = message.getControllerNumber();
            const float normValue = static_cast<float> (message.getControllerValue()) / 127.0f;
            if (cc == 1)
                modWheelDepth.store (normValue, std::memory_order_release);
            else if (cc == 2)
                breathGain.store (normValue, std::memory_order_release);
            else if (cc == 11)
                expressionGain.store (normValue, std::memory_order_release);
        }
    }
}

AudioFeatures MidiInputProcessor::getCurrentPredictControlsInput()
{
    AudioFeatures predictControlsInput;

    const float targetNote = currentMidiNote.load (std::memory_order_acquire);
    const float glideSec = glideTimeSeconds.load (std::memory_order_acquire);
    const float hopDurationSec =
        currentSampleRate > 0.0 ? static_cast<float> (userHopSize / currentSampleRate) : 0.02f;

    const bool shouldSnap = snapGlideToTarget.exchange (false, std::memory_order_acq_rel);
    if (! pitchInitialized || glideSec <= 1e-4f || shouldSnap)
    {
        smoothedMidiNote = targetNote;
        pitchInitialized = true;
    }
    else
    {
        const float alpha = 1.0f - std::exp (-hopDurationSec / glideSec);
        smoothedMidiNote += alpha * (targetNote - smoothedMidiNote);
    }

    const float modDepth = modWheelDepth.load (std::memory_order_acquire);
    float vibratoSemitones = 0.0f;
    if (modDepth > 1e-4f)
    {
        vibratoPhaseRad += juce::MathConstants<float>::twoPi * kVibratoRate_Hz * hopDurationSec;
        if (vibratoPhaseRad >= juce::MathConstants<float>::twoPi)
            vibratoPhaseRad -= juce::MathConstants<float>::twoPi;
        vibratoSemitones = modDepth * kVibratoMaxDepthSemitones * std::sin (vibratoPhaseRad);
    }
    else
    {
        vibratoPhaseRad = 0.0f;
    }

    const float effectiveMidiNote = smoothedMidiNote + vibratoSemitones;
    const float f0_hz = getFreqFromNoteAndBend (effectiveMidiNote, currentPitchBend.load (std::memory_order_acquire));
    const float f0_norm = juce::mapFromLog10 (
        juce::jlimit (kPitchRangeMin_Hz, kPitchRangeMax_Hz, f0_hz), kPitchRangeMin_Hz, kPitchRangeMax_Hz);
    predictControlsInput.f0_norm = f0_norm;
    predictControlsInput.f0_hz = f0_hz;

    const float velocity = currentMidiVelocity.load (std::memory_order_acquire);
    const float ccScale = expressionGain.load (std::memory_order_acquire) * breathGain.load (std::memory_order_acquire);

    for (int i = 0; i < userHopSize; ++i)
    {
        predictControlsInput.loudness_norm = juce::jlimit (0.0f, 1.0f, adsr.getNextSample() * velocity * ccScale);
    }

    return predictControlsInput;
}

void MidiInputProcessor::setAdsrParameters (float attackTimeSeconds,
                                            float decayTimeSeconds,
                                            float sustainLevel,
                                            float releaseTimeSeconds)
{
    if (! adsrInitialized || adsrParams.attack != attackTimeSeconds || adsrParams.decay != decayTimeSeconds
        || adsrParams.sustain != sustainLevel || adsrParams.release != releaseTimeSeconds)
    {
        adsrParams.attack = attackTimeSeconds;
        adsrParams.decay = decayTimeSeconds;
        adsrParams.sustain = sustainLevel;
        adsrParams.release = releaseTimeSeconds;
        adsr.setParameters (adsrParams);
        adsrInitialized = true;
    }
}

void MidiInputProcessor::setAttack (float attackTimeSeconds)
{
    adsrParams.attack = attackTimeSeconds;
    adsr.setParameters (adsrParams);
    adsrInitialized = true;
}

void MidiInputProcessor::setDecay (float decayTimeSeconds)
{
    adsrParams.decay = decayTimeSeconds;
    adsr.setParameters (adsrParams);
    adsrInitialized = true;
}

void MidiInputProcessor::setSustain (float sustainLevel)
{
    adsrParams.sustain = sustainLevel;
    adsr.setParameters (adsrParams);
    adsrInitialized = true;
}

void MidiInputProcessor::setRelease (float releaseTimeSeconds)
{
    adsrParams.release = releaseTimeSeconds;
    adsr.setParameters (adsrParams);
    adsrInitialized = true;
}

void MidiInputProcessor::setGlideTime (float seconds)
{
    glideTimeSeconds.store (juce::jlimit (0.0f, 5.0f, seconds), std::memory_order_release);
}

} // namespace ddsp
