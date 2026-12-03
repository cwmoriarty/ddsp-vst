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

#include "ui/TopPanelComponent.h"
#include "util/Constants.h"

using namespace ddsp;

static void styleActionButton (juce::TextButton& button, DDSPLookAndFeel& laf)
{
    button.setLookAndFeel (&laf);
    button.setColour (juce::TextButton::ColourIds::buttonColourId, juce::Colour (DDSPColourPalette::kMagenta));
    button.setColour (juce::TextButton::ColourIds::buttonOnColourId, juce::Colour (DDSPColourPalette::kMagenta));
    button.setColour (juce::TextButton::ColourIds::textColourOnId, juce::Colour (DDSPColourPalette::kGrey));
    button.setColour (juce::TextButton::ColourIds::textColourOffId, juce::Colour (DDSPColourPalette::kGrey));
    button.setColour (juce::ComboBox::ColourIds::outlineColourId, juce::Colour (DDSPColourPalette::kMagenta));
}

static void styleComboBox (juce::ComboBox& box, DDSPLookAndFeel& laf)
{
    box.setEditableText (false);
    box.setJustificationType (juce::Justification::centredLeft);
    box.setTextWhenNothingSelected (juce::String());
    box.setTextWhenNoChoicesAvailable (TRANS ("(no choices)"));
    box.setLookAndFeel (&laf);
    box.setColour (juce::ComboBox::backgroundColourId, juce::Colours::white);
    box.setColour (juce::ComboBox::outlineColourId, juce::Colour (DDSPColourPalette::kDarkGrey));
    box.setColour (juce::ComboBox::textColourId, juce::Colour (DDSPColourPalette::kLabelTextColour));
    box.setColour (juce::ComboBox::arrowColourId, juce::Colour (DDSPColourPalette::kMagenta));
}

