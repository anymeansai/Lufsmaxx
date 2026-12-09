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
namespace
{
    // The About card, in units. The inner area is 24 in from the card's sides and bottom, and
    // 32 from its top: the top margin holds the heading. The product details (logo and name, two
    // lines, the company) take detailsHeight from the top of the inner area.
    constexpr int cardPadding = 24, headingSpace = 8;   // the top margin: cardPadding + headingSpace
    constexpr float detailsHeight = 40.0f + 12.0f + 18.0f + 18.0f + 8.0f + 20.0f;

    // The tall card: 344 high, 364 with the settings row (inner y 144, 26 high, then 14 to the
    // extra area). The extra area starts at inner y 164, or 184 under the row. The wide card: 232.
    constexpr int tallHeight = 344, tallHeightWithSettings = 364, wideHeight = 232;
    constexpr int settingsRowY = 144, settingsRowHeight = 26;
    constexpr int switchX = 72;   // in the row, after the "SETTINGS" caption

    // The heading "ABOUT AND SETTINGS", in the card's top margin (32), above the logo row: 10 pt
    // caption (as SETTINGS and LICENCE), its capitals about as far from the card's top edge as
    // from the logo's top.
    constexpr int headingY = 10, headingHeight = 14;
}

//==============================================================================
AboutPanel::AboutPanel()
    : nameFont (Style::semibold (26.0f)),
      lineFont (Style::regular (12.5f)),
      companyFont (Style::semibold (13.0f)),
      smallFont (Style::regular (10.5f)),
      captionFont (Style::caption (10.0f)),
      headingFont (Style::caption (10.0f))
{
    setTitle ("About and settings");
    setWantsKeyboardFocus (true);
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);

    addAndMakeVisible (closeButton);
    closeButton.onClick = [this] { close (! closeButton.wasLastClickByMouse()); };

    // Tab order in both views: Close, the switch, then the extra section's keys (Deactivate).
    // Without it the order follows the layout, which differs between the two views.
    closeButton.setExplicitFocusOrder (1);
    updateSwitch.setExplicitFocusOrder (2);

    // The same words as the README's privacy section: the request carries the product ID (in the
    // URL) and the name LufsMaxx (User-Agent), nothing else of the user's.
    const juce::String switchHelp ("Once a day, asks the AnyMeans Audio store whether a newer LufsMaxx is out. "
                                   "Only the product ID and the name LufsMaxx are sent.");
    updateSwitch.setTooltip ("Check for updates\n" + switchHelp);
    updateSwitch.setDescription (switchHelp);
    updateSwitch.onClick = [this]
    {
        if (onUpdateSwitch != nullptr)
            onUpdateSwitch (updateSwitch.getToggleState());
    };
    addChildComponent (updateSwitch);
}

AboutPanel::~AboutPanel() = default;

void AboutPanel::setExtra (std::unique_ptr<juce::Component> component)
{
    if (extra != nullptr)
        removeChildComponent (extra.get());

    extra = std::move (component);

    if (extra != nullptr)
    {
        extra->setExplicitFocusOrder (3);
        addAndMakeVisible (*extra);
    }

    resized();
}

std::unique_ptr<juce::Component> AboutPanel::takeExtra()
{
    if (extra != nullptr)
        removeChildComponent (extra.get());

    return std::move (extra);
}

void AboutPanel::setUpdateSwitch (std::optional<bool> on)
{
    if (on.has_value())
        updateSwitch.setToggleState (*on, juce::dontSendNotification);

    updateSwitch.setVisible (on.has_value());
    resized();
    repaint();
}

juce::Rectangle<int> AboutPanel::cardArea() const
{
    return getLocalBounds().withSizeKeepingCentre (isWide() ? 616 : 440,
                                                   isWide() ? wideHeight : (hasSettings() ? tallHeightWithSettings : tallHeight));
}

juce::Rectangle<int> AboutPanel::innerArea() const
{
    return cardArea().reduced (cardPadding).withTrimmedTop (headingSpace);
}

juce::Rectangle<int> AboutPanel::settingsRow() const
{
    const auto card = innerArea();

    // Wide: right of the 168-unit details column, left of Close (16 apart). Tall: between the
    // details' groove and the extra area.
    return isWide() ? juce::Rectangle<int> (card.getX() + 176, card.getY(), 312, settingsRowHeight)
                    : juce::Rectangle<int> (card.getX(), card.getY() + settingsRowY, card.getWidth(), settingsRowHeight);
}

juce::Rectangle<int> AboutPanel::getHeadingArea() const
{
    const auto card = cardArea();
    return { card.getX() + cardPadding, card.getY() + headingY, card.getWidth() - 2 * cardPadding, headingHeight };
}

juce::Rectangle<int> AboutPanel::getExtraArea() const
{
    const auto card = innerArea();

    // Tall: under the details (and the settings row). Wide: right of the 168-unit details
    // column, under the Close key.
    return isWide() ? juce::Rectangle<int> (card.getX() + 176, card.getY() + 34, 392, 96)
                    : card.withTrimmedTop (hasSettings() ? 184 : 164).withTrimmedBottom (28);
}

