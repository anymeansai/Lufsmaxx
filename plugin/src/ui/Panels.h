#pragma once

#include <functional>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Controls.h"

namespace ui
{

/** The LufsMaxx mark: a ceiling line over four bars, in a rounded square. */
void drawLogoMark (juce::Graphics&, juce::Rectangle<float> area);

//==============================================================================
/** About and settings: product name, version and company, the settings, over a dimmed editor.
    Closes on Escape, on its Close button, or on a click outside the card. Below the text is an
    area for content supplied by others (the licence status): see setExtra(). In an editor less
    than 368 units high (the compact view) the card is wide and low, with that area beside the
    product details.

    The card's top margin (32, the other margins 24) holds its name, "ABOUT AND SETTINGS"
    ("ABOUT" without the settings row), in the 10 pt caption of the SETTINGS and LICENCE
    captions, above the logo, so users who look for Settings see they are here.

    Settings: one row, "SETTINGS" with the "Check for updates" switch, shown only while the
    update check is there to switch (setUpdateSwitch()). Tall card: 440 x 364 with the row
    (inner 0, 144, 392 x 26, between the details and the extra area), 344 without it. Wide card
    (616 x 232): the row is right of the details, left of Close (inner 176, 0, 312 x 26), over the
    extra area. It never covers the extra area. */
class AboutPanel final : public juce::Component
{
public:
    AboutPanel();
    ~AboutPanel() override;

    /** The "Check for updates" switch: nothing hides the settings row; a value shows it, in that
        state (without calling onUpdateSwitch). */
    void setUpdateSwitch (std::optional<bool> on);

    /** Called when the user flips the switch, with its new state. */
    std::function<void (bool)> onUpdateSwitch;

    /** The switch itself (tests). */
    LabelledSwitch& getUpdateSwitch() noexcept   { return updateSwitch; }

    /** The card, in this panel's coordinates (tests). */
    juce::Rectangle<int> getCardArea() const   { return cardArea(); }

    /** Where the extra area is, whether or not it holds anything (tests). */
    juce::Rectangle<int> getExtraArea() const;

    /** Where the heading "ABOUT AND SETTINGS" is printed, in the card's top margin (tests). */
    juce::Rectangle<int> getHeadingArea() const;

    /** True while the extra area holds content. */
    bool hasExtra() const noexcept   { return extra != nullptr; }

    /** Content for the area under the product details: 392 x 96 editor units, in both the tall and
        the wide card. Replaces what was there before; nullptr leaves the area empty. */
    void setExtra (std::unique_ptr<juce::Component> component);

    /** Removes the extra content and hands it back (the editor moves it to a new Content when the
        view changes). */
    std::unique_ptr<juce::Component> takeExtra();

    /** Called when the panel wants to be closed. */
    std::function<void()> onClose;

    /** True when the last close came from the keyboard (Escape, or Return on Close; also an
        accessibility press), false for the mouse (a Close click, a click outside the card). Only a
        keyboard close gives the focus back to the gear key; after a mouse close no key has it,
        so a later Return goes to the host, not to a key the user did not click. */
    bool wasClosedByKeyboard() const noexcept   { return closedByKeyboard; }

    /** Gives the keyboard focus to Close, the first key in the panel; Tab then moves among the
        panel's keys only (the editor calls this when it shows the panel). */
    void focusClose();

    /** The Close key (tests). */
    juce::Button& getCloseButton() noexcept   { return closeButton; }

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void visibilityChanged() override;

private:
    juce::Rectangle<int> cardArea() const;
    juce::Rectangle<int> innerArea() const;   // the card less its margins (top 32, others 24)
    void paintDetails (juce::Graphics&, juce::Rectangle<float> column);
    void close (bool byKeyboard);

    /** True in the compact editor (256 high): the card is wide and low. */
    bool isWide() const noexcept   { return getHeight() < 368; }

    /** True while the settings row shows. */
    bool hasSettings() const noexcept   { return updateSwitch.isVisible(); }

    juce::Rectangle<int> settingsRow() const;   // in this panel's coordinates

    FlatButton closeButton { "Close", "Close\tCloses About and settings" };
    LabelledSwitch updateSwitch { "Check for updates" };
    std::unique_ptr<juce::Component> extra;
    juce::Font nameFont, lineFont, companyFont, smallFont, captionFont, headingFont;
    bool closedByKeyboard = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AboutPanel)
};

//==============================================================================
/** A small question over a dimmed editor: a name to type (Save As, Rename), a yes/no question
    (Delete, Replace) or a message. Return confirms, Escape or a click outside the card cancels.
    The editor keeps one, hidden, and shows it with one of the ask...() calls. */
class PromptPanel final : public juce::Component
{
public:
    PromptPanel();
    ~PromptPanel() override;

    /** Asks for a line of text. `onConfirm` gets what was typed, trimmed; it is not called for
        an empty text. */
    void askForText (const juce::String& title, const juce::String& message, const juce::String& initialText,
                     const juce::String& confirmText, std::function<void (const juce::String&)> onConfirm);

    /** Asks a yes/no question. */
    void askToConfirm (const juce::String& title, const juce::String& message, const juce::String& confirmText,
                       std::function<void()> onConfirm);

    /** Shows a message with a single OK. */
    void showMessage (const juce::String& title, const juce::String& message);

    /** Called after the panel has hidden itself (to hand the keyboard focus back). */
    std::function<void()> onClose;

    /** True when the last close came from the keyboard (Return, Escape, or a key pressed from
        the keyboard; also an accessibility press), false for the mouse (a click on a key or
        outside the card). Only a keyboard close hands the focus back to the preset display. */
    bool wasClosedByKeyboard() const noexcept   { return closedByKeyboard; }

    /** The OK (or Save, Delete...) key and the Cancel key (tests). */
    juce::Button& getConfirmButton() noexcept   { return confirmButton; }
    juce::Button& getCancelButton() noexcept    { return cancelButton; }

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    juce::Rectangle<int> cardArea() const;
    void open (const juce::String& title, const juce::String& message, const juce::String& confirmText, bool withText, bool withCancel);
    void confirm (bool byKeyboard);
    void close (bool byKeyboard);

    juce::String title, message;
    juce::TextEditor field;
    FlatButton confirmButton { "OK", "OK\tConfirm" };
    FlatButton cancelButton { "Cancel", "Cancel\tClose without changing anything" };
    std::function<void (const juce::String&)> textCallback;
    std::function<void()> plainCallback;
    bool hasText = false;
    bool closedByKeyboard = false;
    juce::Font titleFont, messageFont;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PromptPanel)
};

} // namespace ui
