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

#include "audio/tflite/ModelLibrary.h"
#include "util/Constants.h"

#include "tensorflow/lite/interpreter.h"
#include "tensorflow/lite/kernels/register.h"
#include "tensorflow/lite/model.h"
#include "tensorflow/lite/optional_debug_tools.h"

#include <set>

namespace ddsp
{

static bool directoryHasTfliteModels (const juce::File& dir)
{
    if (! dir.isDirectory())
        return false;
    return ! dir.findChildFiles (juce::File::findFiles, false, "*.tflite").isEmpty();
}

static void appendBundleCandidates (const juce::File& baseFile, std::vector<juce::File>& candidates)
{
    if (baseFile == juce::File {})
        return;

    // Inside macOS/VST3 bundle Resources/Models.
    candidates.push_back (baseFile.getChildFile ("Contents").getChildFile ("Resources").getChildFile ("Models"));
    candidates.push_back (baseFile.getChildFile ("Resources").getChildFile ("Models"));

    // Sibling Models/ directory next to the bundle or executable (e.g. extracted release archive).
    candidates.push_back (baseFile.getSiblingFile ("Models"));

    const auto parent = baseFile.getParentDirectory();
    if (parent != juce::File {})
    {
        candidates.push_back (parent.getChildFile ("Resources").getChildFile ("Models"));
        candidates.push_back (parent.getSiblingFile ("Resources").getChildFile ("Models"));
        candidates.push_back (parent.getSiblingFile ("Models"));
    }
}

static void appendAncestorRepoCandidates (const juce::File& startFile, std::vector<juce::File>& candidates)
{
    for (juce::File dir = startFile; dir != juce::File {} && ! dir.isRoot(); dir = dir.getParentDirectory())
    {
        candidates.push_back (dir.getChildFile ("models").getChildFile ("ddsp"));
        if (dir == dir.getParentDirectory())
            break;
    }
}

ModelLibrary::ModelLibrary()
{
    pathToBundledModels = resolveBundledModelsDir();
    setPathToUserModels();
    reloadModels();
}

ModelLibrary::~ModelLibrary() {}

juce::File ModelLibrary::resolveBundledModelsDir() const
{
    std::vector<juce::File> candidates;

    // 1. Explicit environment variable override.
    const auto envDir = juce::SystemStats::getEnvironmentVariable ("DDSP_MODELS_DIR", {});
    if (envDir.isNotEmpty())
        candidates.emplace_back (envDir);

    // 2. Locations relative to the plugin bundle / standalone application and host executable.
    const auto appFile = juce::File::getSpecialLocation (juce::File::currentApplicationFile);
    const auto exeFile = juce::File::getSpecialLocation (juce::File::currentExecutableFile);
    appendBundleCandidates (appFile, candidates);
    appendBundleCandidates (exeFile, candidates);

    // 3. Shared OS application support / data directories.
    const auto commonAppData = juce::File::getSpecialLocation (juce::File::commonApplicationDataDirectory);
    const auto userAppData = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory);
    candidates.push_back (commonAppData.getChildFile ("Magenta").getChildFile ("DDSP").getChildFile ("Models"));
    candidates.push_back (userAppData.getChildFile ("Magenta").getChildFile ("DDSP").getChildFile ("Models"));

#if JUCE_LINUX
    const auto homeDir = juce::File::getSpecialLocation (juce::File::userHomeDirectory);
    candidates.push_back (
        homeDir.getChildFile (".local").getChildFile ("share").getChildFile ("ddsp-vst").getChildFile ("models"));
    candidates.emplace_back ("/usr/local/share/ddsp-vst/models");
    candidates.emplace_back ("/usr/share/ddsp-vst/models");
#endif

    // 4. Source checkout fallback (models/ddsp) for local builds, ctest, and CI pluginval.
    appendAncestorRepoCandidates (appFile, candidates);
    appendAncestorRepoCandidates (exeFile, candidates);

