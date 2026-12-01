#pragma once

#include "PluginProcessor.h"

class LufsMaxxEditor final : public juce::AudioProcessorEditor
{
public:
    explicit LufsMaxxEditor (LufsMaxxProcessor&);
    void paint (juce::Graphics&) override;

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LufsMaxxEditor)
};
