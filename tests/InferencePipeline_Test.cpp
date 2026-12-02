#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>

#include "PluginProcessor.h"
#include "audio/MidiInputProcessor.h"
#include "ui/ParamInfo.h"
#include "util/Constants.h"
#include "util/InputUtils.h"

#include <gtest/gtest.h>

constexpr char ASSETS_DIR[] = "assets";

juce::File locateAsset (const std::string& name)
{
    juce::File executableDir = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    for (juce::File enclosingDir = executableDir; ! enclosingDir.isRoot();
         enclosingDir = enclosingDir.getParentDirectory())
    {
        juce::File maybeAsset = enclosingDir.getChildFile (ASSETS_DIR).getChildFile (name);
        if (maybeAsset.existsAsFile())
        {
            return maybeAsset;
        }
    }
    return juce::File {};
}

std::unique_ptr<juce::FileOutputStream> openForOverwriting (const juce::File& file)
{
    auto stream = std::make_unique<juce::FileOutputStream> (file);
    if (stream->openedOk())
    {
        stream->setPosition (0);
        stream->truncate();
    }
    return stream;
}

TEST (EndToEndTest, Render)
{
    constexpr char inputFilename[] = "ddsp_input_48k.wav";
    constexpr char outputFilename[] = "ddsp_input_48k_test_output.wav";
    constexpr double sampleRate = 48000.0;
    constexpr int numChannels = 1;
    constexpr int bitsPerSample = 16;
    constexpr int frameSize = 512;

    // For message manager, timers, etc.
    juce::ScopedJuceInitialiser_GUI juce_framework;

    juce::File inputFile = locateAsset (inputFilename);
    ASSERT_NE (inputFile, juce::File {}) << "Could not locate the input file: " << inputFile.getFullPathName();

    juce::AudioFormatManager formatManager;
    formatManager.registerBasicFormats();
    juce::AudioFormatReader* reader = formatManager.createReaderFor (inputFile);
    ASSERT_NE (reader, nullptr) << "Could not open the input file for reading: " << inputFile.getFullPathName();

    auto readerSource = std::make_unique<juce::AudioFormatReaderSource> (reader, true);
    juce::AudioTransportSource transportSource;
    transportSource.setSource (readerSource.get(), 0, nullptr, reader->sampleRate);

    juce::File outputFile = inputFile.getSiblingFile (outputFilename);
    std::unique_ptr<juce::FileOutputStream> outputStream = openForOverwriting (outputFile);

    std::unique_ptr<juce::AudioFormatWriter> writer;
    juce::WavAudioFormat format;
    writer.reset (format.createWriterFor (outputStream.release(), sampleRate, numChannels, bitsPerSample, {}, 0));
    ASSERT_NE (writer, nullptr) << "Could not open the output file for writing: " << outputFile.getFullPathName();

    DDSPAudioProcessor processor (/*singleThreaded=*/true);

    transportSource.prepareToPlay (frameSize, sampleRate);
    processor.prepareToPlay (sampleRate, frameSize);

    juce::AudioBuffer<float> buffer (numChannels, frameSize);
    juce::MidiBuffer midiBuffer;
    juce::AudioSourceChannelInfo info (buffer);
    transportSource.start();

    while (! transportSource.hasStreamFinished())
    {
        transportSource.getNextAudioBlock (info);
        processor.processBlock (buffer, midiBuffer);
        writer->writeFromAudioSampleBuffer (buffer, 0, frameSize);
    }

    transportSource.releaseResources();
}

TEST (EditorStateTest, XYOffsetsPreservedAcrossEditorReopen)
{
    juce::ScopedJuceInitialiser_GUI juce_framework;

    DDSPAudioProcessor processor (/*singleThreaded=*/true);
    auto* pitchParam = processor.getValueTree().getParameter ("InputPitch");
    auto* gainParam = processor.getValueTree().getParameter ("InputGain");
    ASSERT_NE (pitchParam, nullptr);
    ASSERT_NE (gainParam, nullptr);

    const float expectedPitchNorm = pitchParam->convertTo0to1 (0.25f);
    const float expectedGainNorm = gainParam->convertTo0to1 (-0.2f);
    pitchParam->setValueNotifyingHost (expectedPitchNorm);
    gainParam->setValueNotifyingHost (expectedGainNorm);

    // Open, resize, close, and reopen the editor; offsets must not reset.
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
        ASSERT_NE (editor, nullptr);
        editor->setSize (800, 700);
    }
    {
        std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
        ASSERT_NE (editor, nullptr);
        editor->setSize (656, 672);
    }

    EXPECT_NEAR (processor.getPitchOffset(), 0.25f, 1e-4f);
    EXPECT_NEAR (processor.getLoudnessOffset(), -0.2f, 1e-4f);
}

