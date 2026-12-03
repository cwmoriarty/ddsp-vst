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

#include <algorithm>

namespace ddsp
{

class AudioRingBuffer : public juce::AbstractFifo
{
public:
    AudioRingBuffer (int bufferSize, int numChannels = 1) : AbstractFifo (bufferSize)
    {
        buffer.setSize (std::max (1, numChannels), bufferSize);
        buffer.clear();
    }

    int getNumChannels() const { return buffer.getNumChannels(); }

    // Copies the incoming buffer into the ring buffer.
    void push (const juce::AudioBuffer<float>& bufferToAdd)
    {
        const int srcChannels = bufferToAdd.getNumChannels();
        if (srcChannels <= 0)
            return;

        int start1, size1, start2, size2;
        prepareToWrite (bufferToAdd.getNumSamples(), start1, size1, start2, size2);
        const int dstChannels = buffer.getNumChannels();
        for (int ch = 0; ch < dstChannels; ++ch)
        {
            const int srcCh = std::min (ch, srcChannels - 1);
            if (size1 > 0)
                buffer.copyFrom (ch, start1, bufferToAdd.getReadPointer (srcCh), size1);
            if (size2 > 0)
                buffer.copyFrom (ch, start2, bufferToAdd.getReadPointer (srcCh, size1), size2);
        }
        finishedWrite (size1 + size2);
    }

    // Advances the read pointer by numSamples. Does not clear the samples or return them.
    void pop (int numSamples)
    {
        int start1, size1, start2, size2;
        prepareToRead (numSamples, start1, size1, start2, size2);
        finishedRead (size1 + size2);
    }

    // Copies the front of the buffer into bufferToFill.
    void copy (juce::AudioBuffer<float>& bufferToFill)
    {
        const int dstChannels = bufferToFill.getNumChannels();
        const int srcChannels = buffer.getNumChannels();
        if (dstChannels <= 0 || srcChannels <= 0)
            return;

        int start1, size1, start2, size2;
        prepareToRead (bufferToFill.getNumSamples(), start1, size1, start2, size2);

        if (dstChannels == 1 && srcChannels >= 2)
        {
            float* dst = bufferToFill.getWritePointer (0);
            if (size1 > 0)
            {
                const float* srcL = buffer.getReadPointer (0, start1);
                const float* srcR = buffer.getReadPointer (1, start1);
                for (int i = 0; i < size1; ++i)
                    dst[i] = 0.5f * (srcL[i] + srcR[i]);
            }
            if (size2 > 0)
            {
                const float* srcL = buffer.getReadPointer (0, start2);
                const float* srcR = buffer.getReadPointer (1, start2);
                for (int i = 0; i < size2; ++i)
                    dst[size1 + i] = 0.5f * (srcL[i] + srcR[i]);
            }
            return;
        }

        for (int ch = 0; ch < dstChannels; ++ch)
        {
            const int srcCh = std::min (ch, srcChannels - 1);
            if (size1 > 0)
                bufferToFill.copyFrom (ch, 0, buffer.getReadPointer (srcCh, start1), size1);
            if (size2 > 0)
                bufferToFill.copyFrom (ch, size1, buffer.getReadPointer (srcCh, start2), size2);
        }
    }

    // Zero-pads the buffer.
    void clear()
    {
        reset();
        buffer.clear();
    }

private:
    juce::AudioBuffer<float> buffer;
};

} // namespace ddsp
