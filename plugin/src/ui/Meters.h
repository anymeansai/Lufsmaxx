#pragma once

#include <array>
#include <cstdint>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Controls.h"
#include "MeterBridge.h"

/** The editor's displays. None of them reads the MeterBridge's held meter frame itself (that
    must happen in one place, see MeterBridge::readFrame): the editor's timer collects it and
    hands it to update(). Each display repaints only when what it shows has changed, and paint()
    builds no strings, fonts or new paths. */
namespace ui
{

/** Scrolling history of the last 8 seconds: output level (and the input level behind it) from
    the bottom, gain reduction from the top, on one dB scale. */
class HistoryView final : public juce::Component,
                          public StatusSource
{
public:
    explicit HistoryView (MeterBridge& bridge);

    /** Reads the points produced since the last call; repaints if there were any. */
    void update();

    /** The Output setting, drawn as a line when it is below 0 dB. */
    void setCeilingDb (float ceilingDb);

    juce::String getStatusText() const override;
    void paint (juce::Graphics&) override;
    void resized() override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

    static constexpr float seconds = 8.0f;
    static constexpr float scaleGutter = 26.0f;
    static constexpr float rangeDb = 36.0f;

private:
    int shownPoints() const noexcept;

    MeterBridge& bridge;
    std::uint32_t readPosition = 0;

    static constexpr int capacity = 2048;
    std::array<MeterBridge::HistoryPoint, capacity> ring {};
    std::array<MeterBridge::HistoryPoint, 128> incoming {};
    int ringWrite = 0, ringCount = 0;

    float ceilingDb = 0.0f;

    juce::Path inputArea, outputArea, outputLine, reductionArea, reductionLine;
    juce::Font scaleFont;
    juce::StringArray scaleLabels;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HistoryView)
};

//==============================================================================
/** Four slim meters for the gain reduction of each band, drawn from the top. */
class BandMeters final : public juce::Component,
                         public StatusSource
{
public:
    BandMeters();

    /** `bandReductionDb` holds lufsmaxx::kNumBands values, or nullptr if there was no audio. */
    void update (const float* bandReductionDb, float secondsElapsed);

    juce::String getStatusText() const override;
    void paint (juce::Graphics&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

    static constexpr float rangeDb = 12.0f;

private:
    std::array<float, lufsmaxx::kNumBands> shown {};
    juce::Font labelFont;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BandMeters)
};

//==============================================================================
/** Where the smoothing speed currently sits between fast and slow. */
class SpeedIndicator final : public juce::Component,
                             public StatusSource
{
public:
    SpeedIndicator();

    /** `speed` 0 fastest .. 1 slowest; negative when there was no audio. */
    void update (float speed, float secondsElapsed);

    juce::String getStatusText() const override;
    void paint (juce::Graphics&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    juce::Rectangle<float> trackArea() const;

    float shown = 0.0f;
    juce::Font captionFont, endFont;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpeedIndicator)
};

//==============================================================================
/** Stereo input and output peak meters with peak hold. Click to clear the holds. */
class LevelMeters final : public juce::Component,
                          public StatusSource
{
public:
    LevelMeters();

    /** `frame` is nullptr if no audio was processed since the last call. */
    void update (const lufsmaxx::MeterFrame* frame, int numChannels, float secondsElapsed);

    juce::String getStatusText() const override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

    static constexpr float topDb = 6.0f, bottomDb = -48.0f;

private:
    struct Bar
    {
        float levelDb = bottomDb;
        float holdDb = bottomDb;
        float holdSeconds = 0.0f;
    };

    juce::Rectangle<float> barsArea() const;
    float yFor (float db, juce::Rectangle<float> area) const noexcept;
    void paintGroup (juce::Graphics&, juce::Rectangle<float> area, int firstBar, const juce::String& readout, float readoutDb);
    void refreshReadouts();

    std::array<Bar, 4> bars;   // in L, in R, out L, out R
    int channels = 2;
    float inHoldShown = bottomDb, outHoldShown = bottomDb;
    juce::String inReadout, outReadout;
    juce::Font scaleFont, readoutFont, labelFont;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LevelMeters)
};

//==============================================================================
/** Integrated, short-term and momentary loudness and the maximum true peak, with a reset. */
class LoudnessPanel final : public juce::Component,
                            public StatusSource
{
public:
    LoudnessPanel();

    void update (const MeterBridge::Loudness& loudness);

    /** Called when Reset is clicked. */
    std::function<void()> onReset;

    juce::String getStatusText() const override;
    void paint (juce::Graphics&) override;
    void resized() override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    struct Readout
    {
        float value = MeterBridge::silenceLufs;
        juce::String text { "--" };
    };

    static bool refresh (Readout&, float value);

    Readout integrated, shortTerm, momentary, truePeak;
    FlatButton resetButton { "Reset", "Reset\tRestart the integrated loudness and true peak measurement" };
    juce::Font captionFont, bigFont, valueFont, unitFont;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LoudnessPanel)
};

} // namespace ui
