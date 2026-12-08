#include "Descriptions.h"

#include <array>

#include "Parameters.h"

namespace descriptions
{

namespace
{
    // Keep every text under about 160 characters: it is read in a tooltip, at a glance.
    // Facts behind the wording (docs/DESIGN.md and the fitted tuning in dsp/src/FittedTuning.cpp):
    // - Style caps how slow the speed selector may go: Open no cap, Balanced/Tight/Hard ever lower.
    // - Soft Clip shapes drive the clipper by +1.5 / +3.7 / +6 dB; the knee starts ever earlier
    //   (High: from the first dB), so more saturation.
    // - Lift: full boost below about -15 dB under the ceiling, none near it, a small dip on loud parts.
    // - Crossovers at about 120 Hz, 1.4 kHz and 6.8 kHz.
    constexpr std::array table
    {
        //==========================================================================================
        // Parameters
        Description { params::id::gain, "Gain",
            "Pushes the mix into the limiter. Every dB makes the master louder until peaks reach the ceiling; "
            "past that, watch the reduction meter." },

        Description { params::id::output, "Output",
            "Final level and peak ceiling. Nothing leaves louder than this. -0.1 dB suits most masters; "
            "-1 dB with True Peak on for streaming." },

        Description { params::id::link, "Gain Match",
            "For fair comparisons: while on, raising Gain lowers Output by the same amount, so you hear "
            "the limiting, not just more level. Off for mastering." },

        Description { params::id::truePeak, "True Peak",
            "Also catches peaks that form between samples when the file is converted or encoded. "
            "Use for streaming and MP3/AAC; costs a little loudness." },

        Description { params::id::character, "Response",
            "How quickly the limiter reacts and recovers. Fast (low): dense and loud, with some grit. Slow "
            "(high): smoother and more open. 2 is a good start." },

        Description { params::id::style, "Style",
            "Sets how slow the limiter's smoothing may get, from Open (slowest, most natural) to Hard "
            "(always fast, closest to a clipper)." },

        Description { params::id::liftOn, "Lift On/Off",
            "Switches Lift in or out. Lift raises quiet passages before limiting, so soft parts sit closer "
            "to the loud ones." },

        Description { params::id::lift, "Lift Amount",
            "How far quiet passages are raised, up to 10 dB; loud moments dip slightly. 1-3 dB evens out "
            "verses and choruses without flattening them." },

        Description { params::id::clipOn, "Soft Clip On/Off",
            "Switches the soft clipper in or out. It rounds off peaks before the limiter, so the limiter "
            "works less and stays smoother." },

        Description { params::id::clipMix, "Soft Clip Mix",
            "Blend of clean (0 %) and clipped (100 %) signal. More mix adds warmth and density and takes "
            "more load off the limiter." },

        Description { params::id::clipShape, "Soft Clip Shape",
            "How hard the clipper is driven: Low, Mid or High. More drive starts the bend earlier, for more "
            "saturation and loudness." },

        Description { params::id::punchOn, "Punch On/Off",
            "Switches Punch in or out. Punch gives back the attack that heavy limiting takes from drums "
            "and other transients." },

        Description { params::id::punch, "Punch Amount",
            "How much snap is restored on hits where the limiter is working, 0-200 %. Quiet parts are "
            "untouched. Try 30-80 % on dense drums." },

        Description { params::id::stereoTransient, "Stereo Transient",
            "How separately left and right are limited on hits. 0 % keeps the image steady; more is "
            "louder but can nudge hits sideways." },

        Description { params::id::stereoSustain, "Stereo Sustain",
            "How separately left and right are limited on held sounds. 0 % keeps the image steady; more "
            "keeps wide pads wide but can make them wander." },

        Description { params::id::stereoLink, "Link Stereo",
            "Moves Stereo Transient and Stereo Sustain together. Switch off to set hits and held sounds "
            "separately." },

        Description { params::id::dc, "DC Filter",
            "Removes DC offset, an inaudible shift of the waveform that wastes headroom and can click at "
            "edits. Only affects content below about 1 Hz." },

        Description { params::id::delta, "Delta",
            "Plays only the difference the processing makes, so you hear exactly what is taken away or "
            "added. Switch off before you bounce." },

        Description { params::id::bypass, "Bypass",
            "Plays the unprocessed mix, still in time with the session. Turn on Gain Match first to "
            "compare at equal loudness." },

        //==========================================================================================
        // Style options
        Description { "style.open", "Style: Open",
            "Lets the limiter use its slowest, gentlest recovery when the music allows. Most natural; for "
            "acoustic, jazz, classical and dynamic mixes." },

        Description { "style.balanced", "Style: Balanced",
            "Allows moderately slow recovery: steady level without pumping. The all-round choice; start "
            "here for most mixes." },

        Description { "style.tight", "Style: Tight",
            "Keeps recovery fairly quick, so the level stays dense and controlled. For pop, rock and "
            "electronic music that should sound forward." },

        Description { "style.hard", "Style: Hard",
            "Always recovers fast and behaves closest to a clipper: most loudness and bite, with an "
            "audible edge. For aggressive, very loud masters." },

        //==========================================================================================
        // Soft Clip shape options
        Description { "clipShape.low", "Soft Clip: Low",
            "Drives the clipper +1.5 dB and bends only the top few dB of peaks. Clean and nearly "
            "invisible; tames spikes without colour." },

        Description { "clipShape.mid", "Soft Clip: Mid",
            "Drives the clipper +3.7 dB with a wider bend: gentle warmth on peaks and clearly less work "
            "for the limiter. A good default." },

        Description { "clipShape.high", "Soft Clip: High",
            "Drives the clipper +6 dB and bends from low levels up: rich saturation and the most density. "
            "Use a lower Mix if it gets gritty." },

        //==========================================================================================
        // Presets
        Description { key::presetMenu, "Presets",
            "Choose a factory starting point or one of your own presets. Afterwards set Gain to suit "
            "your mix." },

        Description { key::presetPrevious, "Previous Preset",
            "Loads the preset before this one in the list." },

        Description { key::presetNext, "Next Preset",
            "Loads the preset after this one in the list." },

        Description { key::presetSave, "Save Preset",
            "Overwrites your current preset with the settings you have now. Factory presets cannot be "
            "overwritten; use Save As." },

        Description { key::presetSaveAs, "Save Preset As",
            "Saves the current settings as a new preset of your own, under a name you choose." },

        Description { key::presetRename, "Rename Preset",
            "Gives your current preset a new name." },

        Description { key::presetDelete, "Delete Preset",
            "Removes your current preset from the list and moves its file to the trash. The settings "
            "stay as they are." },

        Description { key::presetReveal, "Show Preset Folder",
            "Opens the folder that holds your presets, to back them up or share them with other "
            "computers." },

        Description { key::presetModified, "Modified",
            "The settings have changed since this preset was loaded. Save to keep them, or reload the "
            "preset to go back." },

        //==========================================================================================
        // Loudness
        Description { key::loudnessReset, "Reset Loudness",
            "Clears Integrated loudness and True Peak Max and starts measuring again from now." },

        Description { key::loudnessAutoReset, "Auto Reset",
            "Restarts the loudness measurement each time playback starts, so every pass is measured on "
            "its own. Switch off to keep one long reading." },

        //==========================================================================================
        // Views
        Description { key::viewCompact, "Compact View",
            "Shrinks the window to a small panel of knobs. Every control can still be switched and "
            "adjusted." },

        Description { key::viewExpand, "Full View",
            "Returns to the full window with the spectrum, history and loudness displays." },

        Description { key::viewSpectrum, "Spectrum",
            "Frequency content of the output, with how far each of the four bands is being turned down "
            "right now." },

        Description { key::viewHistory, "History",
            "The last seconds scrolling by: input and output level with gain reduction. Shows where "
            "and how hard the limiter worked." },

        Description { key::historyMarks, "Reduction Peaks",
            "Labels on passing peaks: the deepest and the lightest gain reduction in recent seconds, "
            "in dB." },

        //==========================================================================================
        // Meters
        Description { key::meterInput, "Input",
            "Peak level after Gain, per channel. Above 0 dB the limiter has to bring it down." },

        Description { key::meterOutput, "Output",
            "Peak level leaving the plug-in, per channel. It never goes above the Output setting." },

        Description { key::meterReduction, "Gain Reduction",
            "How far the level is being pulled down right now. Brief 1-3 dB dips are usually clean; "
            "constant deep reduction flattens the mix." },

        Description { key::meterCatch, "Catch",
            "Reduction by the final safety limiter, which takes whatever the band stage left above the "
            "ceiling. Mostly brief and small." },

        Description { key::meterBands, "Band Reduction",
            "How far each frequency band is turned down. Uneven bars mean the limiter is also shaping "
            "the tone a little." },

        Description { key::meterBand0, "Low Band",
            "Reduction below about 120 Hz: kick and bass. Steady deep reduction here can make the low end "
            "pump; try less Gain." },

        Description { key::meterBand1, "Low Mid Band",
            "Reduction from about 120 Hz to 1.4 kHz: body of vocals, snare and guitars." },

        Description { key::meterBand2, "High Mid Band",
            "Reduction from about 1.4 to 6.8 kHz: presence and attack. Heavy work here can dull "
            "vocals and snare crack." },

        Description { key::meterBand3, "High Band",
            "Reduction above about 6.8 kHz: cymbals, air and sibilance." },

        Description { key::meterLift, "Lift",
            "How much Lift is raising quiet material right now." },

        Description { key::meterSpeed, "Recovery",
            "How slowly the limiter is letting go right now: more lit steps, slower. Response and Style "
            "set the range; the music playing picks the spot." },

        Description { key::meterMomentary, "Momentary",
            "Loudness of the last 0.4 seconds in LUFS. Follows the music moment to moment." },

        Description { key::meterShortTerm, "Short-Term",
            "Loudness of the last 3 seconds in LUFS. Good for comparing sections such as verse and "
            "chorus." },

        Description { key::meterIntegrated, "Integrated",
            "Average loudness since the last reset, in LUFS (BS.1770). The figure streaming services "
            "use to set their playback level." },

        Description { key::meterTruePeak, "True Peak Max",
            "Highest peak since the last reset, including peaks between samples, in dBTP. Keep it under "
            "-1 dBTP for streaming." },
    };

