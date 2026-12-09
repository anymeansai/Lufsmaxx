#pragma once

#include <span>
#include <string_view>

#include <juce_core/juce_core.h>

/** Hover help for every control, choice option, meter and tool of the editor.

    One table (Descriptions.cpp) holds a short title and a one- or two-sentence explanation in
    mixing language for each key:

    - every parameter, keyed by its ID (params::id::gain, params::id::style, ...);
    - every choice option, keyed "<parameter id>.<option name in lower case>": "style.open",
      "style.balanced", "style.tight", "style.hard", "clipShape.low", "clipShape.mid",
      "clipShape.high" (choiceKey() builds these);
    - every tool that is not a parameter: the constants in descriptions::key below.

    Typical use in the editor:

        slider.setTooltip (descriptions::tooltip (params::id::gain));
        item.setTooltip (descriptions::tooltip (descriptions::choiceKey (params::id::style, 2)));
        resetButton.setTooltip (descriptions::tooltip (descriptions::key::loudnessReset));

    Message thread or any thread: the table is constant data.
*/
namespace descriptions
{

struct Description
{
    const char* key;     ///< see above
    const char* title;   ///< a few words, e.g. "Soft Clip Shape: Mid"
    const char* text;    ///< what it does to the sound and when to use it (at most ~160 characters)
};

/** Keys of everything that is not a parameter. */
namespace key
{
    // Presets
    inline constexpr const char* presetMenu      = "preset.menu";
    inline constexpr const char* presetPrevious  = "preset.previous";
    inline constexpr const char* presetNext      = "preset.next";
    inline constexpr const char* presetSave      = "preset.save";
    inline constexpr const char* presetSaveAs    = "preset.saveAs";
    inline constexpr const char* presetRename    = "preset.rename";
    inline constexpr const char* presetDelete    = "preset.delete";
    inline constexpr const char* presetReveal    = "preset.reveal";
    inline constexpr const char* presetModified  = "preset.modified";

    // Loudness
    inline constexpr const char* loudnessReset     = "loudness.reset";
    inline constexpr const char* loudnessAutoReset = "loudness.autoReset";

    // Views
    inline constexpr const char* viewCompact   = "view.compact";    ///< switch to the small window
    inline constexpr const char* viewExpand    = "view.expand";     ///< back to the full window
    inline constexpr const char* viewSpectrum  = "view.spectrum";   ///< spectrum with per-band reduction
    inline constexpr const char* viewHistory   = "view.history";    ///< scrolling level / reduction graph
    inline constexpr const char* historyMarks  = "view.historyMarks"; ///< the deepest / lightest reduction labels

    // Meters
    inline constexpr const char* meterInput      = "meter.input";
    inline constexpr const char* meterOutput     = "meter.output";
    inline constexpr const char* meterReduction  = "meter.reduction";   ///< total gain reduction
    inline constexpr const char* meterCatch      = "meter.catch";       ///< final safety limiter
    inline constexpr const char* meterBands      = "meter.bands";       ///< the four band meters as a group
    inline constexpr const char* meterBand0      = "meter.band0";       ///< Low
    inline constexpr const char* meterBand1      = "meter.band1";       ///< Low Mid
    inline constexpr const char* meterBand2      = "meter.band2";       ///< High Mid
    inline constexpr const char* meterBand3      = "meter.band3";       ///< High
    inline constexpr const char* meterLift       = "meter.lift";
    inline constexpr const char* meterSpeed      = "meter.speed";
    inline constexpr const char* meterMomentary  = "meter.momentary";
    inline constexpr const char* meterShortTerm  = "meter.shortTerm";
    inline constexpr const char* meterIntegrated = "meter.integrated";
    inline constexpr const char* meterTruePeak   = "meter.truePeak";
}

/** The entry for `key`, or nullptr if there is none. */
const Description* find (std::string_view key) noexcept;

/** Title / text of `key`; empty if there is no entry. */
juce::String title (std::string_view key);
juce::String text (std::string_view key);

/** Ready for setTooltip(): "Title\nText". Empty if there is no entry. */
juce::String tooltip (std::string_view key);

/** Key of choice option `index` of a choice parameter: choiceKey ("style", 0) == "style.open".
    Empty for an index out of range or a parameter that is not a choice. */
juce::String choiceKey (std::string_view parameterId, int index);

/** Key of band meter 0..3 (meter.band0 ... meter.band3). */
const char* bandMeterKey (int band) noexcept;

/** Every entry, in table order (for tests and help pages). */
std::span<const Description> all() noexcept;

} // namespace descriptions
