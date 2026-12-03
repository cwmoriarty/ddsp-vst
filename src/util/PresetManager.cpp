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

#include "util/PresetManager.h"
#include "audio/tflite/ModelLibrary.h"
#include "ui/ParamInfo.h"

namespace ddsp
{

static constexpr const char* kPresetFileExtension = ".ddsppreset";

PresetManager::PresetManager (juce::AudioProcessorValueTreeState& valueTree,
                              ModelLibrary& modelLibrary,
                              ModelLoaderFn loadModelFn,
                              CurrentModelFn getCurrentModelFn,
                              ModelLoaderFn loadMorphModelFn,
                              CurrentModelFn getMorphModelFn)
    : tree (valueTree),
      library (modelLibrary),
      loadModelCallback (std::move (loadModelFn)),
      currentModelCallback (std::move (getCurrentModelFn)),
      loadMorphModelCallback (std::move (loadMorphModelFn)),
      currentMorphModelCallback (std::move (getMorphModelFn)),
      userPresetDirectory (resolveDefaultPresetDirectory())
{
    refreshPresets();
}

juce::String PresetManager::getPluginTag()
{
#if JucePlugin_IsSynth
    return "DDSPSynth";
#else
    return "DDSPEffect";
#endif
}

juce::File PresetManager::resolveDefaultPresetDirectory()
{
#if JUCE_LINUX
    const auto base = juce::File::getSpecialLocation (juce::File::userHomeDirectory)
                          .getChildFile (".local")
                          .getChildFile ("share")
                          .getChildFile ("ddsp-vst")
                          .getChildFile ("presets");
#else
    const auto base = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                          .getChildFile ("Magenta")
                          .getChildFile ("DDSP")
                          .getChildFile ("Presets");
#endif
    return base.getChildFile (getPluginTag());
}

juce::String PresetManager::sanitizePresetFileName (const juce::String& name)
{
    const auto trimmed = name.trim();
    if (trimmed.isEmpty())
        return {};
    return juce::File::createLegalFileName (trimmed);
}

void PresetManager::setUserPresetDirectory (const juce::File& dir)
{
    userPresetDirectory = dir;
    refreshPresets();
}

juce::File PresetManager::getUserPresetDirectory() const { return userPresetDirectory; }

static PresetInfo makeFactoryPreset (const juce::String& name,
                                     const juce::String& modelName,
                                     std::vector<std::pair<juce::String, float>> params,
                                     const juce::String& morphModelName = {})
{
    PresetInfo info;
    info.name = name;
    info.isFactory = true;
    info.modelName = modelName;
    info.morphModelName = morphModelName;
    info.factoryParams = std::move (params);
    return info;
}

void PresetManager::addFactoryPresets()
{
#if JucePlugin_IsSynth
    presets.push_back (makeFactoryPreset ("Init Flute", "Flute", {}));
    presets.push_back (makeFactoryPreset (
        "Legato Solo Violin",
        "Violin",
        { { "Voices", 1.0f }, { "Glide", 0.14f }, { "Attack", 0.15f }, { "Release", 0.8f }, { "ReverbWet", 0.3f } }));
    presets.push_back (makeFactoryPreset (
        "Expressive Sax MPE",
        "Saxophone",
        { { "Voices", 6.0f }, { "MPE", 1.0f }, { "Attack", 0.1f }, { "Release", 0.6f }, { "ReverbWet", 0.25f } }));
    presets.push_back (makeFactoryPreset ("Warm Brass Pad",
                                          "Trombone",
                                          { { "Voices", 6.0f },
                                            { "Attack", 0.65f },
                                            { "Decay", 0.4f },
                                            { "Sustain", 0.85f },
                                            { "Release", 1.8f },
                                            { "ReverbSize", 0.75f },
                                            { "ReverbWet", 0.45f } }));
    presets.push_back (makeFactoryPreset ("Plucked Sitar",
                                          "Sitar",
                                          { { "Voices", 4.0f },
                                            { "Attack", 0.1f },
                                            { "Decay", 0.35f },
                                            { "Sustain", 0.25f },
                                            { "Release", 0.9f },
                                            { "ReverbWet", 0.3f } }));
    presets.push_back (makeFactoryPreset ("Choral Vowels",
                                          "Vowels",
                                          { { "Voices", 6.0f },
                                            { "Attack", 0.5f },
                                            { "Release", 1.6f },
                                            { "NoiseGain", 0.75f },
                                            { "ReverbSize", 0.85f },
                                            { "ReverbWet", 0.55f } }));
    presets.push_back (makeFactoryPreset (
        "Flute-Violin Morph",
        "Flute",
        { { "Voices", 4.0f }, { "Morph", 50.0f }, { "Attack", 0.2f }, { "Release", 1.1f }, { "ReverbWet", 0.3f } },
        "Violin"));
#else
    presets.push_back (makeFactoryPreset ("Init Flute", "Flute", {}));
    presets.push_back (makeFactoryPreset (
        "Parallel Violin (50%)", "Violin", { { "DryWet", 50.0f }, { "ReverbSize", 0.55f }, { "ReverbWet", 0.25f } }));
    presets.push_back (makeFactoryPreset (
        "Lush Saxophone Hall",
        "Saxophone",
        { { "DryWet", 85.0f }, { "ReverbSize", 0.75f }, { "ReverbDamping", 0.3f }, { "ReverbWet", 0.45f } }));
    presets.push_back (makeFactoryPreset (
        "Bright Trumpet Lead",
        "Trumpet",
        { { "HarmonicGain", 1.0f }, { "NoiseGain", 0.35f }, { "OutputGain", 2.0f }, { "DryWet", 100.0f } }));
    presets.push_back (makeFactoryPreset (
        "Sub-Octave Bassoon", "Bassoon", { { "PitchShift", -12.0f }, { "DryWet", 75.0f }, { "ReverbWet", 0.2f } }));
    presets.push_back (makeFactoryPreset (
        "Ethereal Vowels",
        "Vowels",
        { { "DryWet", 65.0f }, { "NoiseGain", 0.7f }, { "ReverbSize", 0.85f }, { "ReverbWet", 0.55f } }));
    const std::vector<std::pair<juce::String, float>> morphParams = {
        { "Morph", 50.0f }, { "DryWet", 90.0f }, { "ReverbSize", 0.5f }, { "ReverbWet", 0.25f }
    };
    presets.push_back (makeFactoryPreset ("Flute-Violin Morph", "Flute", morphParams, "Violin"));

    std::vector<std::pair<juce::String, float>> vocalSnapParams;
    vocalSnapParams.emplace_back ("InputGate", -42.0f);
    vocalSnapParams.emplace_back ("PitchSnap", 100.0f);
    vocalSnapParams.emplace_back ("PitchScale", 1.0f);
    vocalSnapParams.emplace_back ("PitchRoot", 0.0f);
    vocalSnapParams.emplace_back ("ReverbWet", 0.25f);
    presets.push_back (makeFactoryPreset ("Vocal C-Major Flute", "Flute", vocalSnapParams));
#endif
}

void PresetManager::scanUserPresets()
{
    if (! userPresetDirectory.isDirectory())
        return;

    const auto pattern = juce::String ("*") + kPresetFileExtension;
    auto files = userPresetDirectory.findChildFiles (juce::File::findFiles, false, pattern);
    files.sort();

    for (const auto& file : files)
    {
        auto xml = juce::XmlDocument::parse (file);
        if (xml == nullptr || ! xml->hasTagName ("DDSPPreset"))
            continue;

        const auto pluginAttr = xml->getStringAttribute ("plugin");
        if (pluginAttr.isNotEmpty() && pluginAttr != getPluginTag())
            continue;

        const auto name = xml->getStringAttribute ("name", file.getFileNameWithoutExtension());
        const auto modelName = xml->getStringAttribute ("modelName");
        const auto morphModelName = xml->getStringAttribute ("morphModelName");
        presets.push_back ({ name, false, file, modelName, morphModelName, {} });
    }
}

void PresetManager::refreshPresets()
{
    const auto previousName = getCurrentPresetName();
    presets.clear();
    addFactoryPresets();
    scanUserPresets();

    currentPresetIndex = 0;
    if (previousName.isNotEmpty())
        setCurrentPresetByName (previousName);
}

const std::vector<PresetInfo>& PresetManager::getPresets() const { return presets; }

int PresetManager::getCurrentPresetIndex() const { return currentPresetIndex; }

juce::String PresetManager::getCurrentPresetName() const
{
    if (currentPresetIndex < 0 || static_cast<size_t> (currentPresetIndex) >= presets.size())
        return {};
    return presets[static_cast<size_t> (currentPresetIndex)].name;
}

bool PresetManager::isCurrentPresetUser() const
{
    if (currentPresetIndex < 0 || static_cast<size_t> (currentPresetIndex) >= presets.size())
        return false;
    return ! presets[static_cast<size_t> (currentPresetIndex)].isFactory;
}

void PresetManager::setCurrentPresetByName (const juce::String& name)
{
    for (size_t i = 0; i < presets.size(); ++i)
    {
        if (presets[i].name.equalsIgnoreCase (name))
        {
            currentPresetIndex = static_cast<int> (i);
            return;
        }
    }
}

void PresetManager::resetParametersToDefaults()
{
    auto resetParam = [this] (const juce::String& paramID)
    {
        if (auto* param = tree.getParameter (paramID))
            param->setValueNotifyingHost (param->getDefaultValue());
    };

    resetParam ("InputGain");
    resetParam ("InputPitch");
    for (const auto& [groupName, infos] : getSliderParamsInfo())
    {
        juce::ignoreUnused (groupName);
        for (const auto& info : infos)
            resetParam (info.paramID);
    }
}

bool PresetManager::loadPreset (int index)
{
    if (index < 0 || static_cast<size_t> (index) >= presets.size())
        return false;

    const auto& preset = presets[static_cast<size_t> (index)];

    if (preset.isFactory)
    {
        resetParametersToDefaults();
        for (const auto& [paramID, value] : preset.factoryParams)
        {
            if (auto* param = tree.getParameter (paramID))
                param->setValueNotifyingHost (param->convertTo0to1 (value));
        }

        if (loadModelCallback != nullptr && preset.modelName.isNotEmpty())
        {
            const int modelIdx = library.getModelIdxByName (preset.modelName);
            if (modelIdx >= 0)
                loadModelCallback (modelIdx);
        }

        if (loadMorphModelCallback != nullptr && preset.morphModelName.isNotEmpty())
        {
            const int morphIdx = library.getModelIdxByName (preset.morphModelName);
            if (morphIdx >= 0)
                loadMorphModelCallback (morphIdx);
        }

        currentPresetIndex = index;
        return true;
    }

    auto xml = juce::XmlDocument::parse (preset.file);
    if (xml == nullptr || ! xml->hasTagName ("DDSPPreset"))
        return false;

    if (auto* paramsXml = xml->getChildByName (tree.state.getType()))
    {
        resetParametersToDefaults();
        tree.replaceState (juce::ValueTree::fromXml (*paramsXml));
    }

    auto resolveModelFromXml = [this, &xml] (const char* timestampAttr, const char* nameAttr) -> int
    {
        const auto modelTimestamp = xml->getStringAttribute (timestampAttr);
        const auto modelName = xml->getStringAttribute (nameAttr);
        if (modelTimestamp.isNotEmpty())
        {
            for (size_t i = 0; i < library.getModelList().size(); ++i)
            {
                if (library.getModelList()[i].timestamp == modelTimestamp)
                    return static_cast<int> (i);
            }
        }
        if (modelName.isNotEmpty())
            return library.getModelIdxByName (modelName);
        return -1;
    };

    if (loadModelCallback != nullptr)
    {
        const int modelIdx = resolveModelFromXml ("modelTimestamp", "modelName");
        if (modelIdx >= 0)
            loadModelCallback (modelIdx);
    }

    if (loadMorphModelCallback != nullptr)
    {
        const int morphIdx = resolveModelFromXml ("morphModelTimestamp", "morphModelName");
        if (morphIdx >= 0)
            loadMorphModelCallback (morphIdx);
    }

    currentPresetIndex = index;
    return true;
}

bool PresetManager::loadNextPreset()
{
    if (presets.empty())
        return false;
    const int nextIdx = (currentPresetIndex + 1) % static_cast<int> (presets.size());
    return loadPreset (nextIdx);
}

bool PresetManager::loadPreviousPreset()
{
    if (presets.empty())
        return false;
    const int count = static_cast<int> (presets.size());
    const int prevIdx = (currentPresetIndex - 1 + count) % count;
    return loadPreset (prevIdx);
}

bool PresetManager::saveUserPreset (const juce::String& name)
{
    const auto safeFileName = sanitizePresetFileName (name);
    if (safeFileName.isEmpty())
        return false;

    if (! userPresetDirectory.isDirectory())
    {
        const auto result = userPresetDirectory.createDirectory();
        if (result.failed())
            return false;
    }

    juce::XmlElement root ("DDSPPreset");
    root.setAttribute ("version", ProjectInfo::versionString);
    root.setAttribute ("plugin", getPluginTag());
    root.setAttribute ("name", name.trim());

    if (currentModelCallback != nullptr)
    {
        const int modelIdx = currentModelCallback();
        const auto& models = library.getModelList();
        if (modelIdx >= 0 && static_cast<size_t> (modelIdx) < models.size())
        {
            root.setAttribute ("modelName", models[static_cast<size_t> (modelIdx)].name);
            root.setAttribute ("modelTimestamp", models[static_cast<size_t> (modelIdx)].timestamp);
        }
    }

    if (currentMorphModelCallback != nullptr)
    {
        const int morphIdx = currentMorphModelCallback();
        const auto& models = library.getModelList();
        if (morphIdx >= 0 && static_cast<size_t> (morphIdx) < models.size())
        {
            root.setAttribute ("morphModelName", models[static_cast<size_t> (morphIdx)].name);
            root.setAttribute ("morphModelTimestamp", models[static_cast<size_t> (morphIdx)].timestamp);
        }
    }

    auto state = tree.copyState();
    if (auto stateXml = state.createXml())
        root.addChildElement (stateXml.release());

    const auto targetFile = userPresetDirectory.getChildFile (safeFileName + kPresetFileExtension);
    if (! root.writeTo (targetFile))
        return false;

    refreshPresets();
    setCurrentPresetByName (name.trim());
    return true;
}

bool PresetManager::deleteUserPreset (int index)
{
    if (index < 0 || static_cast<size_t> (index) >= presets.size())
        return false;

    const auto& preset = presets[static_cast<size_t> (index)];
    if (preset.isFactory || ! preset.file.existsAsFile())
        return false;

    if (! preset.file.deleteFile())
        return false;

    refreshPresets();
    currentPresetIndex = juce::jlimit (0, std::max (0, static_cast<int> (presets.size()) - 1), currentPresetIndex);
    return true;
}

} // namespace ddsp
