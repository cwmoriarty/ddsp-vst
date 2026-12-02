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

#include "tensorflow/lite/interpreter.h"
#include "tensorflow/lite/kernels/register.h"
#include "tensorflow/lite/model.h"
#include "tensorflow/lite/optional_debug_tools.h"

#ifdef TFLITE_BUILD_WITH_XNNPACK_DELEGATE
#include "tensorflow/lite/delegates/xnnpack/xnnpack_delegate.h"
#endif

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <string>

namespace ddsp
{

enum class InferenceDelegate
{
    Auto,
    XnnpackFp32,
    XnnpackFp16,
    Cpu,
};

inline InferenceDelegate resolveInferenceDelegate (InferenceDelegate requested, bool preferFp16OnArm64 = false)
{
    if (requested != InferenceDelegate::Auto)
        return requested;

    if (const char* envVal = std::getenv ("DDSP_TFLITE_DELEGATE"))
    {
        const juce::String mode = juce::String (envVal).trim().toLowerCase();
        if (mode == "cpu" || mode == "none")
            return InferenceDelegate::Cpu;
        if (mode == "xnnpack_fp16" || mode == "fp16")
            return InferenceDelegate::XnnpackFp16;
        if (mode == "xnnpack" || mode == "xnnpack_fp32" || mode == "fp32")
            return InferenceDelegate::XnnpackFp32;
    }

#ifdef TFLITE_BUILD_WITH_XNNPACK_DELEGATE
#if defined(__aarch64__) || defined(_M_ARM64)
    if (preferFp16OnArm64)
        return InferenceDelegate::XnnpackFp16;
#else
    juce::ignoreUnused (preferFp16OnArm64);
#endif
    return InferenceDelegate::XnnpackFp32;
#else
    juce::ignoreUnused (preferFp16OnArm64);
    return InferenceDelegate::Cpu;
#endif
}

struct SharedModelResources
{
    std::shared_ptr<const tflite::FlatBufferModel> modelBuffer;

#ifdef TFLITE_BUILD_WITH_XNNPACK_DELEGATE
    struct WeightsCacheState
    {
        TfLiteXNNPackDelegateWeightsCache* cache = nullptr;
        std::atomic<bool> finalized { false };

        ~WeightsCacheState()
        {
            if (cache != nullptr)
                TfLiteXNNPackDelegateWeightsCacheDelete (cache);
        }
    };
    std::shared_ptr<WeightsCacheState> weightsCacheState;
#endif

    static SharedModelResources create (const char* modelDataPtr, size_t dataSize, bool createWeightsCache)
    {
        SharedModelResources res;
        res.modelBuffer = std::shared_ptr<const tflite::FlatBufferModel> (
            tflite::FlatBufferModel::VerifyAndBuildFromBuffer (modelDataPtr, dataSize));
#ifdef TFLITE_BUILD_WITH_XNNPACK_DELEGATE
        if (createWeightsCache && res.modelBuffer != nullptr)
        {
            // Reserve enough virtual capacity upfront so XNNPACK never relocates packed weights mid-build.
            const size_t cacheCapacity = std::max<size_t> (dataSize * 3, 24u * 1024u * 1024u);
            auto state = std::make_shared<WeightsCacheState>();
            state->cache = TfLiteXNNPackDelegateWeightsCacheCreateWithSize (cacheCapacity);
            if (state->cache != nullptr)
                res.weightsCacheState = std::move (state);
        }
#else
        juce::ignoreUnused (createWeightsCache);
#endif
        return res;
    }

    void finalizeWeightsCacheIfNeeded() const
    {
#ifdef TFLITE_BUILD_WITH_XNNPACK_DELEGATE
        if (weightsCacheState != nullptr && weightsCacheState->cache != nullptr)
        {
            bool expected = false;
            if (weightsCacheState->finalized.compare_exchange_strong (expected, true, std::memory_order_acq_rel))
            {
                TfLiteXNNPackDelegateWeightsCacheFinalizeSoft (weightsCacheState->cache);
            }
        }
#endif
    }
};

template <typename Input, typename Output>
class ModelBase
{
public:
    ModelBase (const char* modelDataPtr,
               size_t dataSize,
               int numThreads,
               InferenceDelegate delegateMode = InferenceDelegate::Auto,
               bool preferFp16OnArm64 = false)
        : ModelBase (SharedModelResources::create (modelDataPtr, dataSize, false),
                     numThreads,
                     delegateMode,
                     preferFp16OnArm64)
    {
    }

