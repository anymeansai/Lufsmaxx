#include "Controls.h"

#include <cmath>

namespace ui
{

using ember::Align;
using ember::Weight;
namespace col = ember::col;

namespace
{
    bool isFineAdjust (const juce::ModifierKeys& mods) noexcept
    {
        return mods.isShiftDown() || mods.isCommandDown() || mods.isCtrlDown();
    }

    juce::String parameterName (const juce::RangedAudioParameter& p)    { return p.getName (64); }

    /** Width of `text` as it looks: without the letter space after the last letter. */
    float visibleWidth (const juce::Font& font, const juce::String& text)
    {
        return ember::textWidth (font, text) - font.getExtraKerningFactor() * font.getHeight();
    }

    /** The baseline that puts capital letters of `size` in the vertical middle of `area`. */
    float capsBaseline (juce::Rectangle<float> area, float size) noexcept
    {
        return area.getCentreY() + size * 0.35f;
    }

    /** `text`, shortened with an ellipsis until it is no wider than `maxWidth`. */
    juce::String fitted (const juce::Font& font, const juce::String& text, float maxWidth)
    {
        if (ember::textWidth (font, text) <= maxWidth)
            return text;

        static const juce::String ellipsis (juce::CharPointer_UTF8 ("\xe2\x80\xa6"));

        for (auto length = text.length() - 1; length > 0; --length)
        {
            const auto shorter = text.substring (0, length).trimEnd() + ellipsis;

            if (ember::textWidth (font, shorter) <= maxWidth)
                return shorter;
        }

        return {};
    }

    juce::TextLayout tooltipLayout (const juce::String& tip, float maxWidth)
    {
        const auto title = tip.upToFirstOccurrenceOf ("\n", false, false);
        const auto body = tip.fromFirstOccurrenceOf ("\n", false, false);

        juce::AttributedString string;
        string.setJustification (juce::Justification::topLeft);
        string.setLineSpacing (2.0f);
        string.append (body.isNotEmpty() ? title + "\n" : title, ember::label (11.0f, Weight::semibold), col::ink);

        if (body.isNotEmpty())
            string.append (body, ember::label (10.5f, Weight::regular), juce::Colour (0xffb4bac8));

        juce::TextLayout layout;
        layout.createLayout (string, maxWidth);
        return layout;
    }

    constexpr float tooltipWidth = 244.0f;
    constexpr int tooltipPadX = 11, tooltipPadY = 9;
}

//==============================================================================
struct ParamSlider::Knob
{
    int size;             // the square the LED ring fits in
    int segments;
    float ringWidth;
    bool knurled;
    int width;            // of the component
    int below;            // how far the component reaches below the knob's centre
    float captionSize, captionTracking, captionBase;   // baselines are below the knob's centre
    float valueSize, valueBase;
    int fieldWidth;
    int dragDistance;     // mouse travel for the whole range
    bool inlined;         // caption and value side by side on one line, inlineGap apart
    float inlineGap;
};

const ParamSlider::Knob& ParamSlider::knob() const noexcept
{
    static constexpr Knob hero         { 180, 41, 4.14f, true,  200, 142, 12.0f, 0.208f, 112.0f, 17.0f, 134.0f, 130, 320, false, 0.0f };
    static constexpr Knob mid          { 88,  25, 2.64f, false, 100, 84,  8.5f,  0.18f,  60.0f,  11.5f, 75.0f,  76,  240, false, 0.0f };
    static constexpr Knob small        { 68,  17, 2.38f, false, 80,  74,  8.5f,  0.18f,  51.0f,  11.0f, 66.0f,  76,  220, false, 0.0f };
    static constexpr Knob inlined      { 68,  17, 2.38f, false, 132, 58,  8.5f,  0.18f,  52.0f,  11.0f, 52.0f,  64,  220, true,  8.0f };
    static constexpr Knob compactHero  { 56,  17, 2.4f,  true,  120, 42,  8.0f,  0.18f,  36.0f,  9.0f,  36.0f,  64,  320, true,  6.0f };
    static constexpr Knob compactMid   { 38,  13, 2.0f,  false, 100, 42,  7.5f,  0.18f,  36.0f,  8.5f,  36.0f,  56,  240, true,  6.0f };
    static constexpr Knob compactSmall { 30,  11, 1.8f,  false, 88,  28,  7.5f,  0.18f,  23.0f,  8.0f,  23.0f,  48,  220, true,  6.0f };
    static constexpr Knob compactFaderText { 30, 11, 1.8f, false, 48, 0, 7.0f, 0.18f, 0.0f, 8.5f, 0.0f, 48, 220, false, 0.0f };  // faders read only the fonts

    switch (kind)
    {
        case Kind::hero:          return hero;
        case Kind::mid:           return mid;
        case Kind::inlined:       return inlined;
        case Kind::compactHero:   return compactHero;
        case Kind::compactMid:    return compactMid;
        case Kind::compactSmall:  return compactSmall;
        case Kind::faderCompact:  return compactFaderText;
        case Kind::small:
        case Kind::fader:         break;
    }

    return small;
}

//==============================================================================
/** Where a fader's parts go, in units. */
struct ParamSlider::Fader
{
    float capWidth, capHeight;
    float trackWidth, overhang;     // the track reaches `overhang` past each end of the travel
    float tickX, tickLength;        // the five ticks start tickX right of the centre
    float captionBase, valueBase;   // baselines, below the bottom of the travel
};

const ParamSlider::Fader& ParamSlider::fader() const noexcept
{
    static constexpr Fader full    { 36.0f, 16.0f, 4.0f, 8.0f, 22.0f, 6.0f, 22.0f, 40.0f };
    static constexpr Fader compact { 26.0f, 12.0f, 3.0f, 6.0f, 15.0f, 4.0f, 14.0f, 26.0f };

    return kind == Kind::faderCompact ? compact : full;
}

//==============================================================================
/** The value text of a ParamSlider. It never takes mouse clicks itself (dragging on it moves
    the control); the slider opens it for typing on a double-click. */
class ParamSlider::ValueField final : public juce::Label
{
public:
    explicit ValueField (ParamSlider& s) : owner (s)
    {
        setEditable (false, false, false);
        setInterceptsMouseClicks (false, false);
        setJustificationType (juce::Justification::centred);
        setBorderSize ({});
        setMinimumHorizontalScale (0.85f);
        setColour (textColourId, col::ink);
        setAccessible (false);   // the slider itself reports the value
    }