    for (const auto& candidate : candidates)
    {
        if (directoryHasTfliteModels (candidate))
            return candidate;
    }

    return {};
}

void ModelLibrary::loadBundledModels()
{
    models.clear();
    numBundledModels = 0;

    if (! pathToBundledModels.isDirectory())
    {
        DBG ("DDSP - No bundled models directory found.");
        return;
    }

    // Preserve canonical ordering so Flute remains index 0 for existing DAW sessions.
    const auto canonicalNames = juce::StringArray::fromTokens (
        "Flute Violin Trumpet Saxophone Bassoon Clarinet Melodica Sitar Trombone Tuba Vowels", " ", "");

    std::set<juce::String> loadedFilenames;
    for (const auto& name : canonicalNames)
    {
        const auto file = pathToBundledModels.getChildFile (name + ".tflite");
        if (file.existsAsFile() && loadModelFile (file, false))
            loadedFilenames.insert (file.getFileName().toLowerCase());
    }

    auto extraFiles = pathToBundledModels.findChildFiles (juce::File::findFiles, false, "*.tflite");
    extraFiles.sort();
    for (const auto& file : extraFiles)
    {
        if (loadedFilenames.count (file.getFileName().toLowerCase()) > 0)
            continue;
        loadModelFile (file, true);
    }

    numBundledModels = models.size();
}

void ModelLibrary::reloadModels()
{
    loadBundledModels();
    searchPathForModels();
}

bool ModelLibrary::loadModelFile (const juce::File& modelFile, bool validate)
{
    juce::MemoryBlock fileData;
    if (! modelFile.loadFileAsData (fileData) || fileData.isEmpty())
    {
        if (validate)
            showAlertWindow (modelFile.getFileNameWithoutExtension(), { "Could not read .tflite file.\n" });
        return false;
    }

    const auto* dataPtr = static_cast<const char*> (fileData.getData());
    const size_t dataSize = fileData.getSize();
    const auto timestamp = loadModelTimestamp (dataPtr, dataSize);
    ModelInfo modelInfo (modelFile.getFileNameWithoutExtension(), timestamp, dataPtr, dataSize);

    if (validate && ! validateModel (modelInfo))
        return false;

    models.emplace_back (modelInfo);
    return true;
}

void ModelLibrary::setPathToUserModels()
{
    auto documentsDir = juce::File::getSpecialLocation (juce::File::SpecialLocationType::userDocumentsDirectory);
    pathToUserModels = documentsDir.getChildFile ("Magenta").getChildFile ("DDSP").getChildFile ("Models");
}

void ModelLibrary::setPathToUserModels (const juce::File& dir) { pathToUserModels = dir; }

void ModelLibrary::setPathToBundledModels (const juce::File& dir) { pathToBundledModels = dir; }

juce::File ModelLibrary::getPathToBundledModels() const { return pathToBundledModels; }

int ModelLibrary::getModelIdx (juce::String modelTimestamp)
{
    // If the model exists, return its index, otherwise default to the first one.
    for (int i = 0; i < models.size(); i++)
    {
        if (models[i].timestamp == modelTimestamp)
        {
            return i;
        }
    }
    return 0;
}

int ModelLibrary::getModelIdxByName (const juce::String& name) const
{
    for (size_t i = 0; i < models.size(); ++i)
    {
        if (models[i].name.equalsIgnoreCase (name))
            return static_cast<int> (i);
    }
    return -1;
}

juce::String ModelLibrary::getModelTimestamp (int modelIdx)
{
    if (modelIdx < 0 || static_cast<size_t> (modelIdx) >= models.size())
        return "";
    return models[static_cast<size_t> (modelIdx)].timestamp;
}

juce::File ModelLibrary::getPathToUserModels() { return pathToUserModels; }

