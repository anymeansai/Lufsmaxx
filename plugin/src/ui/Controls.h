#pragma once

#include <optional>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "Style.h"

/** The editor's controls, drawn in the Ember look (Ember.h). Every control of a parameter is
    attached to the AudioProcessorValueTreeState, so host automation, gestures and undo work, and
    every one has an accessible title (the parameter name). Hover help comes from setTooltip().

    Mouse, the same everywhere:
    - drag to adjust; Shift (or Cmd/Ctrl) while dragging or scrolling for fine steps
    - double-click resets to the default; Alt-click does the same
    - double-click the value text to type a value
    - mouse wheel adjusts
*/
namespace ui
{

/** A knob or the vertical fader for one float parameter, with its caption and its value as text
    (double-click the text to type a value). */
class ParamSlider final : public juce::Slider
{
public:
    enum class Kind
    {
        hero,      ///< the large knurled knob (Gain): caption and a large value under it
        mid,       ///< medium knob: caption, then the value
        small,     ///< small knob: caption, then the value
        inlined,   ///< small knob with caption and value on one line, placed for the longest value
        fader,     ///< vertical fader: caption and value under the track

        // The compact kinds centre caption and value on the value shown (see resized()).
        compactHero,   ///< compact view: the knurled Gain knob, caption and value on one line under it
        compactMid,    ///< compact view: Response, caption and value on one line
        compactSmall,  ///< compact view: small knob, caption and value on one line
        faderCompact   ///< compact view: the shorter Output fader
    };

    ParamSlider (juce::AudioProcessorValueTreeState& state, const char* parameterId, Kind kind,
                 const juce::String& caption);
    ~ParamSlider() override;

    juce::RangedAudioParameter& getParameter() const noexcept   { return parameter; }

    /** Knobs: sets the bounds so that the knob's centre is at (x, y) in the parent. */
    void setKnobCentre (int x, int y);

    /** Faders: where the top and the bottom of the range are, in this component's coordinates.
        Call after setBounds(). The track is drawn longer at each end (8 units; 6 in the compact
        fader). A drag over the travel's length sweeps the whole range, so the cap follows the
        pointer. */
    void setFaderTravel (int top, int bottom);

    /** Shown at reduced strength while the module it belongs to is switched off. It stays usable. */
    void setDimmed (bool shouldBeDimmed);

    /** Sets the value as one complete user gesture, as if it had been dragged there. */
    void setValueFromUser (double newValue);

    /** The value as the editor prints it: "+6.40 dB", with a real minus sign. */
    juce::String getDisplayText();

    /** Where the mouse moves the value; used by the LookAndFeel. */
    juce::Slider::SliderLayout getLayout() const;

    void paint (juce::Graphics&) override;
    void resized() override;
    void valueChanged() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseEnter (const juce::MouseEvent&) override   { repaint(); }
    void mouseExit (const juce::MouseEvent&) override    { repaint(); }
    void startedDragging() override;
    void stoppedDragging() override;

private:
    class ValueField;
    struct Knob;
    struct Fader;

    const Knob& knob() const noexcept;
    const Fader& fader() const noexcept;
    bool isFader() const noexcept   { return kind == Kind::fader || kind == Kind::faderCompact; }
    juce::Point<float> knobCentre() const noexcept;
    juce::Rectangle<int> fieldArea() const;

    juce::RangedAudioParameter& parameter;
    const Kind kind;
    const juce::String caption;
    juce::Font captionFont, valueFont;
    std::unique_ptr<ValueField> field;
    juce::AudioProcessorValueTreeState::SliderAttachment attachment;

    juce::Point<float> lastMousePosition, virtualMousePosition;
    float captionX = 0.0f, valueX = 0.0f;   // inlined: where caption and value start
    float inlineValueWidth = 0.0f;          // inlined: the value width the pair is centred with
    int faderTop = 0, faderBottom = 1;
    bool dimmed = false;
    bool gestureOpen = false;   // between startedDragging() and stoppedDragging()

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ParamSlider)
};

//==============================================================================
/** A button that shows a keyboard focus ring (1 unit, Style::accent, as FlatButton's) only while
    it has the focus from the keyboard: Tab, or showFocusRing() after the editor hands the focus
    back for a keyboard action. A mouse click that gives it the focus shows no ring, and then
    Return is not its own: it goes to the host (go to start, play), so a key the user clicked
    earlier is never pressed again by a Return meant for the host. Tab still moves on from it. */
