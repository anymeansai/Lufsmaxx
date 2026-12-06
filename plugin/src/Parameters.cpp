#include "Parameters.h"

#include <cmath>

namespace params
{

namespace
{
    juce::ParameterID pid (const char* identifier)    { return { identifier, versionHint }; }

    //==============================================================================
    // Text conversion. The unit is the parameter's label, so hosts show "3.0 dB" or "50 %"
    // without the unit being repeated; the value text itself is just the number.

    juce::String numberToText (float value, int decimals, int maxLength)
    {
        juce::String text;

        if (decimals <= 0)
        {
            text = juce::String (juce::roundToInt (value));
        }
        else
        {
            // Avoid "-0.0" for tiny negative values.
            if (std::abs (value) < 0.5f * std::pow (10.0f, (float) -decimals))
                value = 0.0f;

            text = juce::String (value, decimals);
        }

        return maxLength > 0 ? text.substring (0, maxLength) : text;
    }

    /** Reads the leading number of what a user typed: "3", "3.5 dB", "+3,5dB", " 50 %". */
    float textToNumber (const juce::String& text, float fallback)
    {
        const auto cleaned = text.trim()
                                 .replaceCharacter (',', '.')
                                 .replaceCharacter ((juce::juce_wchar) 0x2212, '-');   // typographic minus

        if (! cleaned.containsAnyOf ("0123456789"))
            return fallback;

        const auto value = cleaned.getFloatValue();
        return std::isfinite (value) ? value : fallback;
    }

    //==============================================================================
    std::unique_ptr<juce::AudioParameterFloat> makeFloat (const char* identifier,
                                                          const juce::String& name,
                                                          float minimum,
                                                          float maximum,
                                                          float step,
                                                          float defaultValue,
                                                          const juce::String& unit,
                                                          int decimals)
    {
        auto attributes = juce::AudioParameterFloatAttributes()
                              .withLabel (unit)
                              .withStringFromValueFunction ([decimals] (float value, int maxLength)
                                                            {
                                                                return numberToText (value, decimals, maxLength);
                                                            })
                              .withValueFromStringFunction ([defaultValue] (const juce::String& text)
                                                            {
                                                                return textToNumber (text, defaultValue);
                                                            });

        return std::make_unique<juce::AudioParameterFloat> (pid (identifier),
                                                            name,
                                                            juce::NormalisableRange<float> (minimum, maximum, step),
                                                            defaultValue,
                                                            attributes);
    }

    std::unique_ptr<juce::AudioParameterBool> makeBool (const char* identifier,
                                                        const juce::String& name,
                                                        bool defaultValue,
                                                        bool automatable = true)
    {
        return std::make_unique<juce::AudioParameterBool> (pid (identifier),
                                                           name,
                                                           defaultValue,
                                                           juce::AudioParameterBoolAttributes().withAutomatable (automatable));
    }

    std::unique_ptr<juce::AudioParameterChoice> makeChoice (const char* identifier,
                                                            const juce::String& name,
                                                            const juce::StringArray& choices,
                                                            int defaultIndex)
    {
        auto attributes = juce::AudioParameterChoiceAttributes()
                              .withStringFromValueFunction ([choices] (int index, int maxLength)
                                                            {
                                                                const auto text = choices[juce::jlimit (0, choices.size() - 1, index)];
                                                                return maxLength > 0 ? text.substring (0, maxLength) : text;
                                                            })
                              .withValueFromStringFunction ([choices, defaultIndex] (const juce::String& text)
                                                            {
                                                                const auto trimmed = text.trim();
                                                                const auto byName = choices.indexOf (trimmed, true);

                                                                if (byName >= 0)
                                                                    return byName;

                                                                // Some hosts send the index instead of the name.
                                                                if (trimmed.isNotEmpty() && trimmed.containsOnly ("0123456789"))
                                                                    return juce::jlimit (0, choices.size() - 1, trimmed.getIntValue());

                                                                return defaultIndex;
                                                            });

        return std::make_unique<juce::AudioParameterChoice> (pid (identifier), name, choices, defaultIndex, attributes);
    }

    //==============================================================================
    // Real-time helpers.

    float load (const std::atomic<float>* value) noexcept
    {
        return value->load (std::memory_order_relaxed);
    }

    bool isOn (const std::atomic<float>* value) noexcept
    {
        return load (value) >= 0.5f;
    }

    /** Clamp that also turns NaN into `low`, so a misbehaving host cannot push a NaN into the engine. */
    float limited (float value, float low, float high) noexcept
    {
        return value >= low ? (value <= high ? value : high) : low;
    }

    int choiceIndex (const std::atomic<float>* value, int numChoices) noexcept
    {
        return (int) limited (std::round (load (value)), 0.0f, (float) (numChoices - 1));
    }