    void editorShown (juce::TextEditor* textEditor) override
    {
        setInterceptsMouseClicks (true, true);
        textEditor->setJustification (juce::Justification::centred);
        textEditor->setInputRestrictions (12, "0123456789.,+-");
        textEditor->setIndents (2, 0);
        textEditor->setText (owner.getTextFromValue (owner.getValue()).upToFirstOccurrenceOf (" ", false, false), false);
        textEditor->selectAll();
    }

    void editorAboutToBeHidden (juce::TextEditor*) override
    {
        setInterceptsMouseClicks (false, false);
    }

    void textWasEdited() override
    {
        const auto typed = getText();

        if (typed.containsAnyOf ("0123456789"))
            owner.setValueFromUser (owner.getValueFromText (typed));

        refresh();
    }

    void refresh()
    {
        setText (owner.getDisplayText(), juce::dontSendNotification);
    }

private:
    ParamSlider& owner;
};

//==============================================================================
ParamSlider::ParamSlider (juce::AudioProcessorValueTreeState& state, const char* parameterId, Kind k,
                          const juce::String& captionText)
    : parameter (*state.getParameter (parameterId)),
      kind (k),
      caption (captionText.toUpperCase()),
      captionFont (ember::label (knob().captionSize, Weight::semibold, knob().captionTracking)),
      valueFont (ember::mono (knob().valueSize)),
      field (std::make_unique<ValueField> (*this)),
      attachment (state, parameterId, *this)
{
    setTitle (parameterName (parameter));

    const auto unit = parameter.getLabel();
    setTextValueSuffix (unit.isEmpty() ? juce::String() : " " + unit);
    setTextBoxStyle (NoTextBox, true, 0, 0);

    // Plain absolute dragging; the modifier keys mean "fine" here, never "velocity mode".
    setVelocityModeParameters (1.0, 1, 0.0, false);
    setSliderSnapsToMousePosition (false);
    setScrollWheelEnabled (true);

    if (isFader())
    {
        setSliderStyle (LinearVertical);
    }
    else
    {
        setSliderStyle (RotaryHorizontalVerticalDrag);
        setRotaryParameters (ember::knobStart, ember::knobEnd, true);
        setMouseDragSensitivity (knob().dragDistance);
    }

    field->setFont (valueFont);

    if (knob().inlined)
        field->setJustificationType (juce::Justification::centredLeft);

    addAndMakeVisible (*field);
    field->refresh();
}

ParamSlider::~ParamSlider()
{
    // Deleted in the middle of a drag (the editor changed views): close the gesture the
    // attachment began, so the host does not wait for its end.
    if (gestureOpen)
        parameter.endChangeGesture();
}

void ParamSlider::startedDragging()   { gestureOpen = true; }
void ParamSlider::stoppedDragging()   { gestureOpen = false; }

void ParamSlider::setKnobCentre (int x, int y)
{
    jassert (! isFader());
    const auto& k = knob();
    setBounds (x - k.width / 2, y - k.size / 2, k.width, k.size / 2 + k.below);
}

void ParamSlider::setFaderTravel (int top, int bottom)
{
    jassert (isFader() && bottom > top);
    faderTop = top;
    faderBottom = bottom;

    // The whole range over the travel's length: the cap stays under the pointer while dragging,
    // in both views (JUCE's default is 250 units, whatever the length).
    setMouseDragSensitivity (bottom - top);
    resized();
    repaint();
}

void ParamSlider::setDimmed (bool shouldBeDimmed)
{
    if (dimmed != shouldBeDimmed)
    {
        dimmed = shouldBeDimmed;
        setAlpha (dimmed ? 0.42f : 1.0f);
    }
}

void ParamSlider::setValueFromUser (double newValue)
{
    if (onDragStart != nullptr)
        onDragStart();

    parameter.beginChangeGesture();
    setValue (newValue, juce::sendNotificationSync);
    parameter.endChangeGesture();

    if (onDragEnd != nullptr)
        onDragEnd();
}

juce::String ParamSlider::getDisplayText()
{
    auto text = getTextFromValue (getValue());

    // Levels show their sign, so a boost reads as one at a glance.
    if (parameter.getLabel() == "dB" && text.getDoubleValue() > 0.0)
        text = "+" + text;

    return ember::withMinus (text);
}

//==============================================================================
juce::Point<float> ParamSlider::knobCentre() const noexcept
{
    return { (float) getWidth() * 0.5f, (float) knob().size * 0.5f };
}

juce::Rectangle<int> ParamSlider::fieldArea() const
{
    const auto& k = knob();
    const auto fontHeight = valueFont.getHeight();
    const auto height = (int) std::ceil (fontHeight) + 4;

    // A Label centres its text vertically; this puts the baseline where the design has it.
    auto topFor = [&] (float baseline)
    {
        return juce::roundToInt (baseline - valueFont.getAscent() - ((float) height - fontHeight) * 0.5f);
    };

    if (isFader())
        return { 0, topFor ((float) faderBottom + fader().valueBase), getWidth(), height };

    const auto centre = knobCentre();

    if (k.inlined)
        return { juce::roundToInt (valueX), topFor (centre.y + k.valueBase), getWidth() - juce::roundToInt (valueX), height };

    return juce::Rectangle<int> (k.fieldWidth, height).withPosition (juce::roundToInt (centre.x) - k.fieldWidth / 2,
                                                                     topFor (centre.y + k.valueBase));
}

juce::Slider::SliderLayout ParamSlider::getLayout() const
{
    SliderLayout layout;

    if (isFader())
    {
        const auto capWidth = fader().capWidth;
        layout.sliderBounds = { getWidth() / 2 - (int) (capWidth / 2), faderTop, (int) capWidth, faderBottom - faderTop };
    }
    else
        layout.sliderBounds = juce::Rectangle<int> (knob().size, knob().size).withCentre (knobCentre().toInt());

    return layout;
}

void ParamSlider::resized()
{
    if (knob().inlined)
    {
        // Caption and value side by side, centred as a pair under the knob. The full view's
        // inlined knob takes the value's width from the longest text it can show, so the pair
        // never shifts. The compact knobs are narrow and sit in pairs: they centre on the value
        // shown, so a short value such as "0 %" does not pull the pair off the knob. The pair then
        // moves only when the text's width changes (the digit count: DM Mono's digits are all
        // one width), which valueChanged() watches for.
        const auto longest = juce::jmax (ember::textWidth (valueFont, ember::withMinus (getTextFromValue (getMaximum()))),
                                         ember::textWidth (valueFont, ember::withMinus (getTextFromValue (getMinimum()))));
        inlineValueWidth = kind == Kind::inlined ? longest : ember::textWidth (valueFont, getDisplayText());

        const auto captionWidth = visibleWidth (captionFont, caption);
        const auto gap = knob().inlineGap;
        const auto total = captionWidth + gap + inlineValueWidth;

        captionX = knobCentre().x - total * 0.5f;
        valueX = captionX + captionWidth + gap;
    }

    juce::Slider::resized();
    field->setBounds (fieldArea());
}

void ParamSlider::valueChanged()
{
    field->refresh();

    // Compact knobs centre the pair on the value shown: lay it out again when its width changed.
    if (knob().inlined && kind != Kind::inlined
        && ! juce::approximatelyEqual (ember::textWidth (valueFont, getDisplayText()), inlineValueWidth))
    {
        resized();
        repaint();
    }
}

//==============================================================================
void ParamSlider::mouseDown (const juce::MouseEvent& e)
{
    lastMousePosition = virtualMousePosition = e.position;
    juce::Slider::mouseDown (e);
}

void ParamSlider::mouseDrag (const juce::MouseEvent& e)
{
    // A slider the editor took out of the window in the middle of a drag (a view change) still
    // gets the drag's events, with positions converted as if it were a window of its own: they
    // would throw the value to one end. It ignores them; its destructor closes the gesture.
    if (! isShowing())
        return;

    // Fine adjustment: the slider is handed a mouse position that moves a tenth as far as the
    // real one, so switching the modifier in the middle of a drag never makes the value jump.
    const auto delta = e.position - lastMousePosition;
    lastMousePosition = e.position;
    virtualMousePosition += delta * (isFineAdjust (e.mods) ? 0.1f : 1.0f);

    juce::Slider::mouseDrag (e.withNewPosition (virtualMousePosition));
}

void ParamSlider::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (isEnabled() && field->getBounds().toFloat().expanded (2.0f).contains (e.position))
    {
        field->showEditor();
        return;
    }

