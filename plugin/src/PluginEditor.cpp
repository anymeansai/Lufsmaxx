#include "PluginEditor.h"

namespace
{
    constexpr int defaultWidth = 640, defaultHeight = 520;
    constexpr int minWidth = 420, minHeight = 240;
    constexpr int maxWidth = 1600, maxHeight = 1400;
}

LufsMaxxEditor::LufsMaxxEditor (LufsMaxxProcessor& p)
    : AudioProcessorEditor (&p), owner (p), parameterList (p)
{
    addAndMakeVisible (parameterList);

    setResizable (true, true);
    setResizeLimits (minWidth, minHeight, maxWidth, maxHeight);

    // Reopen at the size saved with the session.
    const auto saved = owner.getEditorSize();
    const bool hasSaved = saved.x > 0 && saved.y > 0;

    setSize (juce::jlimit (minWidth, maxWidth, hasSaved ? saved.x : defaultWidth),
             juce::jlimit (minHeight, maxHeight, hasSaved ? saved.y : defaultHeight));
}

void LufsMaxxEditor::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff101216));
}

void LufsMaxxEditor::resized()
{
    parameterList.setBounds (getLocalBounds());
    owner.setEditorSize (getWidth(), getHeight());
}
