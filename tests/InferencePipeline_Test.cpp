#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <memory>

#include "PluginProcessor.h"
#include "audio/MidiInputProcessor.h"
#include "audio/tflite/FeatureExtractionModel.h"
#include "audio/tflite/PredictControlsModel.h"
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

TEST (DelegateBenchmarkTest, CompareCpuAndXnnpackDelegatesAndSharedWeightsCache)
{
    juce::ScopedJuceInitialiser_GUI juce_framework;

    ddsp::ModelLibrary library;
    ASSERT_FALSE (library.getModelList().empty());
    const auto& fluteInfo = library.getModelList().front();

    ddsp::AudioFeatures testInput {};
    testInput.f0_hz = 440.0f;
    testInput.f0_norm = ddsp::normalizedPitch (440.0f);
    testInput.loudness_norm = 0.75f;

    auto benchPredict = [&] (ddsp::InferenceDelegate mode, const char* label, ddsp::SynthesisControls& lastOut)
    {
        ddsp::PredictControlsModel model (fluteInfo, mode);
        ddsp::SynthesisControls out {};
        for (int i = 0; i < 5; ++i)
            model.call (testInput, out);
        model.reset();

        constexpr int kIters = 100;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < kIters; ++i)
            model.call (testInput, out);
        const auto elapsedUs =
            std::chrono::duration_cast<std::chrono::microseconds> (std::chrono::steady_clock::now() - start).count();

        lastOut = out;
        std::cout << "[BENCH PredictControls] " << label << " (" << model.getActiveDelegateName()
                  << "): " << (static_cast<double> (elapsedUs) / kIters) << " us/hop" << std::endl;
        return model.getActiveDelegateName();
    };

    ddsp::SynthesisControls cpuOut {}, fp32Out {}, fp16Out {};
    EXPECT_EQ (benchPredict (ddsp::InferenceDelegate::Cpu, "CPU", cpuOut), "cpu");
    const auto fp32Name = benchPredict (ddsp::InferenceDelegate::XnnpackFp32, "XNNPACK FP32", fp32Out);
    const auto fp16Name = benchPredict (ddsp::InferenceDelegate::XnnpackFp16, "XNNPACK FP16", fp16Out);

#ifdef TFLITE_BUILD_WITH_XNNPACK_DELEGATE
    EXPECT_EQ (fp32Name, "xnnpack_fp32");
    EXPECT_EQ (fp16Name, "xnnpack_fp16");
#else
    juce::ignoreUnused (fp32Name, fp16Name);