    constexpr int numStyles = 4;
    constexpr int numClipShapes = 3;
}

//==============================================================================
juce::StringArray styleNames()        { return { "Open", "Balanced", "Tight", "Hard" }; }
juce::StringArray clipShapeNames()    { return { "Low", "Mid", "High" }; }

juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
{
    jassert (styleNames().size() == numStyles && clipShapeNames().size() == numClipShapes);

    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    //                    ID                   name                    min     max     step   default  unit  decimals
    layout.add (makeFloat  (id::gain,            "Gain",                 0.0f,   20.0f,  0.01f,  0.0f,   "dB", 2));
    layout.add (makeFloat  (id::output,          "Output",               -20.0f, 0.0f,   0.01f,  -0.1f,  "dB", 2));
    layout.add (makeBool   (id::link,            "Gain Match",           false,  false));
    layout.add (makeBool   (id::truePeak,        "True Peak",            false));
    layout.add (makeFloat  (id::character,       "Character",            0.0f,   10.0f,  0.01f,  2.0f,   "",   2));
    layout.add (makeChoice (id::style,           "Style",                styleNames(), 1));
    layout.add (makeBool   (id::liftOn,          "Lift",                 false));
    layout.add (makeFloat  (id::lift,            "Lift Amount",          0.0f,   10.0f,  0.1f,   0.0f,   "dB", 1));
    layout.add (makeBool   (id::clipOn,          "Soft Clip",            false));
    layout.add (makeFloat  (id::clipMix,         "Soft Clip Mix",        0.0f,   100.0f, 1.0f,   0.0f,   "%",  0));
    layout.add (makeChoice (id::clipShape,       "Soft Clip Shape",      clipShapeNames(), 1));
    layout.add (makeBool   (id::punchOn,         "Punch",                false));
    layout.add (makeFloat  (id::punch,           "Punch Amount",         0.0f,   200.0f, 1.0f,   0.0f,   "%",  0));
    layout.add (makeFloat  (id::stereoTransient, "Stereo Transient",     0.0f,   100.0f, 1.0f,   0.0f,   "%",  0));
    layout.add (makeFloat  (id::stereoSustain,   "Stereo Sustain",       0.0f,   100.0f, 1.0f,   0.0f,   "%",  0));
    layout.add (makeBool   (id::stereoLink,      "Link Stereo Amounts",  true,   false));
    layout.add (makeBool   (id::dc,              "DC Filter",            false));
    layout.add (makeBool   (id::delta,           "Delta",                false));
    layout.add (makeBool   (id::bypass,          "Bypass",               false));

    return layout;
}

juce::String valueWithUnit (const juce::RangedAudioParameter& parameter)
{
    const auto text = parameter.getCurrentValueAsText();
    const auto unit = parameter.getLabel();

    return unit.isEmpty() ? text : text + " " + unit;
}

//==============================================================================
EngineSettings::EngineSettings (const juce::AudioProcessorValueTreeState& state)
    : gain            (state.getRawParameterValue (id::gain)),
      output          (state.getRawParameterValue (id::output)),
      truePeak        (state.getRawParameterValue (id::truePeak)),
      character       (state.getRawParameterValue (id::character)),
      style           (state.getRawParameterValue (id::style)),
      liftOn          (state.getRawParameterValue (id::liftOn)),
      lift            (state.getRawParameterValue (id::lift)),
      clipOn          (state.getRawParameterValue (id::clipOn)),
      clipMix         (state.getRawParameterValue (id::clipMix)),
      clipShape       (state.getRawParameterValue (id::clipShape)),
      punchOn         (state.getRawParameterValue (id::punchOn)),
      punch           (state.getRawParameterValue (id::punch)),
      stereoTransient (state.getRawParameterValue (id::stereoTransient)),
      stereoSustain   (state.getRawParameterValue (id::stereoSustain)),
      dc              (state.getRawParameterValue (id::dc)),
      delta           (state.getRawParameterValue (id::delta)),
      bypass          (state.getRawParameterValue (id::bypass))
{
    jassert (gain != nullptr && output != nullptr && truePeak != nullptr && character != nullptr
             && style != nullptr && liftOn != nullptr && lift != nullptr && clipOn != nullptr
             && clipMix != nullptr && clipShape != nullptr && punchOn != nullptr && punch != nullptr
             && stereoTransient != nullptr && stereoSustain != nullptr && dc != nullptr
             && delta != nullptr && bypass != nullptr);
}

void EngineSettings::fill (lufsmaxx::Settings& s) const noexcept
{
    s.gainDb    = limited (load (gain), 0.0f, 20.0f);
    s.outputDb  = limited (load (output), -20.0f, 0.0f);
    s.truePeak  = isOn (truePeak);
    s.character = limited (load (character), 0.0f, 10.0f);
    s.style     = choiceIndex (style, numStyles);

    s.liftOn = isOn (liftOn);
    s.liftDb = limited (load (lift), 0.0f, 10.0f);

    s.softClipOn    = isOn (clipOn);
    s.softClipMix   = limited (load (clipMix) * 0.01f, 0.0f, 1.0f);
    s.softClipShape = choiceIndex (clipShape, numClipShapes);

    s.punchOn = isOn (punchOn);
    s.punch   = limited (load (punch) * 0.01f, 0.0f, 2.0f);

    s.stereoIndTransient = limited (load (stereoTransient) * 0.01f, 0.0f, 1.0f);
    s.stereoIndSustain   = limited (load (stereoSustain) * 0.01f, 0.0f, 1.0f);

    s.dcFilter = isOn (dc);
    s.delta    = isOn (delta);
    s.bypass   = isOn (bypass);
}

} // namespace params
