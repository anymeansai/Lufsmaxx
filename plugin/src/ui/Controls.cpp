#include "Controls.h"

#include <cmath>

namespace ui
{

namespace
{
    constexpr float pi = juce::MathConstants<float>::pi;

    // Knob sweep, clockwise from 12 o'clock: 7:30 to 4:30.
    constexpr float rotaryStart = pi * 1.25f;
    constexpr float rotaryEnd   = pi * 2.75f;

    constexpr int knobFieldHeight = 16;     // value text under a small knob

    bool isFineAdjust (const juce::ModifierKeys& mods) noexcept
    {
        return mods.isShiftDown() || mods.isCommandDown() || mods.isCtrlDown();
    }

    juce::Point<float> onCircle (juce::Point<float> centre, float radius, float angle) noexcept
    {
        return centre.getPointOnCircumference (radius, angle);
    }

    void strokeArc (juce::Graphics& g, juce::Path& scratch, juce::Point<float> centre, float radius,
                    float from, float to, float thickness)
    {
        if (to - from < 0.001f)
            return;

        scratch.clear();
        scratch.addCentredArc (centre.x, centre.y, radius, radius, 0.0f, from, to, true);
        g.strokePath (scratch, juce::PathStrokeType (thickness, juce::PathStrokeType::curved,
                                                     juce::PathStrokeType::rounded));
    }

    juce::String parameterName (const juce::RangedAudioParameter& p)    { return p.getName (64); }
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
        setMinimumHorizontalScale (0.8f);
        setColour (textColourId, Style::text);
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
        setText (owner.getTextFromValue (owner.getValue()), juce::dontSendNotification);
    }

private:
    ParamSlider& owner;
};

//==============================================================================
ParamSlider::ParamSlider (juce::AudioProcessorValueTreeState& state, const char* parameterId, Kind k)
    : parameter (*state.getParameter (parameterId)),
      kind (k),
      field (std::make_unique<ValueField> (*this)),
      attachment (state, parameterId, *this),
      reductionFont (Style::semibold (11.0f)),
      scaleFont (Style::regular (10.0f)),
      scaleLow (juce::String (getMinimum(), 0)),
      scaleHigh (juce::String (getMaximum(), 0))
{
    setTitle (parameterName (parameter));

    const auto unit = parameter.getLabel();
    setTextValueSuffix (unit.isEmpty() ? juce::String() : " " + unit);
    setTextBoxStyle (NoTextBox, true, 0, 0);

    // Plain absolute dragging; the modifier keys mean "fine" here, never "velocity mode".
    setVelocityModeParameters (1.0, 1, 0.0, false);
    setSliderSnapsToMousePosition (false);
    setScrollWheelEnabled (true);

    switch (kind)
    {
        case Kind::bigKnob:
            setSliderStyle (RotaryHorizontalVerticalDrag);
            setRotaryParameters (rotaryStart, rotaryEnd, true);
            setMouseDragSensitivity (320);
            field->setFont (Style::semibold (24.0f));
            break;

        case Kind::knob:
            setSliderStyle (RotaryHorizontalVerticalDrag);
            setRotaryParameters (rotaryStart, rotaryEnd, true);
            setMouseDragSensitivity (220);
            field->setFont (Style::regular (12.0f));
            break;

        case Kind::linear:
            setSliderStyle (LinearHorizontal);
            field->setFont (Style::regular (12.0f));
            field->setJustificationType (juce::Justification::centredRight);
            break;

        case Kind::numberBox:
            setSliderStyle (RotaryHorizontalVerticalDrag);
            setMouseDragSensitivity (240);
            field->setFont (Style::semibold (13.0f));
            break;
    }

    addAndMakeVisible (*field);
    field->refresh();
}

ParamSlider::~ParamSlider() = default;

void ParamSlider::setReduction (float newReductionDb)
{
    newReductionDb = juce::jmax (0.0f, newReductionDb);

    // Only what can be seen: a tenth of a dB in the text, a fraction of a degree on the ring.
    if (std::abs (newReductionDb - reductionDb) < 0.05f)
        return;

    reductionDb = newReductionDb;
    reductionText = reductionDb >= 0.05f ? "GR -" + juce::String (reductionDb, 1) + " dB" : juce::String ("GR 0.0 dB");
    repaint (knobArea().toNearestInt());
}

void ParamSlider::setDimmed (bool shouldBeDimmed)
{
    if (dimmed != shouldBeDimmed)
    {
        dimmed = shouldBeDimmed;
        field->setColour (juce::Label::textColourId, dimmed ? Style::textDim : Style::text);
        repaint();
    }
}

