#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <juce_dsp/juce_dsp.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "Controls.h"
#include "MeterBridge.h"

/** The editor's screens. None reads the MeterBridge's held meter frame itself (that must happen
    in one place, see MeterBridge::readFrame): the editor's timer collects it and hands it to
    update(). Each screen keeps its unchanging parts (glass, captions, scales) and the glass
    overlay (pixel grid, sheen) as images, and repaints only when what it shows has changed. */
namespace ui
{

/** The four loudness read-outs as printed text, the glow that shows a reset, and whether True
    Peak Max is over. Both loudness screens (MainScreen and LoudnessScreen) use it. */
struct LoudnessReadings
{
    struct Readout
    {
        float value = MeterBridge::silenceLufs;
        juce::String text;
    };

    Readout integrated, shortTerm, momentary, truePeak;
    std::uint32_t resetsSeen = 0;
    float resetGlow = 0.0f;   // 1 right after a reset, fading to 0 over 0.6 s

    /** Takes what the bridge holds now, without a reset glow. */
    void start (const MeterBridge& bridge);

    /** Reads the bridge. True if a text or the glow changed. */
    bool update (const MeterBridge& bridge, float secondsElapsed);

    /** Over what was asked for: the ceiling while True Peak limiting is on, full scale while it is off. */
    bool truePeakIsOver (bool truePeakOn, float ceilingDb) const noexcept;

    /** "Integrated −14.0 LUFS, short-term …, momentary …, true peak max … dBTP", for accessibility. */
    juce::String describe() const;
};

//==============================================================================

/** The main screen: loudness read-outs, the scrolling history of level and gain reduction, and
    the spectrum with the reduction of each band. Its size is fixed: 616 x 464 units. */
class MainScreen final : public juce::Component,
                         public juce::TooltipClient
{
public:
    explicit MainScreen (MeterBridge& bridge);
    ~MainScreen() override;

    static constexpr int width = 616, height = 464;

    /** `frame` is nullptr if no audio was processed since the last call. */
    void update (const lufsmaxx::MeterFrame* frame, float secondsElapsed);

    /** The Output setting, drawn as the ceiling line of the history. */
    void setCeilingDb (float ceilingDb);

    /** Whether True Peak limiting is on: decides when True Peak Max counts as over. */
    void setTruePeakOn (bool isOn);

    /** The three band edges, in Hz. */
    void setCrossovers (const float* frequenciesHz);

    /** The Auto Reset key shows this; onAutoReset is called when the user changes it. */
    void setAutoReset (bool isOn);
    std::function<void (bool)> onAutoReset;

    /** Called when Reset is clicked. */
    std::function<void()> onReset;

    /** Whether the history shows its peak labels (the Peak Labels key; on at first). Not saved:
        the editor only carries it over to the new screen when it changes views. */
    bool getPeakLabels() const noexcept   { return peakLabelsKey.getToggleState(); }
    void setPeakLabels (bool show);

    juce::String getTooltip() override;
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    struct PeakLabel
    {
        std::uint64_t index = 0;   // absolute history position of the peak
        float reductionDb = 0.0f;
        bool deepest = false;
        float age = 0.0f;          // seconds since it was placed
        juce::String text;
    };

    void paintStatic (juce::Graphics&);
    void paintLoudness (juce::Graphics&);
    void paintHistory (juce::Graphics&);
    void paintMultiband (juce::Graphics&);

    bool readHistory();
    void judgeSegment (std::uint64_t segmentStart);
    const MeterBridge::HistoryPoint& pointAt (std::uint64_t index) const noexcept;
    int shownPoints() const noexcept;

    bool refreshSpectrum (float secondsElapsed);
    void analyse (MeterBridge::Tap tap, std::vector<float>& targetDb);

    juce::String readingText() const;

    MeterBridge& bridge;

    // Loudness.
    LoudnessReadings readings;
    bool truePeakOn = false;

    // History.
    static constexpr int capacity = 2048;
    std::array<MeterBridge::HistoryPoint, capacity> ring {};
    std::array<MeterBridge::HistoryPoint, 128> incoming {};
    std::array<MeterBridge::HistoryPoint, 250> segment {};
    std::uint32_t readPosition = 0;
    std::uint64_t pointsRead = 0, segmentsJudged = 0;
    std::vector<PeakLabel> labels;
    float ceilingDb = 0.0f;
    float recovery = -1.0f;   // 0 fast .. 1 slow, negative: nothing to show
    float silentSeconds = 0.0f;
    int recoveryLit = 0;
    juce::Path inputArea, outputArea, outputLine, reductionLine;

    // Multiband.
    static constexpr int fftOrder = 13, fftSize = 1 << fftOrder;
    static constexpr int spectrumPoints = 138;
    juce::dsp::FFT fft { fftOrder };
    std::vector<float> window, fftData;
    std::vector<double> prefix;
    std::vector<float> inputTarget, outputTarget, inputShown, outputShown;
    std::uint32_t tapSeen = 0;
    bool spectrumValid = false;
    std::array<float, 3> crossovers { 120.0f, 1000.0f, 6000.0f };
    std::array<float, lufsmaxx::kNumBands> bandShown {};
    std::array<juce::String, lufsmaxx::kNumBands> bandText;
    std::array<juce::String, 3> crossoverText;
    juce::Path spectrumArea, spectrumLine, inputLine, takenArea;

    // Keys.
    SoftKey autoResetKey { "Auto Reset", SoftKey::Mark::dot };
    SoftKey resetKey { "Reset", SoftKey::Mark::reset };
    SoftKey peakLabelsKey { "Peak Labels", SoftKey::Mark::dot };

    // Fonts and images.
    juce::Font captionFont, smallCaptionFont, titleFont, unitFont, unitSmallFont, bigFont, valueFont,
               scaleFont, axisFont, bandNameFont, bandValueFont, pillFont;
    juce::Image background, overlay;
    float imageScale = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainScreen)
};

