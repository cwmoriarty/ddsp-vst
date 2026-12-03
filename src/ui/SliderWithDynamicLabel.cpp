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

#include "ui/SliderWithDynamicLabel.h"

//==============================================================================
SliderWithDynamicLabel::SliderWithDynamicLabel (const ParamInfo& i)
{
    info = i;

    slider.reset (new juce::Slider ("new slider"));
    addAndMakeVisible (slider.get());
    slider->setRange (info.rangeMin, info.rangeMax, info.rangeInterval);
    slider->setSliderStyle (juce::Slider::RotaryVerticalDrag);
    slider->setTextBoxStyle (juce::Slider::NoTextBox, false, 80, 20);
    slider->setColour (juce::Slider::backgroundColourId, juce::Colour (0x136236ff));
    slider->setColour (juce::Slider::thumbColourId, juce::Colour (0xff6236ff));
    slider->setColour (juce::Slider::trackColourId, juce::Colour (0x706236ff));
    slider->setColour (juce::Slider::rotarySliderFillColourId, juce::Colour (0x706236ff));
    slider->setColour (juce::Slider::rotarySliderOutlineColourId, juce::Colour (0x136236ff));

    label.reset (new juce::Label ("new label", TRANS (info.paramName)));
    addAndMakeVisible (label.get());
    label->setFont (juce::Font (kFont, kTextSize, juce::Font::plain)
                        .withTypefaceStyle ("Regular")
                        .withExtraKerningFactor (kKerningFactor));
    label->setJustificationType (juce::Justification::centredTop);
    label->setEditable (false, false, false);
    label->setColour (juce::Label::textColourId, juce::Colour (DDSPColourPalette::kLabelTextColour));
    label->setColour (juce::TextEditor::textColourId, juce::Colours::black);
    label->setColour (juce::TextEditor::backgroundColourId, juce::Colour (0x00000000));

    slider->setLookAndFeel (&lookAndFeel);
    slider->addListener (this);

    updateLabel();
}

SliderWithDynamicLabel::~SliderWithDynamicLabel()
{
    slider->removeListener (this);
    slider = nullptr;
    label = nullptr;
}

void SliderWithDynamicLabel::paint (juce::Graphics& g) {}

void SliderWithDynamicLabel::resized()
{
    const auto margin = 46.0f;
    auto localArea = getLocalBounds();
    localArea.removeFromTop (6);
    const int knobHeight = juce::jmax (52, juce::roundToInt (static_cast<float> (getWidth()) - margin));
    slider->setBounds (localArea.removeFromTop (knobHeight));
    label->setBounds (localArea);
}

void SliderWithDynamicLabel::sliderValueChanged (juce::Slider* slider) { updateLabel(); }

void SliderWithDynamicLabel::updateLabel()
{
    juce::String valueText;
    float value = static_cast<float> (slider->getValue());
    if (std::abs (value) < 0.005f)
    {
        value = 0.0f;
    }

    if (! info.valueLabels.isEmpty())
    {
        const int idx = juce::jlimit (0, info.valueLabels.size() - 1, juce::roundToInt (value - info.rangeMin));
        valueText = info.valueLabels[idx];
    }
    else if (info.offAtMin && value <= info.rangeMin + 0.5f * info.rangeInterval)
    {
        valueText = "Off";
    }
    else if (info.isToggleParam)
    {
        valueText = (value >= 0.5f) ? "On" : "Off";
    }
    else
    {
        if (info.isIntParam)
            valueText = juce::String (juce::roundToInt (value));
        else
            valueText = juce::String (value, info.numDecimalPlaces);

        if (info.unit.isNotEmpty())
        {
            if (info.unit == "%")
                valueText += "%";
            else
                valueText += " " + info.unit;
        }
    }

    label->setText (valueText + "\n" + info.paramName, juce::dontSendNotification);
}