// We don't want a call to disk I/O from the plugin on every model load,
// so we will load all models from disk into memory here.
void ModelLibrary::searchPathForModels()
{
    clearUserModels();
    if (pathToUserModels == pathToBundledModels && pathToBundledModels != juce::File {})
        return;

    if (pathToUserModels.createDirectory() == juce::Result::ok())
    {
        auto modelArray = pathToUserModels.findChildFiles (juce::File::findFiles, true, "*.tflite");
        models.reserve (models.size() + static_cast<size_t> (modelArray.size()));

        for (auto& m : modelArray)
        {
            loadModelFile (m, true);
        }
    }
    else
    {
        DBG ("DDSP - Could not create directory " + pathToUserModels.getFullPathName());
    }
}

juce::String ModelLibrary::loadModelTimestamp (const char* modelDataPtr, size_t dataSize)
{
    // Reading model metadata.
    juce::MemoryInputStream modelBufferStream (static_cast<const void*> (modelDataPtr), dataSize, false);
    juce::ZipFile zf (&modelBufferStream, false);

    if (const juce::ZipFile::ZipEntry* e = zf.getEntry ("metadata.json", true))
    {
        std::unique_ptr<juce::InputStream> is (zf.createStreamForEntry (*e));
        if (is != nullptr)
        {
            juce::var json = juce::JSON::parse (is->readEntireStreamAsString());

            DBG (juce::JSON::toString (json));

            return json["export_time"].toString();
        }
    }
    else
    {
        DBG ("Cannot access model metadata.");
    }
    // Maybe something else should go here...
    return "";
}

