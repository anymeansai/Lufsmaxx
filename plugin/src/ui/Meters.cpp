#include "Meters.h"

#include <cmath>

namespace ui
{

namespace
{
    /** Exposes a display to accessibility clients as read-only text: its title, and its current
        reading as the value. */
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

    /** The part of a status line after the tab: the reading. */
    juce::String readingOf (const StatusSource& source)
    {
        return source.getStatusText().fromFirstOccurrenceOf ("\t", false, false);
    }

    float toDb (float gain, float floorDb) noexcept
    {
        return gain > 0.0f ? juce::jmax (floorDb, 20.0f * std::log10 (gain)) : floorDb;
    }

    /** Peak-meter ballistics: rise at once, fall at `fallDbPerSecond`. */
    float fallTowards (float shown, float target, float fallDbPerSecond, float seconds) noexcept
    {
        return target >= shown ? target : juce::jmax (target, shown - fallDbPerSecond * seconds);
    }

    juce::String formatDb (float db, float floorDb)
    {
        if (db <= floorDb + 0.05f)
            return "--";

        const auto rounded = std::round (db * 10.0f) / 10.0f;
        return (rounded > 0.0f ? "+" : "") + juce::String (std::abs (rounded) < 0.05f ? 0.0f : rounded, 1);
    }

    constexpr int maxHistoryColumns = 1600;
}

//==============================================================================
HistoryView::HistoryView (MeterBridge& b)
    : bridge (b),
      scaleFont (Style::regular (10.0f))
{
    setTitle ("History");
    setDescription ("Output level from the bottom, gain reduction from the top");
    setOpaque (true);

    for (int db = 6; db < (int) rangeDb; db += 6)
        scaleLabels.add ("-" + juce::String (db));

    // Start far enough back to fill the display at once.
    readPosition = bridge.historyPosition (shownPoints());

    for (auto* path : { &inputArea, &outputArea, &outputLine, &reductionArea, &reductionLine })
        path->preallocateSpace (3 * maxHistoryColumns + 32);
}

int HistoryView::shownPoints() const noexcept
{
    return juce::jlimit (2, capacity, juce::roundToInt (seconds * bridge.historyPointsPerSecond()));
}

void HistoryView::update()
{
    bool anyNew = false;

    for (;;)
    {
        const auto count = bridge.readHistory (readPosition, incoming.data(), (int) incoming.size());

        for (int i = 0; i < count; ++i)
        {
            ring[(size_t) ringWrite] = incoming[(size_t) i];
            ringWrite = (ringWrite + 1) % capacity;
            ringCount = juce::jmin (ringCount + 1, capacity);
        }

        anyNew = anyNew || count > 0;

        if (count < (int) incoming.size())
            break;
    }

    if (anyNew)
        repaint();
}

void HistoryView::setCeilingDb (float newCeilingDb)
{
    if (std::abs (newCeilingDb - ceilingDb) > 0.01f)
    {
        ceilingDb = newCeilingDb;
        repaint();
    }
}

juce::String HistoryView::getStatusText() const
{
    return "History\tLast 8 seconds";
}

void HistoryView::resized()
{
    repaint();
}

void HistoryView::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();

    g.fillAll (Style::panel);
    g.setColour (Style::well);
    g.fillRoundedRectangle (bounds, Style::radiusSmall);

    // The scale labels get a gutter of their own, so the signal never covers them.
    const auto gutter = bounds.withWidth (scaleGutter);
    const auto plot = bounds.reduced (1.0f).withTrimmedLeft (scaleGutter);
    const auto pxPerDb = plot.getHeight() / rangeDb;
    const auto total = shownPoints();
    const auto shown = juce::jmin (total, ringCount);

    // Scale: a line every 6 dB, and every 2 seconds.
    g.setColour (Style::grid);

    for (int i = 0; i < scaleLabels.size(); ++i)
        g.fillRect (plot.getX(), plot.getY() + 6.0f * (float) (i + 1) * pxPerDb, plot.getWidth(), 1.0f);

    for (int s = 2; s < (int) seconds; s += 2)
        g.fillRect (plot.getRight() - plot.getWidth() * (float) s / seconds, plot.getY(), 1.0f, plot.getHeight());

    auto yForGain = [&] (float gain)
    {
        return plot.getY() + juce::jlimit (0.0f, rangeDb, -toDb (gain, -rangeDb)) * pxPerDb;
    };

