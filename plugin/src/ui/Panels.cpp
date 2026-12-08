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
    g.fillAll (juce::Colours::black.withAlpha (0.62f));
    Style::drawCard (g, cardArea().toFloat());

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
    g.drawText ("AnyMeans", area.removeFromTop (20.0f), juce::Justification::centredLeft, false);

    area.removeFromTop (14.0f);
    ember::grooveH (g, area.getX(), area.getY(), area.getWidth());

    g.setFont (smallFont);
    g.setColour (Style::textDim);
    g.drawText ("Set in Space Grotesk and DM Mono, under the SIL Open Font License 1.1", area.removeFromBottom (14.0f),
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

//==============================================================================
PromptPanel::PromptPanel()
    : titleFont (Style::semibold (17.0f)),
      messageFont (Style::regular (12.5f))
{
    setTitle ("Question");
    setWantsKeyboardFocus (true);
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);

    field.setFont (Style::regular (14.0f));
    field.setIndents (8, 6);
    field.setInputRestrictions (64);
    field.setSelectAllWhenFocused (true);
    field.onReturnKey = [this] { confirm(); };
    field.onEscapeKey = [this] { close(); };

    addChildComponent (field);
    addAndMakeVisible (confirmButton);
    addChildComponent (cancelButton);

    confirmButton.onClick = [this] { confirm(); };
    cancelButton.onClick = [this] { close(); };
}

PromptPanel::~PromptPanel() = default;

void PromptPanel::open (const juce::String& newTitle, const juce::String& newMessage, const juce::String& confirmText,
                        bool withText, bool withCancel)
{
    title = newTitle;
    message = newMessage;
    hasText = withText;

    setTitle (title);
    confirmButton.setButtonText (confirmText);
    confirmButton.setTitle (confirmText);
    field.setVisible (withText);
    cancelButton.setVisible (withCancel);

    resized();
    setVisible (true);
    toFront (true);
    repaint();

    if (withText)
        field.grabKeyboardFocus();
    else
        confirmButton.grabKeyboardFocus();
}

void PromptPanel::askForText (const juce::String& newTitle, const juce::String& newMessage, const juce::String& initialText,
                              const juce::String& confirmText, std::function<void (const juce::String&)> onConfirm)
{
    textCallback = std::move (onConfirm);
    plainCallback = nullptr;
    field.setText (initialText, false);
    open (newTitle, newMessage, confirmText, true, true);
}

void PromptPanel::askToConfirm (const juce::String& newTitle, const juce::String& newMessage, const juce::String& confirmText,
                                std::function<void()> onConfirm)
{
    plainCallback = std::move (onConfirm);
    textCallback = nullptr;
    open (newTitle, newMessage, confirmText, false, true);
}

void PromptPanel::showMessage (const juce::String& newTitle, const juce::String& newMessage)
{
    plainCallback = nullptr;
    textCallback = nullptr;
    open (newTitle, newMessage, "OK", false, false);
}

juce::Rectangle<int> PromptPanel::cardArea() const
{
    return getLocalBounds().withSizeKeepingCentre (380, hasText ? 196 : 164);
}

void PromptPanel::resized()
{
    auto card = cardArea().reduced (24);
    auto buttons = card.removeFromBottom (26);

    confirmButton.setBounds (buttons.removeFromRight (96));
    buttons.removeFromRight (8);
    cancelButton.setBounds (buttons.removeFromRight (84));

    field.setBounds (card.removeFromBottom (44).withTrimmedBottom (14));
}

void PromptPanel::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colours::black.withAlpha (0.62f));
    Style::drawCard (g, cardArea().toFloat());

    auto area = cardArea().reduced (24);

    g.setFont (titleFont);
    g.setColour (Style::text);
    g.drawText (title, area.removeFromTop (24), juce::Justification::centredLeft, true);

    area.removeFromTop (8);
    g.setFont (messageFont);
    g.setColour (Style::textSoft);
    g.drawFittedText (message, area.removeFromTop (hasText ? 20 : 48), juce::Justification::topLeft, hasText ? 1 : 3, 1.0f);
}

void PromptPanel::mouseDown (const juce::MouseEvent& e)
{
    if (! cardArea().contains (e.getPosition()))
        close();
}

bool PromptPanel::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        close();
        return true;
    }

    if (key == juce::KeyPress::returnKey)
    {
        confirm();
        return true;
    }

    return false;
}

void PromptPanel::confirm()
{
    // The callbacks may show this panel again (a follow-up question), so close first and call last.
    const auto text = field.getText().trim();
    auto textDone = std::move (textCallback);
    auto plainDone = std::move (plainCallback);
    const auto wantedText = hasText;

    if (wantedText && text.isEmpty())
    {
        textCallback = std::move (textDone);
        return;
    }

    close();

    if (wantedText && textDone != nullptr)
        textDone (text);
    else if (plainDone != nullptr)
        plainDone();
}

void PromptPanel::close()
{
    textCallback = nullptr;
    plainCallback = nullptr;
    setVisible (false);

    if (onClose != nullptr)
        onClose();
}

} // namespace ui
