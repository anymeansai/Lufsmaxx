#pragma once

#include <atomic>

#include <juce_audio_processors/juce_audio_processors.h>

#include "lufsmaxx/Settings.h"

/** The plug-in's parameters: IDs, layout, and the mapping to lufsmaxx::Settings.

    The IDs are permanent. Sessions and host automation refer to them, so never rename or reuse
    one; add new parameters with new IDs instead (and give them a higher version hint).
*/
namespace params
{

namespace id
{
    inline constexpr const char* gain            = "gain";
    inline constexpr const char* output          = "output";
    inline constexpr const char* link            = "link";             ///< "Gain Match"; UI behaviour only, see below
    inline constexpr const char* truePeak        = "truepeak";
    inline constexpr const char* character       = "character";        ///< shown as "Response" (the ID is permanent)
    inline constexpr const char* style           = "style";
    inline constexpr const char* liftOn          = "liftOn";
    inline constexpr const char* lift            = "lift";
    inline constexpr const char* clipOn          = "clipOn";
    inline constexpr const char* clipMix         = "clipMix";
    inline constexpr const char* clipShape       = "clipShape";
    inline constexpr const char* punchOn         = "punchOn";
    inline constexpr const char* punch           = "punch";
    inline constexpr const char* stereoTransient = "stereoTransient";
    inline constexpr const char* stereoSustain   = "stereoSustain";
    inline constexpr const char* stereoLink      = "stereoLink";       ///< UI behaviour only, see below
    inline constexpr const char* dc              = "dc";
    inline constexpr const char* delta           = "delta";
    inline constexpr const char* bypass          = "bypass";
}

/** Version hint of the parameters that shipped in the first release. Parameters added in a later
    release must use a higher number (Audio Unit hosts rely on this to keep automation in order). */
inline constexpr int versionHint = 1;

/** Choice names, in index order. The index is what lufsmaxx::Settings receives. */
juce::StringArray styleNames();        ///< Open, Balanced, Tight, Hard
juce::StringArray clipShapeNames();    ///< Low, Mid, High

/** Builds every parameter. Pass the result to the AudioProcessorValueTreeState constructor. */
juce::AudioProcessorValueTreeState::ParameterLayout createLayout();

/** "3.0 dB", "50 %", "Balanced": the parameter's current value as a host would show it. */
juce::String valueWithUnit (const juce::RangedAudioParameter& parameter);

/** Real-time access to the parameter values.

    Holds the atomics owned by the AudioProcessorValueTreeState, looked up once at construction.
    fill() only does atomic loads, so it is safe on the audio thread.

    Two parameters never reach the engine; they only tell the editor how its controls behave:

    - `link` (shown as "Gain Match", off by default): while on, dragging Gain moves Output by the
      same amount in the opposite direction, for level-matched comparison with Bypass. The editor
      does this while the user drags. Host automation of Gain never moves Output, so nothing in
      the processor reacts to it. Output is otherwise an ordinary control of its own.
    - `stereoLink`: while on, the two stereo sliders move together in the editor.
*/
class EngineSettings
{
public:
    explicit EngineSettings (const juce::AudioProcessorValueTreeState& state);

    /** Writes the current parameter values into `settings`. Percentages become 0..1 (Punch 0..2),
        choices become their index. Does not allocate or lock. */
    void fill (lufsmaxx::Settings& settings) const noexcept;

private:
    const std::atomic<float>* gain = nullptr;
    const std::atomic<float>* output = nullptr;
    const std::atomic<float>* truePeak = nullptr;
    const std::atomic<float>* character = nullptr;
    const std::atomic<float>* style = nullptr;
    const std::atomic<float>* liftOn = nullptr;
    const std::atomic<float>* lift = nullptr;
    const std::atomic<float>* clipOn = nullptr;
    const std::atomic<float>* clipMix = nullptr;
    const std::atomic<float>* clipShape = nullptr;
    const std::atomic<float>* punchOn = nullptr;
    const std::atomic<float>* punch = nullptr;
    const std::atomic<float>* stereoTransient = nullptr;
    const std::atomic<float>* stereoSustain = nullptr;
    const std::atomic<float>* dc = nullptr;
    const std::atomic<float>* delta = nullptr;
    const std::atomic<float>* bypass = nullptr;
};

} // namespace params