TEST (StateSafetyTest, NullAndCorruptStateAndInvalidModelIndex)
{
    juce::ScopedJuceInitialiser_GUI juce_framework;

    DDSPAudioProcessor processor (/*singleThreaded=*/true);
    processor.prepareToPlay (48000.0, 512);

    // Null, empty, and corrupt state blobs must be ignored without crashing.
    EXPECT_NO_FATAL_FAILURE (processor.setStateInformation (nullptr, 0));
    EXPECT_NO_FATAL_FAILURE (processor.setStateInformation (nullptr, 16));
    const char garbage[] = "not-valid-xml-state";
    EXPECT_NO_FATAL_FAILURE (processor.setStateInformation (garbage, static_cast<int> (sizeof (garbage))));

    // Out-of-range model indices must be ignored safely.
    const int before = processor.getCurrentModel();
    processor.loadModel (-1);
    processor.loadModel (9999);
    EXPECT_EQ (processor.getCurrentModel(), before);

    // Valid round-trip state save & restore.
    processor.loadModel (1);
    juce::MemoryBlock savedState;
    processor.getStateInformation (savedState);
    ASSERT_GT (savedState.getSize(), 0u);

    processor.loadModel (0);
    EXPECT_EQ (processor.getCurrentModel(), 0);
    processor.setStateInformation (savedState.getData(), static_cast<int> (savedState.getSize()));
    EXPECT_EQ (processor.getCurrentModel(), 1);
}

TEST (OfflineRenderTest, NonRealtimeFreezeProducesAudio)
{
    constexpr double sampleRate = 48000.0;
    constexpr int frameSize = 512;

    juce::ScopedJuceInitialiser_GUI juce_framework;

    juce::File inputFile = locateAsset ("ddsp_input_48k.wav");
    ASSERT_NE (inputFile, juce::File {});

    juce::AudioFormatManager formatManager;
    formatManager.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (inputFile));
    ASSERT_NE (reader, nullptr);

    // Fresh non-singleThreaded instance configured for offline freeze/bounce.
    DDSPAudioProcessor processor (/*singleThreaded=*/false);
    processor.setNonRealtime (true);
    processor.prepareToPlay (sampleRate, frameSize);

    juce::AudioBuffer<float> buffer (1, frameSize);
    juce::MidiBuffer midiBuffer;
    float peakOutput = 0.0f;
    const int64_t totalSamples = std::min<int64_t> (reader->lengthInSamples, 48000);

    for (int64_t pos = 0; pos < totalSamples; pos += frameSize)
    {
        buffer.clear();
        const int numToRead = static_cast<int> (std::min<int64_t> (frameSize, totalSamples - pos));
        reader->read (&buffer, 0, numToRead, pos, true, false);
        processor.processBlock (buffer, midiBuffer);
        peakOutput = std::max (peakOutput, buffer.getMagnitude (0, frameSize));
    }

    EXPECT_GT (peakOutput, 0.01f);
    processor.releaseResources();
}