//==============================================================================
/** The compact view's loudness screen: Integrated large, short-term, momentary and True Peak
    Max small, with Auto Reset and Reset. Its size is fixed: 120 x 100 units. */
class LoudnessScreen final : public juce::Component,
                             public juce::TooltipClient
{
public:
    explicit LoudnessScreen (MeterBridge& bridge);

    static constexpr int width = 120, height = 100;

    /** Reads the bridge; repaints if a reading changed. */
    void update (float secondsElapsed);

    /** The Output setting; repaints when True Peak Max changes colour. */
    void setCeilingDb (float ceilingDb);

    /** Whether True Peak limiting is on: decides when True Peak Max counts as over. */
    void setTruePeakOn (bool isOn);

    /** The Auto Reset key shows this; onAutoReset is called when the user changes it. */
    void setAutoReset (bool isOn);
    std::function<void (bool)> onAutoReset;

    /** Called when Reset is clicked. */
    std::function<void()> onReset;

    juce::String getTooltip() override;
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    void paintStatic (juce::Graphics&);

    MeterBridge& bridge;
    LoudnessReadings readings;
    float ceilingDb = 0.0f;
    bool truePeakOn = false;

    SoftKey autoResetKey { "Auto Reset", SoftKey::Mark::dot, 7.0f };
    SoftKey resetKey { "Reset", SoftKey::Mark::reset, 7.0f, false };

    juce::Font captionFont, unitFont, bigFont, valueFont;
    juce::Image background, overlay;
    float imageScale = 0.0f;

    // Worked out from the fonts in the constructor; paint, paintStatic and getTooltip all use them.
    float lufsX = 0.0f, bigRight = 0.0f;   // where LUFS starts and the Integrated number ends
    std::array<float, 3> letterX {}, readoutX {};   // S, M and TP: where each letter and its value start
    std::array<float, 2> zoneX {};          // the tooltip changes from S to M, and from M to TP

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LoudnessScreen)
};

