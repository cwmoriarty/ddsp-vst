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

TEST (SynthPolyphonyTest, PolyphonicChordsVoiceStealingAndSustainPedal)
{
    ddsp::MidiInputProcessor midi;
    midi.prepareToPlay (48000.0, 960);
    midi.setAdsrParameters (0.01f, 0.05f, 1.0f, 0.04f);
    midi.setMaxVoices (3);

    // Play a 3-note C major triad (C4=60, E4=64, G4=67).
    juce::MidiBuffer buf;
    buf.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
    buf.addEvent (juce::MidiMessage::noteOn (1, 64, 1.0f), 0);
    buf.addEvent (juce::MidiMessage::noteOn (1, 67, 1.0f), 0);
    midi.processMidiMessages (buf);

    std::array<ddsp::VoiceControlFeatures, ddsp::MidiInputProcessor::kMaxVoices> vf {};
    const int active3 = midi.getVoiceControlFeatures (vf);
    EXPECT_EQ (active3, 3);
    EXPECT_NEAR (vf[0].features.f0_hz, 261.63f, 1.5f);
    EXPECT_NEAR (vf[1].features.f0_hz, 329.63f, 1.5f);
    EXPECT_NEAR (vf[2].features.f0_hz, 392.00f, 1.5f);

    // Hold sustain pedal (CC64=127), release E4 (64): all 3 voices must keep sounding.
    buf.clear();
    buf.addEvent (juce::MidiMessage::controllerEvent (1, 64, 127), 0);
    buf.addEvent (juce::MidiMessage::noteOff (1, 64), 0);
    midi.processMidiMessages (buf);

    for (int i = 0; i < 6; ++i)
        midi.getVoiceControlFeatures (vf);
    EXPECT_GT (vf[1].features.loudness_norm, 0.5f);

    // Play a 4th note (C5=72) while 3 voices are active: oldest voice (C4 in slot 0) is stolen.
    buf.clear();
    buf.addEvent (juce::MidiMessage::noteOn (1, 72, 1.0f), 0);
    midi.processMidiMessages (buf);

    const int activeAfterSteal = midi.getVoiceControlFeatures (vf);
    EXPECT_EQ (activeAfterSteal, 3);
    EXPECT_NEAR (vf[0].features.f0_hz, 523.25f, 2.0f);

    // Release sustain pedal (CC64=0): released note E4 (slot 1) fades to silence while held notes stay active.
    buf.clear();
    buf.addEvent (juce::MidiMessage::controllerEvent (1, 64, 0), 0);
    midi.processMidiMessages (buf);

    for (int i = 0; i < 8; ++i)
        midi.getVoiceControlFeatures (vf);
    EXPECT_FALSE (vf[1].active);
    EXPECT_TRUE (vf[0].active);
    EXPECT_TRUE (vf[2].active);
}

TEST (SynthMpeTest, PerChannelPitchBendPressureAndTimbreIsolation)
{
    ddsp::MidiInputProcessor midi;
    midi.prepareToPlay (48000.0, 960);
    midi.setAdsrParameters (0.01f, 0.05f, 1.0f, 0.05f);
    midi.setMaxVoices (4);
    midi.setMpeEnabled (true);
    midi.setMpePitchBendRange (48.0f);

    // Trigger two simultaneous MPE member notes on ch 2 (A4=69) and ch 3 (A4=69).
    juce::MidiBuffer buf;
    buf.addEvent (juce::MidiMessage::noteOn (2, 69, 1.0f), 0);
    buf.addEvent (juce::MidiMessage::noteOn (3, 69, 1.0f), 0);
    // Bend ch 2 up by +12 semitones (+0.25 of 48 st -> 8192 + 2048 = 10240), leave ch 3 centered.
    buf.addEvent (juce::MidiMessage::pitchWheel (2, 10240), 0);
    // Apply low pressure on ch 2 (0) and high pressure on ch 3 (127).
    buf.addEvent (juce::MidiMessage::channelPressureChange (2, 0), 0);
    buf.addEvent (juce::MidiMessage::channelPressureChange (3, 127), 0);
    // Apply opposite CC74 slide on ch 2 (127 -> +1) and ch 3 (1 -> -1).
    buf.addEvent (juce::MidiMessage::controllerEvent (2, 74, 127), 0);
    buf.addEvent (juce::MidiMessage::controllerEvent (3, 74, 1), 0);
    midi.processMidiMessages (buf);

    std::array<ddsp::VoiceControlFeatures, ddsp::MidiInputProcessor::kMaxVoices> vf {};
    EXPECT_EQ (midi.getVoiceControlFeatures (vf), 2);

    // Ch 2 jumped up an octave to A5 (880 Hz), ch 3 remained at A4 (440 Hz).
    EXPECT_NEAR (vf[0].features.f0_hz, 880.0f, 4.0f);
    EXPECT_NEAR (vf[1].features.f0_hz, 440.0f, 2.0f);

    // Ch 3 pressure is higher than ch 2 pressure.
    EXPECT_GT (vf[1].features.loudness_norm, vf[0].features.loudness_norm * 2.0f);

    // Per-channel timbre offsets are isolated.
    EXPECT_GT (vf[0].timbreOffset, 0.9f);
    EXPECT_LT (vf[1].timbreOffset, -0.9f);
}