TEST (ModelLibraryTest, LoadsBinaryUserModelAndRejectsCorruptFile)
{
    juce::ScopedJuceInitialiser_GUI juce_framework;

    ddsp::ModelLibrary library;
    ASSERT_TRUE (library.getPathToBundledModels().isDirectory());
    ASSERT_EQ (library.getModelList().size(), static_cast<size_t> (ddsp::kNumEmbeddedPredictControlsModels));
    EXPECT_EQ (library.getModelList().front().name, juce::String ("Flute"));

    const juce::File bundledFlute = library.getPathToBundledModels().getChildFile ("Flute.tflite");
    ASSERT_TRUE (bundledFlute.existsAsFile());
    juce::MemoryBlock fluteBytes;
    ASSERT_TRUE (bundledFlute.loadFileAsData (fluteBytes));
    ASSERT_GT (fluteBytes.getSize(), 0u);

    juce::File tempDir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                             .getNonexistentChildFile ("ddsp_model_library_test_", "", false);
    ASSERT_TRUE (tempDir.createDirectory().wasOk());

    struct DirCleanup
    {
        juce::File dir;
        ~DirCleanup() { dir.deleteRecursively(); }
    } cleanup { tempDir };

    juce::File validModelFile = tempDir.getChildFile ("CustomFlute.tflite");
    ASSERT_TRUE (validModelFile.replaceWithData (fluteBytes.getData(), fluteBytes.getSize()));

    juce::File corruptModelFile = tempDir.getChildFile ("CorruptModel.tflite");
    const char corruptBytes[] = "not-a-valid-flatbuffer-model";
    ASSERT_TRUE (corruptModelFile.replaceWithData (corruptBytes, sizeof (corruptBytes)));

    library.setShowAlerts (false);
    library.setPathToUserModels (tempDir);
    library.searchPathForModels();

    const auto& models = library.getModelList();
    ASSERT_EQ (models.size(), static_cast<size_t> (ddsp::kNumEmbeddedPredictControlsModels + 1));

    const auto& customModel = models.back();
    EXPECT_EQ (customModel.name, juce::String ("CustomFlute"));
    EXPECT_EQ (customModel.data.getSize(), fluteBytes.getSize());
    EXPECT_EQ (std::memcmp (customModel.data.getData(), fluteBytes.getData(), fluteBytes.getSize()), 0);
    EXPECT_EQ (customModel.timestamp, models.front().timestamp);
}

TEST (ModelLibraryTest, HandlesEmptyModelDirectoriesSafely)
{
    juce::ScopedJuceInitialiser_GUI juce_framework;

    juce::File emptyDir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                              .getNonexistentChildFile ("ddsp_empty_models_test_", "", false);
    ASSERT_TRUE (emptyDir.createDirectory().wasOk());

    struct DirCleanup
    {
        juce::File dir;
        ~DirCleanup() { dir.deleteRecursively(); }
    } cleanup { emptyDir };

    ddsp::ModelLibrary library;
    library.setShowAlerts (false);
    library.setPathToBundledModels (emptyDir);
    library.setPathToUserModels (emptyDir);
    library.reloadModels();

    EXPECT_TRUE (library.getModelList().empty());
    EXPECT_EQ (library.getModelTimestamp (0), juce::String (""));
    EXPECT_EQ (library.getModelIdx ("missing"), 0);
}

TEST (ParamInfoTest, DefaultsWithinRangeAndOutputGainSupportsBoost)
{
    bool foundOutputGain = false;
    for (const auto& [groupName, infos] : getSliderParamsInfo())
    {
        for (const auto& info : infos)
        {
            EXPECT_LT (info.rangeMin, info.rangeMax) << info.paramID;
            EXPECT_GE (info.defaultValue, info.rangeMin) << info.paramID;
            EXPECT_LE (info.defaultValue, info.rangeMax) << info.paramID;

            if (info.paramID == "OutputGain")
            {
                foundOutputGain = true;
                EXPECT_FLOAT_EQ (info.rangeMin, -60.0f);
                EXPECT_FLOAT_EQ (info.rangeMax, 12.0f);
                EXPECT_FLOAT_EQ (info.defaultValue, 0.0f);
            }
        }
    }
    EXPECT_TRUE (foundOutputGain);
}

