#include "PluginEditor.h"
#include "lufsmaxx/Version.h"

LufsMaxxEditor::LufsMaxxEditor (LufsMaxxProcessor& p) : AudioProcessorEditor (&p)
{
    setSize (640, 360);
}

void LufsMaxxEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff101216));
    g.setColour (juce::Colours::white);
    g.setFont (22.0f);
    g.drawFittedText (juce::String ("LufsMaxx ") + lufsmaxx::dspVersion(), getLocalBounds(), juce::Justification::centred, 1);
}