    juce::Slider::mouseDoubleClick (e);   // back to the default (set up by the attachment)
}

void ParamSlider::mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    auto scaled = wheel;

    if (isFineAdjust (e.mods))
    {
        scaled.deltaX *= 0.1f;
        scaled.deltaY *= 0.1f;
    }

    juce::Slider::mouseWheelMove (e, scaled);
}

//==============================================================================
void ParamSlider::paint (juce::Graphics& g)
{
    const auto hot = isMouseOverOrDragging() && isEnabled();
    const auto proportion = (float) valueToProportionOfLength (getValue());

    if (isFader())
    {
        const auto& f = fader();
        const auto centreX = (float) getWidth() * 0.5f;
        const auto travel = (float) (faderBottom - faderTop);

        ember::faderTrack (g, { centreX - f.trackWidth * 0.5f, (float) faderTop - f.overhang, f.trackWidth, travel + 2.0f * f.overhang });

        g.setColour (col::tick);

        for (int i = 0; i < 5; ++i)
            g.fillRect (centreX + f.tickX, (float) faderTop + travel * (float) i * 0.25f - 0.5f, f.tickLength, 1.0f);

        const auto y = (float) faderTop + (1.0f - proportion) * travel;
        ember::faderCap (g, juce::Rectangle<float> (f.capWidth, f.capHeight).withCentre ({ centreX, y }), hot);

        g.setColour (col::inkSoft);
        ember::text (g, captionFont, caption, centreX, (float) faderBottom + f.captionBase, Align::centre);
        return;
    }

    const auto& k = knob();
    const auto centre = knobCentre();

    ember::drawKnobBody (g, centre, k.size, k.knurled);
    ember::ledRing (g, centre, (float) k.size, proportion, k.segments, k.ringWidth, hot);
    ember::knobPointer (g, centre, (float) k.size, proportion, k.knurled);

    g.setColour ((kind == Kind::hero || kind == Kind::compactHero) ? col::ink : col::inkSoft);

    if (k.inlined)
        ember::text (g, captionFont, caption, captionX, centre.y + k.captionBase);
    else
        ember::text (g, captionFont, caption, centre.x, centre.y + k.captionBase, Align::centre);
}

//==============================================================================
void FocusRingButton::showFocusRing()
{
    if (hasKeyboardFocus (false) && ! ringShown)
    {
        ringShown = true;
        repaint();
    }
}

bool FocusRingButton::keyPressed (const juce::KeyPress& key)
{
    // A key that took the focus from a click shows no ring: the user cannot see that Return would
    // press it, and in a host Return is go to start or play. Not consumed, the key goes on to the
    // host (and Tab, which juce::Button never takes, still moves the focus on from here).
    if (! ringShown)
        return false;

    return juce::Button::keyPressed (key);
}

void FocusRingButton::focusGained (FocusChangeType cause)
{
    // Only Tab (and Shift+Tab) shows it: a click on the key, or the editor giving the view key the
    // focus after a view switch by mouse, does not. The window getting the focus back gives it
    // back to the key that had it (focusChangedDirectly): the ring comes back if it showed then.
    ringShown = cause == focusChangedByTabKey || (cause == focusChangedDirectly && ringAfterWindowFocus);
    ringAfterWindowFocus = false;
    juce::Button::focusGained (cause);   // repaints
}

void FocusRingButton::focusLost (FocusChangeType cause)
{
    // Only the window losing the focus (ComponentPeer::handleFocusLoss) reports a mouse click with
    // no component focused; a click on another key has already given that key the focus.
    ringAfterWindowFocus = ringShown && cause == focusChangedByMouseClick
                            && juce::Component::getCurrentlyFocusedComponent() == nullptr;
    ringShown = false;
    juce::Button::focusLost (cause);   // repaints
}

void FocusRingButton::paintFocusRing (juce::Graphics& g, juce::Rectangle<float> shape, float radius) const
{
    if (! isFocusRingShown())
        return;

    // As FlatButton's: one unit wide, just outside the outline, in the switch's focus colour.
    g.setColour (Style::accent);
    g.drawRoundedRectangle (shape.expanded (0.5f), radius + 0.5f, 1.0f);
}