TEST (MidiInputProcessorTest, NoteOnOffAndAdsrParameters)
{
    ddsp::MidiInputProcessor midi;
    midi.prepareToPlay (48000.0, 960);
    midi.setAdsrParameters (0.01f, 0.1f, 0.8f, 0.05f);

    juce::MidiBuffer noteOnBuf;
    noteOnBuf.addEvent (juce::MidiMessage::noteOn (1, 69, 1.0f), 0);
    midi.processMidiMessages (noteOnBuf);

    // Repeating unchanged ADSR values must not disrupt the active envelope.
    midi.setAdsrParameters (0.01f, 0.1f, 0.8f, 0.05f);
    const auto activeFeatures = midi.getCurrentPredictControlsInput();
    EXPECT_NEAR (activeFeatures.f0_hz, 440.0f, 1.0f);
    EXPECT_GT (activeFeatures.loudness_norm, 0.5f);

    // NoteOff for a different note must not release the current note.
    juce::MidiBuffer otherOffBuf;
    otherOffBuf.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
    midi.processMidiMessages (otherOffBuf);
    const auto stillHeld = midi.getCurrentPredictControlsInput();
    EXPECT_GT (stillHeld.loudness_norm, 0.5f);

    // NoteOff for the active note releases the envelope to silence.
    juce::MidiBuffer noteOffBuf;
    noteOffBuf.addEvent (juce::MidiMessage::noteOff (1, 69), 0);
    midi.processMidiMessages (noteOffBuf);

    ddsp::AudioFeatures releasedFeatures {};
    for (int i = 0; i < 10; ++i)
        releasedFeatures = midi.getCurrentPredictControlsInput();
    EXPECT_NEAR (releasedFeatures.loudness_norm, 0.0f, 1e-4f);
}

TEST (SafetyLimiterTest, LinearBelowThresholdCapsPeaksAndZerosNonFinite)
{
    EXPECT_FLOAT_EQ (ddsp::applySafetyLimiter (0.0f), 0.0f);
    EXPECT_FLOAT_EQ (ddsp::applySafetyLimiter (0.5f), 0.5f);
    EXPECT_FLOAT_EQ (ddsp::applySafetyLimiter (-0.5f), -0.5f);
    EXPECT_FLOAT_EQ (ddsp::applySafetyLimiter (0.9f), 0.9f);
    EXPECT_FLOAT_EQ (ddsp::applySafetyLimiter (-0.9f), -0.9f);

    const float posHot = ddsp::applySafetyLimiter (5.0f);
    const float negHot = ddsp::applySafetyLimiter (-5.0f);
    EXPECT_GT (posHot, 0.9f);
    EXPECT_LE (posHot, 0.99f);
    EXPECT_FLOAT_EQ (negHot, -posHot);

    EXPECT_FLOAT_EQ (ddsp::applySafetyLimiter (std::numeric_limits<float>::quiet_NaN()), 0.0f);
    EXPECT_FLOAT_EQ (ddsp::applySafetyLimiter (std::numeric_limits<float>::infinity()), 0.0f);
    EXPECT_FLOAT_EQ (ddsp::applySafetyLimiter (-std::numeric_limits<float>::infinity()), 0.0f);
}

TEST (DryWetMixTest, ZeroPercentWetReturnsLatencyAlignedDrySignal)
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;

    juce::ScopedJuceInitialiser_GUI juce_framework;

    DDSPAudioProcessor processor (/*singleThreaded=*/true);
    auto* dryWetParam = processor.getValueTree().getParameter ("DryWet");
    ASSERT_NE (dryWetParam, nullptr);
    dryWetParam->setValueNotifyingHost (0.0f); // 0% wet -> 100% delayed dry

    processor.prepareToPlay (sampleRate, blockSize);
    const int expectedLatency = processor.getLatencySamples();
    ASSERT_EQ (expectedLatency, 3072); // 64 ms at 48 kHz

    // Process 8 blocks (4096 samples) with a single impulse at sample 0.
    std::vector<float> output;
    output.reserve (4096);
    juce::MidiBuffer midiBuffer;
    for (int block = 0; block < 8; ++block)
    {
        juce::AudioBuffer<float> buffer (2, blockSize);
        buffer.clear();
        if (block == 0)
        {
            buffer.setSample (0, 0, 0.5f);
            buffer.setSample (1, 0, -0.4f);
        }
        processor.processBlock (buffer, midiBuffer);
        for (int i = 0; i < blockSize; ++i)
            output.push_back (buffer.getSample (0, i));
    }

    EXPECT_NEAR (output[static_cast<size_t> (expectedLatency)], 0.5f, 1e-4f);
    EXPECT_NEAR (output[static_cast<size_t> (expectedLatency - 1)], 0.0f, 1e-4f);
    EXPECT_NEAR (output[static_cast<size_t> (expectedLatency + 1)], 0.0f, 1e-4f);
    processor.releaseResources();
}