void ParamSlider::setValueWidth (int width)
{
    valueWidth = width;
    resized();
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

juce::String ParamSlider::getStatusText() const
{
    return parameterName (parameter) + "\t" + const_cast<ParamSlider*> (this)->getTextFromValue (getValue());
}

//==============================================================================
juce::Rectangle<float> ParamSlider::knobArea() const
{
    auto bounds = getLocalBounds().toFloat();

    if (kind == Kind::knob)
        bounds.removeFromBottom ((float) knobFieldHeight + 2.0f);

    const auto size = juce::jmin (bounds.getWidth(), bounds.getHeight());
    return bounds.withSizeKeepingCentre (size, size);
}

juce::Rectangle<int> ParamSlider::fieldArea() const
{
    auto bounds = getLocalBounds();

    switch (kind)
    {
        case Kind::bigKnob:
        {
            const auto knob = knobArea();
            const auto width = juce::roundToInt (knob.getWidth() * 0.5f);
            return juce::Rectangle<int> (width, 28).withCentre (knob.getCentre().toInt().translated (0, -6));
        }

        case Kind::knob:       return bounds.removeFromBottom (knobFieldHeight);
        case Kind::linear:     return bounds.removeFromRight (valueWidth);
        case Kind::numberBox:  return bounds.withTrimmedLeft (14).withTrimmedRight (6);
    }

    return {};
}

juce::Slider::SliderLayout ParamSlider::getLayout() const
{
    SliderLayout layout;

    if (kind == Kind::linear)
        layout.sliderBounds = getLocalBounds().withTrimmedRight (valueWidth + 6).reduced (7, 0);
    else
        layout.sliderBounds = knobArea().toNearestInt();

    return layout;
}

void ParamSlider::resized()
{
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
    switch (kind)
    {
        case Kind::bigKnob:    paintKnob (g, true);  break;
        case Kind::knob:       paintKnob (g, false); break;
        case Kind::linear:     paintLinear (g);      break;
        case Kind::numberBox:  paintNumberBox (g);   break;
    }
}

void ParamSlider::paintKnob (juce::Graphics& g, bool big)
{
    const auto area = knobArea();
    const auto centre = area.getCentre();
    const auto radius = area.getWidth() * 0.5f;
    const auto hot = isMouseOverOrDragging() && isEnabled();

    const auto proportion = (float) valueToProportionOfLength (getValue());
    const auto angle = rotaryStart + proportion * (rotaryEnd - rotaryStart);

    const auto trackRadius = big ? radius - 13.0f : radius - 3.0f;
    const auto trackWidth  = big ? 6.0f : 3.5f;
    const auto bodyRadius  = big ? radius - 24.0f : radius - 9.0f;

    if (big)
    {
        // Gain reduction, on an outer ring and on the same dB scale as the Gain: the part of
        // the Gain that the limiter takes back, ending at the pointer. With more reduction than
        // Gain (a hot input) it starts at 0 dB so its full length still shows.
        const auto ringRadius = radius - 3.0f;

        g.setColour (Style::track.withAlpha (0.55f));
        strokeArc (g, scratch, centre, ringRadius, rotaryStart, rotaryEnd, 1.0f);

        if (reductionDb > 0.0f)
        {
            const auto top = juce::jmin (getMaximum(), juce::jmax (getValue(), getMinimum() + (double) reductionDb));
            const auto toAngle = rotaryStart + (float) valueToProportionOfLength (top) * (rotaryEnd - rotaryStart);
            const auto fromAngle = rotaryStart + (float) valueToProportionOfLength (top - (double) reductionDb) * (rotaryEnd - rotaryStart);

            g.setColour (Style::accent);
            strokeArc (g, scratch, centre, ringRadius, fromAngle, juce::jmax (toAngle, fromAngle + 0.02f), 4.0f);
        }

        // Ends of the scale.
        g.setFont (scaleFont);
        g.setColour (Style::textDim);
        const auto low = onCircle (centre, radius - 2.0f, rotaryStart);
        const auto high = onCircle (centre, radius - 2.0f, rotaryEnd);
        g.drawText (scaleLow, juce::Rectangle<float> (24.0f, 12.0f).withCentre (low.translated (6.0f, 12.0f)), juce::Justification::centred, false);
        g.drawText (scaleHigh, juce::Rectangle<float> (24.0f, 12.0f).withCentre (high.translated (-6.0f, 12.0f)), juce::Justification::centred, false);
    }

    g.setColour (Style::track);
    strokeArc (g, scratch, centre, trackRadius, rotaryStart, rotaryEnd, trackWidth);

    g.setColour (dimmed ? Style::textDim.withAlpha (0.6f) : Style::valueArc);
    strokeArc (g, scratch, centre, trackRadius, rotaryStart, angle, trackWidth);

    // Body.
    const auto body = juce::Rectangle<float> (bodyRadius * 2.0f, bodyRadius * 2.0f).withCentre (centre);
    g.setGradientFill (juce::ColourGradient (hot ? Style::hover.brighter (0.08f) : Style::raised.brighter (0.06f), body.getTopLeft(),
                                             Style::panel, body.getBottomRight(), false));
    g.fillEllipse (body);
    g.setColour (Style::outline.brighter (0.1f));
    g.drawEllipse (body.reduced (0.5f), 1.0f);

    // Pointer.
    g.setColour (dimmed ? Style::textDim : Style::text);
    const auto inner = big ? bodyRadius - 13.0f : bodyRadius * 0.35f;
    const auto outer = big ? bodyRadius - 5.0f : bodyRadius - 2.5f;
    g.drawLine ({ onCircle (centre, inner, angle), onCircle (centre, outer, angle) }, big ? 2.5f : 2.0f);

    if (big)
    {
        const auto textArea = juce::Rectangle<float> (bodyRadius * 1.4f, 16.0f).withCentre (centre.translated (0.0f, 18.0f));

        g.setFont (reductionFont);
        g.setColour (reductionDb >= 0.05f ? Style::accent : Style::textDim);
        g.drawText (reductionText, textArea, juce::Justification::centred, false);
    }
}

void ParamSlider::paintLinear (juce::Graphics& g)
{
    const auto region = getLayout().sliderBounds.toFloat();
    const auto y = region.getCentreY();
    const auto proportion = (float) valueToProportionOfLength (getValue());
    const auto x = region.getX() + proportion * region.getWidth();
    const auto hot = isMouseOverOrDragging() && isEnabled();

    const auto track = juce::Rectangle<float> (region.getX() - 3.0f, y - 2.0f, region.getWidth() + 6.0f, 4.0f);
    g.setColour (Style::track);
    g.fillRoundedRectangle (track, 2.0f);

    g.setColour (dimmed ? Style::textDim.withAlpha (0.6f) : Style::valueArc);
    g.fillRoundedRectangle (track.withRight (x), 2.0f);

    const auto thumb = juce::Rectangle<float> (12.0f, 12.0f).withCentre ({ x, y });

    if (hot)
    {
        g.setColour (Style::text.withAlpha (0.12f));
        g.fillEllipse (thumb.expanded (4.0f));
    }

    g.setColour (dimmed ? Style::textSoft : Style::text);
    g.fillEllipse (thumb);
    g.setColour (Style::panel);
    g.drawEllipse (thumb, 1.5f);
}

void ParamSlider::paintNumberBox (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    const auto hot = isMouseOverOrDragging() && isEnabled();

    g.setColour (hot ? Style::hover : Style::raised);
    g.fillRoundedRectangle (bounds, Style::radiusSmall);
    g.setColour (hot ? Style::textDim : Style::outline.brighter (0.15f));
    g.drawRoundedRectangle (bounds, Style::radiusSmall, Style::outlineWidth);

    // Two small arrows: this box can be dragged.
    const auto cx = bounds.getX() + 9.0f;
    const auto cy = bounds.getCentreY();
    juce::Path arrows;
    arrows.addTriangle (cx - 3.0f, cy - 2.0f, cx + 3.0f, cy - 2.0f, cx, cy - 6.0f);
    arrows.addTriangle (cx - 3.0f, cy + 2.0f, cx + 3.0f, cy + 2.0f, cx, cy + 6.0f);
    g.setColour (hot ? Style::textSoft : Style::textDim);
    g.fillPath (arrows);
}

//==============================================================================
ParamToggle::ParamToggle (juce::AudioProcessorValueTreeState& state, const char* parameterId, Kind k,
                          const juce::String& caption)
    : parameter (*state.getParameter (parameterId)),
      kind (k),
      font (Style::semibold (11.5f)),
      attachment (state, parameterId, *this)
{
    setButtonText (caption.isNotEmpty() ? caption : parameterName (parameter));
    setTitle (parameterName (parameter));
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

juce::String ParamToggle::getStatusText() const
{
    return parameterName (parameter) + "\t" + (getToggleState() ? "On" : "Off");
}

void ParamToggle::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto on = getToggleState();
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    const auto hot = isHighlighted || isDown;

    if (kind == Kind::check)
    {
        auto content = bounds;
        const auto led = juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ content.getX() + 4.5f, content.getCentreY() });
        content.removeFromLeft (15.0f);

        if (on)
        {
            g.setColour (Style::accent.withAlpha (0.25f));
            g.fillEllipse (led.expanded (3.0f));
        }

        g.setColour (on ? Style::accent : (hot ? Style::textDim : Style::track.brighter (0.2f)));
        g.fillEllipse (led);

        g.setFont (font);
        g.setColour (on || hot ? Style::text : Style::textSoft);
        g.drawFittedText (getButtonText(), content.toNearestInt(), juce::Justification::centredLeft, 1, 0.85f);
        return;
    }

    if (kind == Kind::pill || kind == Kind::bypass)
    {
        const auto activeFill = kind == Kind::bypass ? Style::accentSoft : Style::raised.brighter (0.05f);

        g.setColour (on ? activeFill : (hot ? Style::hover : Style::raised));
        g.fillRoundedRectangle (bounds, Style::radiusSmall);
        g.setColour (on ? Style::accent.withAlpha (kind == Kind::bypass ? 0.9f : 0.55f)
                        : (hot ? Style::textDim : Style::outline.brighter (0.15f)));
        g.drawRoundedRectangle (bounds, Style::radiusSmall, Style::outlineWidth);

        auto content = bounds.reduced (9.0f, 0.0f);
        const auto iconArea = content.removeFromLeft (12.0f);
        content.removeFromLeft (6.0f);

        if (kind == Kind::bypass)
        {
            const auto c = iconArea.getCentre();
            juce::Path icon;
            icon.addCentredArc (c.x, c.y, 4.5f, 4.5f, 0.0f, pi * 0.22f, pi * 1.78f, true);
            icon.startNewSubPath (c.x, c.y - 6.0f);
            icon.lineTo (c.x, c.y - 1.5f);
            g.setColour (on ? Style::accent : (hot ? Style::text : Style::textSoft));
            g.strokePath (icon, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        }
        else
        {
            const auto led = juce::Rectangle<float> (7.0f, 7.0f).withCentre (iconArea.getCentre());

            if (on)
            {
                g.setColour (Style::accent.withAlpha (0.25f));
                g.fillEllipse (led.expanded (3.0f));
            }

            g.setColour (on ? Style::accent : Style::track.brighter (0.2f));
            g.fillEllipse (led);
        }

        g.setFont (font);
        g.setColour (on || hot ? Style::text : Style::textSoft);
        g.drawFittedText (getButtonText(), content.toNearestInt(), juce::Justification::centredLeft, 1, 0.85f);
        return;
    }

    const auto size = juce::jmin (bounds.getWidth(), bounds.getHeight());
    const auto square = bounds.withSizeKeepingCentre (size, size);
    const auto c = square.getCentre();
    const auto colour = on ? Style::accent : (hot ? Style::text : Style::textDim);
    const juce::PathStrokeType stroke (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);

    if (hot)
    {
        g.setColour (Style::hover);
        g.fillRoundedRectangle (square, Style::radiusSmall);
    }

    juce::Path icon;

    if (kind == Kind::power)
    {
        const auto r = size * 0.3f;
        icon.addCentredArc (c.x, c.y + 0.5f, r, r, 0.0f, pi * 0.22f, pi * 1.78f, true);
        icon.startNewSubPath (c.x, c.y - r - 1.5f);
        icon.lineTo (c.x, c.y - 1.0f);
    }
    else // chain
    {
        const auto w = size * 0.36f, h = size * 0.26f;
        const auto gap = on ? -w * 0.32f : w * 0.12f;
        icon.addRoundedRectangle (c.x - gap * 0.5f - w, c.y - h * 0.5f, w, h, h * 0.5f);
        icon.addRoundedRectangle (c.x + gap * 0.5f, c.y - h * 0.5f, w, h, h * 0.5f);
    }

    g.setColour (colour);
    g.strokePath (icon, stroke);
}

