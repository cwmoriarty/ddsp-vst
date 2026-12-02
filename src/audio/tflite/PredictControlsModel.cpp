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

#include "audio/tflite/PredictControlsModel.h"
#include "util/Constants.h"

#include <cmath>
#include <cstring>

namespace ddsp
{

PredictControlsModel::PredictControlsModel (const ModelInfo& mi, InferenceDelegate delegateMode)
    : ModelBase (mi.data.begin(), mi.data.getSize(), kNumPredictControlsThreads, delegateMode, true)
{
    cacheTensorIndices();
    reset();
}

PredictControlsModel::PredictControlsModel (SharedModelResources resources, InferenceDelegate delegateMode)
    : ModelBase (std::move (resources), kNumPredictControlsThreads, delegateMode, true)
{
    cacheTensorIndices();
    reset();
}

SharedModelResources PredictControlsModel::createSharedResources (const ModelInfo& mi, bool withWeightsCache)
{
    return SharedModelResources::create (mi.data.begin(), mi.data.getSize(), withWeightsCache);
}

void PredictControlsModel::cacheTensorIndices()
{
    if (interpreter == nullptr)
        return;

    for (int i = 0; i < static_cast<int> (interpreter->inputs().size()); ++i)
    {
        const std::string_view inputName (interpreter->GetInputName (i));
        if (inputName == kInputTensorName_F0)
            inputIdxF0 = i;
        else if (inputName == kInputTensorName_Loudness)
            inputIdxLoudness = i;
        else if (inputName == kInputTensorName_State)
            inputIdxState = i;
        else
            std::cerr << "Invalid tensor name: " + juce::StringRef (inputName.data()) << std::endl;
    }

    for (int i = 0; i < static_cast<int> (interpreter->outputs().size()); ++i)
    {
        const std::string_view outputName (interpreter->GetOutputName (i));
        if (outputName == kOutputTensorName_Amplitude)
            outputIdxAmplitude = i;
        else if (outputName == kOutputTensorName_Harmonics)
            outputIdxHarmonics = i;
        else if (outputName == kOutputTensorName_NoiseAmps)
            outputIdxNoiseAmps = i;
        else if (outputName == kOutputTensorName_State)
            outputIdxState = i;
        else
            std::cerr << "Invalid tensor name: " + juce::StringRef (outputName.data()) << std::endl;
    }
}

void PredictControlsModel::call (const AudioFeatures& input, SynthesisControls& output)
{
    if (interpreter == nullptr)
        return;

    if (inputIdxF0 >= 0)
        *interpreter->typed_input_tensor<float> (inputIdxF0) = input.f0_norm;
    if (inputIdxLoudness >= 0)
        *interpreter->typed_input_tensor<float> (inputIdxLoudness) = input.loudness_norm;
    if (inputIdxState >= 0)
        std::memcpy (interpreter->typed_input_tensor<float> (inputIdxState),
                     gruState.data(),
                     gruState.size() * sizeof (float));

    // Run tflite graph computation on input.
    if (auto status = interpreter->Invoke(); status != kTfLiteOk)
    {
        std::cerr << "Failed to compute, status code: " << status << std::endl;
    }

    if (outputIdxAmplitude >= 0)
        output.amplitude = *interpreter->typed_output_tensor<float> (outputIdxAmplitude);
    if (outputIdxHarmonics >= 0)
        std::memcpy (output.harmonics.data(),
                     interpreter->typed_output_tensor<float> (outputIdxHarmonics),
                     static_cast<size_t> (kHarmonicsSize) * sizeof (float));
    if (outputIdxNoiseAmps >= 0)
        std::memcpy (output.noiseAmps.data(),
                     interpreter->typed_output_tensor<float> (outputIdxNoiseAmps),
                     static_cast<size_t> (kNoiseAmpsSize) * sizeof (float));
    if (outputIdxState >= 0)
        std::memcpy (gruState.data(),
                     interpreter->typed_output_tensor<float> (outputIdxState),
                     gruState.size() * sizeof (float));

    for (int i = 0; i < kHarmonicsSize; ++i)
    {
        if (std::isnan (output.harmonics[i]))
        {
            DBG ("is_nan");
            output.harmonics[i] = 0.f;
            output.amplitude = 0.f;
        }
    }

    output.f0_hz = input.f0_hz;
}

void PredictControlsModel::reset()
{
    juce::FloatVectorOperations::clear (gruState.data(), static_cast<int> (gruState.size()));
}

const PredictControlsModel::Metadata PredictControlsModel::getMetadata (const ModelInfo& mi)
{
    PredictControlsModel::Metadata metadata;
    // read model metadata
    juce::MemoryInputStream modelBufferStream (static_cast<const void*> (mi.data.begin()), mi.data.getSize(), false);
    juce::ZipFile zf (&modelBufferStream, false);

    if (const juce::ZipFile::ZipEntry* e = zf.getEntry ("metadata.json", true))
    {
        if (juce::InputStream* is = zf.createStreamForEntry (*e))
        {
            juce::var json = juce::JSON::parse (is->readEntireStreamAsString());

            DBG (juce::JSON::toString (json));

            metadata.minPitch_Hz = json["mean_min_pitch_note_hz"];
            metadata.maxPitch_Hz = json["mean_max_pitch_note_hz"];
            metadata.minPower_dB = json["mean_min_power_note"];
            metadata.maxPower_dB = json["mean_max_power_note"];
            metadata.version = json["version"].toString().toUTF8();
            metadata.exportTime = json["export_time"].toString().toUTF8();

            delete is;
        }
    }
    else
    {
        DBG ("Cannot access model metadata.");
    }

    return metadata;
}

} // namespace ddsp