    if (shown > 1)
    {
        const auto columns = juce::jlimit (2, maxHistoryColumns, (int) (plot.getWidth() * 2.0f));
        const auto columnWidth = plot.getWidth() / (float) columns;
        const auto oldest = (ringWrite - shown + capacity) % capacity;
        const auto missing = total - shown;   // window points from before the first one we have

        inputArea.clear();
        outputArea.clear();
        outputLine.clear();
        reductionArea.clear();
        reductionLine.clear();

        inputArea.startNewSubPath (plot.getBottomLeft());
        outputArea.startNewSubPath (plot.getBottomLeft());
        reductionArea.startNewSubPath (plot.getTopLeft());

        float x = plot.getX(), yIn = plot.getBottom(), yOut = plot.getBottom(), yReduction = plot.getY();
        float previousX = plot.getX(), previousYReduction = plot.getY(), previousReduction = 0.0f;
        bool drawingReduction = false;

        for (int c = 0; c < columns; ++c)
        {
            const auto first = c * total / columns;
            const auto last = juce::jmax (first + 1, (c + 1) * total / columns);
            float input = 0.0f, output = 0.0f, reduction = 0.0f;

            for (int p = first; p < last; ++p)
            {
                const auto index = p - missing;

                if (index < 0)
                    continue;

                const auto& point = ring[(size_t) ((oldest + index) % capacity)];
                input = juce::jmax (input, point.inputPeak);
                output = juce::jmax (output, point.outputPeak);
                reduction = juce::jmax (reduction, point.reductionDb);
            }

            x = c == columns - 1 ? plot.getRight() : plot.getX() + ((float) c + 0.5f) * columnWidth;
            yIn = yForGain (input);
            yOut = yForGain (output);
            yReduction = plot.getY() + juce::jlimit (0.0f, rangeDb, reduction) * pxPerDb;

            if (c == 0)
            {
                inputArea.lineTo (plot.getX(), yIn);
                outputArea.lineTo (plot.getX(), yOut);
                reductionArea.lineTo (plot.getX(), yReduction);
                outputLine.startNewSubPath (plot.getX(), yOut);
            }

            inputArea.lineTo (x, yIn);
            outputArea.lineTo (x, yOut);
            reductionArea.lineTo (x, yReduction);
            outputLine.lineTo (x, yOut);

            // The reduction outline only where there is reduction, so that no line runs along
            // the top edge while nothing happens.
            const auto reducing = reduction > 0.05f || previousReduction > 0.05f;

            if (reducing && ! drawingReduction)
                reductionLine.startNewSubPath (previousX, previousYReduction);

            if (reducing)
                reductionLine.lineTo (x, yReduction);

            drawingReduction = reducing;
            previousReduction = reduction;
            previousX = x;
            previousYReduction = yReduction;
        }

        inputArea.lineTo (plot.getBottomRight());
        inputArea.closeSubPath();
        outputArea.lineTo (plot.getBottomRight());
        outputArea.closeSubPath();
        reductionArea.lineTo (plot.getTopRight());
        reductionArea.closeSubPath();

        g.setColour (Style::levelDim);
        g.fillPath (inputArea);
        g.setColour (Style::level.withAlpha (0.55f));
        g.fillPath (outputArea);
        g.setColour (Style::levelBright.withAlpha (0.9f));
        g.strokePath (outputLine, juce::PathStrokeType (1.0f));

        g.setColour (Style::accent.withAlpha (0.42f));
        g.fillPath (reductionArea);
        g.setColour (Style::accent);
        g.strokePath (reductionLine, juce::PathStrokeType (1.25f));
    }

    if (ceilingDb < -0.25f)
    {
        const auto y = plot.getY() + juce::jmin (rangeDb, -ceilingDb) * pxPerDb;
        const float dashes[] = { 4.0f, 4.0f };
        g.setColour (Style::levelBright.withAlpha (0.5f));
        g.drawDashedLine ({ plot.getX(), y, plot.getRight(), y }, dashes, 2, 1.0f);
    }

    g.setFont (scaleFont);
    g.setColour (Style::textDim);

    for (int i = 0; i < scaleLabels.size(); ++i)
    {
        const auto y = plot.getY() + 6.0f * (float) (i + 1) * pxPerDb;
        g.drawText (scaleLabels[i], gutter.withY (y - 6.0f).withHeight (12.0f).withTrimmedRight (4.0f),
                    juce::Justification::centredRight, false);
    }
}