//==============================================================================
/** The compact view's multiband screen: how far each of the four bands is turned down right
    now. Its size is fixed: 120 x 100 units. */
class BandMeters final : public juce::Component,
                         public juce::TooltipClient
{
public:
    BandMeters();

    static constexpr int width = 120, height = 100;

    /** `frame` is nullptr if no audio was processed since the last call. */
    void update (const lufsmaxx::MeterFrame* frame, float secondsElapsed);

    juce::String getTooltip() override;
    void paint (juce::Graphics&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    void paintStatic (juce::Graphics&);

    std::array<float, lufsmaxx::kNumBands> shown {};
    std::array<juce::String, lufsmaxx::kNumBands> text;   // "0.0" at the start
    juce::Font titleFont, scaleFont, unitFont, nameFont, valueFont;
    juce::Image background, overlay;
    float imageScale = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BandMeters)
};

//==============================================================================
/** The meter strip: a gain reduction ladder, stereo input and output peak meters with peak hold,
    and the overs. Click to clear the holds. Its size is fixed by its layout: 124 x 552 units in
    the full view, 104 x 174 in the compact view. */
class MeterStrip final : public juce::Component,
                         public juce::TooltipClient
{
public:
    /** Where everything in the strip goes, in the strip's own units. */
    struct Layout
    {
        int width, height;
        int rowTop, rowBottom;            // the 0 dB row and the bottom row of every meter
        float ladderX, ladderWidth;       // the gain reduction ladder
        int segments;                     // ladder segments for the 12 dB range
        float segmentGap;
        std::array<float, 4> barX;        // in L, in R, out L, out R
        float barWidth;
        float reductionScaleRight;        // right edge of the 0..−12 numbers
        float levelScaleCentre;           // centre of the 0..−20 numbers between in and out
        float scaleSize, labelSize, valueSize;
        float labelBaseline, valueBaseline;
        std::array<float, 3> labelCentre; // GR, IN, OUT
        juce::Point<float> overText;      // the input over reading
        juce::Rectangle<float> overLamp;  // the output over lamp
        int inputFrom, outputFrom;        // tooltip: x where the input and the output captions begin
    };

    static const Layout fullLayout, compactLayout;

    explicit MeterStrip (const Layout& = fullLayout);

    /** Where the 0 dB row and the bottom row of the meters are (rowTop, rowBottom), in this
        component's coordinates: the Output fader beside the strip lines up with them. */
    const Layout& getLayout() const noexcept   { return layout; }

    /** `frame` is nullptr if no audio was processed since the last call. */
    void update (const lufsmaxx::MeterFrame* frame, int numChannels, float secondsElapsed);

    /** What stays lit until the strip is clicked: the highest input over and the output over lamp. */
    struct Sticky
    {
        float inOverDb = 0.0f;
        bool outOver = false;
    };

    Sticky getSticky() const noexcept   { return { inOverDb, outOver }; }

    /** Takes over what another strip shows (the editor builds a new strip when the view changes). */
    void setSticky (Sticky);

    juce::String getTooltip() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

    static constexpr float reductionRangeDb = 12.0f;
    static constexpr float levelRangeDb = 20.0f;

private:
    struct Bar
    {
        float levelDb = -100.0f;
        float holdDb = -100.0f;
        float holdSeconds = 0.0f;
    };

    void paintStatic (juce::Graphics&);
    juce::String readingText() const;

    const Layout layout;
    std::array<Bar, 4> bars;   // in L, in R, out L, out R
    int channels = 2;
    float reductionShown = 0.0f;
    int reductionLit = 0;
    float inOverDb = 0.0f;     // the highest input peak over 0 dB since the last click
    bool outOver = false;
    juce::String reductionText, inOverText;

    juce::Font scaleFont, labelFont, valueFont;
    juce::Image background, overlay;
    float imageScale = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MeterStrip)
};

} // namespace ui
