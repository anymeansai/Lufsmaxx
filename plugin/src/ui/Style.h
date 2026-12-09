#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include "Ember.h"

/** The LufsMaxx side of the look.

    The look itself is Ember (Ember.h), which every AnyMeans Audio plug-in shares. This file gives
    the parts of LufsMaxx that are laid out like ordinary dialogs (the About and settings panel,
    the licence screens, prompts) a small set of colours, fonts and radii taken from it, and hands
    Ember the fonts embedded in this plug-in.

    All sizes are in editor units: the editor is laid out at its base size and scaled as a whole,
    so a component never needs to know the current zoom. Building a Font allocates: in paint code
    that runs every frame, use Font objects that were made once (for example in a constructor).
*/
namespace ui
{

struct Style
{
    //==============================================================================
    // Surfaces, darkest first.
    static inline const juce::Colour background  { 0xff0c0d11 };   ///< behind everything; text on accent fills
    static inline const juce::Colour well        { 0xff07080a };   ///< inside text fields
    static inline const juce::Colour panel       { 0xff171a20 };   ///< dialog cards
    static inline const juce::Colour raised      { 0xff22252d };   ///< disabled buttons
    static inline const juce::Colour hover       { 0xff2c303a };
    static inline const juce::Colour outline     { 0xff2b2f39 };

    // Text.
    static inline const juce::Colour text        { 0xffe8ebf2 };   ///< values, titles
    static inline const juce::Colour textSoft    { 0xffb4bac8 };   ///< body text
    static inline const juce::Colour textDim     { 0xff98a0b2 };   ///< captions

    // Light.
    static inline const juce::Colour accent      { 0xfff9a13a };   ///< the ember: active states, primary buttons
    static inline const juce::Colour accentSoft  { 0x59f9a13a };

    //==============================================================================
    static constexpr float radiusSmall = 4.0f;    ///< text fields
    static constexpr float radius      = 6.0f;    ///< keys
    static constexpr float radiusLarge = 12.0f;   ///< dialog cards

    static constexpr float outlineWidth = 1.0f;

    //==============================================================================
    /** Space Grotesk Regular / SemiBold at a JUCE font height of `height` editor units, for
        dialog text. (Controls and displays use ember::label() and ember::mono() instead.) */
    static juce::Font regular (float height);
    static juce::Font semibold (float height);

    /** The caption face: SemiBold with letter spacing, meant for UPPERCASE text. */
    static juce::Font caption (float height = 10.0f);

    /** Keeps the embedded typefaces loaded. The editor holds one for its lifetime so that fonts
        are not loaded again for every component; anything else may hold one too. */
    using Typefaces = ember::Typefaces;

    /** A dialog card: the panel colour with a lit top edge and a deep shadow. */
    static void drawCard (juce::Graphics&, juce::Rectangle<float> bounds);
};

} // namespace ui