std::unique_ptr<juce::AccessibilityHandler> HistoryView::createAccessibilityHandler()
{
    return std::make_unique<ReadoutHandler> (*this, [this] { return readingOf (*this); });
}

//==============================================================================
BandMeters::BandMeters()
    : labelFont (Style::semibold (10.0f))
{
    setTitle ("Band reduction");
    setDescription ("Gain reduction in the Low, Low-Mid, High-Mid and High bands");
    setOpaque (true);
}

void BandMeters::update (const float* bandReductionDb, float secondsElapsed)
{
    const auto pxPerDb = (float) getHeight() / rangeDb;
    bool changed = false;

    for (size_t band = 0; band < shown.size(); ++band)
    {
        const auto target = bandReductionDb != nullptr ? juce::jlimit (0.0f, rangeDb, bandReductionDb[band]) : 0.0f;
        const auto next = fallTowards (shown[band], target, 18.0f, secondsElapsed);

        changed = changed || std::abs (next - shown[band]) * pxPerDb > 0.25f;
        shown[band] = next;
    }

    if (changed)
        repaint();
}

juce::String BandMeters::getStatusText() const
{
    return "Band reduction\tLow " + juce::String (shown[0], 1) + "  Low-Mid " + juce::String (shown[1], 1)
         + "  High-Mid " + juce::String (shown[2], 1) + "  High " + juce::String (shown[3], 1) + " dB";
}

void BandMeters::paint (juce::Graphics& g)
{
    static const juce::StringArray names { "Lo", "LM", "HM", "Hi" };

    g.fillAll (Style::panel);

    auto area = getLocalBounds().toFloat();
    const auto labels = area.removeFromBottom (14.0f);
    area.removeFromBottom (4.0f);

    const auto gap = 5.0f;
    const auto barWidth = (area.getWidth() - gap * (float) (shown.size() - 1)) / (float) shown.size();
    const auto pxPerDb = area.getHeight() / rangeDb;

    g.setFont (labelFont);

    for (size_t band = 0; band < shown.size(); ++band)
    {
        const auto x = area.getX() + (float) band * (barWidth + gap);
        const auto bar = juce::Rectangle<float> (x, area.getY(), barWidth, area.getHeight());

        g.setColour (Style::well);
        g.fillRoundedRectangle (bar, 2.0f);

        g.setColour (Style::grid);

        for (int db = 3; db < (int) rangeDb; db += 3)
            g.fillRect (bar.getX(), bar.getY() + (float) db * pxPerDb, bar.getWidth(), 1.0f);

        if (shown[band] > 0.01f)
        {
            g.setColour (Style::accent);
            g.fillRoundedRectangle (bar.withHeight (juce::jmax (1.5f, shown[band] * pxPerDb)), 2.0f);
        }

        g.setColour (Style::textDim);
        g.drawText (names[(int) band], labels.withX (x - 4.0f).withWidth (barWidth + 8.0f), juce::Justification::centred, false);
    }
}

std::unique_ptr<juce::AccessibilityHandler> BandMeters::createAccessibilityHandler()
{
    return std::make_unique<ReadoutHandler> (*this, [this] { return readingOf (*this); });
}

//==============================================================================
SpeedIndicator::SpeedIndicator()
    : captionFont (Style::caption (10.0f)),
      endFont (Style::regular (10.5f))
{
    setTitle ("Smoothing");
    setDescription ("How fast the limiter is currently allowed to move: fast at the left, slow at the right");
    setOpaque (true);
}

juce::Rectangle<float> SpeedIndicator::trackArea() const
{
    auto area = getLocalBounds().toFloat();
    area.removeFromLeft (110.0f);   // caption and "fast"
    area.removeFromRight (36.0f);   // "slow"
    return area.withSizeKeepingCentre (area.getWidth(), 4.0f);
}

void SpeedIndicator::update (float speed, float secondsElapsed)
{
    if (speed < 0.0f)
        return;

    const auto next = shown + (juce::jlimit (0.0f, 1.0f, speed) - shown) * juce::jmin (1.0f, secondsElapsed * 6.0f);

    if (std::abs (next - shown) * trackArea().getWidth() > 0.2f)
    {
        shown = next;
        repaint();
    }
}

juce::String SpeedIndicator::getStatusText() const
{
    return "Smoothing\t" + juce::String (juce::roundToInt (shown * 100.0f)) + " % of the way from fast to slow";
}