//==============================================================================
class ChoiceSelector::Segment final : public juce::Button
{
public:
    Segment (ChoiceSelector& o, const juce::String& name, int i)
        : juce::Button (name), owner (o), index (i), font (Style::semibold (11.0f))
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
        const auto on = getToggleState();
        const auto bounds = getLocalBounds().toFloat().reduced (2.0f);

        if (on)
        {
            g.setColour (Style::hover.brighter (0.06f));
            g.fillRoundedRectangle (bounds, Style::radiusSmall - 1.0f);

            g.setColour (owner.dimmed ? Style::textDim : Style::accent);

            if (owner.vertical)
                g.fillRoundedRectangle (bounds.withWidth (2.0f).reduced (0.0f, bounds.getHeight() * 0.25f), 1.0f);
            else
                g.fillRoundedRectangle (bounds.withTop (bounds.getBottom() - 2.0f).reduced (bounds.getWidth() * 0.3f, 0.0f), 1.0f);
        }
        else if (isHighlighted || isDown)
        {
            g.setColour (Style::hover);
            g.fillRoundedRectangle (bounds, Style::radiusSmall - 1.0f);
        }

        g.setFont (font);
        g.setColour (on || isHighlighted ? Style::text : Style::textSoft);
        g.drawFittedText (getButtonText(), getLocalBounds().reduced (3, 0), juce::Justification::centred, 1, 0.8f);
    }

