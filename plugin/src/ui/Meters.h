#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include <juce_dsp/juce_dsp.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "Controls.h"
#include "MeterBridge.h"

/** The editor's two screens. Neither reads the MeterBridge's held meter frame itself (that must
    happen in one place, see MeterBridge::readFrame): the editor's timer collects it and hands it
    to update(). Each screen keeps its unchanging parts (glass, captions, scales) and the glass
    overlay (pixel grid, sheen) as images, and repaints only when what it shows has changed. */
namespace ui
{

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

    juce::String getTooltip() override;
    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

private:
    struct Readout
    {
        float value = MeterBridge::silenceLufs;
        juce::String text;
    };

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

    bool refreshLoudness();
    bool refreshSpectrum (float secondsElapsed);
    void analyse (MeterBridge::Tap tap, std::vector<float>& targetDb);

    juce::String readingText() const;

    MeterBridge& bridge;

    // Loudness.
    Readout integrated, shortTerm, momentary, truePeak;
    std::uint32_t resetsSeen = 0;
    float resetGlow = 0.0f;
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
/** The meter strip: a gain reduction ladder, stereo input and output peak meters with peak hold,
    and the overs. Click to clear the holds. Its size is fixed: 124 x 552 units. */
class MeterStrip final : public juce::Component,
                         public juce::TooltipClient
{
public:
    MeterStrip();

    static constexpr int width = 124, height = 552;

    /** Where the 0 dB row and the bottom row of the meters are, in this component's coordinates
        (the Output fader beside the strip lines up with them). */
    static constexpr int rowTop = 36, rowBottom = 500;

    /** `frame` is nullptr if no audio was processed since the last call. */
    void update (const lufsmaxx::MeterFrame* frame, int numChannels, float secondsElapsed);

    juce::String getTooltip() override;
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

    static constexpr float reductionRangeDb = 12.0f;
    static constexpr float levelRangeDb = 20.0f;
    static constexpr int reductionSegments = 48;

private:
    struct Bar
    {
        float levelDb = -100.0f;
        float holdDb = -100.0f;
        float holdSeconds = 0.0f;
    };

    void paintStatic (juce::Graphics&);
    juce::String readingText() const;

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
