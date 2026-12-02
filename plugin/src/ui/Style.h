#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

/** The LufsMaxx look, shared by every editor component (and by the licence screens).

    All sizes are in editor units: the editor is laid out at its base size of 900 x 540 and the
    whole thing is scaled as one, so a component never needs to know the current zoom.

    Colours: dark and calm, with one vivid accent (`accent`) kept for what matters: gain
    reduction and things that are switched on. Text colours keep a contrast of at least 4.5:1
    against `panel` and `raised`.

    Fonts come from Inter (SIL Open Font License, see plugin/assets/fonts), embedded in the
    binary, so nothing depends on the fonts installed on the system. Building a Font allocates:
    in paint code that runs every frame, use Font objects that were made once (for example in a
    constructor).
*/
namespace ui
{

struct Style
{
    //==============================================================================
    // Surfaces, darkest first.
    static inline const juce::Colour background  { 0xff0b0d10 };   ///< behind the panels
    static inline const juce::Colour well        { 0xff0e1014 };   ///< inside displays and meters
    static inline const juce::Colour panel       { 0xff14171c };   ///< main panels
    static inline const juce::Colour raised      { 0xff1b1f25 };   ///< cards, boxes, buttons
    static inline const juce::Colour hover       { 0xff232831 };   ///< raised surface under the mouse
    static inline const juce::Colour outline     { 0xff262b33 };
    static inline const juce::Colour grid        { 0xff1d2229 };   ///< scale lines inside displays
    static inline const juce::Colour track       { 0xff2c323b };   ///< unfilled part of knobs and sliders

    // Text.
    static inline const juce::Colour text        { 0xffe8ebef };   ///< values, titles
    static inline const juce::Colour textSoft    { 0xffaab2bd };   ///< secondary values
    static inline const juce::Colour textDim     { 0xff8d96a2 };   ///< captions and scale labels

    // Signal.
    static inline const juce::Colour accent      { 0xffff5a36 };   ///< gain reduction, active states
    static inline const juce::Colour accentSoft  { 0x59ff5a36 };   ///< fills under accent lines
    static inline const juce::Colour level       { 0xff5d8fbb };   ///< output level
    static inline const juce::Colour levelBright { 0xffa6c8e8 };   ///< level outlines, peak marks
    static inline const juce::Colour levelDim    { 0xff2a3d4e };   ///< input level behind the output
    static inline const juce::Colour valueArc    { 0xffd3d9e1 };   ///< knob and slider value

    //==============================================================================
    static constexpr float radiusSmall = 3.0f;    ///< buttons, boxes, meters
    static constexpr float radius      = 6.0f;    ///< cards
    static constexpr float radiusLarge = 9.0f;    ///< main panels, About panel

    static constexpr float outlineWidth = 1.0f;

    //==============================================================================
    /** Inter Regular / SemiBold at `height` editor units. */
    static juce::Font regular (float height);
    static juce::Font semibold (float height);

    /** The caption face: SemiBold with a little letter spacing, meant for UPPERCASE text. */
    static juce::Font caption (float height = 10.0f);

    /** Keeps the embedded typefaces loaded. The editor holds one for its lifetime so that fonts
        are not loaded again for every component; anything else may hold one too. */
    struct Typefaces
    {
        Typefaces();

        juce::Typeface::Ptr regular, semibold;
    };
};

} // namespace ui