void SpeedIndicator::paint (juce::Graphics& g)
{
    g.fillAll (Style::panel);

    auto area = getLocalBounds().toFloat();
    const auto track = trackArea();

    g.setFont (captionFont);
    g.setColour (Style::textDim);
    g.drawText ("SMOOTHING", area.removeFromLeft (80.0f), juce::Justification::centredLeft, false);

    g.setFont (endFont);
    g.setColour (Style::textSoft);
    g.drawText ("fast", juce::Rectangle<float> (track.getX() - 36.0f, area.getY(), 30.0f, area.getHeight()),
                juce::Justification::centredRight, false);
    g.drawText ("slow", juce::Rectangle<float> (track.getRight() + 6.0f, area.getY(), 30.0f, area.getHeight()),
                juce::Justification::centredLeft, false);

    g.setColour (Style::track);
    g.fillRoundedRectangle (track, 2.0f);

    const auto x = track.getX() + shown * track.getWidth();
    g.setColour (Style::levelBright.withAlpha (0.35f));
    g.fillRoundedRectangle (track.withRight (x), 2.0f);

    const auto marker = juce::Rectangle<float> (4.0f, 14.0f).withCentre ({ x, track.getCentreY() });
    g.setColour (Style::text);
    g.fillRoundedRectangle (marker, 2.0f);
}

std::unique_ptr<juce::AccessibilityHandler> SpeedIndicator::createAccessibilityHandler()
{
    return std::make_unique<ReadoutHandler> (*this, [this] { return readingOf (*this); });
}

//==============================================================================
namespace
{
    constexpr float levelScaleDb[] = { 6.0f, 0.0f, -6.0f, -12.0f, -18.0f, -24.0f, -36.0f, -48.0f };
    const juce::StringArray& levelScaleText()
    {
        static const juce::StringArray text { "+6", "0", "6", "12", "18", "24", "36", "48" };
        return text;
    }

    constexpr float levelReadoutHeight = 16.0f, levelLabelHeight = 14.0f;
    constexpr float groupWidth = 30.0f;
}

LevelMeters::LevelMeters()
    : scaleFont (Style::regular (9.5f)),
      readoutFont (Style::semibold (11.0f)),
      labelFont (Style::caption (10.0f))
{
    setTitle ("Peak levels");
    setDescription ("Input and output peak meters with peak hold. Click to clear the peak readings.");
    setOpaque (true);
    refreshReadouts();
}

juce::Rectangle<float> LevelMeters::barsArea() const
{
    auto area = getLocalBounds().toFloat();
    area.removeFromTop (levelReadoutHeight + 4.0f);
    area.removeFromBottom (levelLabelHeight + 4.0f);
    return area;
}

float LevelMeters::yFor (float db, juce::Rectangle<float> area) const noexcept
{
    const auto proportion = (topDb - juce::jlimit (bottomDb, topDb, db)) / (topDb - bottomDb);
    return area.getY() + proportion * area.getHeight();
}

void LevelMeters::update (const lufsmaxx::MeterFrame* frame, int numChannels, float secondsElapsed)
{
    channels = juce::jlimit (1, 2, numChannels);
    const auto pxPerDb = barsArea().getHeight() / (topDb - bottomDb);
    bool changed = false;

    for (size_t i = 0; i < bars.size(); ++i)
    {
        auto& bar = bars[i];
        const auto channel = i % 2;
        const auto peak = frame == nullptr ? 0.0f
                                           : (i < 2 ? frame->inputPeak[channel] : frame->outputPeak[channel]);
        const auto db = toDb (peak, bottomDb);

        const auto level = fallTowards (bar.levelDb, db, 24.0f, secondsElapsed);
        auto hold = bar.holdDb;

        if (db >= hold)
        {
            hold = db;
            bar.holdSeconds = 0.0f;
        }
        else if ((bar.holdSeconds += secondsElapsed) > 1.5f)
        {
            hold = juce::jmax (level, hold - 12.0f * secondsElapsed);
        }

        changed = changed || std::abs (level - bar.levelDb) * pxPerDb > 0.25f
                          || std::abs (hold - bar.holdDb) * pxPerDb > 0.25f;
        bar.levelDb = level;
        bar.holdDb = hold;

        // Largest peak since the last reset, for the numbers.
        auto& peakShown = i < 2 ? inHoldShown : outHoldShown;

        if ((int) channel < channels && db > peakShown + 0.04f)
            peakShown = db;
    }

    const auto oldIn = inReadout, oldOut = outReadout;
    refreshReadouts();

    if (changed || oldIn != inReadout || oldOut != outReadout)
        repaint();
}

