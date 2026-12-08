#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "Controls.h"

namespace ui
{

/** The LufsMaxx mark: a ceiling line over four bars, in a rounded square. */
void drawLogoMark (juce::Graphics&, juce::Rectangle<float> area);

//==============================================================================
/** Product name, version and company, over a dimmed editor. Closes on Escape, on its Close
    button, or on a click outside the card. Below the text is an area for content supplied by
    others (the licence status): see setExtra(). In an editor less than 368 units high (the
    compact view) the card is wide and low, with that area beside the product details. */
class AboutPanel final : public juce::Component
{
public:
    AboutPanel();
    ~AboutPanel() override;

    /** Content for the area under the product details: 392 x 96 editor units, in both the tall and
        the wide card. Replaces what was there before; nullptr leaves the area empty. */
    void setExtra (std::unique_ptr<juce::Component> component);

    /** Removes the extra content and hands it back (the editor moves it to a new Content when the
        view changes). */
    std::unique_ptr<juce::Component> takeExtra();

    /** Called when the panel wants to be closed. */
    std::function<void()> onClose;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;
    void visibilityChanged() override;

private:
    juce::Rectangle<int> cardArea() const;
    void paintDetails (juce::Graphics&, juce::Rectangle<float> column);
    void close();

    /** True in the compact editor (256 high): the card is wide and low. */
    bool isWide() const noexcept   { return getHeight() < 368; }

    FlatButton closeButton { "Close", "Close\tClose the About panel" };
    std::unique_ptr<juce::Component> extra;
    juce::Font nameFont, lineFont, companyFont, smallFont;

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

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    juce::Rectangle<int> cardArea() const;
    void open (const juce::String& title, const juce::String& message, const juce::String& confirmText, bool withText, bool withCancel);
    void confirm();
    void close();

    juce::String title, message;
    juce::TextEditor field;
    FlatButton confirmButton { "OK", "OK\tConfirm" };
    FlatButton cancelButton { "Cancel", "Cancel\tClose without changing anything" };
    std::function<void (const juce::String&)> textCallback;
    std::function<void()> plainCallback;
    bool hasText = false;
    juce::Font titleFont, messageFont;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PromptPanel)
};

} // namespace ui
