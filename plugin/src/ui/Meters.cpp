#include "Meters.h"

#include <cmath>

#include "Descriptions.h"

namespace ui
{

using ember::Align;
using ember::Weight;
namespace col = ember::col;

namespace
{
    /** Exposes a screen to accessibility clients as read-only text: its title, and its current
        readings as the value. */
    class ReadoutHandler final : public juce::AccessibilityHandler
    {
    public:
        ReadoutHandler (juce::Component& display, std::function<juce::String()> reading)
            : juce::AccessibilityHandler (display, juce::AccessibilityRole::staticText, {},
                                          { std::make_unique<Value> (std::move (reading)) })
        {
        }

    private:
        struct Value final : public juce::AccessibilityTextValueInterface
        {
            explicit Value (std::function<juce::String()> r) : reading (std::move (r)) {}

            bool isReadOnly() const override                          { return true; }
            juce::String getCurrentValueAsString() const override     { return reading(); }
            void setValueAsString (const juce::String&) override      {}

            std::function<juce::String()> reading;
        };
    };

    float toDb (float gain, float floorDb) noexcept
    {
        return gain > 0.0f ? juce::jmax (floorDb, 20.0f * std::log10 (gain)) : floorDb;
    }

    /** Peak-meter ballistics: rise at once, fall at `fallDbPerSecond`. */
    float fallTowards (float shown, float target, float fallDbPerSecond, float seconds) noexcept
    {
        return target >= shown ? target : juce::jmax (target, shown - fallDbPerSecond * seconds);
    }

    /** "-3.4" with a real minus sign; never "-0.0". */
    juce::String number (float value, bool showPlus = false)
    {
        const auto rounded = std::round (value * 10.0f) / 10.0f;

        if (std::abs (rounded) < 0.05f)
            return "0.0";

        return ember::withMinus ((showPlus && rounded > 0.0f ? "+" : "") + juce::String (rounded, 1));
    }

    juce::String frequency (float hz)
    {
        return hz >= 1000.0f ? juce::String (hz / 1000.0f, std::fmod (hz, 1000.0f) < 50.0f ? 0 : 1) + " kHz"
                             : juce::String (juce::roundToInt (hz)) + " Hz";
    }

    /** The pixel scale to make images for: what the context draws at, in steps of 1/64. */
    float imageScaleFor (juce::Graphics& g) noexcept
    {
        return juce::jlimit (0.5f, 3.0f, std::round (ember::pixelScale (g) * 64.0f) / 64.0f);
    }

    template <typename Paint>
    juce::Image render (int width, int height, float scale, Paint&& paint)
    {
        juce::Image image (juce::Image::RGB, juce::roundToInt (std::ceil ((float) width * scale)),
                           juce::roundToInt (std::ceil ((float) height * scale)), true);
        juce::Graphics g (image);
        g.addTransform (juce::AffineTransform::scale (scale));
        paint (g);
        return image;
    }

    const juce::Colour bezelBlack { 0xff020203 };

    //==============================================================================
    // Main screen geometry, in the screen's own coordinates.
    constexpr float plotX = 52.0f, plotRight = 600.0f, plotWidth = plotRight - plotX;
    constexpr float historyY = 112.0f, historyHeight = 160.0f;
    constexpr float spectrumY = 342.0f, spectrumHeight = 96.0f;
    constexpr float headBaseline = 67.0f;

    constexpr float historySeconds = 8.0f;
    constexpr int segmentPoints = 250;   // 2.5 s: the stretch of history that gets its own peak labels
    constexpr int settlePoints = 25;     // wait this long past a stretch, so a peak at its end can be judged

    const juce::Rectangle<int> headRegion { 0, 0, MainScreen::width, 78 };
    const juce::Rectangle<int> historyRegion { 0, 78, MainScreen::width, 202 };
    const juce::Rectangle<int> multibandRegion { 0, 280, MainScreen::width, MainScreen::height - 280 };

    constexpr int historyScale[] = { 0, -3, -6, -9, -12, -18, -24, -30 };

    /** History dB scale, as a distance below the plot's top: 0 to -12 dB takes the top half,
        -12 to -36 dB the bottom half. */
    float historyOffset (float db) noexcept
    {
        const auto down = juce::jlimit (0.0f, 36.0f, -db);
        return down <= 12.0f ? down / 12.0f * 80.0f : 80.0f + (down - 12.0f) / 24.0f * 80.0f;
    }

    /** Spectrum dB scale: 0 to -48 dB, two units per dB. */
    float spectrumOffset (float db) noexcept
    {
        return juce::jlimit (0.0f, 48.0f, -db) * 2.0f;
    }

    float xForFrequency (float hz) noexcept
    {
        return plotX + juce::jlimit (0.0f, 1.0f, std::log10 (hz / 20.0f) / 3.0f) * plotWidth;
    }

    const char* const bandNames[] = { "LOW", "LOW MID", "HIGH MID", "HIGH" };

    //==============================================================================
    // Meter strip geometry.
    constexpr float ladderX = 28.0f, ladderWidth = 22.0f;
    constexpr float barX[] = { 64.0f, 73.0f, 101.0f, 110.0f };
    constexpr float barWidth = 6.0f;
    constexpr float rows = (float) (MeterStrip::rowBottom - MeterStrip::rowTop);