#endif

    // FP32 XNNPACK must closely match CPU reference output.
    EXPECT_NEAR (fp32Out.amplitude, cpuOut.amplitude, 1e-3f);
    EXPECT_TRUE (std::isfinite (fp16Out.amplitude));
    float maxFp32Diff = 0.0f;
    float maxFp16Diff = 0.0f;
    for (int i = 0; i < ddsp::kHarmonicsSize; ++i)
    {
        maxFp32Diff = std::max (maxFp32Diff, std::abs (fp32Out.harmonics[i] - cpuOut.harmonics[i]));
        maxFp16Diff = std::max (maxFp16Diff, std::abs (fp16Out.harmonics[i] - cpuOut.harmonics[i]));
    }
    std::cout << "[BENCH PredictControls] max harmonic diff vs CPU: FP32=" << maxFp32Diff
              << " FP16=" << maxFp16Diff << std::endl;
    EXPECT_LT (maxFp32Diff, 1e-3f);

    // FeatureExtractionModel benchmark (CPU vs XNNPACK FP32 vs FP16).
    juce::AudioBuffer<float> sineFrame (1, ddsp::kModelFrameSize);
    for (int i = 0; i < ddsp::kModelFrameSize; ++i)
        sineFrame.setSample (
            0, i, 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi * 440.0f * i / ddsp::kModelSampleRate_Hz));

    auto benchExtract = [&] (ddsp::InferenceDelegate mode, const char* label, ddsp::AudioFeatures& lastOut)
    {
        ddsp::FeatureExtractionModel model (mode);
        ddsp::AudioFeatures out {};
        for (int i = 0; i < 3; ++i)
            model.call (sineFrame, out);

        constexpr int kIters = 50;
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < kIters; ++i)
            model.call (sineFrame, out);
        const auto elapsedUs =
            std::chrono::duration_cast<std::chrono::microseconds> (std::chrono::steady_clock::now() - start).count();

        lastOut = out;
        std::cout << "[BENCH FeatureExtraction] " << label << " (" << model.getActiveDelegateName()
                  << "): " << (static_cast<double> (elapsedUs) / kIters) << " us/hop, f0=" << out.f0_hz << " Hz"
                  << std::endl;
    };

    ddsp::AudioFeatures extCpu {}, extFp32 {}, extFp16 {};
    benchExtract (ddsp::InferenceDelegate::Cpu, "CPU", extCpu);
    benchExtract (ddsp::InferenceDelegate::XnnpackFp32, "XNNPACK FP32", extFp32);
    benchExtract (ddsp::InferenceDelegate::XnnpackFp16, "XNNPACK FP16", extFp16);
    EXPECT_NEAR (extFp32.f0_hz, extCpu.f0_hz, 2.0f);
    EXPECT_NEAR (extFp32.f0_hz, 440.0f, 15.0f);

    // Verify multiple PredictControlsModel instances share one FlatBufferModel + XNNPACK weights cache safely.
    auto sharedFp32 = ddsp::PredictControlsModel::createSharedResources (fluteInfo, true);
    ddsp::PredictControlsModel voiceA (sharedFp32, ddsp::InferenceDelegate::XnnpackFp32);
    ddsp::PredictControlsModel voiceB (sharedFp32, ddsp::InferenceDelegate::XnnpackFp32);

    ddsp::SynthesisControls outA {}, outB {};
    voiceA.call (testInput, outA);
    voiceB.call (testInput, outB);
    EXPECT_FLOAT_EQ (outA.amplitude, outB.amplitude);
    EXPECT_GT (outA.amplitude, 0.0f);

    auto sharedFp16 = ddsp::PredictControlsModel::createSharedResources (fluteInfo, true);
    ddsp::PredictControlsModel voiceC (sharedFp16, ddsp::InferenceDelegate::XnnpackFp16);
    ddsp::PredictControlsModel voiceD (sharedFp16, ddsp::InferenceDelegate::XnnpackFp16);

    ddsp::SynthesisControls outC {}, outD {};
    voiceC.call (testInput, outC);
    voiceD.call (testInput, outD);
    EXPECT_FLOAT_EQ (outC.amplitude, outD.amplitude);
    EXPECT_GT (outC.amplitude, 0.0f);
}