TopPanelComponent::TopPanelComponent (DDSPAudioProcessor& p) : audioProcessor (p)
{
    modelList = std::make_unique<juce::ComboBox> ("modelComboBox");
    addAndMakeVisible (modelList.get());
    styleComboBox (*modelList, lookAndFeel);
    modelList->onChange = [this] { changeDDSPModel(); };

    morphArrowLabel = std::make_unique<juce::Label> ("morphArrowLabel", "->");
    addAndMakeVisible (morphArrowLabel.get());
    morphArrowLabel->setJustificationType (juce::Justification::centred);
    morphArrowLabel->setEditable (false, false, false);
    morphArrowLabel->setColour (juce::Label::textColourId, juce::Colour (DDSPColourPalette::kLabelTextColour));

    morphModelList = std::make_unique<juce::ComboBox> ("morphModelComboBox");
    addAndMakeVisible (morphModelList.get());
    styleComboBox (*morphModelList, lookAndFeel);
    morphModelList->onChange = [this] { changeMorphModel(); };

    presetList = std::make_unique<juce::ComboBox> ("presetComboBox");
    addAndMakeVisible (presetList.get());
    styleComboBox (*presetList, lookAndFeel);
    presetList->onChange = [this] { changePreset(); };

    lookAndFeel.setColour (juce::PopupMenu::backgroundColourId, juce::Colours::white);
    lookAndFeel.setColour (juce::PopupMenu::highlightedBackgroundColourId,
                           juce::Colour (DDSPColourPalette::kMagenta).withMultipliedAlpha (0.13f));
    lookAndFeel.setColour (juce::PopupMenu::textColourId, juce::Colour (DDSPColourPalette::kLabelTextColour));
    lookAndFeel.setColour (juce::PopupMenu::highlightedTextColourId, juce::Colour (DDSPColourPalette::kMagenta));

    ddspLogo = juce::Drawable::createFromImageData (BinaryData::logo_thin_svg, BinaryData::logo_thin_svgSize);
    addAndMakeVisible (ddspLogo.get());

    const auto versionString = "Version " + juce::String (ProjectInfo::versionString);
    versionLabel = std::make_unique<juce::Label> ("versionLabel", TRANS (versionString));
    addAndMakeVisible (versionLabel.get());
    const auto opts = juce::FontOptions (kFont, 10.00f, juce::Font::plain).withKerningFactor (kKerningFactor);
    versionLabel->setFont (juce::Font (opts));
    versionLabel->setJustificationType (juce::Justification::right);
    versionLabel->setEditable (false, false, false);
    versionLabel->setColour (juce::Label::textColourId,
                             juce::Colour (DDSPColourPalette::kGrey).withMultipliedAlpha (0.5f));

    customModelsButton = std::make_unique<juce::TextButton> ("");
    addAndMakeVisible (customModelsButton.get());
    customModelsButton->setLookAndFeel (&openFolderButtonLookAndFeel);
    customModelsButton->onClick = [this] { openFileBrowser(); };
    customModelsButton->setColour (juce::TextButton::ColourIds::buttonColourId,
                                   juce::Colour (DDSPColourPalette::kMagenta));

    refreshButton = std::make_unique<juce::TextButton> ("");
    addAndMakeVisible (refreshButton.get());
    refreshButton->setLookAndFeel (&refreshButtonLookAndFeel);
    refreshButton->onClick = [this] { refreshModels(); };
    refreshButton->setColour (juce::TextButton::ColourIds::buttonColourId, juce::Colour (DDSPColourPalette::kMagenta));

    urlButton = std::make_unique<juce::TextButton> ("Train New Model");
    addAndMakeVisible (urlButton.get());
    styleActionButton (*urlButton, lookAndFeel);
    urlButton->onClick = []
    {
        juce::URL modelTrainingUrl (kModelTrainingColabUrl.data());
        modelTrainingUrl.launchInDefaultBrowser();
    };

    prevPresetButton = std::make_unique<juce::TextButton> ("<");
    addAndMakeVisible (prevPresetButton.get());
    styleActionButton (*prevPresetButton, lookAndFeel);
    prevPresetButton->onClick = [this]
    {
        if (audioProcessor.getPresetManager().loadPreviousPreset())
            syncFromProcessor();
    };

    nextPresetButton = std::make_unique<juce::TextButton> (">");
    addAndMakeVisible (nextPresetButton.get());
    styleActionButton (*nextPresetButton, lookAndFeel);
    nextPresetButton->onClick = [this]
    {
        if (audioProcessor.getPresetManager().loadNextPreset())
            syncFromProcessor();
    };

    savePresetButton = std::make_unique<juce::TextButton> ("Save");
    addAndMakeVisible (savePresetButton.get());
    styleActionButton (*savePresetButton, lookAndFeel);
    savePresetButton->onClick = [this] { showSavePresetDialog(); };

    deletePresetButton = std::make_unique<juce::TextButton> ("Delete");
    addAndMakeVisible (deletePresetButton.get());
    styleActionButton (*deletePresetButton, lookAndFeel);
    deletePresetButton->onClick = [this] { deleteCurrentPreset(); };

    infoButton = std::make_unique<juce::TextButton> ("");
    addAndMakeVisible (infoButton.get());
    infoButton->setLookAndFeel (&infoButtonLookAndFeel);
    infoButton->setColour (juce::TextButton::ColourIds::buttonColourId,
                           juce::Colour (DDSPColourPalette::kMagentaHeader));
    infoButton->onClick = []
    {
        juce::URL infoUrl (kInfoUrl.data());
        infoUrl.launchInDefaultBrowser();
    };

    fillComboBox();
    fillPresetComboBox();
    syncFromProcessor();
    audioProcessor.addChangeListener (this);
}

TopPanelComponent::~TopPanelComponent()
{
    audioProcessor.removeChangeListener (this);
    modelList = nullptr;
    morphArrowLabel = nullptr;
    morphModelList = nullptr;
    presetList = nullptr;
    ddspLogo = nullptr;
    customModelsButton = nullptr;
    refreshButton = nullptr;
    infoButton = nullptr;
    urlButton = nullptr;
    prevPresetButton = nullptr;
    nextPresetButton = nullptr;
    savePresetButton = nullptr;
    deletePresetButton = nullptr;
}

