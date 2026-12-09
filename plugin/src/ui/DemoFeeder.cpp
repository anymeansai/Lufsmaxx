#include "DemoFeeder.h"

#include <cmath>

#include "PluginEditor.h"
#include "Controls.h"

#if JucePlugin_Build_Standalone
 #include <juce_audio_utils/juce_audio_utils.h>
 #include <juce_audio_plugin_client/Standalone/juce_StandaloneFilterWindow.h>
#endif

namespace ui
{

#if JucePlugin_Build_Standalone
namespace
{

class Feeder final : public DemoFeeder,
                     private juce::Thread
{
public:
    explicit Feeder (juce::AudioProcessor& p)
        : juce::Thread ("LufsMaxx demo"), processor (p)
    {
        // Take the processor away from the audio device so that only this thread drives it.
        if (auto* holder = juce::StandalonePluginHolder::getInstance())
            holder->stopPlaying();

        processor.setRateAndBufferSizeDetails (sampleRate, blockSize);
        processor.prepareToPlay (sampleRate, blockSize);
        buffer.setSize (2, blockSize);

        startThread();
    }

    ~Feeder() override
    {
        stopThread (2000);
        processor.releaseResources();

        if (auto* holder = juce::StandalonePluginHolder::getInstance())
            holder->startPlaying();
    }

    void decorate (lufsmaxx::MeterFrame& frame) override
    {
        if (! juce::exactlyEqual (frame.speed, 0.0f))
            return;

        for (auto band : frame.bandReductionDb)
            if (! juce::exactlyEqual (band, 0.0f))
                return;

        const float share[] = { 1.0f, 0.45f, 0.3f, 0.7f };

        for (int band = 0; band < lufsmaxx::kNumBands; ++band)
            frame.bandReductionDb[band] = frame.totalReductionDb * share[band];

        speedPhase += 0.02;
        frame.speed = (float) (0.5 + 0.35 * std::sin (speedPhase));
    }

private:
    static constexpr double sampleRate = 48000.0;
    static constexpr int blockSize = 480;   // 10 ms

    void run() override
    {
        const auto blockMs = 1000.0 * blockSize / sampleRate;
        auto next = juce::Time::getMillisecondCounterHiRes();

        while (! threadShouldExit())
        {
            render();

            {
                const juce::ScopedLock lock (processor.getCallbackLock());
                processor.processBlock (buffer, midi);
            }

            next += blockMs;
            const auto now = juce::Time::getMillisecondCounterHiRes();

            if (next > now + 1.0)
                wait ((int) (next - now));
            else if (next < now - 250.0)
                next = now;   // fell far behind (a debugger, a loaded machine): don't race to catch up
        }
    }

    /** A 120 BPM loop: kick, snare, hats, bass and a soft chord, getting louder and quieter
        over 16 seconds so the limiter has varying work to do. Peaks reach about +4 dBFS. */
    void render()
    {
        constexpr double twoPi = juce::MathConstants<double>::twoPi;
        auto* left = buffer.getWritePointer (0);
        auto* right = buffer.getWritePointer (1);

        for (int i = 0; i < blockSize; ++i)
        {
            const auto t = (double) sampleCount++ / sampleRate;
            const auto beat = t * 2.0;
            const auto beatIndex = (long long) beat;
            const auto sinceBeat = (beat - (double) beatIndex) * 0.5;
            const auto eighth = beat * 2.0;
            const auto sinceEighth = (eighth - std::floor (eighth)) * 0.25;
            const auto swell = 0.65 + 0.25 * std::sin (twoPi * t / 16.0);

            if (beatIndex != lastBeat)
            {
                lastBeat = beatIndex;
                kickPhase = 0.0;
            }

            kickPhase += twoPi * (48.0 + 110.0 * std::exp (-sinceBeat * 28.0)) / sampleRate;
            const auto kick = 1.05 * std::sin (kickPhase) * std::exp (-sinceBeat * 6.5);

            const auto noise = (double) random.nextFloat() * 2.0 - 1.0;
            const auto snare = (beatIndex % 2 == 1)
                                   ? (0.6 * noise * std::exp (-sinceBeat * 16.0)
                                      + 0.35 * std::sin (twoPi * 185.0 * sinceBeat) * std::exp (-sinceBeat * 22.0))
                                   : 0.0;

            const auto hat = 0.16 * (noise - lastNoise) * std::exp (-sinceEighth * 70.0);
            lastNoise = noise;

            const auto bassFrequency = (beatIndex / 4) % 2 == 0 ? 55.0 : 73.42;
            bassPhase += twoPi * bassFrequency / sampleRate;
            const auto bass = 0.32 * std::sin (bassPhase);

            const auto tremolo = 0.75 + 0.25 * std::sin (twoPi * t * 0.25);
            const auto chordL = 0.06 * tremolo * (std::sin (twoPi * 220.0 * t) + std::sin (twoPi * 277.18 * t) + std::sin (twoPi * 329.63 * t));
            const auto chordR = 0.06 * tremolo * (std::sin (twoPi * 220.6 * t) + std::sin (twoPi * 277.9 * t) + std::sin (twoPi * 330.4 * t));

            const auto mix = swell * (kick + snare + bass);
            left[i] = (float) (mix + hat + chordL);
            right[i] = (float) (mix * 0.96 - hat * 0.5 + chordR);
        }
    }

    juce::AudioProcessor& processor;
    juce::AudioBuffer<float> buffer;
    juce::MidiBuffer midi;
    juce::Random random { 1234 };
    long long sampleCount = 0, lastBeat = -1;
    double kickPhase = 0.0, bassPhase = 0.0, lastNoise = 0.0;
    double speedPhase = 0.0;   // message thread only (decorate)
};

//==============================================================================
class SampleOverlay final : public juce::Component
{
public:
    SampleOverlay()
    {
        setTitle ("Sample overlay");
        addAndMakeVisible (closeButton);

        closeButton.onClick = [this]
        {
            // Removing the overlay deletes this component, so do it after the click has finished.
            juce::MessageManager::callAsync ([editor = juce::Component::SafePointer<LufsMaxxEditor> (findParentComponentOfClass<LufsMaxxEditor>())]
            {
                if (editor != nullptr)
                    editor->setOverlay (nullptr);
            });
        };
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colours::black.withAlpha (0.7f));

