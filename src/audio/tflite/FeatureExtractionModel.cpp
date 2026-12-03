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

#include "audio/tflite/FeatureExtractionModel.h"

#include <cstring>

namespace ddsp
{

FeatureExtractionModel::FeatureExtractionModel (InferenceDelegate delegateMode)
    : ModelBase (BinaryData::extract_features_micro_tflite,
                 BinaryData::extract_features_micro_tfliteSize,
                 kNumFeatureExtractionThreads,
                 delegateMode)
{
    cacheOutputIndices();
}

FeatureExtractionModel::FeatureExtractionModel (SharedModelResources resources, InferenceDelegate delegateMode)
    : ModelBase (std::move (resources), kNumFeatureExtractionThreads, delegateMode)
{
    cacheOutputIndices();
}

SharedModelResources FeatureExtractionModel::createSharedResources (bool withWeightsCache)
{
    return SharedModelResources::create (
        BinaryData::extract_features_micro_tflite, BinaryData::extract_features_micro_tfliteSize, withWeightsCache);
}

void FeatureExtractionModel::cacheOutputIndices()
{
    if (interpreter != nullptr && interpreter->outputs().size() >= outputTensorIndices.size())
    {
        for (size_t i = 0; i < outputTensorIndices.size(); ++i)
            outputTensorIndices[i] = interpreter->outputs()[i];
    }
}

void FeatureExtractionModel::call (const juce::AudioBuffer<float>& audioInput, AudioFeatures& output)
{
    if (interpreter == nullptr)
        return;

    const int numSamples = audioInput.getNumSamples();
    if (numSamples > 0)
    {
        std::memcpy (interpreter->typed_input_tensor<float> (0),
                     audioInput.getReadPointer (0),
                     static_cast<size_t> (numSamples) * sizeof (float));
    }

    if (auto status = interpreter->Invoke(); status != kTfLiteOk)
    {
        std::cerr << "Failed to compute, status code: " << status << std::endl;
    }

    // Outputs: [0]=f0_scaled, [1]=pw_scaled, [2]=f0_hz, [3]=pw_db
    output.f0_norm = *interpreter->typed_tensor<float> (outputTensorIndices[0]);
    output.loudness_norm = *interpreter->typed_tensor<float> (outputTensorIndices[1]);
    output.f0_hz = *interpreter->typed_tensor<float> (outputTensorIndices[2]);
    output.loudness_db = *interpreter->typed_tensor<float> (outputTensorIndices[3]);
}

} // namespace ddsp