class FocusRingButton : public juce::Button
{
public:
    explicit FocusRingButton (const juce::String& name) : juce::Button (name) {}

    /** Return presses the key only while its ring shows (juce::Button's rule otherwise). */
    bool keyPressed (const juce::KeyPress&) override;

    /** Shows the ring while this button keeps the focus (call after grabKeyboardFocus() for a
        keyboard action). Does nothing without the focus. */
    void showFocusRing();

    /** True while the ring shows. */
    bool isFocusRingShown() const noexcept   { return ringShown && hasKeyboardFocus (false); }

    /** True when the last focus came from Tab or showFocusRing(), not a click (until it goes). */
    bool wasFocusedByKeyboard() const noexcept   { return ringShown; }

    /** @internal */
    void focusGained (FocusChangeType) override;
    /** @internal */
    void focusLost (FocusChangeType) override;

protected:
    /** Draws the ring round `shape` (the key's outline, corner `radius`) while it shows. */
    void paintFocusRing (juce::Graphics&, juce::Rectangle<float> shape, float radius) const;

private:
    bool ringShown = false;
    bool ringAfterWindowFocus = false;   // the window lost the focus while the ring showed: it comes back with it
};

//==============================================================================
/** Base of everything drawn as a raised key: the component is ember::keyMargin larger than the
    key on every side, to hold the key's shadow. Place it with setKeyBounds(). Tab to it, and
    it shows the focus ring round the key. */
class KeyButton : public FocusRingButton
{
public:
    explicit KeyButton (const juce::String& name);

    /** Where the key itself goes, in the parent. */
    void setKeyBounds (juce::Rectangle<int> keyBounds);
    void setKeyBounds (int x, int y, int width, int height)    { setKeyBounds ({ x, y, width, height }); }

    bool hitTest (int x, int y) override;

    /** Prints an IconKey's icon or a TextKey's name in `colour` instead of the key text tone,
        and in ember::col::hot under the mouse (the update notice's Download, in the lamp's
        light, so it never reads as one of the preset keys beside it). */
    void setInkColour (juce::Colour colour);
    std::optional<juce::Colour> getInkColour() const noexcept   { return ink; }

protected:
    juce::Rectangle<float> keyArea() const noexcept;
    ember::KeyState keyState (bool isHighlighted, bool isDown) const noexcept;
    juce::Colour inkColour (ember::KeyState) const noexcept;   // the set ink colour, or the key text tone

private:
    std::optional<juce::Colour> ink;
};

/** An on/off switch for a bool parameter. */
class ParamToggle final : public KeyButton
{
public:
    enum class Kind
    {
        key,          ///< a key with a lamp and its name
        keyCompact,   ///< compact view: the same, with the lamp closer to the name (the keys are narrower)
        plain,        ///< a key with only its name
        bypass,       ///< the header's Bypass key: a pill with a power symbol, lit in the alert colour
        power         ///< a module's on/off switch: a small slide switch
    };

    /** `textSizeIn` and `tracking`: the size and letter spacing of the name (the compact view
        prints smaller keys). */
    ParamToggle (juce::AudioProcessorValueTreeState& state, const char* parameterId, Kind kind,
                 const juce::String& caption = {}, float textSizeIn = 8.5f, float tracking = 0.14f);

    juce::RangedAudioParameter& getParameter() const noexcept   { return parameter; }

    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    juce::RangedAudioParameter& parameter;
    const Kind kind;
    const float textSize;
    juce::Font font;
    juce::AudioProcessorValueTreeState::ButtonAttachment attachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ParamToggle)
};

/** A square key with an icon (previous / next preset, save, about). */
class IconKey final : public KeyButton
{
public:
    IconKey (ember::Icon icon, const juce::String& name);

    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    const ember::Icon icon;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (IconKey)
};

/** A raised key with a name, not attached to a parameter (the update notice's Download in the
    full view). Place it with setKeyBounds(). `textSize` and `tracking` as ParamToggle (the
    compact view prints smaller keys). Not a toggle: set onClick. */