TEST (PresetManagerTest, FactoryAndUserPresetsRoundTripAndOrderedTabs)
{
    juce::ScopedJuceInitialiser_GUI juce_framework;

    // Dry / Wet must appear on the primary Controls tab on DDSP Effect.
    const auto groups = getSliderParamsInfo();
    ASSERT_FALSE (groups.empty());
    EXPECT_EQ (groups.front().first, juce::String ("Controls"));
    bool foundDryWetInControls = false;
    for (const auto& info : groups.front().second)
    {
        if (info.paramID == "DryWet")
            foundDryWetInControls = true;
    }
    EXPECT_TRUE (foundDryWetInControls);

    juce::File tempDir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                             .getNonexistentChildFile ("ddsp_preset_test_", "", false);
    ASSERT_TRUE (tempDir.createDirectory().wasOk());
    struct DirCleanup
    {
        juce::File dir;
        ~DirCleanup() { dir.deleteRecursively(); }
    } cleanup { tempDir };

    DDSPAudioProcessor processor (/*singleThreaded=*/true);
    processor.prepareToPlay (48000.0, 512);
    auto& pm = processor.getPresetManager();
    pm.setUserPresetDirectory (tempDir);

    const int factoryCount = static_cast<int> (pm.getPresets().size());
    ASSERT_GE (factoryCount, 5);
    EXPECT_EQ (processor.getNumPrograms(), factoryCount);

    // Load factory preset "Parallel Violin (50%)" via DAW program API.
    processor.setCurrentProgram (1);
    EXPECT_EQ (processor.getProgramName (1), juce::String ("Parallel Violin (50%)"));
    EXPECT_NEAR (processor.getValueTree().getRawParameterValue ("DryWet")->load(), 50.0f, 1e-3f);
    EXPECT_EQ (processor.getModelLibrary().getModelList()[static_cast<size_t> (processor.getCurrentModel())].name,
               juce::String ("Violin"));

    // Factory presets cannot be deleted.
    EXPECT_FALSE (pm.deleteUserPreset (1));

    // Modify parameters, save a user preset, switch away, reload, and verify exact restoration.
    auto* dryWetParam = processor.getValueTree().getParameter ("DryWet");
    ASSERT_NE (dryWetParam, nullptr);
    dryWetParam->setValueNotifyingHost (dryWetParam->convertTo0to1 (33.0f));
    processor.loadModel (0); // Flute

    ASSERT_TRUE (pm.saveUserPreset ("My Custom Blend"));
    EXPECT_EQ (static_cast<int> (pm.getPresets().size()), factoryCount + 1);
    EXPECT_TRUE (pm.isCurrentPresetUser());
    const int userIdx = pm.getCurrentPresetIndex();

    // Switch to another preset, then back to user preset.
    ASSERT_TRUE (pm.loadPreset (1));
    EXPECT_NEAR (processor.getValueTree().getRawParameterValue ("DryWet")->load(), 50.0f, 1e-3f);

    ASSERT_TRUE (pm.loadPreset (userIdx));
    EXPECT_NEAR (processor.getValueTree().getRawParameterValue ("DryWet")->load(), 33.0f, 1e-3f);
    EXPECT_EQ (processor.getCurrentModel(), 0);

    // Delete user preset cleanly.
    ASSERT_TRUE (pm.deleteUserPreset (userIdx));
    EXPECT_EQ (static_cast<int> (pm.getPresets().size()), factoryCount);

    // Open and resize editor with Preset bar and responsive Controls panel.
    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditor());
    ASSERT_NE (editor, nullptr);
    editor->setSize (656, 704);
    editor->setSize (900, 740);
    processor.releaseResources();
}

