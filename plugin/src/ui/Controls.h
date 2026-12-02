#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "Style.h"

/** The editor's controls. Every one is attached to a parameter of the
    AudioProcessorValueTreeState, so host automation, gestures and undo work, and every one has
    an accessible title (the parameter name).

    Mouse, the same everywhere:
    - drag to adjust; Shift (or Cmd/Ctrl) while dragging or scrolling for fine steps
    - double-click resets to the default; Alt-click does the same
    - double-click the value text to type a value
    - mouse wheel adjusts
*/
namespace ui
{

/** Something that has a line to show in the editor's status line while the mouse is over it:
    usually the control's name and its current value. */
struct StatusSource
{
    virtual ~StatusSource() = default;
    virtual juce::String getStatusText() const = 0;
};

//==============================================================================
/** A knob, a horizontal slider or a draggable number box for one float parameter, with its
    value shown as text (double-click the text to type a value). */
class ParamSlider final : public juce::Slider,
                          public StatusSource
{
public:
    enum class Kind
    {
        bigKnob,     ///< the Gain knob: value in the centre, gain reduction drawn around it
        knob,        ///< small knob with the value underneath
        linear,      ///< horizontal slider with the value at the right
        numberBox    ///< a box showing the value; drag up/down
    };

    ParamSlider (juce::AudioProcessorValueTreeState& state, const char* parameterId, Kind kind);
    ~ParamSlider() override;

    juce::RangedAudioParameter& getParameter() const noexcept   { return parameter; }

    /** Gain reduction (dB, >= 0) to draw around a big knob. Repaints only when it shows. */
    void setReduction (float reductionDb);

    /** Greys the value out while the module it belongs to is switched off. It stays usable. */
    void setDimmed (bool shouldBeDimmed);

    /** Width of the value text of a linear slider (default 46). */
    void setValueWidth (int width);

    /** Sets the value as one complete user gesture, as if it had been dragged there. */
    void setValueFromUser (double newValue);

    /** Where the knob, track and value text go; used by the LookAndFeel. */
    juce::Slider::SliderLayout getLayout() const;

    juce::String getStatusText() const override;

    //==============================================================================
    void paint (juce::Graphics&) override;
    void resized() override;
    void valueChanged() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseEnter (const juce::MouseEvent&) override   { repaint(); }
    void mouseExit (const juce::MouseEvent&) override    { repaint(); }

private:
    class ValueField;

    juce::Rectangle<float> knobArea() const;
    juce::Rectangle<int> fieldArea() const;
    void paintKnob (juce::Graphics&, bool big);
    void paintLinear (juce::Graphics&);
    void paintNumberBox (juce::Graphics&);

    juce::RangedAudioParameter& parameter;
    const Kind kind;
    std::unique_ptr<ValueField> field;
    juce::AudioProcessorValueTreeState::SliderAttachment attachment;

    juce::Path scratch;   // reused by paint: the Gain knob is redrawn every frame while limiting
    juce::Point<float> lastMousePosition, virtualMousePosition;
    int valueWidth = 46;
    float reductionDb = 0.0f;
    juce::String reductionText { "GR 0.0 dB" };
    bool dimmed = false;
    juce::Font reductionFont, scaleFont;
    juce::String scaleLow, scaleHigh;   // labels at the ends of the big knob's scale

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ParamSlider)
};

//==============================================================================
/** An on/off switch for a bool parameter. */
class ParamToggle final : public juce::ToggleButton,
                          public StatusSource
{
public:
    enum class Kind
    {
        pill,      ///< rounded button with a light and its name
        check,     ///< a light and its name, no box (small switches)
        power,     ///< a module's on/off switch: a power symbol
        chain,     ///< a link symbol (the stereo link)
        bypass     ///< the header's Bypass button
    };

    ParamToggle (juce::AudioProcessorValueTreeState& state, const char* parameterId, Kind kind,
                 const juce::String& caption = {});

    juce::RangedAudioParameter& getParameter() const noexcept   { return parameter; }

    juce::String getStatusText() const override;
    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    juce::RangedAudioParameter& parameter;
    const Kind kind;
    juce::Font font;
    juce::AudioProcessorValueTreeState::ButtonAttachment attachment;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ParamToggle)
};

//==============================================================================
/** A row (or column) of segments for a choice parameter: one segment per choice. */
class ChoiceSelector final : public juce::Component,
                             public StatusSource
{
public:
    ChoiceSelector (juce::AudioProcessorValueTreeState& state, const char* parameterId, bool vertical);
    ~ChoiceSelector() override;

    void setDimmed (bool shouldBeDimmed);

    juce::String getStatusText() const override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class Segment;

    void parameterChanged (float newValue);

    juce::RangedAudioParameter& parameter;
    const bool vertical;
    juce::OwnedArray<Segment> segments;
    juce::ParameterAttachment attachment;
    bool dimmed = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChoiceSelector)
};

//==============================================================================
/** A small text button (About, Reset). */
class FlatButton final : public juce::Button,
                         public StatusSource
{
public:
    FlatButton (const juce::String& text, const juce::String& statusText);

    // Name only: the detail after the tab is the description, which the status line adds itself.
    juce::String getStatusText() const override   { return status.upToFirstOccurrenceOf ("\t", false, false); }
    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    juce::String status;
    juce::Font font;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FlatButton)
};

//==============================================================================
/** The editor's LookAndFeel: colours, the embedded font for labels and text editors, the
    corner resizer, and the slider layout of ParamSlider. */
class LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    LookAndFeel();

    juce::Slider::SliderLayout getSliderLayout (juce::Slider&) override;
    juce::Font getLabelFont (juce::Label&) override;
    void drawCornerResizer (juce::Graphics&, int w, int h, bool isMouseOver, bool isMouseDragging) override;
    void fillTextEditorBackground (juce::Graphics&, int width, int height, juce::TextEditor&) override;
    void drawTextEditorOutline (juce::Graphics&, int width, int height, juce::TextEditor&) override;
};

} // namespace ui