    const char* const bandKeys[] = { key::meterBand0, key::meterBand1, key::meterBand2, key::meterBand3 };
}

//==============================================================================
const Description* find (std::string_view wanted) noexcept
{
    for (const auto& entry : table)
        if (wanted == entry.key)
            return &entry;

    return nullptr;
}

juce::String title (std::string_view key)
{
    const auto* entry = find (key);
    return entry != nullptr ? juce::String::fromUTF8 (entry->title) : juce::String();
}

juce::String text (std::string_view key)
{
    const auto* entry = find (key);
    return entry != nullptr ? juce::String::fromUTF8 (entry->text) : juce::String();
}

juce::String tooltip (std::string_view key)
{
    const auto* entry = find (key);

    if (entry == nullptr)
        return {};

    return juce::String::fromUTF8 (entry->title) + "\n" + juce::String::fromUTF8 (entry->text);
}

juce::String choiceKey (std::string_view parameterId, int index)
{
    juce::StringArray names;

    if (parameterId == params::id::style)
        names = params::styleNames();
    else if (parameterId == params::id::clipShape)
        names = params::clipShapeNames();

    if (! juce::isPositiveAndBelow (index, names.size()))
        return {};

    return juce::String (parameterId.data(), parameterId.size()) + "." + names[index].toLowerCase();
}

const char* bandMeterKey (int band) noexcept
{
    return juce::isPositiveAndBelow (band, (int) std::size (bandKeys)) ? bandKeys[band] : key::meterBands;
}

std::span<const Description> all() noexcept
{
    return { table.data(), table.size() };
}

} // namespace descriptions