TEST (ModelMorphTest, MorphBlendsDistinctModelsAndPersistsState)
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;

    juce::ScopedJuceInitialiser_GUI juce_framework;

    auto renderWithMorph = [&] (float morphPercent)
    {
        DDSPAudioProcessor proc (/*singleThreaded=*/true);
        proc.loadModel (0); // Flute
        proc.loadMorphModel (2); // Trumpet
        auto* morphParam = proc.getValueTree().getParameter ("Morph");
        EXPECT_NE (morphParam, nullptr);
        if (morphParam != nullptr)
            morphParam->setValueNotifyingHost (morphParam->convertTo0to1 (morphPercent));

        proc.prepareToPlay (sampleRate, blockSize);
        std::vector<float> out;
        out.reserve (blockSize * 20);
        juce::MidiBuffer midi;
        for (int b = 0; b < 20; ++b)
        {
            juce::AudioBuffer<float> buf (2, blockSize);
            for (int i = 0; i < blockSize; ++i)
            {
                const float t = static_cast<float> (b * blockSize + i) / static_cast<float> (sampleRate);
                const float s = 0.4f * std::sin (2.0f * juce::MathConstants<float>::pi * 440.0f * t);
                buf.setSample (0, i, s);
                buf.setSample (1, i, s);
            }
            proc.processBlock (buf, midi);
            for (int i = 0; i < blockSize; ++i)
            {
                EXPECT_TRUE (std::isfinite (buf.getSample (0, i)));
                out.push_back (buf.getSample (0, i));
            }
        }
        proc.releaseResources();
        return out;
    };

    const auto out0 = renderWithMorph (0.0f);
    const auto out50 = renderWithMorph (50.0f);
    const auto out100 = renderWithMorph (100.0f);

    double diff0vs50 = 0.0;
    double diff50vs100 = 0.0;
    for (size_t i = 3072; i < out0.size(); ++i)
    {
        diff0vs50 += std::abs (out0[i] - out50[i]);
        diff50vs100 += std::abs (out50[i] - out100[i]);
    }
    EXPECT_GT (diff0vs50, 1.0);
    EXPECT_GT (diff50vs100, 1.0);

    // Verify morphModel persists across state save/restore and factory morph preset loads cleanly.
    DDSPAudioProcessor proc (/*singleThreaded=*/true);
    proc.prepareToPlay (sampleRate, blockSize);
    proc.loadModel (0);
    proc.loadMorphModel (3); // Saxophone
    juce::MemoryBlock state;
    proc.getStateInformation (state);

    proc.loadMorphModel (1);
    EXPECT_EQ (proc.getMorphModel(), 1);
    proc.setStateInformation (state.getData(), static_cast<int> (state.getSize()));
    EXPECT_EQ (proc.getMorphModel(), 3);

    proc.setCurrentProgram (6); // Flute-Violin Morph
    EXPECT_EQ (proc.getProgramName (6), juce::String ("Flute-Violin Morph"));
    EXPECT_NEAR (proc.getValueTree().getRawParameterValue ("Morph")->load(), 50.0f, 1e-3f);
    EXPECT_EQ (proc.getCurrentModel(), 0);
    EXPECT_EQ (proc.getMorphModel(), 1);
    proc.releaseResources();
}

TEST (StereoWidthTest, DualMonoEffectPreservesStereoDifferenceAtFullWidth)
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 512;

    juce::ScopedJuceInitialiser_GUI juce_framework;

    auto runWithWidth = [&] (float widthPercent)
    {
        DDSPAudioProcessor proc (/*singleThreaded=*/true);
        auto* widthParam = proc.getValueTree().getParameter ("StereoWidth");
        EXPECT_NE (widthParam, nullptr);
        if (widthParam != nullptr)
            widthParam->setValueNotifyingHost (widthParam->convertTo0to1 (widthPercent));

        proc.prepareToPlay (sampleRate, blockSize);
        juce::MidiBuffer midi;
        double stereoDiff = 0.0;
        for (int b = 0; b < 20; ++b)
        {
            juce::AudioBuffer<float> buf (2, blockSize);
            for (int i = 0; i < blockSize; ++i)
            {
                const float t = static_cast<float> (b * blockSize + i) / static_cast<float> (sampleRate);
                // Distinct frequencies on L (261.6 Hz C4) and R (523.25 Hz C5).
                buf.setSample (0, i, 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi * 261.63f * t));
                buf.setSample (1, i, 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi * 523.25f * t));
            }
            proc.processBlock (buf, midi);
            if (b >= 8)
            {
                for (int i = 0; i < blockSize; ++i)
                    stereoDiff += std::abs (buf.getSample (0, i) - buf.getSample (1, i));
            }
        }
        proc.releaseResources();
        return stereoDiff;
    };

    EXPECT_NEAR (runWithWidth (0.0f), 0.0, 1e-3);
    EXPECT_GT (runWithWidth (100.0f), 5.0);
}

