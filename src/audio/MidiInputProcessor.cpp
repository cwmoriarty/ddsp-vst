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
#include <limits>

namespace ddsp
{

void MidiInputProcessor::prepareToPlay (double sampleRate, int blockSize)
{
    jassert (blockSize > 0);
    const juce::SpinLock::ScopedLockType lock (stateLock);

    userHopSize = blockSize;
    currentSampleRate = sampleRate > 0.0 ? sampleRate : 48000.0;

    noteStackSize = 0;
    triggerCounter = 0;
    hasLastPolyNote = false;
    sustainPedalDown = false;
    vibratoPhaseRad = 0.0f;
    globalPitchBend = static_cast<int> (ddsp::kPitchBendBase);

    channelPitchBend.fill (static_cast<int> (ddsp::kPitchBendBase));
    channelPressure.fill (0.0f);
    channelHasPressure.fill (false);
    channelTimbre.fill (0.0f);

    for (auto& voice : voices)
    {
        voice.noteNumber = static_cast<int> (ddsp::kMidiNoteA4);
        voice.channel = 1;
        voice.velocity = 0.0f;
        voice.smoothedMidiNote = ddsp::kMidiNoteA4;
        voice.polyAftertouch = 0.0f;
        voice.hasPolyAftertouch = false;
        voice.pitchInitialized = false;
        voice.snapGlideToTarget = true;
        voice.keyHeld = false;
        voice.sustainedByPedal = false;
        voice.triggerOrder = 0;
        voice.adsr.setSampleRate (currentSampleRate);
        voice.adsr.reset();
    }

    adsrInitialized = false;
}

void MidiInputProcessor::handleNoteOnMono (int midiNoteNumber, float velocity, int channel)
{
    const bool wasEmpty = (noteStackSize == 0);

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

    auto& v = voices[0];
    v.noteNumber = midiNoteNumber;
    v.channel = channel;
    v.velocity = velocity;
    v.keyHeld = true;
    v.sustainedByPedal = false;
    v.hasPolyAftertouch = false;
    v.triggerOrder = ++triggerCounter;

    if (wasEmpty)
    {
        v.snapGlideToTarget = true;
        v.adsr.noteOn();
    }
}

void MidiInputProcessor::handleNoteOffMono (int midiNoteNumber)
{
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

    auto& v = voices[0];
    if (noteStackSize > 0)
    {
        const auto& prevNote = noteStack[noteStackSize - 1];
        v.noteNumber = prevNote.noteNumber;
        v.velocity = prevNote.velocity;
    }
    else
    {
        v.keyHeld = false;
        if (sustainPedalDown)
        {
            v.sustainedByPedal = true;
        }
        else
        {
            v.sustainedByPedal = false;
            v.adsr.noteOff();
        }
    }
}

int MidiInputProcessor::allocatePolyVoice (int midiNoteNumber, int channel) const
{
    const int voiceLimit = juce::jlimit (1, kMaxVoices, maxVoices);

    // 1. Reuse a voice already assigned to this note (and channel in MPE mode).
    for (int i = 0; i < voiceLimit; ++i)
    {
        const auto& v = voices[static_cast<size_t> (i)];
        const bool sameChannel = (! mpeEnabled || v.channel == channel);
        if (v.noteNumber == midiNoteNumber && sameChannel && (v.keyHeld || v.sustainedByPedal || v.adsr.isActive()))
            return i;
    }

    // 2. Find an idle voice.
    for (int i = 0; i < voiceLimit; ++i)
    {
        const auto& v = voices[static_cast<size_t> (i)];
        if (! v.keyHeld && ! v.sustainedByPedal && ! v.adsr.isActive())
            return i;
    }

    // 3. Steal oldest releasing voice.
    int bestReleasing = -1;
    uint64_t oldestReleasingOrder = std::numeric_limits<uint64_t>::max();
    for (int i = 0; i < voiceLimit; ++i)
    {
        const auto& v = voices[static_cast<size_t> (i)];
        if (! v.keyHeld && ! v.sustainedByPedal && v.triggerOrder < oldestReleasingOrder)
        {
            oldestReleasingOrder = v.triggerOrder;
            bestReleasing = i;
        }
    }
    if (bestReleasing >= 0)
        return bestReleasing;

    // 4. Steal oldest active voice.
    int oldestIdx = 0;
    uint64_t oldestOrder = voices[0].triggerOrder;
    for (int i = 1; i < voiceLimit; ++i)
    {
        if (voices[static_cast<size_t> (i)].triggerOrder < oldestOrder)
        {
            oldestOrder = voices[static_cast<size_t> (i)].triggerOrder;
            oldestIdx = i;
        }
    }
    return oldestIdx;
}

void MidiInputProcessor::handleNoteOnPoly (int midiNoteNumber, float velocity, int channel)
{
    const int voiceIdx = allocatePolyVoice (midiNoteNumber, channel);
    auto& v = voices[static_cast<size_t> (voiceIdx)];

    if (mpeEnabled && channel >= 2 && channel <= 16)
    {
        const size_t chIdx = static_cast<size_t> (channel - 1);
        channelHasPressure[chIdx] = false;
        channelPressure[chIdx] = 0.0f;
    }

    v.noteNumber = midiNoteNumber;
    v.channel = channel;
    v.velocity = velocity;
    v.keyHeld = true;
    v.sustainedByPedal = false;
    v.hasPolyAftertouch = false;
    v.polyAftertouch = 0.0f;
    v.triggerOrder = ++triggerCounter;

    if (glideTimeSeconds > 1e-4f && hasLastPolyNote)
    {
        v.smoothedMidiNote = lastPolyNote;
        v.pitchInitialized = true;
        v.snapGlideToTarget = false;
    }
    else
    {
        v.snapGlideToTarget = true;
    }

    lastPolyNote = static_cast<float> (midiNoteNumber);
    hasLastPolyNote = true;
    v.adsr.noteOn();
}

void MidiInputProcessor::handleNoteOffPoly (int midiNoteNumber, int channel)
{
    const int voiceLimit = juce::jlimit (1, kMaxVoices, maxVoices);
    for (int i = 0; i < voiceLimit; ++i)
    {
        auto& v = voices[static_cast<size_t> (i)];
        const bool sameChannel = (! mpeEnabled || v.channel == channel);
        if (v.keyHeld && v.noteNumber == midiNoteNumber && sameChannel)
        {
            v.keyHeld = false;
            if (sustainPedalDown)
            {
                v.sustainedByPedal = true;
            }
            else
            {
                v.sustainedByPedal = false;
                v.adsr.noteOff();
            }
            break;
        }
    }
}

void MidiInputProcessor::processMidiMessages (juce::MidiBuffer& midiMessages)
{
    const juce::SpinLock::ScopedLockType lock (stateLock);

    for (const auto metadata : midiMessages)
    {
        const auto message = metadata.getMessage();
        const int channel = juce::jlimit (1, static_cast<int> (kNumMidiChannels), message.getChannel());
        const size_t chIdx = static_cast<size_t> (channel - 1);

        if (message.isNoteOn())
        {
            if (maxVoices <= 1)
                handleNoteOnMono (message.getNoteNumber(), message.getFloatVelocity(), channel);
            else
                handleNoteOnPoly (message.getNoteNumber(), message.getFloatVelocity(), channel);
        }
        else if (message.isNoteOff())
        {
            if (maxVoices <= 1)
                handleNoteOffMono (message.getNoteNumber());
            else
                handleNoteOffPoly (message.getNoteNumber(), channel);
        }
        else if (message.isPitchWheel())
        {
            const int bendValue = message.getPitchWheelValue();
            channelPitchBend[chIdx] = bendValue;
            if (! mpeEnabled || channel == 1)
                globalPitchBend = bendValue;
        }
        else if (message.isChannelPressure())
        {
            const float pressure = static_cast<float> (message.getChannelPressureValue()) / 127.0f;
            channelPressure[chIdx] = pressure;
            channelHasPressure[chIdx] = true;
        }
        else if (message.isAftertouch())
        {
            const int note = message.getNoteNumber();
            const float pressure = static_cast<float> (message.getAfterTouchValue()) / 127.0f;
            for (auto& v : voices)
            {
                if (v.noteNumber == note && (v.keyHeld || v.sustainedByPedal))
                {
                    v.polyAftertouch = pressure;
                    v.hasPolyAftertouch = true;
                }
            }
        }
        else if (message.isAllNotesOff() || message.isAllSoundOff())
        {
            noteStackSize = 0;
            sustainPedalDown = false;
            for (auto& v : voices)
            {
                v.keyHeld = false;
                v.sustainedByPedal = false;
                v.adsr.noteOff();
                if (message.isAllSoundOff())
                    v.adsr.reset();
            }
        }
        else if (message.isController())
        {
            const int cc = message.getControllerNumber();
            const float normValue = static_cast<float> (message.getControllerValue()) / 127.0f;
            if (cc == 1)
            {
                modWheelDepth = normValue;
            }
            else if (cc == 2)
            {
                breathGain = normValue;
            }
            else if (cc == 11)
            {
                expressionGain = normValue;
            }
            else if (cc == 64)
            {
                const bool pedalNowDown = (message.getControllerValue() >= 64);
                if (sustainPedalDown && ! pedalNowDown)
                {
                    for (auto& v : voices)
                    {
                        if (v.sustainedByPedal && ! v.keyHeld)
                        {
                            v.sustainedByPedal = false;
                            v.adsr.noteOff();
                        }
                    }
                }
                sustainPedalDown = pedalNowDown;
            }
            else if (cc == 74)
            {
                // MPE Slide / Timbre: neutral at 64 -> 0.0, range [-1, +1].
                const float centered = (static_cast<float> (message.getControllerValue()) - 64.0f) / 63.0f;
                channelTimbre[chIdx] = juce::jlimit (-1.0f, 1.0f, centered);
            }
        }
    }
}

int MidiInputProcessor::getVoiceControlFeatures (std::array<VoiceControlFeatures, kMaxVoices>& outVoices)
{
    const juce::SpinLock::ScopedLockType lock (stateLock);

    const float hopDurationSec = currentSampleRate > 0.0 ? static_cast<float> (userHopSize / currentSampleRate) : 0.02f;

    float vibratoSemitones = 0.0f;
    if (modWheelDepth > 1e-4f)
    {
        vibratoPhaseRad += juce::MathConstants<float>::twoPi * kVibratoRate_Hz * hopDurationSec;
        if (vibratoPhaseRad >= juce::MathConstants<float>::twoPi)
            vibratoPhaseRad -= juce::MathConstants<float>::twoPi;
        vibratoSemitones = modWheelDepth * kVibratoMaxDepthSemitones * std::sin (vibratoPhaseRad);
    }
    else
    {
        vibratoPhaseRad = 0.0f;
    }

    const float ccScale = expressionGain * breathGain;
    const float globalBendSemitones =
        ((static_cast<float> (globalPitchBend) - kPitchBendBase) / kPitchBendBase) * pitchBendRangeSemitones;

    int activeVoiceCount = 0;

    for (int i = 0; i < kMaxVoices; ++i)
    {
        auto& v = voices[static_cast<size_t> (i)];
        auto& out = outVoices[static_cast<size_t> (i)];

        const bool voiceActive = v.adsr.isActive();
        out.active = voiceActive;
        out.triggerOrder = v.triggerOrder;

        const float targetNote = static_cast<float> (v.noteNumber);
        const bool shouldSnap = v.snapGlideToTarget;
        v.snapGlideToTarget = false;

        if (! v.pitchInitialized || glideTimeSeconds <= 1e-4f || shouldSnap)
        {
            v.smoothedMidiNote = targetNote;
            v.pitchInitialized = true;
        }
        else
        {
            const float alpha = 1.0f - std::exp (-hopDurationSec / glideTimeSeconds);
            v.smoothedMidiNote += alpha * (targetNote - v.smoothedMidiNote);
        }

        const size_t chIdx = static_cast<size_t> (juce::jlimit (1, static_cast<int> (kNumMidiChannels), v.channel) - 1);
        float effectiveMidiNote = v.smoothedMidiNote + vibratoSemitones + globalBendSemitones;
        float pressureScale = 1.0f;
        float timbreOffset = 0.0f;

        if (mpeEnabled && v.channel >= 2 && v.channel <= 16)
        {
            const float bendRaw = static_cast<float> (channelPitchBend[chIdx]);
            const float memberBendNorm = (bendRaw - kPitchBendBase) / kPitchBendBase;
            effectiveMidiNote += memberBendNorm * mpePitchBendRangeSemitones;

            if (channelHasPressure[chIdx])
                pressureScale = 0.25f + 0.75f * channelPressure[chIdx];

            timbreOffset = channelTimbre[chIdx];
        }
        else if (v.hasPolyAftertouch)
        {
            pressureScale = 0.25f + 0.75f * v.polyAftertouch;
        }

        const float f0_hz = getFreqFromNoteAndBend (effectiveMidiNote, static_cast<int> (kPitchBendBase), 0.0f);
        const float f0_norm = juce::mapFromLog10 (
            juce::jlimit (kPitchRangeMin_Hz, kPitchRangeMax_Hz, f0_hz), kPitchRangeMin_Hz, kPitchRangeMax_Hz);

        out.features.f0_hz = f0_hz;
        out.features.f0_norm = f0_norm;
        out.timbreOffset = timbreOffset;

        float loudness = 0.0f;
        if (voiceActive)
        {
            const float gainScale = v.velocity * ccScale * pressureScale;
            for (int s = 0; s < userHopSize; ++s)
            {
                loudness = juce::jlimit (0.0f, 1.0f, v.adsr.getNextSample() * gainScale);
            }
            ++activeVoiceCount;
        }
        out.features.loudness_norm = loudness;
    }

    return activeVoiceCount;
}

AudioFeatures MidiInputProcessor::getCurrentPredictControlsInput()
{
    std::array<VoiceControlFeatures, kMaxVoices> voiceFeatures {};
    getVoiceControlFeatures (voiceFeatures);
    return voiceFeatures[0].features;
}

void MidiInputProcessor::applyAdsrToAllVoices()
{
    for (auto& v : voices)
        v.adsr.setParameters (adsrParams);
    adsrInitialized = true;
}

void MidiInputProcessor::setAdsrParameters (float attackTimeSeconds,
                                            float decayTimeSeconds,
                                            float sustainLevel,
                                            float releaseTimeSeconds)
{
    const juce::SpinLock::ScopedLockType lock (stateLock);
    if (! adsrInitialized || adsrParams.attack != attackTimeSeconds || adsrParams.decay != decayTimeSeconds
        || adsrParams.sustain != sustainLevel || adsrParams.release != releaseTimeSeconds)
    {
        adsrParams.attack = attackTimeSeconds;
        adsrParams.decay = decayTimeSeconds;
        adsrParams.sustain = sustainLevel;
        adsrParams.release = releaseTimeSeconds;
        applyAdsrToAllVoices();
    }
}

void MidiInputProcessor::setAttack (float attackTimeSeconds)
{
    const juce::SpinLock::ScopedLockType lock (stateLock);
    adsrParams.attack = attackTimeSeconds;
    applyAdsrToAllVoices();
}

void MidiInputProcessor::setDecay (float decayTimeSeconds)
{
    const juce::SpinLock::ScopedLockType lock (stateLock);
    adsrParams.decay = decayTimeSeconds;
    applyAdsrToAllVoices();
}

void MidiInputProcessor::setSustain (float sustainLevel)
{
    const juce::SpinLock::ScopedLockType lock (stateLock);
    adsrParams.sustain = sustainLevel;
    applyAdsrToAllVoices();
}

void MidiInputProcessor::setRelease (float releaseTimeSeconds)
{
    const juce::SpinLock::ScopedLockType lock (stateLock);
    adsrParams.release = releaseTimeSeconds;
    applyAdsrToAllVoices();
}

void MidiInputProcessor::setGlideTime (float seconds)
{
    const juce::SpinLock::ScopedLockType lock (stateLock);
    glideTimeSeconds = juce::jlimit (0.0f, 5.0f, seconds);
}

void MidiInputProcessor::setMaxVoices (int newMaxVoices)
{
    const juce::SpinLock::ScopedLockType lock (stateLock);
    const int clamped = juce::jlimit (1, kMaxVoices, newMaxVoices);
    if (clamped < maxVoices)
    {
        for (int i = clamped; i < kMaxVoices; ++i)
        {
            voices[static_cast<size_t> (i)].keyHeld = false;
            voices[static_cast<size_t> (i)].sustainedByPedal = false;
            voices[static_cast<size_t> (i)].adsr.noteOff();
        }
    }
    if (clamped == 1 && maxVoices > 1)
    {
        noteStackSize = 0;
    }
    maxVoices = clamped;
}

void MidiInputProcessor::setMpeEnabled (bool enabled)
{
    const juce::SpinLock::ScopedLockType lock (stateLock);
    mpeEnabled = enabled;
}

void MidiInputProcessor::setPitchBendRange (float semitones)
{
    const juce::SpinLock::ScopedLockType lock (stateLock);
    pitchBendRangeSemitones = juce::jlimit (1.0f, 48.0f, semitones);
}

void MidiInputProcessor::setMpePitchBendRange (float semitones)
{
    const juce::SpinLock::ScopedLockType lock (stateLock);
    mpePitchBendRangeSemitones = juce::jlimit (1.0f, 96.0f, semitones);
}

int MidiInputProcessor::getMaxVoices() const { return maxVoices; }

bool MidiInputProcessor::isMpeEnabled() const { return mpeEnabled; }

} // namespace ddsp