//==============================================================================
KeyButton::KeyButton (const juce::String& name)
    : FocusRingButton (name)
{
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void KeyButton::setKeyBounds (juce::Rectangle<int> keyBounds)
{
    setBounds (keyBounds.expanded (ember::keyMargin));
}

bool KeyButton::hitTest (int x, int y)
{
    return getLocalBounds().reduced (ember::keyMargin).contains (x, y);
}

juce::Rectangle<float> KeyButton::keyArea() const noexcept
{
    return getLocalBounds().reduced (ember::keyMargin).toFloat();
}

ember::KeyState KeyButton::keyState (bool isHighlighted, bool isDown) const noexcept
{
    return { getToggleState(), (isHighlighted || isDown) && isEnabled(), isDown };
}

void KeyButton::setInkColour (juce::Colour colour)
{
    ink = colour;
    repaint();
}

juce::Colour KeyButton::inkColour (ember::KeyState state) const noexcept
{
    if (! ink.has_value())
        return ember::keyTextColour (state);

    return state.hot ? col::hot : *ink;
}

//==============================================================================
ParamToggle::ParamToggle (juce::AudioProcessorValueTreeState& state, const char* parameterId, Kind k,
                          const juce::String& caption, float textSizeIn, float tracking)
    : KeyButton (parameterName (*state.getParameter (parameterId))),
      parameter (*state.getParameter (parameterId)),
      kind (k),
      textSize (textSizeIn),
      font (ember::label (textSizeIn, Weight::semibold, tracking)),
      attachment (state, parameterId, *this)
{
    setButtonText ((caption.isNotEmpty() ? caption : parameterName (parameter)).toUpperCase());
    setTitle (parameterName (parameter));

    // A click (and Return, and an accessibility press) flips the state; the attachment then
    // writes it to the parameter. Only here: an IconKey is also a KeyButton and must not latch.
    setClickingTogglesState (true);
}

void ParamToggle::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto area = keyArea();
    const auto state = keyState (isHighlighted, isDown);

    if (kind == Kind::power)
    {
        ember::powerSwitch (g, area, state.on, state.hot);
        paintFocusRing (g, area, area.getHeight() * 0.5f);
        return;
    }

    const auto bypass = kind == Kind::bypass;
    const auto height = area.getHeight();
    const auto radius = bypass ? height * 0.5f : juce::jmin (6.0f, height * 0.3f);
    ember::key (g, area, state, radius);
    paintFocusRing (g, area, radius);

    // The power symbol grows with the text; 11 units at the full view's 8.5. The lamp is 5 units
    // across in both views; in the compact view's narrower keys it sits 3.5 from the name, not 7.
    const auto iconSize = textSize + 2.5f;
    const auto textWidth = visibleWidth (font, getButtonText());
    const auto hasLamp = kind == Kind::key || kind == Kind::keyCompact;
    const auto markWidth = hasLamp ? 5.0f : (bypass ? iconSize : 0.0f);
    const auto gap = kind == Kind::keyCompact ? 3.5f : (markWidth > 0.0f ? 7.0f * textSize / 8.5f : 0.0f);
    auto x = area.getCentreX() - (markWidth + gap + textWidth) * 0.5f;
    const auto colour = ember::keyTextColour (state, bypass);

    if (hasLamp)
        ember::lamp (g, { x + 2.5f, area.getCentreY() }, state.on);

    g.setColour (colour);

    if (bypass)
        ember::icon (g, ember::Icon::power, juce::Rectangle<float> (iconSize, iconSize).withCentre ({ x + iconSize * 0.5f, area.getCentreY() }), 2.2f);

    x += markWidth + gap;
    ember::text (g, font, getButtonText(), x, capsBaseline (area, textSize));
}

//==============================================================================
IconKey::IconKey (ember::Icon i, const juce::String& name)
    : KeyButton (name), icon (i)
{
    setTitle (name);
}

void IconKey::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto area = keyArea();
    const auto state = keyState (isHighlighted, isDown);

    ember::key (g, area, state);
    paintFocusRing (g, area, 6.0f);
    g.setColour (inkColour (state).withMultipliedAlpha (isEnabled() ? 1.0f : 0.4f));

    // The icon follows the key (13 in a 24 key, 11 in a 20 key); the line weight does not: the
    // same as the full view's 13-unit icons (ember::icon scales its stroke with the size).
    const auto size = std::round (area.getHeight() * 0.54f);
    ember::icon (g, icon, juce::Rectangle<float> (size, size).withCentre (area.getCentre()), 1.8f * 13.0f / size);
}

//==============================================================================
TextKey::TextKey (const juce::String& name, float textSizeIn, float tracking)
    : KeyButton (name), textSize (textSizeIn), font (ember::label (textSizeIn, Weight::semibold, tracking))
{
    setButtonText (name);
    setTitle (name);
}

void TextKey::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto area = keyArea();
    const auto state = keyState (isHighlighted, isDown);

    ember::key (g, area, state, juce::jmin (6.0f, area.getHeight() * 0.3f));
    paintFocusRing (g, area, juce::jmin (6.0f, area.getHeight() * 0.3f));

    const auto caption = getButtonText().toUpperCase();
    const auto width = visibleWidth (font, caption);
    const auto available = area.getWidth() - 8.0f;
    auto fittedFont = font;

    if (width > available && width > 0.0f)
        fittedFont.setHorizontalScale (juce::jmax (0.8f, available / width));

    g.setColour (inkColour (state).withMultipliedAlpha (isEnabled() ? 1.0f : 0.4f));
    ember::text (g, fittedFont, caption, area.getCentreX(), capsBaseline (area, textSize), Align::centre);
}

//==============================================================================
FlatButton::FlatButton (const juce::String& buttonText, const juce::String& statusText)
    : juce::Button (buttonText), font (ember::label (9.0f, Weight::semibold, 0.12f))
{
    setTitle (buttonText);
    setDescription (statusText.fromFirstOccurrenceOf ("\t", false, false));
    setTooltip (getDescription());
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setMouseClickGrabsKeyboardFocus (false);   // the focus ring is for keyboard use (Tab)
}

void FlatButton::clicked (const juce::ModifierKeys& modifiers)
{
    // A mouse click reaches here with the released button in `modifiers` (JUCE passes a mouse-up
    // the buttons as they were); Return, Space and an accessibility press come through
    // triggerClick(), with no mouse button down.
    lastClickByMouse = modifiers.isAnyMouseButtonDown();
    juce::Button::clicked (modifiers);
}