private:
    ChoiceSelector& owner;
    const int index;
    juce::Font font;
};

ChoiceSelector::ChoiceSelector (juce::AudioProcessorValueTreeState& state, const char* parameterId, bool isVertical)
    : parameter (*state.getParameter (parameterId)),
      vertical (isVertical),
      attachment (parameter, [this] (float value) { parameterChanged (value); }, state.undoManager)
{
    setTitle (parameterName (parameter));

    const auto names = parameter.getAllValueStrings();

    for (int i = 0; i < names.size(); ++i)
        addAndMakeVisible (segments.add (new Segment (*this, names[i], i)));

    attachment.sendInitialUpdate();
}

ChoiceSelector::~ChoiceSelector() = default;

void ChoiceSelector::parameterChanged (float value)
{
    const auto index = juce::roundToInt (value);

    for (int i = 0; i < segments.size(); ++i)
        segments[i]->setToggleState (i == index, juce::dontSendNotification);
}

void ChoiceSelector::setDimmed (bool shouldBeDimmed)
{
    if (dimmed != shouldBeDimmed)
    {
        dimmed = shouldBeDimmed;
        repaint();

        for (auto* segment : segments)
            segment->repaint();
    }
}

juce::String ChoiceSelector::getStatusText() const
{
    return parameterName (parameter) + "\t" + parameter.getCurrentValueAsText();
}

