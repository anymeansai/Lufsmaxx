#include "ActivationUI.h"

#include "PluginEditor.h"
#include "ui/Panels.h"
#include "ui/Style.h"

namespace activation
{

using ui::Style;

namespace
{
    constexpr int keyLength = 20, groupLength = 5;

    const juce::String ellipsis (juce::CharPointer_UTF8 ("\xe2\x80\xa6"));
    const juce::String bullets (juce::CharPointer_UTF8 ("\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2"));

    bool isKeyCharacter (juce::juce_wchar c) noexcept
    {
        return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    }

    void setUpLabel (juce::Label& label, juce::Font font, juce::Colour colour)
    {
        label.setFont (font);
        label.setColour (juce::Label::textColourId, colour);
        label.setJustificationType (juce::Justification::topLeft);
        label.setBorderSize ({});
        label.setMinimumHorizontalScale (1.0f);
        label.setInterceptsMouseClicks (false, false);
    }
}

//==============================================================================
std::unique_ptr<LicenceManager> createPluginLicence (std::atomic<bool>& processingEnabled)
{
    LicenceManager::Config config;
    config.storeUrl = storeUrl;
    config.productId = LUFSMAXX_PRODUCT_ID;
    config.publicKey = lufsmaxx::licence::storePublicKey();
    config.settingsFile = LicenceManager::defaultSettingsFile();

    auto manager = std::make_unique<LicenceManager> (std::move (config));
    manager->bindProcessingFlag (processingEnabled);
    return manager;
}

//==============================================================================
AccentButton::AccentButton (const juce::String& buttonText)
    : juce::Button (buttonText), font (Style::semibold (13.0f))
{
    setTitle (buttonText);
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void AccentButton::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto bounds = getLocalBounds().toFloat();
    const auto enabled = isEnabled();

    auto fill = enabled ? Style::accent : Style::raised;

    if (enabled && isDown)
        fill = fill.darker (0.15f);
    else if (enabled && isHighlighted)
        fill = fill.brighter (0.1f);

    g.setColour (fill);
    g.fillRoundedRectangle (bounds, Style::radiusSmall);

    if (! enabled)
    {
        g.setColour (Style::outline);
        g.drawRoundedRectangle (bounds.reduced (0.5f), Style::radiusSmall, Style::outlineWidth);
    }

    g.setFont (font);
    g.setColour (enabled ? Style::background : Style::textSoft);
    g.drawFittedText (getButtonText(), getLocalBounds().reduced (8, 0), juce::Justification::centred, 1, 0.85f);
}

//==============================================================================
ActivationScreen::ActivationScreen (LicenceManager& m)
    : manager (m),
      nameFont (Style::semibold (24.0f)),
      bodyFont (Style::regular (13.0f)),
      captionFont (Style::caption (10.0f)),
      smallFont (Style::regular (11.0f))
{
    setTitle ("Activate LufsMaxx");
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);

    keyField.setTitle ("Licence key");
    keyField.setDescription ("20 letters and digits, like XXXXX-XXXXX-XXXXX-XXXXX");
    keyField.setFont (Style::semibold (18.0f));
    keyField.setJustification (juce::Justification::centred);
    keyField.setTextToShowWhenEmpty ("XXXXX-XXXXX-XXXXX-XXXXX", Style::textDim);
    keyField.setInputRestrictions (0, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789- ");
    keyField.setText (manager.getStoredKey(), false);
    keyField.onTextChange = [this] { reformatKey(); };
    keyField.onReturnKey = [this] { startActivation(); };
    addAndMakeVisible (keyField);

    setUpLabel (status, Style::regular (12.5f), Style::textSoft);
    status.setText (manager.getStoredKey().isNotEmpty() ? "Your key is filled in: click Activate to use it on this computer."
                                                        : "Paste or type the key from your purchase.",
                    juce::dontSendNotification);
    addAndMakeVisible (status);

    activateButton.setDescription ("Activates the key on this computer");
    activateButton.onClick = [this] { startActivation(); };
    addAndMakeVisible (activateButton);

    buyButton.onClick = [] { juce::URL (buyUrl).launchInDefaultBrowser(); };
    addAndMakeVisible (buyButton);

    manager.addListener (this);
    licenceChanged();
}

ActivationScreen::~ActivationScreen()
{
    manager.removeListener (this);
}

juce::Rectangle<int> ActivationScreen::cardArea() const
{
    return getLocalBounds().withSizeKeepingCentre (440, 320);
}

void ActivationScreen::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colours::black.withAlpha (0.62f));

    const auto card = cardArea().toFloat();
    g.setColour (Style::panel);
    g.fillRoundedRectangle (card, Style::radiusLarge);
    g.setColour (Style::outline.brighter (0.15f));
    g.drawRoundedRectangle (card.reduced (0.5f), Style::radiusLarge, Style::outlineWidth);

    auto area = cardArea().reduced (28).toFloat();

    auto top = area.removeFromTop (32.0f);
    ui::drawLogoMark (g, top.removeFromLeft (32.0f).withSizeKeepingCentre (28.0f, 28.0f));
    top.removeFromLeft (10.0f);
    g.setFont (nameFont);
    g.setColour (Style::text);
    g.drawText ("LufsMaxx", top, juce::Justification::centredLeft, false);

    area.removeFromTop (10.0f);
    g.setFont (bodyFont);
    g.setColour (Style::textSoft);
    g.drawText ("Enter your licence key to activate LufsMaxx on this computer.", area.removeFromTop (18.0f),
                juce::Justification::centredLeft, true);

    area.removeFromTop (14.0f);
    g.setFont (captionFont);
    g.setColour (Style::textDim);
    g.drawText ("LICENCE KEY", area.removeFromTop (14.0f), juce::Justification::centredLeft, false);

    g.setFont (smallFont);
    g.drawText ("One key activates one computer.  Help: support@anymeansaudio.com", area.removeFromBottom (14.0f),
                juce::Justification::centredLeft, true);
}