void FlatButton::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto area = getLocalBounds().toFloat().reduced (1.0f);
    const ember::KeyState state { false, (isHighlighted || isDown) && isEnabled(), isDown };

    ember::key (g, area, state);

    const auto caption = getButtonText().toUpperCase();
    const auto width = visibleWidth (font, caption);
    const auto available = area.getWidth() - 10.0f;
    auto fittedFont = font;

    if (width > available && width > 0.0f)
        fittedFont.setHorizontalScale (juce::jmax (0.7f, available / width));

    g.setColour (ember::keyTextColour (state).withMultipliedAlpha (isEnabled() ? 1.0f : 0.4f));
    ember::text (g, fittedFont, caption, area.getCentreX(), capsBaseline (area, 9.0f), Align::centre);

    if (hasKeyboardFocus (false))
    {
        // Round the key, in the switch's focus colour: the key's 6-unit corners, one unit out.
        g.setColour (Style::accent);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 6.5f, 1.0f);
    }
}

//==============================================================================
GlyphButton::GlyphButton (ember::Icon i, const juce::String& name)
    : juce::Button (name), icon (i)
{
    setTitle (name);
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setMouseClickGrabsKeyboardFocus (false);   // the focus ring is for keyboard use (Tab)
}

void GlyphButton::setGlyphSize (float size)
{
    glyphSize = size;
    repaint();
}

void GlyphButton::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto box = getLocalBounds().toFloat();
    const auto active = isEnabled();

    // No key body: it reads as part of the line it ends, not as one of the header's keys.
    g.setColour ((isDown && active ? col::lit : (isHighlighted && active ? col::ink : col::inkSoft))
                     .withMultipliedAlpha (active ? 1.0f : 0.4f));
    ember::icon (g, icon, juce::Rectangle<float> (glyphSize, glyphSize).withCentre (box.getCentre()), 1.3f * 24.0f / glyphSize);

    if (hasKeyboardFocus (false))
    {
        g.setColour (col::glow.withAlpha (0.6f));
        g.drawRoundedRectangle (box.reduced (0.5f), 3.0f, 1.0f);
    }
}

//==============================================================================
LabelledSwitch::LabelledSwitch (const juce::String& label)
    : juce::Button (label), font (Style::regular (12.5f))
{
    setButtonText (label);
    setTitle (label);
    setClickingTogglesState (true);
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setMouseClickGrabsKeyboardFocus (false);   // the focus ring is for keyboard use (Tab)

    // One unit spare, so the last letter is never clipped; the switch 9 units after the name.
    labelWidth = (int) std::ceil (ember::textWidth (font, label)) + 1;
    switchX = textInset + labelWidth + 9;
}

std::unique_ptr<juce::AccessibilityHandler> LabelledSwitch::createAccessibilityHandler()
{
    struct Handler final : juce::AccessibilityHandler
    {
        explicit Handler (LabelledSwitch& s)
            : juce::AccessibilityHandler (s, juce::AccessibilityRole::toggleButton,
                                          juce::AccessibilityActions()
                                              .addAction (juce::AccessibilityActionType::press, [&s] { s.triggerClick(); })
                                              .addAction (juce::AccessibilityActionType::toggle, [&s] { s.triggerClick(); })),
              owner (s)
        {
        }

        juce::AccessibleState getCurrentState() const override
        {
            const auto state = juce::AccessibilityHandler::getCurrentState().withCheckable();
            return owner.getToggleState() ? state.withChecked() : state;
        }

        LabelledSwitch& owner;
    };

    return std::make_unique<Handler> (*this);
}

bool LabelledSwitch::keyPressed (const juce::KeyPress& key)
{
    // Space flips a switch, as on a Mac checkbox: at once, as a click does. Return too, through
    // juce::Button (a moment later). With a modifier, Space is not the switch's.
    const auto space = key.isKeyCode (juce::KeyPress::spaceKey) && ! key.getModifiers().isAnyModifierKeyDown();
    const auto enter = key.isKeyCode (juce::KeyPress::returnKey);   // as juce::Button takes it

    if (! isEnabled() || ! (space || enter))
        return juce::Button::keyPressed (key);

    // Once per press, as a Mac checkbox: JUCE passes a held key's repeats to keyPressed (on
    // Linux and macOS alike), and each would flip the switch again and write the settings file.
    if (heldKey == 0)
    {
        heldKey = key.getKeyCode();

        if (space)
            internalClickCallback (key.getModifiers());
        else
            triggerClick();
    }

    return true;
}

bool LabelledSwitch::keyStateChanged (bool keyWentDown)
{
    if (heldKey != 0 && ! juce::KeyPress::isKeyCurrentlyDown (heldKey))
        heldKey = 0;   // the key is up: the next press flips again

    return juce::Button::keyStateChanged (keyWentDown);
}

void LabelledSwitch::focusLost (FocusChangeType cause)
{
    heldKey = 0;   // its key-up may go elsewhere
    juce::Button::focusLost (cause);
}

void LabelledSwitch::paintButton (juce::Graphics& g, bool isHighlighted, bool /*isDown*/)
{
    const auto active = isEnabled();

    g.setFont (font);
    g.setColour (Style::text.withMultipliedAlpha (active ? 1.0f : 0.4f));
    g.drawText (getButtonText(), getLabelBox().withTrimmedLeft (textInset), juce::Justification::centredLeft, false);

    ember::powerSwitch (g, getTrack(), getToggleState(), isHighlighted && active);

    if (hasKeyboardFocus (false))
    {
        // Round the name and the switch: textInset before the name, 3 units past the track.
        g.setColour (Style::accent);
        g.drawRoundedRectangle (juce::Rectangle<float> (0.0f, 0.0f, getTrack().getRight() + 3.0f, 26.0f).reduced (0.5f),
                                Style::radiusSmall, 1.0f);
    }
}