void LevelMeters::refreshReadouts()
{
    inReadout = formatDb (inHoldShown, bottomDb);
    outReadout = formatDb (outHoldShown, bottomDb);
}

void LevelMeters::mouseDown (const juce::MouseEvent&)
{
    inHoldShown = outHoldShown = bottomDb;

    for (auto& bar : bars)
        bar.holdDb = bar.levelDb;

    refreshReadouts();
    repaint();
}

juce::String LevelMeters::getStatusText() const
{
    return "Peak levels\tIn " + inReadout + " dB, Out " + outReadout + " dB (click to clear)";
}

void LevelMeters::paintGroup (juce::Graphics& g, juce::Rectangle<float> area, int firstBar,
                              const juce::String& readout, float readoutDb)
{
    const auto bars0 = barsArea();
    const auto group = juce::Rectangle<float> (area.getX(), bars0.getY(), area.getWidth(), bars0.getHeight());
    const auto zeroY = yFor (0.0f, bars0);
    const auto gap = 3.0f;
    const auto barWidth = channels == 2 ? (group.getWidth() - gap) * 0.5f : group.getWidth();

    for (int c = 0; c < channels; ++c)
    {
        const auto& bar = bars[(size_t) (firstBar + c)];
        const auto r = juce::Rectangle<float> (group.getX() + (float) c * (barWidth + gap), group.getY(), barWidth, group.getHeight());

        g.setColour (Style::well);
        g.fillRoundedRectangle (r, 2.0f);

        if (bar.levelDb > bottomDb)
        {
            const auto top = yFor (bar.levelDb, bars0);
            g.setColour (Style::level);
            g.fillRect (r.withTop (juce::jmax (top, zeroY)));

            if (top < zeroY)
            {
                g.setColour (Style::accent);
                g.fillRect (r.withTop (top).withBottom (zeroY));
            }
        }

        if (bar.holdDb > bottomDb)
        {
            g.setColour (bar.holdDb > 0.0f ? Style::accent : Style::levelBright);
            g.fillRect (r.withTop (yFor (bar.holdDb, bars0) - 1.0f).withHeight (2.0f));
        }
    }

    g.setFont (readoutFont);
    g.setColour (readoutDb > 0.0f ? Style::accent : Style::text);
    g.drawText (readout, area.withY (0.0f).withHeight (levelReadoutHeight).expanded (6.0f, 0.0f),
                juce::Justification::centred, false);
}

void LevelMeters::paint (juce::Graphics& g)
{
    g.fillAll (Style::panel);

    const auto bounds = getLocalBounds().toFloat();
    const auto bars0 = barsArea();
    const auto inArea = bounds.withWidth (groupWidth);
    const auto outArea = bounds.withX (bounds.getRight() - groupWidth).withWidth (groupWidth);
    const auto scale = juce::Rectangle<float> (inArea.getRight(), bars0.getY(), outArea.getX() - inArea.getRight(), bars0.getHeight());

    paintGroup (g, inArea, 0, inReadout, inHoldShown);
    paintGroup (g, outArea, 2, outReadout, outHoldShown);

    g.setFont (scaleFont);

    for (size_t i = 0; i < std::size (levelScaleDb); ++i)
    {
        const auto y = yFor (levelScaleDb[i], bars0);
        g.setColour (Style::outline.brighter (0.2f));
        g.fillRect (scale.getX() + 2.0f, y, 3.0f, 1.0f);
        g.fillRect (scale.getRight() - 5.0f, y, 3.0f, 1.0f);
        g.setColour (Style::textDim);
        g.drawText (levelScaleText()[(int) i], juce::Rectangle<float> (scale.getX(), y - 6.0f, scale.getWidth(), 12.0f),
                    juce::Justification::centred, false);
    }

    static const juce::String in ("IN"), out ("OUT");

    g.setFont (labelFont);
    g.setColour (Style::textDim);
    const auto labelY = bounds.getBottom() - levelLabelHeight;
    g.drawText (in, inArea.withY (labelY).withHeight (levelLabelHeight), juce::Justification::centred, false);
    g.drawText (out, outArea.withY (labelY).withHeight (levelLabelHeight).expanded (4.0f, 0.0f), juce::Justification::centred, false);
}