void ActivationScreen::resized()
{
    auto area = cardArea().reduced (28);
    area.removeFromTop (92);
    keyField.setBounds (area.removeFromTop (40));
    area.removeFromTop (10);
    status.setBounds (area.removeFromTop (46));
    area.removeFromTop (8);

    auto buttons = area.removeFromTop (32);
    activateButton.setBounds (buttons.removeFromRight (136));
    buyButton.setBounds (buttons.removeFromLeft (124));
}

// The field is not focused on its own: in a host, a focused text field would swallow the keys
// meant for the host (the space bar for play). It takes focus when clicked, or after a failure.
void ActivationScreen::focusKeyField()
{
    if (isShowing() && ! keyField.hasKeyboardFocus (false))
        keyField.grabKeyboardFocus();
}

void ActivationScreen::licenceChanged()
{
    const auto busy = manager.isBusy();

    keyField.setReadOnly (busy);
    activateButton.setEnabled (! busy);
    activateButton.setButtonText (busy ? "Activating" + ellipsis : juce::String ("Activate"));
}

/** Keeps the field in the form XXXXX-XXXXX-XXXXX-XXXXX while typing or pasting: upper case,
    letters and digits only, dashes placed automatically, at most 20 characters. */
void ActivationScreen::reformatKey()
{
    if (formatting)
        return;

    const auto text = keyField.getText();
    const auto caret = keyField.getCaretPosition();

    juce::String raw;
    int beforeCaret = 0;

    for (int i = 0; i < text.length() && raw.length() < keyLength; ++i)
    {
        const auto c = juce::CharacterFunctions::toUpperCase (text[i]);

        if (isKeyCharacter (c))
        {
            raw += c;

            if (i < caret)
                ++beforeCaret;
        }
    }

    juce::String formatted;

    for (int i = 0; i < raw.length(); ++i)
    {
        if (i > 0 && i % groupLength == 0)
            formatted += '-';

        formatted += raw[i];
    }

    if (formatted == text)
        return;

    const juce::ScopedValueSetter<bool> guard (formatting, true);
    keyField.setText (formatted, false);
    keyField.setCaretPosition (beforeCaret + (beforeCaret > 0 ? (beforeCaret - 1) / groupLength : 0));
}

void ActivationScreen::startActivation()
{
    if (manager.isBusy())
        return;

    const auto key = keyField.getText().trim();

    if (key.isEmpty())
    {
        showStatus ("Enter your licence key first.", Style::accent);
        focusKeyField();
        return;
    }

    showStatus ("Contacting the store" + ellipsis, Style::textSoft);

    manager.activate (key, [safe = juce::Component::SafePointer<ActivationScreen> (this)] (const LicenceManager::Result& result)
    {
        // On success the editor removes this screen before the callback arrives.
        if (safe == nullptr)
            return;

        safe->showStatus (result.message, result.success ? Style::text : Style::accent);

        if (! result.success)
            safe->focusKeyField();
    });
}

void ActivationScreen::showStatus (const juce::String& text, juce::Colour colour)
{
    status.setColour (juce::Label::textColourId, colour);
    status.setText (text, juce::dontSendNotification);
}

