#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "Controls.h"

namespace ui
{

/** The LufsMaxx mark: a ceiling line over four bars, in a rounded square. */
void drawLogoMark (juce::Graphics&, juce::Rectangle<float> area);

//==============================================================================
/** A module in the bottom strip: a card with a title, an optional on/off switch in its header,
    and an optional small control at the right of the header. The editor places the module's
    controls inside getBodyArea(). */
class ModuleCard final : public juce::Component
{
public:
    explicit ModuleCard (const juce::String& title);

    /** The module's on/off switch (owned by the caller), shown left of the title. */
    void setPowerSwitch (ParamToggle* toggle);

    /** A small control (owned by the caller) at the right end of the header. */
    void setHeaderAccessory (juce::Component* component);

    /** True if the module has no switch or its switch is on. */
    bool isOn() const;

    juce::Rectangle<int> getBodyArea() const;

    void paint (juce::Graphics&) override;
    void resized() override;

    static constexpr int headerHeight = 30;

private:
    juce::String title;
    ParamToggle* power = nullptr;
    juce::Component* accessory = nullptr;
    juce::Font titleFont;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ModuleCard)
};

//==============================================================================
/** Product name, version and company, over a dimmed editor. Closes on Escape, on its Close
    button, or on a click outside the card. Below the text is an area for content supplied by
    others (the licence status): see setExtra(). */
class AboutPanel final : public juce::Component
{
public:
    AboutPanel();
    ~AboutPanel() override;

    /** Content for the area under the product details, about 392 x 112 editor units. Replaces
        what was there before; nullptr leaves the area empty. */
    void setExtra (std::unique_ptr<juce::Component> component);

    /** Called when the panel wants to be closed. */
    std::function<void()> onClose;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void visibilityChanged() override;

private:
    juce::Rectangle<int> cardArea() const;
    void close();

    FlatButton closeButton { "Close", "Close\tClose the About panel" };
    std::unique_ptr<juce::Component> extra;
    juce::Font nameFont, lineFont, companyFont, smallFont;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AboutPanel)
};

} // namespace ui
