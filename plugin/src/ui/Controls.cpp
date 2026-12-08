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
};

const ParamSlider::Knob& ParamSlider::knob() const noexcept
{
    static constexpr Knob hero    { 180, 41, 4.14f, true,  200, 142, 12.0f, 0.208f, 112.0f, 17.0f, 134.0f, 130, 320 };
    static constexpr Knob mid     { 88,  25, 2.64f, false, 100, 84,  8.5f,  0.18f,  60.0f,  11.5f, 75.0f,  76,  240 };
    static constexpr Knob small   { 68,  17, 2.38f, false, 80,  74,  8.5f,  0.18f,  51.0f,  11.0f, 66.0f,  76,  220 };
    static constexpr Knob inlined { 68,  17, 2.38f, false, 132, 58,  8.5f,  0.18f,  52.0f,  11.0f, 52.0f,  64,  220 };

    switch (kind)
    {
        case Kind::hero:     return hero;
        case Kind::mid:      return mid;
        case Kind::inlined:  return inlined;
        case Kind::small:
        case Kind::fader:    break;
    }

    return small;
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

    if (kind == Kind::fader)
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

    if (kind == Kind::inlined)
        field->setJustificationType (juce::Justification::centredLeft);

    addAndMakeVisible (*field);
    field->refresh();
}

ParamSlider::~ParamSlider() = default;

void ParamSlider::setKnobCentre (int x, int y)
{
    jassert (kind != Kind::fader);
    const auto& k = knob();
    setBounds (x - k.width / 2, y - k.size / 2, k.width, k.size / 2 + k.below);
}

void ParamSlider::setFaderTravel (int top, int bottom)
{
    jassert (kind == Kind::fader && bottom > top);
    faderTop = top;
    faderBottom = bottom;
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

    if (kind == Kind::fader)
        return { 0, topFor ((float) faderBottom + 40.0f), getWidth(), height };

    const auto centre = knobCentre();

    if (kind == Kind::inlined)
        return { juce::roundToInt (valueX), topFor (centre.y + k.valueBase), getWidth() - juce::roundToInt (valueX), height };

    return juce::Rectangle<int> (k.fieldWidth, height).withPosition (juce::roundToInt (centre.x) - k.fieldWidth / 2,
                                                                     topFor (centre.y + k.valueBase));
}

juce::Slider::SliderLayout ParamSlider::getLayout() const
{
    SliderLayout layout;

    if (kind == Kind::fader)
        layout.sliderBounds = { getWidth() / 2 - 18, faderTop, 36, faderBottom - faderTop };
    else
        layout.sliderBounds = juce::Rectangle<int> (knob().size, knob().size).withCentre (knobCentre().toInt());

    return layout;
}

void ParamSlider::resized()
{
    if (kind == Kind::inlined)
    {
        // Caption and value side by side, centred as a pair under the knob. The value's width is
        // taken from the longest text it can show, so the pair does not shift while it changes.
        const auto longest = juce::jmax (ember::textWidth (valueFont, ember::withMinus (getTextFromValue (getMaximum()))),
                                         ember::textWidth (valueFont, ember::withMinus (getTextFromValue (getMinimum()))));
        const auto captionWidth = visibleWidth (captionFont, caption);
        const auto total = captionWidth + 8.0f + longest;

        captionX = knobCentre().x - total * 0.5f;
        valueX = captionX + captionWidth + 8.0f;
    }

    juce::Slider::resized();
    field->setBounds (fieldArea());
}

void ParamSlider::valueChanged()
{
    field->refresh();
}

//==============================================================================
void ParamSlider::mouseDown (const juce::MouseEvent& e)
{
    lastMousePosition = virtualMousePosition = e.position;
    juce::Slider::mouseDown (e);
}

void ParamSlider::mouseDrag (const juce::MouseEvent& e)
{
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

    if (kind == Kind::fader)
    {
        const auto centreX = (float) getWidth() * 0.5f;
        const auto travel = (float) (faderBottom - faderTop);

        ember::faderTrack (g, { centreX - 2.0f, (float) faderTop - 8.0f, 4.0f, travel + 16.0f });

        g.setColour (col::tick);

        for (int i = 0; i < 5; ++i)
            g.fillRect (centreX + 22.0f, (float) faderTop + travel * (float) i * 0.25f - 0.5f, 6.0f, 1.0f);

        const auto y = (float) faderTop + (1.0f - proportion) * travel;
        ember::faderCap (g, juce::Rectangle<float> (36.0f, 16.0f).withCentre ({ centreX, y }), hot);

        g.setColour (col::inkSoft);
        ember::text (g, captionFont, caption, centreX, (float) faderBottom + 22.0f, Align::centre);
        return;
    }

    const auto& k = knob();
    const auto centre = knobCentre();

    ember::drawKnobBody (g, centre, k.size, k.knurled);
    ember::ledRing (g, centre, (float) k.size, proportion, k.segments, k.ringWidth, hot);
    ember::knobPointer (g, centre, (float) k.size, proportion, k.knurled);

    g.setColour (kind == Kind::hero ? col::ink : col::inkSoft);

    if (kind == Kind::inlined)
        ember::text (g, captionFont, caption, captionX, centre.y + k.captionBase);
    else
        ember::text (g, captionFont, caption, centre.x, centre.y + k.captionBase, Align::centre);
}

//==============================================================================
KeyButton::KeyButton (const juce::String& name)
    : juce::Button (name)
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

