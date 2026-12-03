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

#include <functional>
#include <utility>
#include <vector>

namespace ddsp
{

class ModelLibrary;

struct PresetInfo
{
    juce::String name;
    bool isFactory = false;
    juce::File file;
    juce::String modelName;
    juce::String morphModelName;
    std::vector<std::pair<juce::String, float>> factoryParams;
};

class PresetManager
{
public:
    using ModelLoaderFn = std::function<void (int)>;
    using CurrentModelFn = std::function<int()>;

    PresetManager (juce::AudioProcessorValueTreeState& valueTree,
                   ModelLibrary& modelLibrary,
                   ModelLoaderFn loadModelFn,
                   CurrentModelFn getCurrentModelFn,
                   ModelLoaderFn loadMorphModelFn = {},
                   CurrentModelFn getMorphModelFn = {});

    void refreshPresets();
    void setUserPresetDirectory (const juce::File& dir);
    juce::File getUserPresetDirectory() const;

    const std::vector<PresetInfo>& getPresets() const;
    int getCurrentPresetIndex() const;
    juce::String getCurrentPresetName() const;
    bool isCurrentPresetUser() const;
    void setCurrentPresetByName (const juce::String& name);

    bool loadPreset (int index);
    bool loadNextPreset();
    bool loadPreviousPreset();
    bool saveUserPreset (const juce::String& name);
    bool deleteUserPreset (int index);

private:
    static juce::String getPluginTag();
    static juce::File resolveDefaultPresetDirectory();
    static juce::String sanitizePresetFileName (const juce::String& name);

    void addFactoryPresets();
    void scanUserPresets();
    void resetParametersToDefaults();

    juce::AudioProcessorValueTreeState& tree;
    ModelLibrary& library;
    ModelLoaderFn loadModelCallback;
    CurrentModelFn currentModelCallback;
    ModelLoaderFn loadMorphModelCallback;
    CurrentModelFn currentMorphModelCallback;

    juce::File userPresetDirectory;
    std::vector<PresetInfo> presets;
    int currentPresetIndex = 0;
};

} // namespace ddsp