TEST (InputGateAndPitchSnapTest, QuantizePitchToScaleAndHysteresisNoiseGate)
{
    // C Major scale (scaleIndex=1, rootKey=0): C#4 (277.18 Hz) snaps to C4 (261.63 Hz) or D4 (293.66 Hz).
    // 285 Hz is slightly sharp of C#4 -> closest C Major note is D4 (293.66 Hz).
    const float snappedMajor = ddsp::quantizePitchToScale (285.0f, 1.0f, 1, 0);
    EXPECT_NEAR (snappedMajor, 293.66f, 0.5f);

    // 50% snap moves halfway in log-frequency space between 285 Hz and 293.66 Hz.
    const float halfSnap = ddsp::quantizePitchToScale (285.0f, 0.5f, 1, 0);
    EXPECT_GT (halfSnap, 287.0f);
    EXPECT_LT (halfSnap, 292.0f);

    // Chromatic snap (scaleIndex=0): 448 Hz snaps to A4 (440 Hz).
    const float snappedChromatic = ddsp::quantizePitchToScale (448.0f, 1.0f, 0, 0);
    EXPECT_NEAR (snappedChromatic, 440.0f, 0.5f);

    // Pentatonic C Major (0,2,4,7,9): F4 (349.23 Hz, MIDI 65) is outside pentatonic; nearest is E4 (329.63 Hz, MIDI 64).
    const float snappedPentatonic = ddsp::quantizePitchToScale (349.23f, 1.0f, 3, 0);
    EXPECT_NEAR (snappedPentatonic, 329.63f, 0.5f);

    // Disabled gate (-80 dB) always stays open at 1.0.
    bool gateOpen = true;
    float env = 1.0f;
    EXPECT_FLOAT_EQ (ddsp::updateNoiseGateEnvelope (-70.0f, -80.0f, gateOpen, env), 1.0f);
    EXPECT_TRUE (gateOpen);

    // Active gate (-30 dB): quiet signal (-50 dB) closes smoothly to 0.0; loud signal (-20 dB) reopens quickly.
    for (int i = 0; i < 30; ++i)
        ddsp::updateNoiseGateEnvelope (-50.0f, -30.0f, gateOpen, env);
    EXPECT_FALSE (gateOpen);
    EXPECT_FLOAT_EQ (env, 0.0f);

    // Hysteresis: -32 dB stays closed until reaching -30 dB.
    ddsp::updateNoiseGateEnvelope (-32.0f, -30.0f, gateOpen, env);
    EXPECT_FALSE (gateOpen);

    // Above threshold (-25 dB): opens back to 1.0 in 2 hops.
    ddsp::updateNoiseGateEnvelope (-25.0f, -30.0f, gateOpen, env);
    EXPECT_TRUE (gateOpen);
    ddsp::updateNoiseGateEnvelope (-25.0f, -30.0f, gateOpen, env);
    EXPECT_FLOAT_EQ (env, 1.0f);

    // End-to-end gated silence on Effect processor with InputGate = -10 dB and low-level noise.
    juce::ScopedJuceInitialiser_GUI juce_framework;
    DDSPAudioProcessor proc (/*singleThreaded=*/true);
    auto* gateParam = proc.getValueTree().getParameter ("InputGate");
    ASSERT_NE (gateParam, nullptr);
    gateParam->setValueNotifyingHost (gateParam->convertTo0to1 (-10.0f));
    proc.prepareToPlay (48000.0, 512);

    juce::MidiBuffer midi;
    float tailPeak = 0.0f;
    for (int b = 0; b < 40; ++b)
    {
        juce::AudioBuffer<float> buf (2, 512);
        for (int i = 0; i < 512; ++i)
        {
            const float quiet = 0.0005f * std::sin (2.0f * juce::MathConstants<float>::pi * 440.0f * i / 48000.0f);
            buf.setSample (0, i, quiet);
            buf.setSample (1, i, quiet);
        }
        proc.processBlock (buf, midi);
        if (b >= 30)
            tailPeak = std::max (tailPeak, buf.getMagnitude (0, 512));
    }
    EXPECT_LT (tailPeak, 1e-3f);
    proc.releaseResources();
}