//==============================================================================
SoftKey::SoftKey (const juce::String& name, Mark m, float textSizeIn, bool showText)
    : FocusRingButton (name), mark (m), textSize (textSizeIn), font (ember::label (textSizeIn, Weight::semibold, 0.14f))
{
    setButtonText (showText ? name.toUpperCase() : juce::String());
    setTitle (name);
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void SoftKey::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto area = getLocalBounds().toFloat();
    const ember::KeyState state { getToggleState(), isHighlighted || isDown, isDown };
    const auto colour = ember::softKeyTextColour (state);

    ember::softKey (g, area, state);

    const auto caption = getButtonText();
    const auto textWidth = caption.isEmpty() ? 0.0f : visibleWidth (font, caption);
    const auto markWidth = mark == Mark::dot ? 4.0f : mark == Mark::reset ? 10.0f : mark == Mark::expand ? 11.0f : 0.0f;
    const auto gap = markWidth > 0.0f && textWidth > 0.0f ? 6.0f : 0.0f;
    auto x = area.getCentreX() - (markWidth + gap + textWidth) * 0.5f;
    const auto markArea = juce::Rectangle<float> (markWidth, markWidth).withCentre ({ x + markWidth * 0.5f, area.getCentreY() });

    g.setColour (colour);

    if (mark == Mark::dot)
        g.fillEllipse (markArea);
    else if (mark == Mark::reset)
        ember::icon (g, ember::Icon::reset, markArea, 2.2f);
    else if (mark == Mark::expand)
        ember::icon (g, ember::Icon::expand, markArea, 2.0f);

    x += markWidth + gap;

    if (state.on)
        ember::glowText (g, font, caption, x, capsBaseline (area, textSize), Align::left, colour, col::glow.withAlpha (0.55f), 4);
    else
        ember::text (g, font, caption, x, capsBaseline (area, textSize));

    // Inside the outline (the key fills its bounds), one unit clear of it, so it never reads as
    // the lit outline of a key that is on: centred 2.5 units in, concentric with the 4-unit corners.
    paintFocusRing (g, area.reduced (3.0f), 1.0f);
}

//==============================================================================
class ChoiceSelector::Segment final : public FocusRingButton
{
public:
    Segment (ChoiceSelector& o, const juce::String& name, int i, float textSizeIn)
        : FocusRingButton (name), owner (o), index (i), text (name.toUpperCase()), textSize (textSizeIn),
          font (ember::label (textSizeIn, Weight::semibold, 0.12f))
    {
        setTitle (name);
        setClickingTogglesState (true);
        setRadioGroupId (1);
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    using juce::Button::clicked;

    void clicked() override
    {
        owner.attachment.setValueAsCompleteGesture ((float) index);
    }

    void paintButton (juce::Graphics& g, bool isHighlighted, bool isDown) override
    {
        const auto area = getLocalBounds().toFloat();
        const auto on = getToggleState();

        if (on)
            ember::wellSegment (g, area, 5.0f * owner.cornerScale());

        g.setColour (on ? col::lit : ((isHighlighted || isDown) ? col::ink : col::inkSoft));
        ember::text (g, font, text, area.getCentreX(), capsBaseline (area, textSize), Align::centre);

        // On the segment's own edge (the well leaves 2 units round it), with its corners.
        const auto radius = 5.0f * owner.cornerScale();
        paintFocusRing (g, area.reduced (1.0f), juce::jmax (0.0f, radius - 1.0f));
    }

private:
    ChoiceSelector& owner;
    const int index;
    const juce::String text;
    const float textSize;
    juce::Font font;
};

ChoiceSelector::ChoiceSelector (juce::AudioProcessorValueTreeState& state, const char* parameterId,
                                juce::Array<int> segmentWidths, float textSize)
    : parameter (*state.getParameter (parameterId)),
      widths (segmentWidths),
      attachment (parameter, [this] (float value) { parameterChanged (value); }, state.undoManager)
{
    setTitle (parameterName (parameter));

    const auto names = parameter.getAllValueStrings();

    for (int i = 0; i < names.size(); ++i)
        addAndMakeVisible (segments.add (new Segment (*this, names[i], i, textSize)));

    attachment.sendInitialUpdate();
}

ChoiceSelector::~ChoiceSelector() = default;

void ChoiceSelector::setSegmentTooltip (int index, const juce::String& tooltip)
{
    if (auto* segment = segments[index])
        segment->setTooltip (tooltip);
}

void ChoiceSelector::parameterChanged (float value)
{
    const auto index = juce::roundToInt (value);

    for (int i = 0; i < segments.size(); ++i)
        segments[i]->setToggleState (i == index, juce::dontSendNotification);
}

void ChoiceSelector::paint (juce::Graphics& g)
{
    // One unit is left free under the well for its lit lower edge.
    ember::well (g, getLocalBounds().toFloat().withTrimmedBottom (1.0f), 7.0f * cornerScale());
}

void ChoiceSelector::resized()
{
    const auto count = segments.size();
    auto area = getLocalBounds().withTrimmedBottom (1).reduced (2);
    const auto gap = 2;
    const auto equal = count > 0 ? (area.getWidth() - gap * (count - 1)) / count : 0;

    for (int i = 0; i < count; ++i)
    {
        const auto width = i == count - 1 ? area.getWidth() : (widths.size() == count ? widths[i] : equal);
        segments[i]->setBounds (area.removeFromLeft (width));
        area.removeFromLeft (gap);
    }
}

//==============================================================================
ActivityMeter::ActivityMeter (const juce::String& captionText, float range, bool plus, int width, float captionSizeIn)
    : caption (captionText.toUpperCase()), rangeDb (range), showPlus (plus), barWidth (width),
      captionSize (captionSizeIn),
      text ("0.0 dB"),
      captionFont (ember::label (captionSizeIn, Weight::semibold, 0.18f)),
      valueFont (ember::mono (captionSizeIn + 1.0f))
{
    setTitle (captionText);
}

void ActivityMeter::update (float valueDb, float secondsElapsed)
{
    const auto target = juce::jmax (0.0f, valueDb);
    const auto next = target >= shown ? target : juce::jmax (target, shown - 12.0f * secondsElapsed);

    if (std::abs (next - shown) < 0.02f && ! (next <= 0.0f && shown > 0.0f))
        return;

    shown = next;

    const auto rounded = std::round (shown * 10.0f) / 10.0f;
    text = (showPlus && rounded > 0.0f ? "+" : "") + juce::String (rounded, 1) + " dB";
    repaint();
}

void ActivityMeter::paint (juce::Graphics& g)
{
    // Everything is in proportion to the caption size: at 8, gaps of 8 and a bar 6 high.
    const auto c = captionSize;
    const auto area = getLocalBounds().toFloat();
    const auto centreY = area.getCentreY();
    const auto captionWidth = visibleWidth (captionFont, caption);
    const auto valueWidth = ember::textWidth (valueFont, showPlus ? "+10.0 dB" : "10.0 dB");
    auto x = area.getCentreX() - (captionWidth + c + (float) barWidth + c + valueWidth) * 0.5f;

    g.setColour (col::inkSoft);
    ember::text (g, captionFont, caption, x, centreY + 0.35f * c);
    x += captionWidth + c;

    ember::activityBar (g, { x, centreY - 0.375f * c, (float) barWidth, 0.75f * c }, shown / rangeDb);
    x += (float) barWidth + c;

    g.setColour (col::inkSoft);
    ember::text (g, valueFont, text, x, centreY + 0.4f * c);
}

//==============================================================================
PresetDisplay::PresetDisplay (bool compactIn)
    : FocusRingButton ("Preset"),
      compact (compactIn),
      categoryFont (ember::label (8.0f, Weight::semibold, 0.125f)),
      nameFont (ember::label (compactIn ? 10.0f : 12.0f, Weight::regular))
{
    setTitle ("Preset");
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void PresetDisplay::setPreset (const juce::String& newCategory, const juce::String& newName, bool isModified)
{
    const auto upper = newCategory.toUpperCase();

    if (upper == category && newName == name && isModified == modified)
        return;

    category = upper;
    name = newName;
    modified = isModified;

    setDescription (name.isEmpty() ? juce::String ("No preset") : name + (modified ? ", modified" : ""));
    repaint();
}

void PresetDisplay::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto area = getLocalBounds().toFloat().reduced (1.0f, 1.0f).withTrimmedBottom (1.0f);
    const auto hot = isHighlighted || isDown;
    const auto shownName = name.isEmpty() ? juce::String ("No preset") : name;

    if (compact)
    {
        // The compact header has no room for the category: name, modified mark, chevron.
        ember::lcd (g, area, 5.0f);
        paintFocusRing (g, area, 5.0f);

        const auto centreY = area.getCentreY();
        const auto chevronArea = juce::Rectangle<float> (10.0f, 10.0f).withCentre ({ area.getRight() - 12.0f, centreY });
        const auto dividerX = area.getRight() - 23.0f;
        const auto dotX = dividerX - 11.0f;
        const auto x = area.getX() + 9.0f;

        ember::glowText (g, nameFont, fitted (nameFont, shownName, dotX - 8.0f - x), x, centreY + 3.5f, Align::left,
                         name.isEmpty() ? col::screenSoft : col::screenInk, col::glow.withAlpha (name.isEmpty() ? 0.0f : 0.45f), 3);

        if (modified)
        {
            juce::Path dot;
            dot.addEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre ({ dotX, centreY }));
            ember::shadow (g, dot, col::glow.withAlpha (0.9f), 3);
            g.setColour (col::glow);
            g.fillPath (dot);
        }

        g.setColour (juce::Colours::white.withAlpha (hot ? 0.3f : 0.16f));
        g.fillRect (dividerX, centreY - 6.0f, 1.0f, 12.0f);
        g.setColour (hot ? col::screenInk : col::screenSoft);
        ember::icon (g, ember::Icon::down, chevronArea);
        return;
    }

