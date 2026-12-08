#pragma once

#include <memory>

#include "PluginProcessor.h"
#include "ui/Controls.h"
#include "ui/Style.h"

namespace ui { class DemoFeeder; }
namespace activation { class EditorHook; }

/** The LufsMaxx editor, in the Ember look (ui/Ember.h).

    Everything is laid out at a base size of baseWidth x baseHeight and scaled as a whole, so the
    editor can be resized by its corner from 75 % to 200 % with a fixed aspect ratio and stays
    sharp at any size and pixel density. The size is kept in the plug-in state.

    Layout, left to right: the main screen (loudness, history, multiband) with the Lift, Soft Clip
    and Punch modules under it; the tower (Gain, the limiter's Response and Style, Stereo); the
    meter strip with the Output fader beside it. The header holds the presets, Delta and Bypass.

    Hooks for other parts of the plug-in (the licence screens):
    - setOverlay(): a component over the whole editor that blocks everything underneath.
    - setAboutExtra(): content under the product details in the About panel.
    Both receive components laid out in base-size units; ui::Style (ui/Style.h) has the colours,
    fonts and radii to match the rest of the editor, and a tooltip set on a component shows as
    hover help like everywhere else.
*/
class LufsMaxxEditor final : public juce::AudioProcessorEditor,
                             private juce::Timer
{
public:
    explicit LufsMaxxEditor (LufsMaxxProcessor&);
    ~LufsMaxxEditor() override;

    /** Covers the whole editor with `overlay`, on top of every control including the header,
        and blocks mouse, keyboard and accessibility interaction with everything underneath until
        it is removed again with nullptr. The overlay gets bounds of baseWidth x baseHeight (it is
        scaled with the editor) and is responsible for its own background; a translucent one lets
        the dimmed editor show through. Replaces any previous overlay. */
    void setOverlay (std::unique_ptr<juce::Component> overlay);

    /** The current overlay, or nullptr. */
    juce::Component* getOverlay() const noexcept;

    /** Content for the About panel, in the area under the product name, version and company
        (about 392 x 112 base units). Replaces any previous content; nullptr clears it. */
    void setAboutExtra (std::unique_ptr<juce::Component> component);

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int baseWidth = 1120, baseHeight = 720;

private:
    struct Content;

    void timerCallback() override;
    juce::Rectangle<int> sizeFor (juce::Point<int> wanted) const;

    LufsMaxxProcessor& owner;
    juce::SharedResourcePointer<ui::Style::Typefaces> typefaces;   // fonts stay loaded while open
    ui::LookAndFeel lookAndFeel;
    std::unique_ptr<Content> content;
    std::unique_ptr<ui::DemoFeeder> demo;    // Standalone "--demo" only
    std::unique_ptr<activation::EditorHook> licenceHook;   // key entry and About section; nullptr without activation

    juce::Point<int> storedSize;
    double lastTick = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LufsMaxxEditor)
};