bool ModelLibrary::validateModel (const ModelInfo& modelInfo)
{
    juce::StringArray errorMsg;

    std::unique_ptr<tflite::FlatBufferModel> modelBuffer;
    std::unique_ptr<tflite::Interpreter> interpreter;
    tflite::ops::builtin::BuiltinOpResolver resolver;

    // Check if the model is able to load.
    modelBuffer = tflite::FlatBufferModel::VerifyAndBuildFromBuffer (modelInfo.data.begin(), modelInfo.data.getSize());

    if (modelBuffer == nullptr)
    {
        errorMsg.add ("Invalid .tflite file.\n");
        showAlertWindow (modelInfo.name, errorMsg);
        return false;
    }

    // Continue setting up model.
    tflite::InterpreterBuilder initBuilder (*modelBuffer, resolver);
    initBuilder (&interpreter);
    if (interpreter == nullptr)
    {
        errorMsg.add ("Could not construct TensorFlow Lite interpreter.\n");
        showAlertWindow (modelInfo.name, errorMsg);
        return false;
    }

    interpreter->SetNumThreads (1);
    if (interpreter->AllocateTensors() != kTfLiteOk)
    {
        errorMsg.add ("Could not allocate model tensors.\n");
        showAlertWindow (modelInfo.name, errorMsg);
        return false;
    }

    // Check if model has correct number of I/O tensors.
    if (interpreter->inputs().size() != kNumPredictControlsInputTensors)
    {
        errorMsg.add ("Invalid number of input tensors: " + std::to_string (interpreter->inputs().size()) + "\n");
    }

    if (interpreter->outputs().size() != kNumPredictControlsOutputTensors)
    {
        errorMsg.add ("Invalid number of output tensors: " + std::to_string (interpreter->outputs().size()) + "\n");
    }

    if (! errorMsg.isEmpty())
    {
        showAlertWindow (modelInfo.name, errorMsg);
        return false;
    }

    // Check if tensors have the correct names. Sometimes the colab
    // puts them in different orders so we will stay order-agnostic here.
    // We also do not want repeats.
    juce::StringArray inputNames;
    inputNames.add (kInputTensorName_F0.data());
    inputNames.add (kInputTensorName_Loudness.data());
    inputNames.add (kInputTensorName_State.data());

    for (int i = 0; i < interpreter->inputs().size(); i++)
    {
        auto name = interpreter->GetInputName (i);
        if (int idx = inputNames.indexOf (name); idx != -1)
        {
            inputNames.remove (idx);
        }
        else
        {
            errorMsg.add ("Invalid input tensor name " + std::string (name) + "\n");
        }
    }

    juce::StringArray outputNames;
    outputNames.add (kOutputTensorName_Amplitude.data());
    outputNames.add (kOutputTensorName_Harmonics.data());
    outputNames.add (kOutputTensorName_NoiseAmps.data());
    outputNames.add (kOutputTensorName_State.data());

    for (int i = 0; i < interpreter->outputs().size(); i++)
    {
        auto name = interpreter->GetOutputName (i);
        if (int idx = outputNames.indexOf (name); idx != -1)
        {
            outputNames.remove (idx);
        }
        else
        {
            errorMsg.add ("Invalid output tensor name " + std::string (name) + "\n");
        }
    }

    if (! errorMsg.isEmpty())
    {
        showAlertWindow (modelInfo.name, errorMsg);
        return false;
    }

    // Check if tensors have correct sizes.
    for (int i = 0; i < interpreter->inputs().size(); i++)
    {
        const std::string_view name = interpreter->GetInputName (i);
        auto size = interpreter->input_tensor (i)->bytes / sizeof (float);

        if (name == kInputTensorName_F0)
        {
            if (size != kF0Size)
            {
                errorMsg.add ("Invalid tensor size " + std::to_string (size) + " for " + name.data() + "\n");
            }
        }
        else if (name == kInputTensorName_Loudness)
        {
            if (size != kLoudnessSize)
            {
                errorMsg.add ("Invalid tensor size " + std::to_string (size) + " for " + name.data() + "\n");
            }
        }
        else if (name == kInputTensorName_State)
        {
            if (size != kGruModelStateSize)
            {
                errorMsg.add ("Invalid tensor size " + std::to_string (size) + " for " + name.data() + "\n");
            }
        }
    }

    for (int i = 0; i < interpreter->outputs().size(); i++)
    {
        const std::string_view name = interpreter->GetOutputName (i);
        auto size = interpreter->output_tensor (i)->bytes / sizeof (float);

        if (name == kOutputTensorName_Amplitude)
        {
            if (size != kAmplitudeSize)
            {
                errorMsg.add ("Invalid tensor size " + std::to_string (size) + " for " + name.data() + "\n");
            }
        }
        else if (name == kOutputTensorName_Harmonics)
        {
            if (size != kHarmonicsSize)
            {
                errorMsg.add ("Invalid tensor size " + std::to_string (size) + " for " + name.data() + "\n");
            }
        }
        else if (name == kOutputTensorName_NoiseAmps)
        {
            if (size != kNoiseAmpsSize)
            {
                errorMsg.add ("Invalid tensor size " + std::to_string (size) + " for " + name.data() + "\n");
            }
        }
        else if (name == kOutputTensorName_State)
        {
            if (size != kGruModelStateSize)
            {
                errorMsg.add ("Invalid tensor size " + std::to_string (size) + " for " + name.data() + "\n");
            }
        }
    }

    if (! errorMsg.isEmpty())
    {
        showAlertWindow (modelInfo.name, errorMsg);
        return false;
    }

    return true;
}

void ModelLibrary::clearUserModels()
{
    while (models.size() > numBundledModels)
    {
        models.pop_back();
    }
}

void ModelLibrary::showAlertWindow (juce::String modelName, juce::StringArray messages)
{
    juce::String message;
    for (int i = 0; i < messages.size(); i++)
    {
        message.append (messages[i], messages[i].length());
    }

    if (! showAlerts)
    {
        DBG ("DDSP - Error loading model: " + modelName + " - " + message);
        return;
    }

    juce::NativeMessageBox::showMessageBoxAsync (
        juce::AlertWindow::AlertIconType::WarningIcon, "DDSP - Error loading model: " + modelName, message);
}

} // namespace ddsp
