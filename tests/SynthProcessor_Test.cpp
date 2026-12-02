#include <algorithm>
#include <cmath>
#include <memory>

#include "PluginProcessor.h"
#include "audio/MidiInputProcessor.h"
#include "ui/ParamInfo.h"

#include <gtest/gtest.h>

TEST (SynthParamInfoTest, AllSynthDefaultsWithinRange)
{
    bool foundAttack = false;
    bool foundDecay = false;
    bool foundSustain = false;
    bool foundRelease = false;
    bool foundGlide = false;

    for (const auto& [groupName, infos] : getSliderParamsInfo())
    {
        for (const auto& info : infos)
        {
            EXPECT_LT (info.rangeMin, info.rangeMax) << info.paramID;
            EXPECT_GE (info.defaultValue, info.rangeMin) << info.paramID;
            EXPECT_LE (info.defaultValue, info.rangeMax) << info.paramID;

            if (info.paramID == "Attack")
                foundAttack = true;
            else if (info.paramID == "Decay")
                foundDecay = true;
            else if (info.paramID == "Sustain")
                foundSustain = true;
            else if (info.paramID == "Release")
                foundRelease = true;
            else if (info.paramID == "Glide")
                foundGlide = true;
        }
    }

    EXPECT_TRUE (foundAttack);
    EXPECT_TRUE (foundDecay);
    EXPECT_TRUE (foundSustain);
    EXPECT_TRUE (foundRelease);
    EXPECT_TRUE (foundGlide);
}

TEST (SynthMidiTest, LegatoNoteStackGlideVibratoAndExpression)
{
    ddsp::MidiInputProcessor midi;
    midi.prepareToPlay (48000.0, 960); // 20 ms hop
    midi.setAdsrParameters (0.01f, 0.1f, 1.0f, 0.05f);

    // Hold C4 (60), then overlap E4 (64), then release E4: pitch must return to C4 while envelope stays active.
    juce::MidiBuffer buf;
    buf.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
    midi.processMidiMessages (buf);
    const auto c4 = midi.getCurrentPredictControlsInput();
    EXPECT_NEAR (c4.f0_hz, 261.63f, 1.5f);
    EXPECT_GT (c4.loudness_norm, 0.5f);

    buf.clear();
    buf.addEvent (juce::MidiMessage::noteOn (1, 64, 1.0f), 0);
    midi.processMidiMessages (buf);
    const auto e4 = midi.getCurrentPredictControlsInput();
    EXPECT_NEAR (e4.f0_hz, 329.63f, 1.5f);

    buf.clear();
    buf.addEvent (juce::MidiMessage::noteOff (1, 64), 0);
    midi.processMidiMessages (buf);
    const auto backToC4 = midi.getCurrentPredictControlsInput();
    EXPECT_NEAR (backToC4.f0_hz, 261.63f, 1.5f);
    EXPECT_GT (backToC4.loudness_norm, 0.5f);

    // Glide from C4 (60) to C5 (72) with 0.2s portamento must pass through intermediate frequencies.
    midi.setGlideTime (0.2f);
    buf.clear();
    buf.addEvent (juce::MidiMessage::noteOn (1, 72, 1.0f), 0);
    midi.processMidiMessages (buf);
    const auto midGlide = midi.getCurrentPredictControlsInput();
    EXPECT_GT (midGlide.f0_hz, 265.0f);
    EXPECT_LT (midGlide.f0_hz, 515.0f);

    ddsp::AudioFeatures settled {};
    for (int i = 0; i < 60; ++i)
        settled = midi.getCurrentPredictControlsInput();
    EXPECT_NEAR (settled.f0_hz, 523.25f, 5.0f);

    // CC1 Mod Wheel must modulate pitch above and below center frequency.
    midi.setGlideTime (0.0f);
    buf.clear();
    buf.addEvent (juce::MidiMessage::noteOn (1, 69, 1.0f), 0); // A4 = 440 Hz
    buf.addEvent (juce::MidiMessage::controllerEvent (1, 1, 127), 0);
    midi.processMidiMessages (buf);

    float minHz = 1e9f;
    float maxHz = 0.0f;
    for (int i = 0; i < 12; ++i)
    {
        const auto f = midi.getCurrentPredictControlsInput();
        minHz = std::min (minHz, f.f0_hz);
        maxHz = std::max (maxHz, f.f0_hz);
    }
    EXPECT_LT (minHz, 435.0f);
    EXPECT_GT (maxHz, 445.0f);

    // CC11 Expression scales loudness proportionally.
    buf.clear();
    buf.addEvent (juce::MidiMessage::controllerEvent (1, 1, 0), 0);
    buf.addEvent (juce::MidiMessage::controllerEvent (1, 11, 127), 0);
    midi.processMidiMessages (buf);
    const float fullExpr = midi.getCurrentPredictControlsInput().loudness_norm;

    buf.clear();
    buf.addEvent (juce::MidiMessage::controllerEvent (1, 11, 64), 0);
    midi.processMidiMessages (buf);
    const float halfExpr = midi.getCurrentPredictControlsInput().loudness_norm;
    EXPECT_GT (fullExpr, 0.8f);
    EXPECT_NEAR (halfExpr / fullExpr, 64.0f / 127.0f, 0.05f);

    // All Notes Off releases the held note cleanly.
    buf.clear();
    buf.addEvent (juce::MidiMessage::allNotesOff (1), 0);
    midi.processMidiMessages (buf);
    ddsp::AudioFeatures afterAllOff {};
    for (int i = 0; i < 15; ++i)
        afterAllOff = midi.getCurrentPredictControlsInput();
    EXPECT_NEAR (afterAllOff.loudness_norm, 0.0f, 1e-4f);
}

TEST (SynthEndToEndTest, MidiNoteProducesSynthesizedAudio)
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;

    juce::ScopedJuceInitialiser_GUI juce_framework;

    DDSPAudioProcessor processor (/*singleThreaded=*/true);
    EXPECT_TRUE (processor.acceptsMidi());
    processor.prepareToPlay (sampleRate, blockSize);
    EXPECT_EQ (processor.getLatencySamples(), 960); // 20 ms at 48 kHz

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midiBuffer;
    float peakOutput = 0.0f;

    for (int block = 0; block < 16; ++block)
    {
        buffer.clear();
        midiBuffer.clear();
        if (block == 0)
            midiBuffer.addEvent (juce::MidiMessage::noteOn (1, 69, 1.0f), 0);

        processor.processBlock (buffer, midiBuffer);
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
        {
            const float* ptr = buffer.getReadPointer (ch);
            for (int i = 0; i < blockSize; ++i)
            {
                ASSERT_TRUE (std::isfinite (ptr[i]));
                peakOutput = std::max (peakOutput, std::abs (ptr[i]));
            }
        }
    }

    EXPECT_GT (peakOutput, 0.01f);
    EXPECT_LE (peakOutput, 0.99f);
    processor.releaseResources();
}