class TextKey final : public KeyButton
{
public:
    TextKey (const juce::String& name, float textSize = 8.5f, float tracking = 0.14f);

    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    const float textSize;
    juce::Font font;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TextKey)
};

/** A key with text, for dialogs (Close, Save, Cancel). `statusText` is "name<TAB>what it does";
    the part after the tab becomes the tooltip and the accessible description. Unlike the keys
    above it is placed with plain setBounds() and fills its bounds. With keyboard focus it shows
    a ring round the key (Tab moves through a panel's buttons); a click does not take the focus. */
class FlatButton final : public juce::Button
{
public:
    FlatButton (const juce::String& text, const juce::String& statusText);

    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

    /** True when the last click came from the mouse; false for Return (or Space) on the focused
        key and for an accessibility press. A panel closed with the mouse gives the keyboard focus
        back to no key. */
    bool wasLastClickByMouse() const noexcept   { return lastClickByMouse; }

    /** @internal */
    using juce::Button::clicked;
    /** @internal */
    void clicked (const juce::ModifierKeys&) override;

private:
    juce::Font font;
    bool lastClickByMouse = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FlatButton)
};

/** A flat icon with no key body (the update notice's dismiss x): ink in the captions' tone,
    brighter on hover, lit while pressed. Placed with plain setBounds(); its whole box takes the
    click. Not a toggle: set onClick. A click does not take the keyboard focus (Tab does). */
class GlyphButton final : public juce::Button
{
public:
    GlyphButton (ember::Icon icon, const juce::String& name);

    /** The icon's square, in units (the cross inside it is 11/24 of this wide). Default 14. */
    void setGlyphSize (float size);
    float getGlyphSize() const noexcept   { return glyphSize; }

    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    const ember::Icon icon;
    float glyphSize = 14.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlyphButton)
};

/** A setting that is on or off: its name and a slide switch right of it, 26 units high (the
    About and settings panel's "Check for updates"). The whole component takes the click and
    flips the state; set onClick to hear it. Size it with getIdealWidth() x 26: the width holds
    the name, the switch and the ON thumb's glow. The name starts textInset units in, so the
    keyboard focus ring (round the name and the switch) clears its first letter. A click does not
    take the keyboard focus (Tab does), so the ring shows only for keyboard use. */
class LabelledSwitch final : public juce::Button
{
public:
    explicit LabelledSwitch (const juce::String& label);

    static constexpr int textInset = 4;

    int getIdealWidth() const noexcept                     { return switchX + 26 + ember::keyMargin; }
    juce::Rectangle<int> getLabelBox() const noexcept      { return { 0, 0, textInset + labelWidth, 26 }; }
    juce::Rectangle<float> getTrack() const noexcept       { return { (float) switchX, 6.0f, 26.0f, 14.0f }; }
    const juce::Font& getLabelFont() const noexcept        { return font; }

    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

    /** Space flips the switch, as Return does: once per press. A held key repeats its key
        presses; those flip nothing until the key is up again (keyStateChanged) or the switch
        loses the focus. */
    bool keyPressed (const juce::KeyPress&) override;
    bool keyStateChanged (bool keyWentDown) override;
    void focusLost (FocusChangeType) override;

    /** A toggle button for screen readers, checked while on (juce::Button reports a plain button). */
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    juce::Font font;
    int labelWidth = 0, switchX = 0;   // from the font, in the constructor
    int heldKey = 0;                   // the key (Space or Return) whose press flipped the switch, while it is down

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LabelledSwitch)
};

//==============================================================================
/** A flat key on a screen (Auto Reset, Reset, Peak Labels). Not attached to a parameter: set
    onClick, and setClickingTogglesState() for the ones that stay lit. Tab to it, and it shows the
    focus ring just inside its outline (it has no margin for one outside). */
class SoftKey final : public FocusRingButton
{
public:
    enum class Mark { none, dot, reset, expand };

    /** `showText` false: only the mark is drawn; `text` stays the title (accessibility, hover help). */
    SoftKey (const juce::String& text, Mark mark, float textSizeIn = 8.0f, bool showText = true);

    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    const Mark mark;
    const float textSize;
    juce::Font font;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SoftKey)
};