void TopPanelComponent::paint (juce::Graphics& g)
{
    juce::Rectangle<int> localArea (getLocalBounds());
    auto cardArea = localArea.reduced (kPadding, kPadding / 2);
    auto topArea = cardArea.removeFromTop (88);
    auto bottomArea = cardArea;

    juce::DropShadow dsTop (juce::Colours::black.withMultipliedAlpha (0.4f), 4, juce::Point<int> (0, 0));

    juce::Path header;
    header.addRoundedRectangle (topArea.getX(),
                                topArea.getY(),
                                topArea.getWidth(),
                                topArea.getHeight(),
                                kRoundedRectangleCornerSize,
                                kRoundedRectangleCornerSize,
                                true,
                                true,
                                false,
                                false);

    juce::Path footer;
    footer.addRoundedRectangle (bottomArea.getX(),
                                bottomArea.getY(),
                                bottomArea.getWidth(),
                                bottomArea.getHeight(),
                                10,
                                10,
                                false,
                                false,
                                true,
                                true);

    juce::Path shadowPath;
    auto shadowRect = localArea.reduced (kPadding, kPadding / 2);
    shadowPath.addRoundedRectangle (shadowRect.getX(),
                                    shadowRect.getY(),
                                    shadowRect.getWidth(),
                                    shadowRect.getHeight(),
                                    kRoundedRectangleCornerSize,
                                    kRoundedRectangleCornerSize,
                                    true,
                                    true,
                                    true,
                                    true);

    dsTop.drawForPath (g, shadowPath);

    g.setColour (juce::Colour (DDSPColourPalette::kMagentaHeader));
    g.fillPath (header);
    g.setColour (juce::Colour (DDSPColourPalette::kGrey));
    g.fillPath (footer);
}

void TopPanelComponent::resized()
{
    const int height = 24;
    const int modelListWidth = 166;
    const int morphArrowWidth = 20;
    const int morphModelListWidth = 152;
    const int presetListWidth = 200;
    const int iconWidth = height;
    const int urlButtonWidth = 112;
    const int presetActionWidth = 56;
    const float logoPadding = 22.0f;
    const float margin = 5.0f;

    juce::Rectangle<int> localArea (getLocalBounds());
    auto cardArea = localArea.reduced (kPadding, kPadding / 2);
    auto topArea = cardArea.removeFromTop (88);
    auto bottomArea = cardArea;
    auto modelRowArea = bottomArea.removeFromTop (bottomArea.getHeight() / 2);
    auto presetRowArea = bottomArea;

    juce::FlexBox fbModelRow;
    fbModelRow.flexWrap = juce::FlexBox::Wrap::noWrap;
    fbModelRow.flexDirection = juce::FlexBox::Direction::row;
    fbModelRow.justifyContent = juce::FlexBox::JustifyContent::center;

    fbModelRow.items.add (juce::FlexItem (*modelList)
                              .withWidth (modelListWidth)
                              .withHeight (height)
                              .withMargin (margin)
                              .withAlignSelf (juce::FlexItem::AlignSelf::center));
    fbModelRow.items.add (juce::FlexItem (*morphArrowLabel)
                              .withWidth (morphArrowWidth)
                              .withHeight (height)
                              .withMargin (juce::FlexItem::Margin (0, 1, 0, 1))
                              .withAlignSelf (juce::FlexItem::AlignSelf::center));
    fbModelRow.items.add (juce::FlexItem (*morphModelList)
                              .withWidth (morphModelListWidth)
                              .withHeight (height)
                              .withMargin (margin)
                              .withAlignSelf (juce::FlexItem::AlignSelf::center));
    fbModelRow.items.add (juce::FlexItem (*customModelsButton)
                              .withWidth (iconWidth)
                              .withMargin (margin)
                              .withHeight (height)
                              .withAlignSelf (juce::FlexItem::AlignSelf::center));
    fbModelRow.items.add (juce::FlexItem (*refreshButton)
                              .withWidth (iconWidth)
                              .withMargin (margin)
                              .withHeight (height)
                              .withAlignSelf (juce::FlexItem::AlignSelf::center));
    fbModelRow.items.add (juce::FlexItem (*urlButton)
                              .withWidth (urlButtonWidth)
                              .withMargin (margin)
                              .withHeight (height)
                              .withAlignSelf (juce::FlexItem::AlignSelf::center));
    fbModelRow.performLayout (modelRowArea);

    juce::FlexBox fbPresetRow;
    fbPresetRow.flexWrap = juce::FlexBox::Wrap::noWrap;
    fbPresetRow.flexDirection = juce::FlexBox::Direction::row;
    fbPresetRow.justifyContent = juce::FlexBox::JustifyContent::center;

    fbPresetRow.items.add (juce::FlexItem (*prevPresetButton)
                               .withWidth (iconWidth)
                               .withHeight (height)
                               .withMargin (margin)
                               .withAlignSelf (juce::FlexItem::AlignSelf::center));
    fbPresetRow.items.add (juce::FlexItem (*presetList)
                               .withWidth (presetListWidth)
                               .withHeight (height)
                               .withMargin (margin)
                               .withAlignSelf (juce::FlexItem::AlignSelf::center));
    fbPresetRow.items.add (juce::FlexItem (*nextPresetButton)
                               .withWidth (iconWidth)
                               .withHeight (height)
                               .withMargin (margin)
                               .withAlignSelf (juce::FlexItem::AlignSelf::center));
    fbPresetRow.items.add (juce::FlexItem (*savePresetButton)
                               .withWidth (presetActionWidth)
                               .withHeight (height)
                               .withMargin (margin)
                               .withAlignSelf (juce::FlexItem::AlignSelf::center));
    fbPresetRow.items.add (juce::FlexItem (*deletePresetButton)
                               .withWidth (presetActionWidth)
                               .withHeight (height)
                               .withMargin (margin)
                               .withAlignSelf (juce::FlexItem::AlignSelf::center));
    fbPresetRow.performLayout (presetRowArea);

    auto logoArea = topArea;
    logoArea.removeFromLeft (static_cast<int> (logoPadding));
    ddspLogo->setTransformToFit (logoArea.removeFromLeft (150).toFloat().reduced (kPadding),
                                 juce::RectanglePlacement::centred);

    juce::FlexBox fbTop;
    fbTop.flexWrap = juce::FlexBox::Wrap::noWrap;
    fbTop.flexDirection = juce::FlexBox::Direction::column;
    fbTop.justifyContent = juce::FlexBox::JustifyContent::spaceBetween;

    fbTop.items.add (juce::FlexItem (*infoButton)
                         .withWidth (iconWidth)
                         .withMargin (margin)
                         .withHeight (height)
                         .withAlignSelf (juce::FlexItem::AlignSelf::flexEnd));
    fbTop.items.add (juce::FlexItem (*versionLabel)
                         .withWidth (120)
                         .withHeight (height)
                         .withMargin (juce::FlexItem::Margin (4, 8, 0, 0))
                         .withAlignSelf (juce::FlexItem::AlignSelf::flexEnd));
    fbTop.performLayout (topArea);
}