    juce::ColourGradient meterFill()
    {
        juce::ColourGradient fill (juce::Colour (0xff3d1466), 0.0f, (float) MeterStrip::rowBottom,
                                   juce::Colour (0xfffce7a0), 0.0f, (float) MeterStrip::rowTop, false);
        fill.addColour (0.30, juce::Colour (0xff8f2a86));
        fill.addColour (0.52, juce::Colour (0xffb83a6e));
        fill.addColour (0.74, juce::Colour (0xffe8664a));
        fill.addColour (0.90, juce::Colour (0xfff9a13a));
        return fill;
    }
}

//==============================================================================
MainScreen::MainScreen (MeterBridge& b)
    : bridge (b),
      captionFont (ember::label (8.5f, Weight::semibold, 0.18f)),
      smallCaptionFont (ember::label (8.0f, Weight::semibold, 0.18f)),
      titleFont (ember::label (10.0f, Weight::semibold, 0.15f)),
      unitFont (ember::label (11.0f, Weight::semibold, 0.12f)),
      unitSmallFont (ember::label (8.0f, Weight::semibold, 0.08f)),
      bigFont (ember::mono (42.0f, Weight::light, -0.04f)),
      valueFont (ember::mono (18.0f)),
      scaleFont (ember::mono (8.0f)),
      axisFont (ember::mono (8.0f, Weight::medium)),
      bandNameFont (ember::label (8.0f, Weight::semibold, 0.12f)),
      bandValueFont (ember::mono (13.0f, Weight::medium)),
      pillFont (ember::mono (8.0f, Weight::medium))
{
    setTitle ("Display");
    setDescription ("Loudness, the history of level and gain reduction, and the spectrum with the reduction of each band");
    setOpaque (true);

    // Spectrum analysis.
    window.resize ((size_t) fftSize);

    for (int i = 0; i < fftSize; ++i)
        window[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / (float) fftSize);

    fftData.assign ((size_t) fftSize * 2, 0.0f);
    prefix.assign ((size_t) fftSize / 2 + 2, 0.0);

    for (auto* values : { &inputTarget, &outputTarget, &inputShown, &outputShown })
        values->assign ((size_t) spectrumPoints, -120.0f);

    for (auto* path : { &inputArea, &outputArea, &outputLine, &reductionLine })
        path->preallocateSpace (3 * capacity + 32);

    for (auto& text : bandText)
        text = "0.0";

    setCrossovers (crossovers.data());

    // Keys.
    for (auto* key : { &autoResetKey, &resetKey, &peakLabelsKey })
        addAndMakeVisible (key);

    autoResetKey.setBounds (516, 16, 84, 20);
    resetKey.setBounds (516, 40, 84, 20);
    peakLabelsKey.setBounds (104, 84, 92, 20);

    autoResetKey.setClickingTogglesState (true);
    autoResetKey.setTooltip (descriptions::tooltip (descriptions::key::loudnessAutoReset));
    autoResetKey.onClick = [this]
    {
        if (onAutoReset != nullptr)
            onAutoReset (autoResetKey.getToggleState());
    };

    resetKey.setTooltip (descriptions::tooltip (descriptions::key::loudnessReset));
    resetKey.onClick = [this]
    {
        if (onReset != nullptr)
            onReset();
    };

    peakLabelsKey.setClickingTogglesState (true);
    peakLabelsKey.setToggleState (true, juce::dontSendNotification);
    peakLabelsKey.setTooltip (descriptions::tooltip (descriptions::key::historyMarks));
    peakLabelsKey.onClick = [this] { repaint (historyRegion); };

    readPosition = bridge.historyPosition (shownPoints());
    resetsSeen = bridge.loudnessResetCount();
    refreshLoudness();
}

MainScreen::~MainScreen() = default;

int MainScreen::shownPoints() const noexcept
{
    return juce::jlimit (2, capacity - 64, juce::roundToInt (historySeconds * bridge.historyPointsPerSecond()));
}

void MainScreen::setCeilingDb (float newCeilingDb)
{
    if (std::abs (newCeilingDb - ceilingDb) > 0.005f)
    {
        ceilingDb = newCeilingDb;
        repaint (historyRegion);
    }
}

void MainScreen::setTruePeakOn (bool isOn)
{
    if (truePeakOn != isOn)
    {
        truePeakOn = isOn;
        repaint (headRegion);
    }
}

void MainScreen::setCrossovers (const float* frequenciesHz)
{
    for (size_t i = 0; i < crossovers.size(); ++i)
    {
        crossovers[i] = frequenciesHz[i];
        crossoverText[i] = frequency (crossovers[i]);
    }

    background = {};   // the band edges are part of the unchanging picture
    repaint();
}

void MainScreen::setAutoReset (bool isOn)
{
    autoResetKey.setToggleState (isOn, juce::dontSendNotification);
}

//==============================================================================
bool MainScreen::refreshLoudness()
{
    const auto loudness = bridge.readLoudness();

    auto refresh = [] (Readout& readout, float value, bool showPlus)
    {
        const auto silent = value <= MeterBridge::silenceLufs + 0.5f;
        const auto rounded = silent ? MeterBridge::silenceLufs : std::round (value * 10.0f) / 10.0f;

        if (juce::exactlyEqual (rounded, readout.value) && readout.text.isNotEmpty())
            return false;

        readout.value = rounded;
        readout.text = silent ? ember::withMinus ("--") : number (rounded, showPlus);
        return true;
    };

    bool changed = refresh (integrated, loudness.integratedLufs, false);
    changed = refresh (shortTerm, loudness.shortTermLufs, false) || changed;
    changed = refresh (momentary, loudness.momentaryLufs, false) || changed;
    changed = refresh (truePeak, loudness.maxTruePeakDb, true) || changed;
    return changed;
}

const MeterBridge::HistoryPoint& MainScreen::pointAt (std::uint64_t index) const noexcept
{
    return ring[(size_t) (index % (std::uint64_t) capacity)];
}

bool MainScreen::readHistory()
{
    bool anyNew = false;

    for (;;)
    {
        const auto count = bridge.readHistory (readPosition, incoming.data(), (int) incoming.size());

        for (int i = 0; i < count; ++i)
            ring[(size_t) (pointsRead++ % (std::uint64_t) capacity)] = incoming[(size_t) i];

        anyNew = anyNew || count > 0;

        if (count < (int) incoming.size())
            break;
    }

    if (! anyNew)
        return false;

    // Peak labels: each 2.5 s stretch is judged once, when it has fully arrived, so a label
    // never moves or flickers after it was placed.
    while ((segmentsJudged + 1) * (std::uint64_t) segmentPoints + (std::uint64_t) settlePoints <= pointsRead)
    {
        const auto start = segmentsJudged * (std::uint64_t) segmentPoints;

        if (pointsRead - start <= (std::uint64_t) capacity)
            judgeSegment (start);

        ++segmentsJudged;
    }

    const auto shown = (std::uint64_t) shownPoints();
    std::erase_if (labels, [&] (const PeakLabel& label) { return label.index + shown < pointsRead; });
    return true;
}

void MainScreen::judgeSegment (std::uint64_t start)
{
    for (int i = 0; i < segmentPoints; ++i)
        segment[(size_t) i] = pointAt (start + (std::uint64_t) i);

    const auto peaks = MeterBridge::findReductionPeaks (segment.data(), segmentPoints);
    const auto unitsPerPoint = plotWidth / (float) (shownPoints() - 1);

    auto place = [&] (const MeterBridge::ReductionPeak& peak, bool deepest, float clearance)
    {
        const auto index = start + (std::uint64_t) peak.index;

        for (const auto& other : labels)
            if (std::abs ((float) ((std::int64_t) other.index - (std::int64_t) index)) * unitsPerPoint < clearance)
                return;

        // The pill hangs under the peak. Skip it if the reduction trace next to the peak dips
        // through where the pill would be, or if it would leave the plot.
        const auto pillTop = historyOffset (-peak.reductionDb) + 9.0f;

        if (pillTop + 13.0f > historyHeight)
            return;

        const auto reach = (std::uint64_t) std::ceil (17.0f / unitsPerPoint);
        const auto first = index > reach ? index - reach : 0;
        const auto last = juce::jmin (pointsRead - 1, index + reach);

        for (auto i = first; i <= last; ++i)
        {
            const auto distance = std::abs ((float) ((std::int64_t) i - (std::int64_t) index)) * unitsPerPoint;

            if (distance > 3.0f && historyOffset (-pointAt (i).reductionDb) > pillTop - 2.0f)
                return;
        }

        labels.push_back ({ index, peak.reductionDb, deepest, 0.0f, number (-peak.reductionDb) });
    };

    if (peaks.deepest.index >= 0 && peaks.deepest.reductionDb >= 0.5f)
        place (peaks.deepest, true, 34.0f);

    if (peaks.numPeaks >= 2 && peaks.lightest.index >= 0 && peaks.lightest.index != peaks.deepest.index
        && peaks.lightest.reductionDb <= peaks.deepest.reductionDb - 1.0f)
        place (peaks.lightest, false, 48.0f);
}

//==============================================================================
void MainScreen::analyse (MeterBridge::Tap tap, std::vector<float>& targetDb)
{
    const auto rate = bridge.sampleRate();

    std::fill (fftData.begin(), fftData.end(), 0.0f);

    if (rate <= 0.0f || bridge.readLatest (tap, fftData.data(), fftSize) < fftSize)
    {
        std::fill (targetDb.begin(), targetDb.end(), -120.0f);
        return;
    }

    for (int i = 0; i < fftSize; ++i)
        fftData[(size_t) i] *= window[(size_t) i];

    fft.performFrequencyOnlyForwardTransform (fftData.data(), true);

    // Running sum of the power in the bins, so that the power in any band is one subtraction.
    const auto bins = fftSize / 2;
    prefix[0] = 0.0;

    for (int k = 0; k <= bins; ++k)
        prefix[(size_t) k + 1] = prefix[(size_t) k] + (double) fftData[(size_t) k] * (double) fftData[(size_t) k];

    auto powerBelow = [&] (double position)   // bin k covers k - 0.5 to k + 0.5
    {
        const auto p = juce::jlimit (0.0, (double) bins + 1.0, position + 0.5);
        const auto whole = juce::jmin ((size_t) p, (size_t) bins);
        return prefix[whole] + (p - (double) whole) * (prefix[whole + 1] - prefix[whole]);
    };

    // Each point shows the level of the third of an octave around it. A full-scale sine reads
    // 0 dB (1.5: what the Hann window spreads over the neighbouring bins).
    const auto binHz = (double) rate / (double) fftSize;
    const auto fullScale = 1.5 * ((double) fftSize * 0.25) * ((double) fftSize * 0.25);
    const auto halfBand = std::pow (2.0, 1.0 / 6.0);

    for (int j = 0; j < spectrumPoints; ++j)
    {
        const auto hz = 20.0 * std::pow (10.0, 3.0 * (double) j / (double) (spectrumPoints - 1));
        const auto power = powerBelow (hz * halfBand / binHz) - powerBelow (hz / halfBand / binHz);
        targetDb[(size_t) j] = (float) (10.0 * std::log10 (juce::jmax (1.0e-12, power / fullScale)));
    }
}

bool MainScreen::refreshSpectrum (float secondsElapsed)
{
    const auto written = bridge.tapSamplesWritten (MeterBridge::Tap::output);

    if (written != tapSeen)
    {
        tapSeen = written;
        analyse (MeterBridge::Tap::input, inputTarget);
        analyse (MeterBridge::Tap::output, outputTarget);
    }
    else
    {
        // No audio arrived: let the picture fall away.
        std::fill (inputTarget.begin(), inputTarget.end(), -120.0f);
        std::fill (outputTarget.begin(), outputTarget.end(), -120.0f);
    }

    bool changed = false;
    bool anyShown = false;
    const auto rise = juce::jmin (1.0f, secondsElapsed * 22.0f);
    const auto fall = 26.0f * secondsElapsed;

    auto move = [&] (std::vector<float>& shown, const std::vector<float>& target)
    {
        for (size_t j = 0; j < shown.size(); ++j)
        {
            const auto next = target[j] > shown[j] ? shown[j] + (target[j] - shown[j]) * rise
                                                   : juce::jmax (target[j], shown[j] - fall);

            if (std::abs (next - shown[j]) > 0.1f && (next > -48.0f || shown[j] > -48.0f))
                changed = true;

            shown[j] = next;
            anyShown = anyShown || next > -48.0f;
        }
    };

    move (inputShown, inputTarget);
    move (outputShown, outputTarget);

    if (anyShown != spectrumValid)
    {
        spectrumValid = anyShown;
        changed = true;
    }

    return changed;
}

//==============================================================================
void MainScreen::update (const lufsmaxx::MeterFrame* frame, float secondsElapsed)
{
    // Loudness.
    bool headChanged = refreshLoudness();

    if (const auto resets = bridge.loudnessResetCount(); resets != resetsSeen)
    {
        resetsSeen = resets;
        resetGlow = 1.0f;
    }

    if (resetGlow > 0.0f)
    {
        resetGlow = juce::jmax (0.0f, resetGlow - secondsElapsed / 0.6f);
        headChanged = true;
    }

    if (headChanged)
        repaint (headRegion);

    // History.
    bool historyChanged = readHistory();

    for (auto& label : labels)
    {
        if (label.age < 0.15f)
        {
            label.age += secondsElapsed;
            historyChanged = true;
        }
    }

    if (frame != nullptr)
    {
        const auto target = juce::jlimit (0.0f, 1.0f, frame->speed);
        recovery = recovery < 0.0f ? target : recovery + (target - recovery) * juce::jmin (1.0f, secondsElapsed / 0.15f);
        silentSeconds = 0.0f;
    }
    else if ((silentSeconds += secondsElapsed) > 0.3f)
    {
        recovery = -1.0f;
    }

    if (const auto lit = recovery < 0.0f ? 0 : 1 + juce::roundToInt (recovery * 4.0f); lit != recoveryLit)
    {
        recoveryLit = lit;
        historyChanged = true;
    }

    if (historyChanged)
        repaint (historyRegion);

    // Multiband.
    bool bandsChanged = refreshSpectrum (secondsElapsed);

    for (size_t band = 0; band < bandShown.size(); ++band)
    {
        const auto target = frame != nullptr ? juce::jlimit (0.0f, 24.0f, frame->bandReductionDb[band]) : 0.0f;
        const auto next = fallTowards (bandShown[band], target, 18.0f, secondsElapsed);

        if (std::abs (next - bandShown[band]) > 0.04f || (next <= 0.0f && bandShown[band] > 0.0f))
        {
            bandShown[band] = next;
            bandText[band] = number (-next);
            bandsChanged = true;
        }
    }

    if (bandsChanged)
        repaint (multibandRegion);
}

//==============================================================================
juce::String MainScreen::getTooltip()
{
    const auto mouse = getMouseXYRelative();
    namespace key = descriptions::key;

    if (mouse.y < 78)
    {
        return descriptions::tooltip (mouse.x < 196 ? key::meterIntegrated
                                      : mouse.x < 304 ? key::meterShortTerm
                                      : mouse.x < 404 ? key::meterMomentary
                                                      : key::meterTruePeak);
    }

    // Only the printed captions explain themselves: help that popped up over a moving graph
    // would cover what the user is watching.
    if (mouse.y < 108)
        return descriptions::tooltip (mouse.x > 480 ? key::meterSpeed : key::viewHistory);

    if (mouse.y < 286 || mouse.y >= 342)
        return {};

    if (mouse.y < 312)
        return descriptions::tooltip (key::viewSpectrum);

    for (int band = 0; band < 3; ++band)
        if ((float) mouse.x < xForFrequency (crossovers[(size_t) band]))
            return descriptions::tooltip (descriptions::bandMeterKey (band));

    return descriptions::tooltip (descriptions::bandMeterKey (3));
}

juce::String MainScreen::readingText() const
{
    return "Integrated " + integrated.text + " LUFS, short-term " + shortTerm.text + " LUFS, momentary "
         + momentary.text + " LUFS, true peak max " + truePeak.text + " dBTP. Band reduction: low " + bandText[0]
         + ", low mid " + bandText[1] + ", high mid " + bandText[2] + ", high " + bandText[3] + " dB";
}

std::unique_ptr<juce::AccessibilityHandler> MainScreen::createAccessibilityHandler()
{
    return std::make_unique<ReadoutHandler> (*this, [this] { return readingText(); });
}

//==============================================================================
void MainScreen::paintStatic (juce::Graphics& g)
{
    const auto bounds = juce::Rectangle<float> ((float) width, (float) height);

    g.fillAll (bezelBlack);
    ember::glass (g, bounds);

    // Loudness head.
    g.setColour (col::screenSoft);
    ember::text (g, captionFont, "INTEGRATED", 20.0f, 26.0f);
    ember::text (g, unitFont, "LUFS", 147.0f, headBaseline);

    const char* const captions[] = { "SHORT-TERM", "MOMENTARY", "TRUE PEAK MAX" };
    const char* const units[] = { "LUFS", "LUFS", "dBTP" };

    for (int i = 0; i < 3; ++i)
    {
        const auto x = 212.0f + 100.0f * (float) i;
        ember::text (g, smallCaptionFont, captions[i], x, 26.0f);
        ember::text (g, unitSmallFont, units[i], x + 60.0f, headBaseline);
    }

    g.setColour (juce::Colours::white.withAlpha (0.13f));
    g.fillRect (196.0f, 16.0f, 1.0f, 52.0f);

    // History.
    ember::glowText (g, titleFont, "HISTORY", 20.0f, 98.0f, Align::left, col::screenInk, col::glow.withAlpha (0.45f), 4);

    g.setColour (col::screenSoft);
    ember::text (g, smallCaptionFont, "RECOVERY", 538.0f, 98.0f, Align::right);

    g.setColour (col::screenFaint);

    for (auto db : historyScale)
        ember::text (g, scaleFont, ember::withMinus (juce::String (db)), 44.0f, historyY + historyOffset ((float) db) + 3.0f, Align::right);

    // Multiband.
    ember::glowText (g, titleFont, "MULTIBAND", 20.0f, 302.0f, Align::left, col::screenInk, col::glow.withAlpha (0.45f), 4);

    g.setColour (col::screenFaint);
    ember::text (g, unitSmallFont, "dB", 44.0f, 336.0f, Align::right);

    for (auto db : { -12, -24, -36 })
        ember::text (g, scaleFont, ember::withMinus (juce::String (db)), 44.0f, spectrumY + spectrumOffset ((float) db) + 3.0f, Align::right);

    ember::text (g, scaleFont, "20", plotX, 452.0f);
    ember::text (g, scaleFont, "20k", plotRight, 452.0f, Align::right);

    float edges[5] = { plotX, 0.0f, 0.0f, 0.0f, plotRight };
    const float dashes[] = { 3.0f, 3.0f };

    for (int i = 0; i < 3; ++i)
    {
        const auto x = xForFrequency (crossovers[(size_t) i]);
        edges[i + 1] = x;

        g.setColour (juce::Colours::white.withAlpha (0.3f));
        g.drawDashedLine ({ x, 312.0f, x, spectrumY + spectrumHeight }, dashes, 2, 1.0f);

        g.setColour (col::screenSoft);
        ember::text (g, axisFont, crossoverText[(size_t) i], x, 452.0f, Align::centre);
    }

    g.setColour (col::screenSoft);

    for (int band = 0; band < lufsmaxx::kNumBands; ++band)
        ember::text (g, bandNameFont, bandNames[band], (edges[band] + edges[band + 1]) * 0.5f, 321.0f, Align::centre);
}

void MainScreen::paintLoudness (juce::Graphics& g)
{
    const auto halo = col::glow.withAlpha (0.5f + 0.4f * resetGlow);

    ember::glowText (g, bigFont, integrated.text, 140.0f, headBaseline, Align::right, col::screenInk, halo, 10);

    const Readout* const readouts[] = { &shortTerm, &momentary, &truePeak };

    for (int i = 0; i < 3; ++i)
    {
        // True Peak Max turns to the alert colour when it is over what was asked for: the
        // ceiling while True Peak limiting is on, full scale while it is off.
        const auto isOver = i == 2 && truePeak.value > MeterBridge::silenceLufs + 1.0f
                            && truePeak.value > (truePeakOn ? ceilingDb : 0.0f) + 0.05f;

        ember::glowText (g, valueFont, readouts[i]->text, 267.0f + 100.0f * (float) i, headBaseline, Align::right,
                         isOver ? col::alert : col::screenInk, (isOver ? col::alert : col::glow).withAlpha (0.5f), 5);
    }

    if (resetGlow > 0.0f)
    {
        // A reset shows: the head's lower edge lights up and fades.
        g.setGradientFill (juce::ColourGradient (col::glow.withAlpha (0.0f), 0.0f, 58.0f,
                                                 col::glow.withAlpha (0.22f * resetGlow), 0.0f, 76.0f, false));
        g.fillRect (12.0f, 58.0f, 496.0f, 18.0f);
    }
}

void MainScreen::paintHistory (juce::Graphics& g)
{
    // Recovery: how slow the limiter lets go right now, five steps.
    for (int i = 0; i < 5; ++i)
    {
        const auto segmentArea = juce::Rectangle<float> (546.0f + 11.0f * (float) i, 91.0f, 9.0f, 5.0f);

        if (i < recoveryLit)
        {
            g.setColour (col::glow.withAlpha (0.3f));
            g.fillRoundedRectangle (segmentArea.expanded (2.0f), 3.0f);
            g.setColour (col::glow);
        }
        else
        {
            g.setColour (juce::Colours::white.withAlpha (0.14f));
        }

        g.fillRoundedRectangle (segmentArea, 1.5f);
    }

    const auto plot = juce::Rectangle<float> (plotX, historyY, plotWidth, historyHeight);
    const auto total = shownPoints();
    const auto available = (int) juce::jmin ((std::uint64_t) total, pointsRead);
    const auto unitsPerPoint = plotWidth / (float) (total - 1);

    auto xFor = [&] (std::uint64_t index)
    {
        return plotRight - (float) (pointsRead - 1 - index) * unitsPerPoint;
    };

    {
        const juce::Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (plot.toNearestInt());

        if (available > 1)
        {
            const auto first = pointsRead - (std::uint64_t) available;
            const auto firstX = xFor (first);

            inputArea.clear();
            outputArea.clear();
            outputLine.clear();
            reductionLine.clear();

            inputArea.startNewSubPath (firstX, plot.getBottom());
            outputArea.startNewSubPath (firstX, plot.getBottom());

            for (auto index = first; index < pointsRead; ++index)
            {
                const auto& point = pointAt (index);
                const auto x = xFor (index);
                const auto yIn = historyY + historyOffset (toDb (point.inputPeak, -36.0f));
                const auto yOut = historyY + historyOffset (toDb (point.outputPeak, -36.0f));
                const auto yReduction = historyY + historyOffset (-point.reductionDb);

                inputArea.lineTo (x, yIn);
                outputArea.lineTo (x, yOut);

                if (index == first)
                {
                    outputLine.startNewSubPath (x, yOut);
                    reductionLine.startNewSubPath (x, yReduction);
                }
                else
                {
                    outputLine.lineTo (x, yOut);
                    reductionLine.lineTo (x, yReduction);
                }
            }

            inputArea.lineTo (plotRight, plot.getBottom());
            inputArea.closeSubPath();
            outputArea.lineTo (plotRight, plot.getBottom());
            outputArea.closeSubPath();

            // What goes in, behind what comes out.
            g.setColour (juce::Colour (0xffb83a6e).withAlpha (0.3f));
            g.fillPath (inputArea);

            g.setGradientFill (ember::heatFill (plot.getY(), plot.getBottom()));
            g.fillPath (outputArea);

            // The light the lit area throws upwards.
            g.setColour (col::glow.withAlpha (0.07f));
            g.strokePath (outputLine, juce::PathStrokeType (9.0f, juce::PathStrokeType::curved));
            g.setColour (col::glow.withAlpha (0.1f));
            g.strokePath (outputLine, juce::PathStrokeType (4.0f, juce::PathStrokeType::curved));
        }

        // The scale, over the levels.
        const float dashes[] = { 3.0f, 3.0f };

        for (auto db : historyScale)
        {
            const auto y = std::floor (historyY + historyOffset ((float) db)) + 0.5f;

            if (db == 0 || db == -12)
            {
                g.setColour (juce::Colours::white.withAlpha (0.2f));
                g.drawLine (plotX, y, plotRight, y, 1.0f);
            }
            else
            {
                g.setColour (juce::Colours::white.withAlpha (0.1f));
                g.drawDashedLine ({ plotX, y, plotRight, y }, dashes, 2, 1.0f);
            }
        }

        if (available > 1)
        {
            g.setColour (juce::Colour (0xffffecc8).withAlpha (0.75f));
            g.strokePath (outputLine, juce::PathStrokeType (1.0f, juce::PathStrokeType::curved));
        }

        if (ceilingDb < -0.25f)
        {
            const float ceilingDashes[] = { 6.0f, 3.0f };
            const auto y = historyY + historyOffset (ceilingDb);
            g.setColour (col::alert);
            g.drawDashedLine ({ plotX, y, plotRight, y }, ceilingDashes, 2, 1.2f);
        }

        if (available > 1)
        {
            // Gain reduction, from the top on the same scale: a white-hot line.
            const auto joint = juce::PathStrokeType::curved;
            g.setColour (col::glow.withAlpha (0.2f));
            g.strokePath (reductionLine, juce::PathStrokeType (7.0f, joint, juce::PathStrokeType::rounded));
            g.setColour (juce::Colour (0xffffd696).withAlpha (0.38f));
            g.strokePath (reductionLine, juce::PathStrokeType (3.6f, joint, juce::PathStrokeType::rounded));
            g.setColour (col::hot);
            g.strokePath (reductionLine, juce::PathStrokeType (1.6f, joint, juce::PathStrokeType::rounded));
        }
    }

    if (! peakLabelsKey.getToggleState())
        return;

    for (const auto& label : labels)
    {
        if (label.index >= pointsRead)
            continue;

        const auto x = xFor (label.index);
        const auto y = historyY + historyOffset (-label.reductionDb);
        const auto alpha = juce::jlimit (0.0f, 1.0f, label.age / 0.15f) * juce::jlimit (0.0f, 1.0f, (x - plotX) / 40.0f);

        if (alpha <= 0.01f)
            continue;

        const auto pill = juce::Rectangle<float> (juce::jlimit (plotX, plotRight - 30.0f, x - 15.0f), y + 9.0f, 30.0f, 13.0f);

        g.setColour (col::hot.withAlpha (alpha));
        g.fillEllipse (x - 2.0f, y - 2.0f, 4.0f, 4.0f);
        g.setColour (col::lit.withAlpha (alpha));
        g.fillRect (x - 0.5f, y + 2.0f, 1.0f, 7.0f);

        if (label.deepest)
        {
            g.setColour (col::glow.withAlpha (0.28f * alpha));
            g.fillRoundedRectangle (pill.expanded (2.5f), 5.0f);
            g.setColour (col::lit.withAlpha (alpha));
            g.fillRoundedRectangle (pill, 3.0f);
            g.setColour (juce::Colour (0xff1d1206).withAlpha (alpha));
        }
        else
        {
            g.setColour (juce::Colour (0xff07080c).withAlpha (0.86f * alpha));
            g.fillRoundedRectangle (pill, 3.0f);
            g.setColour (col::lit.withAlpha (alpha));
            g.drawRoundedRectangle (pill.reduced (0.5f), 2.5f, 1.0f);
        }

        ember::text (g, pillFont, label.text, pill.getCentreX(), pill.getCentreY() + 2.9f, Align::centre);
    }
}

void MainScreen::paintMultiband (juce::Graphics& g)
{
    const auto plot = juce::Rectangle<float> (plotX, spectrumY, plotWidth, spectrumHeight);
    float edges[5] = { plotX, xForFrequency (crossovers[0]), xForFrequency (crossovers[1]), xForFrequency (crossovers[2]), plotRight };

    {
        const juce::Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (plot.toNearestInt());

        if (spectrumValid)
        {
            const auto step = plotWidth / (float) (spectrumPoints - 1);

            spectrumArea.clear();
            spectrumLine.clear();
            inputLine.clear();
            takenArea.clear();

            spectrumArea.startNewSubPath (plotX, plot.getBottom());

            for (int j = 0; j < spectrumPoints; ++j)
            {
                const auto x = plotX + step * (float) j;
                const auto yOut = spectrumY + spectrumOffset (outputShown[(size_t) j]);
                const auto yIn = juce::jmin (yOut, spectrumY + spectrumOffset (inputShown[(size_t) j]));

                spectrumArea.lineTo (x, yOut);

                if (j == 0)
                {
                    spectrumLine.startNewSubPath (x, yOut);
                    inputLine.startNewSubPath (x, yIn);
                    takenArea.startNewSubPath (x, yIn);
                }
                else
                {
                    spectrumLine.lineTo (x, yOut);
                    inputLine.lineTo (x, yIn);
                    takenArea.lineTo (x, yIn);
                }
            }

            spectrumArea.lineTo (plotRight, plot.getBottom());
            spectrumArea.closeSubPath();

            for (int j = spectrumPoints - 1; j >= 0; --j)
                takenArea.lineTo (plotX + step * (float) j, spectrumY + spectrumOffset (outputShown[(size_t) j]));

            takenArea.closeSubPath();

            // What comes out, lit from below.
            g.setGradientFill (ember::heatFill (plot.getY(), plot.getBottom()));
            g.setOpacity (0.78f);
            g.fillPath (spectrumArea);
            g.setOpacity (1.0f);

            g.setColour (col::glow.withAlpha (0.09f));
            g.strokePath (spectrumLine, juce::PathStrokeType (8.0f, juce::PathStrokeType::curved));

            // What the limiter took away: between what went in and what comes out.
            g.setColour (col::lit.withAlpha (0.8f));
            g.fillPath (takenArea);
        }

        const float dots[] = { 1.5f, 3.0f };
        g.setColour (juce::Colours::white.withAlpha (0.12f));

        for (auto db : { -12.0f, -24.0f, -36.0f })
        {
            const auto y = std::floor (spectrumY + spectrumOffset (db)) + 0.5f;
            g.drawDashedLine ({ plotX, y, plotRight, y }, dots, 2, 1.0f);
        }

        if (spectrumValid)
        {
            g.setColour (col::hot);
            g.strokePath (spectrumLine, juce::PathStrokeType (1.4f, juce::PathStrokeType::curved));

            const float dashes[] = { 3.0f, 2.5f };
            juce::Path dashed;
            juce::PathStrokeType (1.0f, juce::PathStrokeType::curved).createDashedStroke (dashed, inputLine, dashes, 2);
            g.setColour (juce::Colours::white.withAlpha (0.7f));
            g.fillPath (dashed);
        }

        // The reduction of each band: a lid that comes down from the top.
        for (int band = 0; band < lufsmaxx::kNumBands; ++band)
        {
            const auto reduction = bandShown[(size_t) band];

            if (reduction < 0.05f)
                continue;

            const auto lid = juce::Rectangle<float> (edges[band] + 1.0f, spectrumY, edges[band + 1] - edges[band] - 2.0f,
                                                     juce::jmin (spectrumHeight, reduction * 2.0f + 2.0f));
            g.setColour (col::glow.withAlpha (0.26f));
            g.fillRect (lid);
            g.setColour (col::glow.withAlpha (0.25f));
            g.fillRect (lid.getX(), lid.getBottom() - 1.5f, lid.getWidth(), 4.0f);
            g.setColour (juce::Colour (0xffffcf8c));
            g.fillRect (lid.getX(), lid.getBottom() - 1.5f, lid.getWidth(), 1.5f);
        }
    }

    for (int band = 0; band < lufsmaxx::kNumBands; ++band)
        ember::glowText (g, bandValueFont, bandText[(size_t) band], (edges[band] + edges[band + 1]) * 0.5f, 336.0f, Align::centre,
                         col::screenInk, col::glow.withAlpha (0.45f), 4);
}

void MainScreen::paint (juce::Graphics& g)
{
    if (const auto scale = imageScaleFor (g); ! juce::approximatelyEqual (scale, imageScale) || ! background.isValid())
    {
        imageScale = scale;
        background = render (width, height, scale, [this] (juce::Graphics& ig) { paintStatic (ig); });
        overlay = ember::glassOverlay (width, height, scale);
    }

    const auto clip = g.getClipBounds();
    ember::drawScaled (g, background, getLocalBounds().toFloat());

    if (clip.intersects (headRegion))
        paintLoudness (g);

    if (clip.intersects (historyRegion))
        paintHistory (g);

    if (clip.intersects (multibandRegion))
        paintMultiband (g);
}

void MainScreen::paintOverChildren (juce::Graphics& g)
{
    ember::drawScaled (g, overlay, getLocalBounds().toFloat());
}

//==============================================================================
MeterStrip::MeterStrip()
    : reductionText ("0.0"),
      scaleFont (ember::mono (8.0f)),
      labelFont (ember::label (8.0f, Weight::semibold, 0.18f)),
      valueFont (ember::mono (12.0f, Weight::medium))
{
    setTitle ("Meters");
    setDescription ("Gain reduction, input and output peak levels. Click to clear the peak holds");
    setOpaque (true);
}

void MeterStrip::update (const lufsmaxx::MeterFrame* frame, int numChannels, float secondsElapsed)
{
    channels = juce::jlimit (1, 2, numChannels);
    bool changed = false;
    const auto unitsPerDb = rows / levelRangeDb;
    const auto floorDb = -levelRangeDb - 1.0f;

    for (size_t i = 0; i < bars.size(); ++i)
    {
        auto& bar = bars[i];
        const auto channel = channels == 2 ? i % 2 : 0;
        const auto peak = frame == nullptr ? 0.0f
                                           : (i < 2 ? frame->inputPeak[channel] : frame->outputPeak[channel]);
        const auto db = toDb (peak, floorDb);
        const auto level = fallTowards (juce::jmax (floorDb, bar.levelDb), db, 24.0f, secondsElapsed);
        auto hold = juce::jmax (floorDb, bar.holdDb);

        if (db >= hold)
        {
            hold = db;
            bar.holdSeconds = 0.0f;
        }
        else if ((bar.holdSeconds += secondsElapsed) > 1.5f)
        {
            hold = juce::jmax (level, hold - 12.0f * secondsElapsed);
        }

        changed = changed || std::abs (level - bar.levelDb) * unitsPerDb > 0.25f
                          || std::abs (hold - bar.holdDb) * unitsPerDb > 0.25f;
        bar.levelDb = level;
        bar.holdDb = hold;

        // Overs stay until the strip is clicked.
        if (i < 2 && db > inOverDb + 0.04f && db > 0.05f)
        {
            inOverDb = db;
            inOverText = number (db, true);
            changed = true;
        }

        if (i >= 2 && db > 0.05f && ! outOver)
        {
            outOver = true;
            changed = true;
        }
    }

    const auto target = frame != nullptr ? juce::jmax (0.0f, frame->totalReductionDb) : 0.0f;
    const auto reduction = fallTowards (reductionShown, target, 20.0f, secondsElapsed);

    if (std::abs (reduction - reductionShown) > 0.02f || (reduction <= 0.0f && reductionShown > 0.0f))
    {
        reductionShown = reduction;

        const auto lit = juce::jlimit (0, reductionSegments,
                                       juce::roundToInt (reductionShown / reductionRangeDb * (float) reductionSegments));
        const auto text = number (-reductionShown);

        if (lit != reductionLit || text != reductionText)
        {
            reductionLit = lit;
            reductionText = text;
            changed = true;
        }
    }

    if (changed)
        repaint();
}

void MeterStrip::mouseDown (const juce::MouseEvent&)
{
    for (auto& bar : bars)
        bar.holdDb = bar.levelDb;

    inOverDb = 0.0f;
    inOverText.clear();
    outOver = false;
    repaint();
}

juce::String MeterStrip::getTooltip()
{
    const auto mouse = getMouseXYRelative();
    const auto x = mouse.x;
    namespace key = descriptions::key;

    if (mouse.y <= rowBottom + 6)   // the captions explain; the moving bars stay uncovered
        return {};

    return descriptions::tooltip (x < 56 ? key::meterReduction : x < 94 ? key::meterInput : key::meterOutput);
}

juce::String MeterStrip::readingText() const
{
    return "Gain reduction " + reductionText + " dB, input " + number (juce::jmax (bars[0].holdDb, bars[1].holdDb), true)
         + " dB, output " + number (juce::jmax (bars[2].holdDb, bars[3].holdDb), true) + " dB";
}

std::unique_ptr<juce::AccessibilityHandler> MeterStrip::createAccessibilityHandler()
{
    return std::make_unique<ReadoutHandler> (*this, [this] { return readingText(); });
}

void MeterStrip::paintStatic (juce::Graphics& g)
{
    g.fillAll (bezelBlack);
    ember::glass (g, juce::Rectangle<float> ((float) width, (float) height));

    g.setColour (col::screenFaint);

    for (int i = 0; i < 5; ++i)
    {
        const auto baseline = (float) rowTop + rows * (float) i * 0.25f + 3.0f;
        ember::text (g, scaleFont, ember::withMinus (juce::String (-3 * i)), 24.0f, baseline, Align::right);
        ember::text (g, scaleFont, ember::withMinus (juce::String (-5 * i)), 90.0f, baseline, Align::centre);
    }

    // The unlit ladder and the empty meters.
    const auto pitch = rows / (float) reductionSegments;
    g.setColour (juce::Colour (0xff15181e));

    for (int i = 0; i < reductionSegments; ++i)
        g.fillRoundedRectangle (ladderX, (float) rowTop + pitch * (float) i, ladderWidth, pitch - 2.6f, 1.5f);

    g.setColour (juce::Colour (0xff0e1015));

    for (auto x : barX)
        g.fillRoundedRectangle (x, (float) rowTop, barWidth, rows, 1.0f);

    g.setColour (col::screenSoft);
    ember::text (g, labelFont, "GR", 39.0f, 522.0f, Align::centre);
    ember::text (g, labelFont, "IN", 71.5f, 522.0f, Align::centre);
    ember::text (g, labelFont, "OUT", 108.5f, 522.0f, Align::centre);
}

void MeterStrip::paint (juce::Graphics& g)
{
    if (const auto scale = imageScaleFor (g); ! juce::approximatelyEqual (scale, imageScale) || ! background.isValid())
    {
        imageScale = scale;
        background = render (width, height, scale, [this] (juce::Graphics& ig) { paintStatic (ig); });
        overlay = ember::glassOverlay (width, height, scale);
    }

    const auto bounds = getLocalBounds().toFloat();
    ember::drawScaled (g, background, bounds);

    // Gain reduction: lit from the top, brightest at the top.
    if (reductionLit > 0)
    {
        const auto pitch = rows / (float) reductionSegments;

        g.setColour (col::glow.withAlpha (0.16f));
        g.fillRoundedRectangle (juce::Rectangle<float> (ladderX, (float) rowTop, ladderWidth, pitch * (float) reductionLit - 2.6f).expanded (4.0f), 5.0f);
        g.setColour (col::glow.withAlpha (0.16f));
        g.fillRoundedRectangle (juce::Rectangle<float> (ladderX, (float) rowTop, ladderWidth, pitch * (float) reductionLit - 2.6f).expanded (2.0f), 3.0f);

        for (int i = 0; i < reductionLit; ++i)
        {
            g.setColour (ember::heat (1.0f - (float) i / (float) reductionLit * 0.55f));
            g.fillRoundedRectangle (ladderX, (float) rowTop + pitch * (float) i, ladderWidth, pitch - 2.6f, 1.5f);
        }
    }

    // Levels.
    g.setGradientFill (meterFill());

    for (size_t i = 0; i < bars.size(); ++i)
    {
        const auto down = juce::jlimit (0.0f, levelRangeDb, -bars[i].levelDb);

        if (down < levelRangeDb)
            g.fillRect (barX[i], (float) rowTop + rows * down / levelRangeDb, barWidth, rows * (1.0f - down / levelRangeDb));
    }

    for (size_t i = 0; i < bars.size(); ++i)
    {
        if (bars[i].holdDb <= -levelRangeDb)
            continue;

        const auto y = (float) rowTop + rows * juce::jlimit (0.0f, levelRangeDb, -bars[i].holdDb) / levelRangeDb;
        g.setColour (col::glow.withAlpha (0.4f));
        g.fillRect (barX[i] - 1.0f, y - 2.5f, barWidth + 2.0f, 5.0f);
        g.setColour (col::screenInk);
        g.fillRect (barX[i], y - 1.0f, barWidth, 2.0f);
    }

    // Overs.
    if (inOverText.isNotEmpty())
        ember::glowText (g, scaleFont, inOverText, 71.5f, 26.0f, Align::centre, col::screenInk, col::glow.withAlpha (0.5f), 3);

    const auto overLamp = juce::Rectangle<float> (101.0f, 19.0f, 15.0f, 5.0f);

    if (outOver)
    {
        g.setColour (col::alert.withAlpha (0.35f));
        g.fillRoundedRectangle (overLamp.expanded (2.5f), 4.0f);
        g.setColour (col::alert);
    }
    else
    {
        g.setColour (juce::Colour (0xff1a1d24));
    }

    g.fillRoundedRectangle (overLamp, 1.5f);

    ember::glowText (g, valueFont, reductionText, 39.0f, 540.0f, Align::centre, col::screenInk, col::glow.withAlpha (0.45f), 4);

    ember::drawScaled (g, overlay, bounds);
}

} // namespace ui