//==============================================================================
ParamToggle::ParamToggle (juce::AudioProcessorValueTreeState& state, const char* parameterId, Kind k,
                          const juce::String& caption)
    : KeyButton (parameterName (*state.getParameter (parameterId))),
      parameter (*state.getParameter (parameterId)),
      kind (k),
      font (ember::label (8.5f, Weight::semibold, 0.14f)),
      attachment (state, parameterId, *this)
{
    setButtonText ((caption.isNotEmpty() ? caption : parameterName (parameter)).toUpperCase());
    setTitle (parameterName (parameter));
}

void ParamToggle::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto area = keyArea();
    const auto state = keyState (isHighlighted, isDown);

    if (kind == Kind::power)
    {
        ember::powerSwitch (g, area, state.on, state.hot);
        return;
    }

    const auto bypass = kind == Kind::bypass;
    ember::key (g, area, state, bypass ? area.getHeight() * 0.5f : 6.0f);

    const auto textWidth = visibleWidth (font, getButtonText());
    const auto markWidth = kind == Kind::key ? 5.0f : (bypass ? 11.0f : 0.0f);
    const auto gap = markWidth > 0.0f ? 7.0f : 0.0f;
    auto x = area.getCentreX() - (markWidth + gap + textWidth) * 0.5f;
    const auto colour = ember::keyTextColour (state, bypass);

    if (kind == Kind::key)
        ember::lamp (g, { x + 2.5f, area.getCentreY() }, state.on);

    g.setColour (colour);

    if (bypass)
        ember::icon (g, ember::Icon::power, juce::Rectangle<float> (11.0f, 11.0f).withCentre ({ x + 5.5f, area.getCentreY() }), 2.2f);

    x += markWidth + gap;
    ember::text (g, font, getButtonText(), x, capsBaseline (area, 8.5f));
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
    g.setColour (ember::keyTextColour (state).withMultipliedAlpha (isEnabled() ? 1.0f : 0.4f));
    ember::icon (g, icon, juce::Rectangle<float> (13.0f, 13.0f).withCentre (area.getCentre()));
}

//==============================================================================
FlatButton::FlatButton (const juce::String& buttonText, const juce::String& statusText)
    : juce::Button (buttonText), font (ember::label (9.0f, Weight::semibold, 0.12f))
{
    setTitle (buttonText);
    setDescription (statusText.fromFirstOccurrenceOf ("\t", false, false));
    setTooltip (getDescription());
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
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
}

//==============================================================================
SoftKey::SoftKey (const juce::String& name, Mark m)
    : juce::Button (name), mark (m), font (ember::label (8.0f, Weight::semibold, 0.14f))
{
    setButtonText (name.toUpperCase());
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
        ember::glowText (g, font, caption, x, capsBaseline (area, 8.0f), Align::left, colour, col::glow.withAlpha (0.55f), 4);
    else
        ember::text (g, font, caption, x, capsBaseline (area, 8.0f));
}

//==============================================================================
class ChoiceSelector::Segment final : public juce::Button
{
public:
    Segment (ChoiceSelector& o, const juce::String& name, int i)
        : juce::Button (name), owner (o), index (i), text (name.toUpperCase()),
          font (ember::label (8.5f, Weight::semibold, 0.12f))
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
            ember::wellSegment (g, area);

        g.setColour (on ? col::lit : ((isHighlighted || isDown) ? col::ink : col::inkSoft));
        ember::text (g, font, text, area.getCentreX(), capsBaseline (area, 8.5f), Align::centre);
    }

private:
    ChoiceSelector& owner;
    const int index;
    const juce::String text;
    juce::Font font;
};

ChoiceSelector::ChoiceSelector (juce::AudioProcessorValueTreeState& state, const char* parameterId,
                                std::initializer_list<int> segmentWidths)
    : parameter (*state.getParameter (parameterId)),
      widths (segmentWidths),
      attachment (parameter, [this] (float value) { parameterChanged (value); }, state.undoManager)
{
    setTitle (parameterName (parameter));

    const auto names = parameter.getAllValueStrings();

    for (int i = 0; i < names.size(); ++i)
        addAndMakeVisible (segments.add (new Segment (*this, names[i], i)));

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
    ember::well (g, getLocalBounds().toFloat().withTrimmedBottom (1.0f));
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
ActivityMeter::ActivityMeter (const juce::String& captionText, float range, bool plus, int width)
    : caption (captionText.toUpperCase()), rangeDb (range), showPlus (plus), barWidth (width),
      text ("0.0 dB"),
      captionFont (ember::label (8.0f, Weight::semibold, 0.18f)),
      valueFont (ember::mono (9.0f))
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
    const auto area = getLocalBounds().toFloat();
    const auto captionWidth = visibleWidth (captionFont, caption);
    const auto valueWidth = ember::textWidth (valueFont, showPlus ? "+10.0 dB" : "10.0 dB");
    auto x = area.getCentreX() - (captionWidth + 8.0f + (float) barWidth + 8.0f + valueWidth) * 0.5f;

    g.setColour (col::inkSoft);
    ember::text (g, captionFont, caption, x, area.getCentreY() + 2.8f);
    x += captionWidth + 8.0f;

    ember::activityBar (g, { x, area.getCentreY() - 3.0f, (float) barWidth, 6.0f }, shown / rangeDb);
    x += (float) barWidth + 8.0f;

    g.setColour (col::inkSoft);
    ember::text (g, valueFont, text, x, area.getCentreY() + 3.2f);
}

//==============================================================================
PresetDisplay::PresetDisplay()
    : juce::Button ("Preset"),
      categoryFont (ember::label (8.0f, Weight::semibold, 0.125f)),
      nameFont (ember::label (12.0f, Weight::regular))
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

    ember::lcd (g, area);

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

    const auto shownName = name.isEmpty() ? juce::String ("No preset") : name;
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