//==============================================================================
/** A row of segments in a recessed well for a choice parameter: one segment per choice. */
class ChoiceSelector final : public juce::Component,
                             public juce::SettableTooltipClient
{
public:
    /** `segmentWidths`: the width of each segment in units, or empty for equal widths (the last
        segment takes what is left). `textSize`: the size of the option names. */
    ChoiceSelector (juce::AudioProcessorValueTreeState& state, const char* parameterId,
                    juce::Array<int> segmentWidths = {}, float textSize = 8.5f);
    ~ChoiceSelector() override;

    /** Hover help for one option. */
    void setSegmentTooltip (int index, const juce::String& tooltip);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class Segment;

    void parameterChanged (float newValue);

    /** 1 for wells 20 units high or more (the full view); less for the compact view's shorter wells. */
    float cornerScale() const noexcept   { return juce::jmin (1.0f, (float) (getHeight() - 1) / 20.0f); }

    juce::RangedAudioParameter& parameter;
    juce::Array<int> widths;
    juce::OwnedArray<Segment> segments;
    juce::ParameterAttachment attachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChoiceSelector)
};

//==============================================================================
/** A caption, a slim bar and a number: how much a module is doing right now. */
class ActivityMeter final : public juce::Component,
                            public juce::SettableTooltipClient
{
public:
    /** `rangeDb`: the reading that fills the bar. `showPlus`: print "+2.4 dB" for a boost.
        `captionSizeIn`: the caption size; the value is one unit larger and the gaps as wide. */
    ActivityMeter (const juce::String& caption, float rangeDb, bool showPlus, int barWidth,
                   float captionSizeIn = 8.0f);

    /** `valueDb` >= 0, or negative when there was no audio. Repaints only when the reading changes. */
    void update (float valueDb, float secondsElapsed);

    void paint (juce::Graphics&) override;

private:
    const juce::String caption;
    const float rangeDb;
    const bool showPlus;
    const int barWidth;
    const float captionSize;
    float shown = 0.0f;
    juce::String text;
    juce::Font captionFont, valueFont;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ActivityMeter)
};

//==============================================================================
/** The preset display in the header: category, name, a mark while the preset is modified, and a
    chevron. A click opens the preset menu (onClick). The compact one is smaller and leaves the
    category out. Tab to it, and it shows the focus ring round the window. */
class PresetDisplay final : public FocusRingButton
{
public:
    explicit PresetDisplay (bool compactIn = false);

    void setPreset (const juce::String& category, const juce::String& name, bool modified);

    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    const bool compact;
    juce::String category, name;
    bool modified = false;
    juce::Font categoryFont, nameFont;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PresetDisplay)
};

//==============================================================================
/** The editor's LookAndFeel: the embedded fonts for labels and text editors, the corner resizer,
    the slider layout of ParamSlider, and the Ember drawing of pop-up menus and tooltips. */
class LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    LookAndFeel();

    juce::Slider::SliderLayout getSliderLayout (juce::Slider&) override;
    juce::Font getLabelFont (juce::Label&) override;
    void drawCornerResizer (juce::Graphics&, int w, int h, bool isMouseOver, bool isMouseDragging) override;
    void fillTextEditorBackground (juce::Graphics&, int width, int height, juce::TextEditor&) override;
    void drawTextEditorOutline (juce::Graphics&, int width, int height, juce::TextEditor&) override;

    juce::Font getPopupMenuFont() override;
    int getPopupMenuBorderSize() override;
    void drawPopupMenuBackground (juce::Graphics&, int width, int height) override;
    void getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int standardMenuItemHeight,
                                    int& idealWidth, int& idealHeight) override;
    void drawPopupMenuItem (juce::Graphics&, const juce::Rectangle<int>& area, bool isSeparator, bool isActive,
                            bool isHighlighted, bool isTicked, bool hasSubMenu, const juce::String& text,
                            const juce::String& shortcutKeyText, const juce::Drawable* icon,
                            const juce::Colour* textColour) override;
    void drawPopupMenuSectionHeader (juce::Graphics&, const juce::Rectangle<int>& area,
                                     const juce::String& sectionName) override;

    juce::Rectangle<int> getTooltipBounds (const juce::String& tipText, juce::Point<int> screenPos,
                                           juce::Rectangle<int> parentArea) override;
    void drawTooltip (juce::Graphics&, const juce::String& text, int width, int height) override;

private:
    juce::Font menuFont, headerFont;
};

} // namespace ui