std::unique_ptr<juce::AccessibilityHandler> LevelMeters::createAccessibilityHandler()
{
    return std::make_unique<ReadoutHandler> (*this, [this] { return readingOf (*this); });
}

//==============================================================================
LoudnessPanel::LoudnessPanel()
    : captionFont (Style::caption (10.0f)),
      bigFont (Style::semibold (32.0f)),
      valueFont (Style::semibold (16.0f)),
      unitFont (Style::regular (10.5f))
{
    setTitle ("Loudness");
    setDescription ("Integrated, short-term and momentary loudness of the output, and its maximum true peak");
    setOpaque (true);

    addAndMakeVisible (resetButton);
    resetButton.onClick = [this]
    {
        if (onReset != nullptr)
            onReset();
    };
}

bool LoudnessPanel::refresh (Readout& readout, float value)
{
    const auto silent = value <= MeterBridge::silenceLufs + 0.5f;
    const auto rounded = silent ? MeterBridge::silenceLufs : std::round (value * 10.0f) / 10.0f;

    if (juce::exactlyEqual (rounded, readout.value))
        return false;

    readout.value = rounded;
    readout.text = silent ? juce::String ("--") : juce::String (std::abs (rounded) < 0.05f ? 0.0f : rounded, 1);
    return true;
}

void LoudnessPanel::update (const MeterBridge::Loudness& loudness)
{
    bool changed = refresh (integrated, loudness.integratedLufs);
    changed = refresh (shortTerm, loudness.shortTermLufs) || changed;
    changed = refresh (momentary, loudness.momentaryLufs) || changed;
    changed = refresh (truePeak, loudness.maxTruePeakDb) || changed;

    if (changed)
        repaint();
}

juce::String LoudnessPanel::getStatusText() const
{
    return "Loudness\tIntegrated " + integrated.text + " LUFS, short-term " + shortTerm.text
         + " LUFS, momentary " + momentary.text + " LUFS, true peak max " + truePeak.text + " dBTP";
}

void LoudnessPanel::resized()
{
    resetButton.setBounds (getLocalBounds().removeFromBottom (24).withWidth (64));
}

void LoudnessPanel::paint (juce::Graphics& g)
{
    g.fillAll (Style::panel);

    auto area = getLocalBounds().toFloat();

    auto caption = [&] (const char* text, juce::Rectangle<float> r)
    {
        g.setFont (captionFont);
        g.setColour (Style::textDim);
        g.drawText (text, r, juce::Justification::centredLeft, false);
    };

    auto small = [&] (const char* name, const Readout& readout, const char* unit)
    {
        caption (name, area.removeFromTop (13.0f));
        auto row = area.removeFromTop (22.0f);
        area.removeFromTop (9.0f);

        g.setFont (valueFont);
        g.setColour (readout.value > MeterBridge::silenceLufs ? Style::text : Style::textDim);
        g.drawText (readout.text, row.removeFromLeft (54.0f), juce::Justification::centredLeft, false);

        g.setFont (unitFont);
        g.setColour (Style::textSoft);
        g.drawText (unit, row.translated (0.0f, 1.0f), juce::Justification::centredLeft, false);
    };

    caption ("INTEGRATED", area.removeFromTop (13.0f));
    auto big = area.removeFromTop (40.0f);

    g.setFont (bigFont);
    g.setColour (integrated.value > MeterBridge::silenceLufs ? Style::text : Style::textDim);
    g.drawText (integrated.text, big, juce::Justification::centredLeft, false);

    g.setFont (unitFont);
    g.setColour (Style::textSoft);
    g.drawText ("LUFS", area.removeFromTop (12.0f), juce::Justification::centredLeft, false);

    area.removeFromTop (10.0f);
    g.setColour (Style::outline);
    g.fillRect (area.removeFromTop (1.0f));
    area.removeFromTop (10.0f);

    small ("SHORT-TERM", shortTerm, "LUFS");
    small ("MOMENTARY", momentary, "LUFS");
    small ("TRUE PEAK MAX", truePeak, "dBTP");
}

std::unique_ptr<juce::AccessibilityHandler> LoudnessPanel::createAccessibilityHandler()
{
    return std::make_unique<ReadoutHandler> (*this, [this] { return readingOf (*this); });
}

} // namespace ui