void AboutPanel::resized()
{
    const auto card = innerArea();
    closeButton.setBounds (card.getRight() - 64, card.getY(), 64, 26);

    const auto row = settingsRow();
    updateSwitch.setBounds (row.getX() + switchX, row.getY(), updateSwitch.getIdealWidth(), settingsRowHeight);

    if (extra != nullptr)
        extra->setBounds (getExtraArea());
}

void AboutPanel::paintDetails (juce::Graphics& g, juce::Rectangle<float> column)
{
    auto top = column.removeFromTop (40.0f);
    drawLogoMark (g, top.removeFromLeft (34.0f).withSizeKeepingCentre (30.0f, 30.0f));
    top.removeFromLeft (10.0f);

    g.setFont (nameFont);
    g.setColour (Style::text);
    g.drawText ("LufsMaxx", top, juce::Justification::centredLeft, false);

    column.removeFromTop (12.0f);
    g.setFont (lineFont);
    g.setColour (Style::textSoft);
    g.drawText ("Mastering limiter", column.removeFromTop (18.0f), juce::Justification::centredLeft, false);
    g.drawText ("Version " + juce::String (JucePlugin_VersionString), column.removeFromTop (18.0f),
                juce::Justification::centredLeft, false);

    column.removeFromTop (8.0f);
    g.setFont (companyFont);
    g.setColour (Style::text);
    g.drawText ("AnyMeans Audio", column.removeFromTop (20.0f), juce::Justification::centredLeft, false);
}

void AboutPanel::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colours::black.withAlpha (0.62f));
    Style::drawCard (g, cardArea().toFloat());

    // The panel's name, in the section captions' size and tone, in the card's top margin above
    // the logo: the header key is a gear, and these words say where the settings are (the privacy
    // policy sends users to "the plug-in's Settings").
    g.setFont (headingFont);
    g.setColour (Style::textDim);
    g.drawText (hasSettings() ? "ABOUT AND SETTINGS" : "ABOUT", getHeadingArea(), juce::Justification::centredLeft, false);

    auto area = innerArea().toFloat();

    if (isWide())
    {
        paintDetails (g, area.withWidth (168.0f));
        ember::grooveH (g, area.getX(), area.getY() + 146.0f, area.getWidth());
    }
    else
    {
        paintDetails (g, area);
        area.removeFromTop (detailsHeight + 14.0f);
        ember::grooveH (g, area.getX(), area.getY(), area.getWidth());
    }

    if (hasSettings())
    {
        // Captioned as the licence section is ("LICENCE"), centred on the row.
        g.setFont (captionFont);
        g.setColour (Style::textDim);
        g.drawText ("SETTINGS", settingsRow().withWidth (switchX - 8), juce::Justification::centredLeft, false);
    }

    g.setFont (smallFont);
    g.setColour (Style::textDim);
    g.drawText ("Set in Space Grotesk and DM Mono, under the SIL Open Font License 1.1", area.removeFromBottom (14.0f),
                juce::Justification::centredLeft, false);
}

void AboutPanel::mouseDown (const juce::MouseEvent& e)
{
    if (! cardArea().contains (e.getPosition()))
        close (false);
}

bool AboutPanel::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        close (true);
        return true;
    }

    return false;
}

void AboutPanel::visibilityChanged()
{
    if (isShowing())
        focusClose();
}

void AboutPanel::focusClose()
{
    if (isShowing())
        closeButton.grabKeyboardFocus();
}

void AboutPanel::close (bool byKeyboard)
{
    closedByKeyboard = byKeyboard;

    // A mouse close leaves no key with the focus. Without this, hiding the panel with the focus
    // in it would ask the window for a key to focus: in the Standalone, its "Settings..." key,
    // which a later Return would press.
    if (! byKeyboard)
        giveAwayKeyboardFocus();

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
    field.onReturnKey = [this] { confirm (true); };
    field.onEscapeKey = [this] { close (true); };

    addChildComponent (field);
    addAndMakeVisible (confirmButton);
    addChildComponent (cancelButton);

    confirmButton.onClick = [this] { confirm (! confirmButton.wasLastClickByMouse()); };
    cancelButton.onClick = [this] { close (! cancelButton.wasLastClickByMouse()); };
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
        close (false);
}

bool PromptPanel::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        close (true);
        return true;
    }

    if (key == juce::KeyPress::returnKey)
    {
        confirm (true);
        return true;
    }

    return false;
}

void PromptPanel::confirm (bool byKeyboard)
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

    close (byKeyboard);

    if (wantedText && textDone != nullptr)
        textDone (text);
    else if (plainDone != nullptr)
        plainDone();
}

void PromptPanel::close (bool byKeyboard)
{
    closedByKeyboard = byKeyboard;
    textCallback = nullptr;
    plainCallback = nullptr;

    // A mouse close leaves no key with the focus (as AboutPanel::close).
    if (! byKeyboard)
        giveAwayKeyboardFocus();

    setVisible (false);

    if (onClose != nullptr)
        onClose();
}

} // namespace ui