void TopPanelComponent::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    juce::ignoreUnused (source);
    syncFromProcessor();
}

void TopPanelComponent::syncFromProcessor()
{
    const auto numModels = audioProcessor.getModelLibrary().getModelList().size();
    if (numModels > 0)
    {
        const int maxIdx = static_cast<int> (numModels) - 1;
        const int idx = juce::jlimit (0, maxIdx, audioProcessor.getCurrentModel());
        const int morphIdx = juce::jlimit (0, maxIdx, audioProcessor.getMorphModel());
        modelList->setSelectedId (idx + 1, juce::dontSendNotification);
        morphModelList->setSelectedId (morphIdx + 1, juce::dontSendNotification);
    }
    else
    {
        modelList->setTextWhenNothingSelected (TRANS ("No models found (open folder)"));
        morphModelList->setTextWhenNothingSelected (TRANS ("(none)"));
    }

    auto& pm = audioProcessor.getPresetManager();
    const auto& presets = pm.getPresets();
    if (static_cast<int> (presets.size()) != presetList->getNumItems())
        fillPresetComboBox();

    if (! presets.empty())
    {
        const int presetIdx = juce::jlimit (0, static_cast<int> (presets.size()) - 1, pm.getCurrentPresetIndex());
        presetList->setSelectedId (presetIdx + 1, juce::dontSendNotification);
    }

    deletePresetButton->setEnabled (pm.isCurrentPresetUser());
    sendChangeMessage();
}

