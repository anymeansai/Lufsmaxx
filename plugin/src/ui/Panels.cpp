#include "Panels.h"

namespace ui
{

void drawLogoMark (juce::Graphics& g, juce::Rectangle<float> area)
{
    const auto box = area.withSizeKeepingCentre (juce::jmin (area.getWidth(), area.getHeight()),
                                                 juce::jmin (area.getWidth(), area.getHeight()));
    const auto unit = box.getWidth() / 20.0f;

    g.setColour (Style::text);
    g.drawRoundedRectangle (box.reduced (unit * 0.75f), unit * 4.5f, unit * 1.5f);

    // Four bars that all stop at the same ceiling.
    const float heights[] = { 5.0f, 9.0f, 7.0f, 10.0f };
    const auto ceiling = box.getY() + unit * 6.5f;
    const auto floor = box.getY() + unit * 15.5f;

    for (int i = 0; i < 4; ++i)
    {
        const auto x = box.getX() + unit * (5.0f + 3.0f * (float) i);
        const auto top = juce::jmax (ceiling + unit * 1.5f, floor - unit * heights[i]);
        g.fillRoundedRectangle (x, top, unit * 1.6f, floor - top, unit * 0.6f);
    }

    g.setColour (Style::accent);
    g.fillRoundedRectangle (box.getX() + unit * 4.5f, ceiling - unit * 0.7f, unit * 11.0f, unit * 1.4f, unit * 0.7f);
}

//==============================================================================
ModuleCard::ModuleCard (const juce::String& t)
    : title (t.toUpperCase()), titleFont (Style::caption (10.5f))
{
    setTitle (t);
    setFocusContainerType (FocusContainerType::focusContainer);
}

void ModuleCard::setPowerSwitch (ParamToggle* toggle)
{
    power = toggle;

    if (power != nullptr)
        addAndMakeVisible (power);

    resized();
}

void ModuleCard::setHeaderAccessory (juce::Component* component)
{
    accessory = component;

    if (accessory != nullptr)
        addAndMakeVisible (accessory);

    resized();
}

bool ModuleCard::isOn() const
{
    return power == nullptr || power->getToggleState();
}

juce::Rectangle<int> ModuleCard::getBodyArea() const
{
    return getLocalBounds().withTrimmedTop (headerHeight).reduced (12, 0).withTrimmedBottom (12);
}

void ModuleCard::resized()
{
    auto header = getLocalBounds().removeFromTop (headerHeight).reduced (8, 5);

    if (power != nullptr)
        power->setBounds (header.removeFromLeft (20));

    if (accessory != nullptr)
        accessory->setBounds (header.removeFromRight (24));
}

void ModuleCard::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);

    g.setColour (Style::panel);
    g.fillRoundedRectangle (bounds, Style::radius);
    g.setColour (isOn() && power != nullptr ? Style::accent.withAlpha (0.35f) : Style::outline);
    g.drawRoundedRectangle (bounds, Style::radius, Style::outlineWidth);

    auto header = getLocalBounds().removeFromTop (headerHeight).reduced (12, 0);

    if (power != nullptr)
        header.removeFromLeft (20);

    if (accessory != nullptr)
        header.removeFromRight (24);

    g.setFont (titleFont);
    g.setColour (isOn() ? Style::text : Style::textDim);
    g.drawText (title, header.toFloat().translated (0.0f, 1.0f), juce::Justification::centredLeft, true);
}

//==============================================================================
AboutPanel::AboutPanel()
    : nameFont (Style::semibold (26.0f)),
      lineFont (Style::regular (12.5f)),
      companyFont (Style::semibold (13.0f)),
      smallFont (Style::regular (10.5f))
{
    setTitle ("About LufsMaxx");
    setWantsKeyboardFocus (true);
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);

    addAndMakeVisible (closeButton);
    closeButton.onClick = [this] { close(); };
}

AboutPanel::~AboutPanel() = default;

void AboutPanel::setExtra (std::unique_ptr<juce::Component> component)
{
    if (extra != nullptr)
        removeChildComponent (extra.get());

    extra = std::move (component);

    if (extra != nullptr)
        addAndMakeVisible (*extra);

    resized();
}

juce::Rectangle<int> AboutPanel::cardArea() const
{
    return getLocalBounds().withSizeKeepingCentre (440, 336);
}

void AboutPanel::resized()
{
    auto card = cardArea().reduced (24);

    closeButton.setBounds (card.getRight() - 64, card.getY(), 64, 26);

    if (extra != nullptr)
        extra->setBounds (card.withTrimmedTop (164).withTrimmedBottom (28));
}

void AboutPanel::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colours::black.withAlpha (0.6f));

    const auto cardBounds = cardArea().toFloat();
    g.setColour (Style::panel);
    g.fillRoundedRectangle (cardBounds, Style::radiusLarge);
    g.setColour (Style::outline.brighter (0.15f));
    g.drawRoundedRectangle (cardBounds.reduced (0.5f), Style::radiusLarge, Style::outlineWidth);

    auto area = cardArea().reduced (24).toFloat();

    auto top = area.removeFromTop (40.0f);
    drawLogoMark (g, top.removeFromLeft (34.0f).withSizeKeepingCentre (30.0f, 30.0f));
    top.removeFromLeft (10.0f);
    g.setFont (nameFont);
    g.setColour (Style::text);
    g.drawText ("LufsMaxx", top, juce::Justification::centredLeft, false);

    area.removeFromTop (12.0f);
    g.setFont (lineFont);
    g.setColour (Style::textSoft);
    g.drawText ("Mastering limiter", area.removeFromTop (18.0f), juce::Justification::centredLeft, false);
    g.drawText ("Version " + juce::String (JucePlugin_VersionString), area.removeFromTop (18.0f),
                juce::Justification::centredLeft, false);

    area.removeFromTop (8.0f);
    g.setFont (companyFont);
    g.setColour (Style::text);
    g.drawText ("AnyMeans Audio", area.removeFromTop (20.0f), juce::Justification::centredLeft, false);

    area.removeFromTop (14.0f);
    g.setColour (Style::outline);
    g.fillRect (area.removeFromTop (1.0f));

    g.setFont (smallFont);
    g.setColour (Style::textDim);
    g.drawText ("Set in Inter, under the SIL Open Font License 1.1", area.removeFromBottom (14.0f),
                juce::Justification::centredLeft, false);
}

void AboutPanel::mouseDown (const juce::MouseEvent& e)
{
    if (! cardArea().contains (e.getPosition()))
        close();
}

bool AboutPanel::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        close();
        return true;
    }

    return false;
}

void AboutPanel::visibilityChanged()
{
    if (isShowing())
        closeButton.grabKeyboardFocus();
}

void AboutPanel::close()
{
    if (onClose != nullptr)
        onClose();
}

} // namespace ui