//==============================================================================
LicenceSection::LicenceSection (LicenceManager& m)
    : manager (m),
      captionFont (Style::caption (10.0f)),
      stateFont (Style::semibold (13.0f)),
      keyFont (Style::regular (12.5f))
{
    setTitle ("Licence");

    deactivateButton.onClick = [this] { deactivateClicked(); };
    addAndMakeVisible (deactivateButton);

    setUpLabel (message, Style::regular (11.5f), Style::textSoft);
    addAndMakeVisible (message);

    manager.addListener (this);
    update();
}

LicenceSection::~LicenceSection()
{
    manager.removeListener (this);
}

void LicenceSection::paint (juce::Graphics& g)
{
    const auto activated = manager.isActivated();
    const auto key = manager.getStoredKey();

    g.setFont (captionFont);
    g.setColour (Style::textDim);
    g.drawText ("LICENCE", juce::Rectangle<int> (0, 0, 200, 14), juce::Justification::centredLeft, false);

    g.setColour (activated ? Style::accent : Style::textDim);
    g.fillEllipse (0.0f, 25.0f, 8.0f, 8.0f);

    g.setFont (stateFont);
    g.setColour (Style::text);
    g.drawText (activated ? "Activated on this computer" : "Not activated", juce::Rectangle<int> (16, 20, 240, 18),
                juce::Justification::centredLeft, true);

    g.setFont (keyFont);
    g.setColour (Style::textSoft);
    const auto shown = key.length() == keyLength + 3 ? "Key  " + bullets + "-" + bullets + "-" + bullets + "-" + key.getLastCharacters (groupLength)
                                                     : juce::String ("No key entered");
    g.drawText (shown, juce::Rectangle<int> (16, 40, 240, 16), juce::Justification::centredLeft, true);
}

void LicenceSection::resized()
{
    deactivateButton.setBounds (getWidth() - 112, 16, 112, 28);
    message.setBounds (0, 62, getWidth(), juce::jmax (0, getHeight() - 62));
}

void LicenceSection::licenceChanged()
{
    update();
}

void LicenceSection::update()
{
    const auto busy = manager.isBusy();

    deactivateButton.setVisible (manager.isActivated());
    deactivateButton.setEnabled (! busy);
    deactivateButton.setButtonText (busy ? "Deactivating" + ellipsis : juce::String (confirming ? "Confirm" : "Deactivate"));
    repaint();
}

void LicenceSection::deactivateClicked()
{
    if (manager.isBusy())
        return;

    message.setColour (juce::Label::textColourId, Style::textSoft);

    if (! confirming)
    {
        // Deactivating stops the processing in every open session, so it takes a second click.
        confirming = true;
        message.setText ("Deactivate LufsMaxx on this computer? It stops processing until a key is activated again. "
                         "Click Confirm to go ahead.", juce::dontSendNotification);
        startTimer (8000);
        update();
        return;
    }

    confirming = false;
    stopTimer();
    message.setText ("Contacting the store" + ellipsis, juce::dontSendNotification);

    manager.deactivate ([safe = juce::Component::SafePointer<LicenceSection> (this)] (const LicenceManager::Result& result)
    {
        if (safe == nullptr)
            return;

        safe->message.setColour (juce::Label::textColourId, result.success ? Style::textSoft : Style::accent);
        safe->message.setText (result.message, juce::dontSendNotification);
    });

    update();
}

void LicenceSection::timerCallback()
{
    stopTimer();
    confirming = false;
    message.setText ({}, juce::dontSendNotification);
    update();
}

//==============================================================================
std::unique_ptr<EditorHook> EditorHook::create (LicenceManager* manager, LufsMaxxEditor& editor)
{
    return manager != nullptr ? std::make_unique<EditorHook> (*manager, editor) : nullptr;
}

EditorHook::EditorHook (LicenceManager& m, LufsMaxxEditor& e)
    : manager (m), editor (e)
{
    manager.reload();   // another process may have activated or deactivated since this one started
    editor.setAboutExtra (std::make_unique<LicenceSection> (manager));
    manager.addListener (this);
    licenceChanged();
}

EditorHook::~EditorHook()
{
    manager.removeListener (this);
}

void EditorHook::licenceChanged()
{
    const auto showing = screen != nullptr && editor.getOverlay() == screen.getComponent();

    if (manager.isActivated())
    {
        if (showing)
            editor.setOverlay (nullptr);
    }
    else if (! showing)
    {
        auto newScreen = std::make_unique<ActivationScreen> (manager);
        screen = newScreen.get();
        editor.setOverlay (std::move (newScreen));
    }
}

} // namespace activation