void TopPanelComponent::changeDDSPModel()
{
    const int selectedIdx = modelList->getSelectedId() - 1;
    if (selectedIdx >= 0)
    {
        audioProcessor.loadModel (selectedIdx);
        sendChangeMessage();
    }
}

void TopPanelComponent::changeMorphModel()
{
    const int selectedIdx = morphModelList->getSelectedId() - 1;
    if (selectedIdx >= 0)
        audioProcessor.loadMorphModel (selectedIdx);
}

void TopPanelComponent::changePreset()
{
    const int selectedIdx = presetList->getSelectedId() - 1;
    if (selectedIdx >= 0 && audioProcessor.getPresetManager().loadPreset (selectedIdx))
    {
        syncFromProcessor();
    }
}

void TopPanelComponent::showSavePresetDialog()
{
    const juce::String prompt ("Enter a name for this preset:");
    auto* dialog = new juce::AlertWindow ("Save Preset", prompt, juce::MessageBoxIconType::NoIcon);
    auto& pm = audioProcessor.getPresetManager();
    const auto defaultName = pm.isCurrentPresetUser() ? pm.getCurrentPresetName() : juce::String ("Custom Preset");
    dialog->addTextEditor ("presetName", defaultName, "Preset name:");
    dialog->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    dialog->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<TopPanelComponent> safeThis (this);
    auto onComplete = [safeThis, dialog] (int result)
    {
        if (result == 1 && safeThis != nullptr)
        {
            const auto presetName = dialog->getTextEditorContents ("presetName").trim();
            auto& presetMgr = safeThis->audioProcessor.getPresetManager();
            if (presetName.isNotEmpty() && presetMgr.saveUserPreset (presetName))
            {
                safeThis->fillPresetComboBox();
                safeThis->syncFromProcessor();
            }
        }
    };
    dialog->enterModalState (true, juce::ModalCallbackFunction::create (onComplete), true);
}

void TopPanelComponent::deleteCurrentPreset()
{
    auto& pm = audioProcessor.getPresetManager();
    if (! pm.isCurrentPresetUser())
        return;

    if (pm.deleteUserPreset (pm.getCurrentPresetIndex()))
    {
        fillPresetComboBox();
        syncFromProcessor();
    }
}

void TopPanelComponent::openFileBrowser() { audioProcessor.getModelLibrary().getPathToUserModels().startAsProcess(); }

void TopPanelComponent::refreshModels()
{
    audioProcessor.getModelLibrary().searchPathForModels();
    fillComboBox();

    const auto numModels = audioProcessor.getModelLibrary().getModelList().size();
    if (numModels == 0)
    {
        modelList->setTextWhenNothingSelected (TRANS ("No models found (open folder)"));
        morphModelList->setTextWhenNothingSelected (TRANS ("(none)"));
        return;
    }

    // If the user removes models while in use, fall back to the first available model.
    const int currentIdx = audioProcessor.getCurrentModel();
    if (currentIdx < 0 || static_cast<size_t> (currentIdx) >= numModels)
    {
        modelList->setSelectedId (1);
    }
    else
    {
        modelList->setSelectedId (currentIdx + 1, juce::dontSendNotification);
    }

    const int morphIdx = audioProcessor.getMorphModel();
    if (morphIdx < 0 || static_cast<size_t> (morphIdx) >= numModels)
    {
        morphModelList->setSelectedId (1);
    }
    else
    {
        morphModelList->setSelectedId (morphIdx + 1, juce::dontSendNotification);
    }
}

void TopPanelComponent::fillComboBox()
{
    modelList->clear (juce::dontSendNotification);
    morphModelList->clear (juce::dontSendNotification);
    // Must start from 1.
    int comboBoxId = 1;
    for (auto& model : audioProcessor.getModelLibrary().getModelList())
    {
        modelList->addItem (model.name, comboBoxId);
        morphModelList->addItem (model.name, comboBoxId);
        ++comboBoxId;
    }
}

void TopPanelComponent::fillPresetComboBox()
{
    presetList->clear (juce::dontSendNotification);
    int comboBoxId = 1;
    for (const auto& preset : audioProcessor.getPresetManager().getPresets())
    {
        const auto label = preset.isFactory ? preset.name : ("[User] " + preset.name);
        presetList->addItem (label, comboBoxId++);
    }
}