    ember::lcd (g, area);
    paintFocusRing (g, area, 6.0f);

    const auto baseline = area.getCentreY() + 4.2f;
    const auto chevronArea = juce::Rectangle<float> (12.0f, 12.0f).withCentre ({ area.getRight() - 14.0f, area.getCentreY() });
    const auto dividerX = area.getRight() - 27.0f;
    const auto dotX = dividerX - 14.0f;
    auto x = area.getX() + 12.0f;

    if (category.isNotEmpty())
    {
        g.setColour (col::screenSoft);
        ember::text (g, categoryFont, category, x, baseline - 0.4f);
        x += visibleWidth (categoryFont, category) + 12.0f;
    }

    ember::glowText (g, nameFont, fitted (nameFont, shownName, dotX - 10.0f - x), x, baseline, Align::left,
                     name.isEmpty() ? col::screenSoft : col::screenInk, col::glow.withAlpha (name.isEmpty() ? 0.0f : 0.45f), 4);

    if (modified)
    {
        juce::Path dot;
        dot.addEllipse (juce::Rectangle<float> (6.0f, 6.0f).withCentre ({ dotX, area.getCentreY() }));
        ember::shadow (g, dot, col::glow.withAlpha (0.9f), 4);
        g.setColour (col::glow);
        g.fillPath (dot);
    }

    g.setColour (juce::Colours::white.withAlpha (hot ? 0.3f : 0.16f));
    g.fillRect (dividerX, area.getCentreY() - 7.0f, 1.0f, 14.0f);
    g.setColour (hot ? col::screenInk : col::screenSoft);
    ember::icon (g, ember::Icon::down, chevronArea);
}

//==============================================================================
LookAndFeel::LookAndFeel()
    : menuFont (ember::label (11.5f, Weight::regular)),
      headerFont (ember::label (8.0f, Weight::semibold, 0.16f))
{
    setColour (juce::ResizableWindow::backgroundColourId, Style::background);

    setColour (juce::Label::textColourId, Style::text);
    setColour (juce::Label::textWhenEditingColourId, Style::text);
    setColour (juce::Label::backgroundWhenEditingColourId, Style::well);
    setColour (juce::Label::outlineWhenEditingColourId, Style::accent);

    setColour (juce::TextEditor::backgroundColourId, Style::well);
    setColour (juce::TextEditor::textColourId, Style::text);
    setColour (juce::TextEditor::highlightColourId, Style::accent.withAlpha (0.35f));
    setColour (juce::TextEditor::highlightedTextColourId, Style::text);
    setColour (juce::TextEditor::outlineColourId, Style::outline);
    setColour (juce::TextEditor::focusedOutlineColourId, Style::accent);
    setColour (juce::CaretComponent::caretColourId, Style::text);

    setColour (juce::PopupMenu::backgroundColourId, col::panel);
    setColour (juce::PopupMenu::textColourId, col::ink);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, col::glow.withAlpha (0.16f));
    setColour (juce::PopupMenu::highlightedTextColourId, col::lit);
}

juce::Slider::SliderLayout LookAndFeel::getSliderLayout (juce::Slider& slider)
{
    if (auto* paramSlider = dynamic_cast<ParamSlider*> (&slider))
        return paramSlider->getLayout();

    return juce::LookAndFeel_V4::getSliderLayout (slider);
}