    ModelBase (SharedModelResources resources,
               int numThreads,
               InferenceDelegate delegateMode = InferenceDelegate::Auto,
               bool preferFp16OnArm64 = false)
        : sharedResources (std::move (resources))
    {
        jassert (sharedResources.modelBuffer != nullptr);
        if (sharedResources.modelBuffer == nullptr)
            return;

        tflite::ops::builtin::BuiltinOpResolverWithoutDefaultDelegates resolver;
        tflite::InterpreterBuilder builder (*sharedResources.modelBuffer, resolver);

        builder.SetNumThreads (numThreads);
        auto status = builder (&interpreter);
        jassert (status == kTfLiteOk);
        jassert (interpreter != nullptr);
        if (status != kTfLiteOk || interpreter == nullptr)
            return;

        status = interpreter->AllocateTensors();
        jassert (status == kTfLiteOk);
        if (status != kTfLiteOk)
            return;

        const InferenceDelegate effectiveDelegate = resolveInferenceDelegate (delegateMode, preferFp16OnArm64);
        applyDelegate (effectiveDelegate, numThreads);
    }

    virtual ~ModelBase() = default;

    const std::string& getActiveDelegateName() const { return activeDelegateName; }

    // Describe the model's inputs and outputs.
    void describe()
    {
        tflite::PrintInterpreterState (interpreter.get());

        // Inspect inputs.
        DBG ("Interpreter num inputs: " << interpreter->inputs().size() << "\n");

        for (int i = 0; i < interpreter->inputs().size(); ++i)
        {
            const char* inputName = interpreter->GetInputName (i);
            auto type = interpreter->input_tensor (i)->type;
            auto size = interpreter->input_tensor (i)->bytes / sizeof (type);
            const int tensorIndex = interpreter->inputs()[i];

            DBG ("Input name: " << inputName);
            DBG ("Input size: " << size);
            DBG ("Input type: " << TfLiteTypeGetName (type));
            DBG ("Input tensor idx: " << tensorIndex << "\n");
        }

        // Inspect outputs.
        DBG ("Interpreter num outputs: " << interpreter->outputs().size() << "\n");

        for (int i = 0; i < interpreter->outputs().size(); ++i)
        {
            const char* outputName = interpreter->GetOutputName (i);
            auto type = interpreter->output_tensor (i)->type;
            auto size = interpreter->output_tensor (i)->bytes / sizeof (type);
            const int tensorIndex = interpreter->outputs()[i];

            DBG ("Output name: " << outputName);
            DBG ("Output size: " << size);
            DBG ("Output type: " << TfLiteTypeGetName (type));
            DBG ("Output tensor idx: " << tensorIndex << "\n");
        }
    }

    // TODO: return error code.
    virtual void call (const Input& input, Output& output) = 0;

protected:
    // Declaration order guarantees destruction happens in reverse:
    // interpreter -> xnnpackDelegate -> sharedResources (weightsCache, modelBuffer).
    SharedModelResources sharedResources;
#ifdef TFLITE_BUILD_WITH_XNNPACK_DELEGATE
    struct DelegateDeleter
    {
        void operator() (TfLiteDelegate* delegate) const noexcept
        {
            if (delegate != nullptr)
                TfLiteXNNPackDelegateDelete (delegate);
        }
    };
    std::unique_ptr<TfLiteDelegate, DelegateDeleter> xnnpackDelegate;
#endif
    std::unique_ptr<tflite::Interpreter> interpreter;
    std::string activeDelegateName { "cpu" };

private:
    void applyDelegate (InferenceDelegate effectiveDelegate, int numThreads)
    {
        activeDelegateName = "cpu";
#ifdef TFLITE_BUILD_WITH_XNNPACK_DELEGATE
        if (effectiveDelegate == InferenceDelegate::XnnpackFp32 || effectiveDelegate == InferenceDelegate::XnnpackFp16)
        {
            TfLiteXNNPackDelegateOptions opts = TfLiteXNNPackDelegateOptionsDefault();
            opts.num_threads = numThreads;
            if (sharedResources.weightsCacheState != nullptr)
                opts.weights_cache = sharedResources.weightsCacheState->cache;
            if (effectiveDelegate == InferenceDelegate::XnnpackFp16)
                opts.flags |= TFLITE_XNNPACK_DELEGATE_FLAG_FORCE_FP16;

            xnnpackDelegate.reset (TfLiteXNNPackDelegateCreate (&opts));
            if (xnnpackDelegate != nullptr)
            {
                if (interpreter->ModifyGraphWithDelegate (xnnpackDelegate.get()) == kTfLiteOk)
                {
                    sharedResources.finalizeWeightsCacheIfNeeded();
                    activeDelegateName =
                        (effectiveDelegate == InferenceDelegate::XnnpackFp16) ? "xnnpack_fp16" : "xnnpack_fp32";
                }
                else
                {
                    xnnpackDelegate.reset();
                }
            }
        }
#else
        juce::ignoreUnused (effectiveDelegate, numThreads);
#endif
    }
};

} // namespace ddsp