        const auto card = cardArea().toFloat();
        g.setColour (Style::panel);
        g.fillRoundedRectangle (card, Style::radiusLarge);
        g.setColour (Style::accent.withAlpha (0.6f));
        g.drawRoundedRectangle (card.reduced (0.5f), Style::radiusLarge, Style::outlineWidth);

        auto text = cardArea().reduced (28);
        g.setColour (Style::text);
        g.setFont (titleFont);
        g.drawText ("Sample overlay", text.removeFromTop (30), juce::Justification::centredLeft, false);
        g.setColour (Style::textSoft);
        g.setFont (bodyFont);
        g.drawFittedText ("The licence step puts its key-entry screen here. Everything underneath is blocked "
                          "until the overlay is removed.", text.removeFromTop (60), juce::Justification::topLeft, 3, 1.0f);
    }

    void resized() override
    {
        closeButton.setBounds (cardArea().reduced (28).removeFromBottom (28).removeFromRight (80));
    }

private:
    juce::Rectangle<int> cardArea() const   { return getLocalBounds().withSizeKeepingCentre (420, 200); }

    FlatButton closeButton { "Close", "Close\tRemove the sample overlay" };
    juce::Font titleFont { Style::semibold (20.0f) }, bodyFont { Style::regular (13.0f) };
};

//==============================================================================
/** Drawn as activation::LicenceSection draws an activated licence, with a placeholder key. */
class SampleLicence final : public juce::Component
{
public:
    SampleLicence()
    {
        setSize (392, 96);
        addAndMakeVisible (deactivateButton);   // does nothing: a stand-in
    }

    void paint (juce::Graphics& g) override
    {
        g.setFont (captionFont);
        g.setColour (Style::textDim);
        g.drawText ("LICENCE", juce::Rectangle<int> (0, 0, 200, 14), juce::Justification::centredLeft, false);

        g.setColour (Style::accent);
        g.fillEllipse (0.0f, 25.0f, 8.0f, 8.0f);

        g.setFont (stateFont);
        g.setColour (Style::text);
        g.drawText ("Activated on this computer", juce::Rectangle<int> (16, 20, 240, 18), juce::Justification::centredLeft, true);

        g.setFont (keyFont);
        g.setColour (Style::textSoft);
        g.drawText ("XXXX-XXXX-XXXX-XXXX", juce::Rectangle<int> (16, 40, 240, 16), juce::Justification::centredLeft, true);
    }

    void resized() override
    {
        deactivateButton.setBounds (getWidth() - 112, 16, 112, 28);
    }

private:
    FlatButton deactivateButton { "Deactivate", "Deactivate\tA stand-in: does nothing" };
    juce::Font captionFont { Style::caption (10.0f) }, stateFont { Style::semibold (13.0f) }, keyFont { Style::regular (12.5f) };
};

} // namespace
#endif

std::unique_ptr<juce::Component> DemoFeeder::createSampleLicenceIfRequested()
{
   #if JucePlugin_Build_Standalone
    if (juce::JUCEApplicationBase::isStandaloneApp()
        && juce::JUCEApplicationBase::getCommandLineParameterArray().contains ("--demo-licence"))
    {
        return std::make_unique<SampleLicence>();
    }
   #endif

    return nullptr;
}

std::unique_ptr<juce::Component> DemoFeeder::createSampleOverlayIfRequested()
{
   #if JucePlugin_Build_Standalone
    if (juce::JUCEApplicationBase::isStandaloneApp()
        && juce::JUCEApplicationBase::getCommandLineParameterArray().contains ("--demo-overlay"))
    {
        return std::make_unique<SampleOverlay>();
    }
   #endif

    return nullptr;
}

std::unique_ptr<DemoFeeder> DemoFeeder::createIfRequested ([[maybe_unused]] juce::AudioProcessor& processor)
{
   #if JucePlugin_Build_Standalone
    if (processor.wrapperType == juce::AudioProcessor::wrapperType_Standalone
        && juce::JUCEApplicationBase::isStandaloneApp()
        && juce::JUCEApplicationBase::getCommandLineParameterArray().contains ("--demo"))
    {
        // "--demo-preset=N" starts the demo on factory preset N, to look at other settings.
        for (const auto& argument : juce::JUCEApplicationBase::getCommandLineParameterArray())
            if (argument.startsWith ("--demo-preset="))
                processor.setCurrentProgram (argument.fromFirstOccurrenceOf ("=", false, false).getIntValue());

        // "--demo-view=compact" (or "=full") opens the editor in that view.
        for (const auto& argument : juce::JUCEApplicationBase::getCommandLineParameterArray())
            if (argument.startsWith ("--demo-view="))
                if (auto* lufsmaxx = dynamic_cast<LufsMaxxProcessor*> (&processor))
                    lufsmaxx->setEditorView (argument.fromFirstOccurrenceOf ("=", false, false) == "compact"
                                                 ? LufsMaxxProcessor::EditorView::compact
                                                 : LufsMaxxProcessor::EditorView::full);

        return std::make_unique<Feeder> (processor);
    }
   #endif

    return nullptr;
}

} // namespace ui