juce::Font LookAndFeel::getLabelFont (juce::Label& label)
{
    return label.getFont();
}

void LookAndFeel::drawCornerResizer (juce::Graphics& g, int w, int h, bool isMouseOver, bool isMouseDragging)
{
    ember::cornerGrip (g, juce::Rectangle<int> (w, h).toFloat().reduced (2.0f), isMouseOver || isMouseDragging);
}

void LookAndFeel::fillTextEditorBackground (juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    g.setColour (editor.findColour (juce::TextEditor::backgroundColourId));
    g.fillRoundedRectangle (juce::Rectangle<int> (width, height).toFloat(), Style::radiusSmall);
}

void LookAndFeel::drawTextEditorOutline (juce::Graphics& g, int width, int height, juce::TextEditor& editor)
{
    const auto focused = editor.hasKeyboardFocus (true) && ! editor.isReadOnly();
    g.setColour (editor.findColour (focused ? juce::TextEditor::focusedOutlineColourId
                                            : juce::TextEditor::outlineColourId));
    g.drawRoundedRectangle (juce::Rectangle<int> (width, height).toFloat().reduced (0.5f), Style::radiusSmall, 1.0f);
}

//==============================================================================
juce::Font LookAndFeel::getPopupMenuFont()
{
    return menuFont;
}

int LookAndFeel::getPopupMenuBorderSize()
{
    return 5;
}

void LookAndFeel::drawPopupMenuBackground (juce::Graphics& g, int width, int height)
{
    const auto bounds = juce::Rectangle<int> (width, height).toFloat();

    g.fillAll (juce::Colour (0xff050608));
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff1c1f27), 0.0f, 0.0f,
                                             juce::Colour (0xff14161b), 0.0f, bounds.getBottom(), false));
    g.fillRoundedRectangle (bounds.reduced (1.0f), 5.0f);
    g.setColour (juce::Colours::white.withAlpha (0.08f));
    g.drawRoundedRectangle (bounds.reduced (1.5f), 4.5f, 1.0f);
}

void LookAndFeel::getIdealPopupMenuItemSize (const juce::String& text, bool isSeparator, int,
                                             int& idealWidth, int& idealHeight)
{
    if (isSeparator)
    {
        idealWidth = 50;
        idealHeight = 9;
        return;
    }

    idealWidth = juce::roundToInt (ember::textWidth (menuFont, text)) + 52;
    idealHeight = 24;
}

void LookAndFeel::drawPopupMenuItem (juce::Graphics& g, const juce::Rectangle<int>& area, bool isSeparator, bool isActive,
                                     bool isHighlighted, bool isTicked, bool hasSubMenu, const juce::String& text,
                                     const juce::String& shortcutKeyText, const juce::Drawable*, const juce::Colour*)
{
    const auto bounds = area.toFloat();

    if (isSeparator)
    {
        ember::grooveH (g, bounds.getX() + 8.0f, bounds.getCentreY() - 1.0f, bounds.getWidth() - 16.0f);
        return;
    }

    const auto lit = isHighlighted && isActive;

    if (lit)
    {
        g.setColour (col::glow.withAlpha (0.16f));
        g.fillRoundedRectangle (bounds.reduced (4.0f, 1.0f), 4.0f);
    }

    if (isTicked)
    {
        juce::Path dot;
        dot.addEllipse (juce::Rectangle<float> (5.0f, 5.0f).withCentre ({ bounds.getX() + 15.0f, bounds.getCentreY() }));
        ember::shadow (g, dot, col::glow.withAlpha (0.9f), 3);
        g.setColour (col::lamp);
        g.fillPath (dot);
    }

    const auto colour = ! isActive ? col::inkFaint.withAlpha (0.55f) : (lit || isTicked ? col::lit : col::ink);
    const auto baseline = bounds.getCentreY() + 4.0f;

    g.setColour (colour);
    ember::text (g, menuFont, text, bounds.getX() + 26.0f, baseline);

    if (shortcutKeyText.isNotEmpty())
    {
        g.setColour (col::inkFaint);
        ember::text (g, menuFont, shortcutKeyText, bounds.getRight() - 12.0f, baseline, Align::right);
    }

    if (hasSubMenu)
    {
        g.setColour (colour);
        ember::icon (g, ember::Icon::next, juce::Rectangle<float> (11.0f, 11.0f).withCentre ({ bounds.getRight() - 13.0f, bounds.getCentreY() }));
    }
}

void LookAndFeel::drawPopupMenuSectionHeader (juce::Graphics& g, const juce::Rectangle<int>& area, const juce::String& sectionName)
{
    g.setColour (col::inkFaint);
    ember::text (g, headerFont, sectionName.toUpperCase(), (float) area.getX() + 12.0f, (float) area.getCentreY() + 4.5f);
}

//==============================================================================
juce::Rectangle<int> LookAndFeel::getTooltipBounds (const juce::String& tipText, juce::Point<int> screenPos,
                                                    juce::Rectangle<int> parentArea)
{
    const auto layout = tooltipLayout (tipText, tooltipWidth);
    const auto width = juce::roundToInt (std::ceil (layout.getWidth())) + 2 * tooltipPadX;
    const auto height = juce::roundToInt (std::ceil (layout.getHeight())) + 2 * tooltipPadY;

    return juce::Rectangle<int> (screenPos.x > parentArea.getCentreX() ? screenPos.x - (width + 12) : screenPos.x + 16,
                                 screenPos.y > parentArea.getCentreY() ? screenPos.y - (height + 8) : screenPos.y + 18,
                                 width, height)
               .constrainedWithin (parentArea);
}

void LookAndFeel::drawTooltip (juce::Graphics& g, const juce::String& text, int width, int height)
{
    const auto bounds = juce::Rectangle<int> (width, height).toFloat();

    g.fillAll (juce::Colour (0xff050608));
    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff20232c), 0.0f, 0.0f,
                                             juce::Colour (0xff16181e), 0.0f, bounds.getBottom(), false));
    g.fillRoundedRectangle (bounds.reduced (1.0f), 5.0f);
    g.setColour (juce::Colours::white.withAlpha (0.1f));
    g.drawRoundedRectangle (bounds.reduced (1.5f), 4.5f, 1.0f);

    tooltipLayout (text, tooltipWidth).draw (g, bounds.reduced ((float) tooltipPadX, (float) tooltipPadY));
}

} // namespace ui