TEST (SynthPolyphonyTest, EndToEndPolyphonicChordProducesFiniteAudio)
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;

    juce::ScopedJuceInitialiser_GUI juce_framework;

    DDSPAudioProcessor processor (/*singleThreaded=*/true);
    processor.prepareToPlay (sampleRate, blockSize);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midiBuffer;
    float peakOutput = 0.0f;

    for (int block = 0; block < 20; ++block)
    {
        buffer.clear();
        midiBuffer.clear();
        if (block == 0)
        {
            midiBuffer.addEvent (juce::MidiMessage::noteOn (1, 60, 0.9f), 0);
            midiBuffer.addEvent (juce::MidiMessage::noteOn (1, 64, 0.9f), 0);
            midiBuffer.addEvent (juce::MidiMessage::noteOn (1, 67, 0.9f), 0);
        }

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

TEST (SynthPresetAndUiTest, VoiceTabAndMpeFactoryPreset)
{
    juce::ScopedJuceInitialiser_GUI juce_framework;

    const auto groups = getSliderParamsInfo();
    ASSERT_EQ (groups.size(), 4u);
    EXPECT_EQ (groups[0].first, juce::String ("Controls"));
    EXPECT_EQ (groups[1].first, juce::String ("Voice"));
    EXPECT_EQ (groups[2].first, juce::String ("Envelope"));
    EXPECT_EQ (groups[3].first, juce::String ("Effects"));

    DDSPAudioProcessor processor (/*singleThreaded=*/true);
    processor.prepareToPlay (48000.0, 512);

    // Load factory preset "Expressive Sax MPE" (index 2).
    processor.setCurrentProgram (2);
    EXPECT_EQ (processor.getProgramName (2), juce::String ("Expressive Sax MPE"));
    EXPECT_NEAR (processor.getValueTree().getRawParameterValue ("Voices")->load(), 6.0f, 1e-3f);
    EXPECT_NEAR (processor.getValueTree().getRawParameterValue ("MPE")->load(), 1.0f, 1e-3f);
    EXPECT_EQ (processor.getModelLibrary().getModelList()[static_cast<size_t> (processor.getCurrentModel())].name,
               juce::String ("Saxophone"));

    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    ASSERT_NE (editor, nullptr);
    editor->setSize (656, 704);
    processor.releaseResources();
}

TEST (SynthMorphTest, DualModelMorphProducesFiniteBlendedAudio)
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;

    juce::ScopedJuceInitialiser_GUI juce_framework;

    DDSPAudioProcessor processor (/*singleThreaded=*/true);
    processor.prepareToPlay (sampleRate, blockSize);
    processor.setCurrentProgram (6); // Flute-Violin Morph (50%)
    EXPECT_EQ (processor.getProgramName (6), juce::String ("Flute-Violin Morph"));
    EXPECT_NEAR (processor.getValueTree().getRawParameterValue ("Morph")->load(), 50.0f, 1e-3f);
    EXPECT_EQ (processor.getCurrentModel(), 0);
    EXPECT_EQ (processor.getMorphModel(), 1);

    juce::AudioBuffer<float> buffer (2, blockSize);
    juce::MidiBuffer midiBuffer;
    float peakOutput = 0.0f;

    for (int block = 0; block < 16; ++block)
    {
        buffer.clear();
        midiBuffer.clear();
        if (block == 0)
        {
            midiBuffer.addEvent (juce::MidiMessage::noteOn (1, 64, 0.9f), 0);
            midiBuffer.addEvent (juce::MidiMessage::noteOn (1, 69, 0.9f), 0);
        }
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

TEST (SynthStereoSpreadTest, PolyphonicSpreadSeparatesLeftAndRightChannels)
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;

    juce::ScopedJuceInitialiser_GUI juce_framework;

    auto runChordWithSpread = [&] (float spreadPercent)
    {
        DDSPAudioProcessor proc (/*singleThreaded=*/true);
        auto* spreadParam = proc.getValueTree().getParameter ("StereoSpread");
        EXPECT_NE (spreadParam, nullptr);
        if (spreadParam != nullptr)
            spreadParam->setValueNotifyingHost (spreadParam->convertTo0to1 (spreadPercent));

        proc.prepareToPlay (sampleRate, blockSize);
        juce::AudioBuffer<float> buf (2, blockSize);
        juce::MidiBuffer midi;
        double stereoDiff = 0.0;

        for (int b = 0; b < 16; ++b)
        {
            buf.clear();
            midi.clear();
            if (b == 0)
            {
                // Slot 0 (pan left) = C4, Slot 1 (pan right) = G4.
                midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.9f), 0);
                midi.addEvent (juce::MidiMessage::noteOn (1, 67, 0.9f), 0);
            }
            proc.processBlock (buf, midi);
            if (b >= 4)
            {
                for (int i = 0; i < blockSize; ++i)
                    stereoDiff += std::abs (buf.getSample (0, i) - buf.getSample (1, i));
            }
        }
        proc.releaseResources();
        return stereoDiff;
    };

    EXPECT_NEAR (runChordWithSpread (0.0f), 0.0, 1e-3);
    EXPECT_GT (runChordWithSpread (100.0f), 5.0);
}