void ChoiceSelector::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (Style::well);
    g.fillRoundedRectangle (bounds, Style::radiusSmall);
    g.setColour (Style::outline);
    g.drawRoundedRectangle (bounds, Style::radiusSmall, Style::outlineWidth);
}

void ChoiceSelector::resized()
{
    const auto count = segments.size();
    auto area = getLocalBounds();

    for (int i = 0; i < count; ++i)
    {
        if (vertical)
        {
            const auto height = area.getHeight() / (count - i);
            segments[i]->setBounds (area.removeFromTop (height));
        }
        else
        {
            const auto width = area.getWidth() / (count - i);
            segments[i]->setBounds (area.removeFromLeft (width));
        }
    }
}

//==============================================================================
FlatButton::FlatButton (const juce::String& buttonText, const juce::String& statusText)
    : juce::Button (buttonText), status (statusText), font (Style::semibold (11.5f))
{
    setTitle (buttonText);
    // The status line shows "name<TAB>value" from getStatusText() plus this description, so the
    // description must hold only the part after the tab, or the text would appear twice.
    setDescription (statusText.fromFirstOccurrenceOf ("\t", false, false));
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
}

void FlatButton::paintButton (juce::Graphics& g, bool isHighlighted, bool isDown)
{
    const auto bounds = getLocalBounds().toFloat().reduced (0.5f);
    const auto hot = isHighlighted || isDown;

    g.setColour (isDown ? Style::hover.brighter (0.05f) : (hot ? Style::hover : Style::raised));
    g.fillRoundedRectangle (bounds, Style::radiusSmall);
    g.setColour (hot ? Style::textDim : Style::outline.brighter (0.15f));
    g.drawRoundedRectangle (bounds, Style::radiusSmall, Style::outlineWidth);

    g.setFont (font);
    g.setColour (hot ? Style::text : Style::textSoft);
    g.drawFittedText (getButtonText(), getLocalBounds().reduced (6, 0), juce::Justification::centred, 1, 0.85f);
}

//==============================================================================
LookAndFeel::LookAndFeel()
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
    const auto size = (float) juce::jmin (w, h);
    g.setColour ((isMouseOver || isMouseDragging) ? Style::textSoft : Style::textDim.withAlpha (0.6f));

    for (float i = 0.3f; i < 1.0f; i += 0.3f)
        g.drawLine ((float) w - size * i, (float) h - 2.0f, (float) w - 2.0f, (float) h - size * i, 1.2f);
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

} // namespace ui
