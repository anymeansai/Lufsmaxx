#pragma once

#include "PluginProcessor.h"

/** Placeholder editor: JUCE's generic parameter list, resizable, with the size kept in the
    plug-in state. The real editor replaces this class. */
class LufsMaxxEditor final : public juce::AudioProcessorEditor
{
public:
    explicit LufsMaxxEditor (LufsMaxxProcessor&);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    LufsMaxxProcessor& owner;
    juce::GenericAudioProcessorEditor parameterList;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LufsMaxxEditor)
};
