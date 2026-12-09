#include "PluginEditor.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "Descriptions.h"
#include "activation/ActivationUI.h"
#include "ui/DemoFeeder.h"
#include "ui/Meters.h"
#include "ui/Panels.h"
#include "update/UpdateUI.h"

using ui::Style;
using ember::Align;
using ember::Weight;
namespace col = ember::col;

namespace
{
    constexpr int meterRateHz = 40;

    /** While `enabled` is on and the user adjusts `leader`, moves `follower` by the same amount
        (direction +1) or the opposite amount (-1). Only user gestures on the leader in this
        editor do that: host automation of the leader never moves the follower. */
    class Follow
    {
    public:
        Follow (ui::ParamSlider& leaderIn, juce::RangedAudioParameter& followerIn,
                juce::RangedAudioParameter& enabledIn, float directionIn)
            : leader (leaderIn), follower (followerIn), enabled (enabledIn), direction (directionIn)
        {
            leader.onDragStart = [this] { start(); };
            leader.onValueChange = [this] { follow(); };
            leader.onDragEnd = [this] { stop(); };
        }

        // Deleted during a drag (the editor changed views): close the follower's gesture too.
        ~Follow()   { stop(); }

    private:
        void start()
        {
            active = enabled.getValue() >= 0.5f;

            if (active)
            {
                leaderStart = (float) leader.getValue();
                followerStart = follower.convertFrom0to1 (follower.getValue());
                follower.beginChangeGesture();
            }
        }

        void follow()
        {
            if (! active)
                return;

            const auto& range = follower.getNormalisableRange();
            const auto target = juce::jlimit (range.start, range.end,
                                              followerStart + direction * ((float) leader.getValue() - leaderStart));
            follower.setValueNotifyingHost (follower.convertTo0to1 (target));
        }

        void stop()
        {
            if (active)
                follower.endChangeGesture();

            active = false;
        }

        ui::ParamSlider& leader;
        juce::RangedAudioParameter& follower;
        juce::RangedAudioParameter& enabled;
        const float direction;
        bool active = false;
        float leaderStart = 0.0f, followerStart = 0.0f;
    };

    //==============================================================================
    namespace full
    {
        // Layout of the full view, in base units (1120 x 720). The three columns: screen, tower, meters.
        const juce::Rectangle<int> screenBezel { 16, 56, 624, 472 };
        const juce::Rectangle<int> meterBezel { 912, 56, 132, 560 };

        constexpr int moduleX[] = { 16, 224, 432 };      // Lift, Soft Clip, Punch: 208 wide each
        constexpr int moduleKnobY = 617;
        constexpr int towerX = 776;                       // the axis Gain, Response and Stereo share
        constexpr int gainY = 172;
    }

    namespace compact
    {
        // Layout of the compact view, in base units (780 x 256). Columns, left to right: Gain,
        // the loudness screen, the limiter and Stereo, the multiband screen, the meters. The
        // Lift, Soft Clip and Punch modules sit in the bottom row under the Gain column and the
        // two screens.
        const juce::Rectangle<int> loudnessBezel { 144, 40, 128, 108 };
        const juce::Rectangle<int> bandsBezel    { 472, 40, 128, 108 };
        const juce::Rectangle<int> meterBezel    { 608, 40, 112, 182 };

        constexpr int moduleX[] = { 8, 144, 472 };   // Lift, Soft Clip, Punch: 128 wide each
        constexpr int moduleWidth = 128;
        constexpr int moduleKnobY = 196;
        constexpr int limiterX = 288;                // left edge of the Limiter and Stereo printing
        const juce::Point<int> gainCentre { 72, 82 };
    }

    /** The scale engraved round the Gain knob, in units from the knob's centre. */
    struct GainScale
    {
        float tickFrom, minorTo, majorTo;   // tick radii
        float minorWidth, majorWidth;       // tick strokes
        bool numbers;                       // print 0, 5, 10, 15, 20 at the major ticks
        float numberRadius, numberDrop;     // where (only with numbers)
    };

    constexpr GainScale fullGainScale    { 91.35f, 94.05f, 97.2f, 1.0f, 1.45f, true,  108.0f, 3.0f };
    constexpr GainScale compactGainScale { 29.5f,  31.5f,  33.0f, 0.8f, 1.2f,  false, 0.0f,   0.0f };   // ticks only: the value is printed under the knob

    // Ids of the preset menu's commands (presets themselves use 1 upwards).
    enum MenuCommand { save = 1001, saveAs, rename, remove, revert, reveal };
}

//==============================================================================
/** Everything inside the editor, at the base size of one view. A view switch replaces it. */
struct LufsMaxxEditor::Content final : public juce::Component,
                                       private juce::ChangeListener
{
    using SliderKind = ui::ParamSlider::Kind;
    using ToggleKind = ui::ParamToggle::Kind;

    Content (LufsMaxxProcessor& p, View view, std::function<void (View)> onViewKeyIn)
        : processor (p),
          state (p.apvts),
          isCompact (view == View::compact),
          onViewKey (std::move (onViewKeyIn)),
          wordmarkLight (ember::label (isCompact ? 13.0f : 18.0f, Weight::regular, 0.167f)),
          wordmarkBold (ember::label (isCompact ? 13.0f : 18.0f, Weight::semibold, 0.167f)),
          companyFont (ember::label (isCompact ? 7.0f : 8.0f, Weight::semibold, 0.25f)),
          titleFont (ember::label (isCompact ? 8.0f : 10.0f, Weight::semibold, 0.15f)),
          tagFont (ember::label (isCompact ? 7.0f : 8.0f, Weight::semibold, 0.18f)),
          numberFont (ember::mono (8.5f))
    {
        setTitle ("LufsMaxx");
        setFocusContainerType (FocusContainerType::focusContainer);
        setMouseClickGrabsKeyboardFocus (false);   // a click on the background moves no focus (the editor's comment)
        setOpaque (true);

        // The screens only one view has.
        if (isCompact)
        {
            loudness = std::make_unique<ui::LoudnessScreen> (processor.meters);
            bands = std::make_unique<ui::BandMeters>();
        }
        else
        {
            screen = std::make_unique<ui::MainScreen> (processor.meters);
        }

        for (auto* c : std::initializer_list<juce::Component*> {
                 &previousKey, &presetDisplay, &nextKey, &saveKey, &delta, &viewKey, &aboutKey, &bypass,
                 &meters,
                 &liftOn, &lift, &lifting, &clipOn, &clipMix, &clipShape, &punchOn, &punch, &catching,
                 &gain, &dc, &link, &character, &style, &stereoTransient, &stereoSustain, &stereoLink,
                 &output, &truePeak })
            addAndMakeVisible (c);

        for (auto* c : std::initializer_list<juce::Component*> { screen.get(), loudness.get(), bands.get() })
            if (c != nullptr)
                addAndMakeVisible (c);

        // The update notice: shown by setUpdateNotice(). Added before the dialogs, which stay on top of it.
        addChildComponent (updateBar);

        // Tab walks the header left to right: the notice's keys, "<", the preset display, ">" and
        // on to Bypass. JUCE sorts by top edge first, and the keys' bounds (with their shadow
        // margin) start above the preset display's, which would put it last. The rest of the
        // editor follows, by position.
        int focusOrder = 1;

        for (auto* c : std::initializer_list<juce::Component*> {
                 &updateBar, &previousKey, &presetDisplay, &nextKey, &saveKey, &delta, &viewKey, &aboutKey, &bypass })
            c->setExplicitFocusOrder (focusOrder++);

        describe();

        // Header.
        previousKey.onClick = [this] { processor.presetManager.loadPrevious(); };
        nextKey.onClick = [this] { processor.presetManager.loadNext(); };
        saveKey.onClick = [this] { savePreset(); };
        presetDisplay.onClick = [this] { showPresetMenu(); };
        aboutKey.onClick = [this] { showAbout (true); };
        viewKey.onClick = [this]
        {
            if (onViewKey != nullptr)
                onViewKey (isCompact ? View::full : View::compact);
        };

        processor.presetManager.addChangeListener (this);
        refreshPreset();

        // Screens.
        if (screen != nullptr)
        {
            screen->setCrossovers (LufsMaxxProcessor::crossoverFrequenciesHz().data());
            screen->setAutoReset (processor.getLoudnessAutoReset());
            screen->onAutoReset = [this] (bool on) { processor.setLoudnessAutoReset (on); };
            screen->onReset = [this] { processor.meters.requestLoudnessReset(); };
        }

        if (loudness != nullptr)
        {
            loudness->setAutoReset (processor.getLoudnessAutoReset());
            loudness->onAutoReset = [this] (bool on) { processor.setLoudnessAutoReset (on); };
            loudness->onReset = [this] { processor.meters.requestLoudnessReset(); };
        }

        // Dialogs.
        addChildComponent (about);
        about.onClose = [this] { showAbout (false, about.wasClosedByKeyboard()); };

        addChildComponent (prompt);
        // Back to the preset display only after a keyboard close: after a mouse close no key has
        // the focus (hiding the panel gave it away), so a later Return goes to the host, not to
        // the preset menu.
        prompt.onClose = [this]
        {
            if (prompt.wasClosedByKeyboard())
            {
                presetDisplay.grabKeyboardFocus();
                presetDisplay.showFocusRing();
            }
        };

        layOut();
    }

    ~Content() override
    {
        processor.presetManager.removeChangeListener (this);
    }

    /** The base size of this Content's view. */
    juce::Point<int> viewSize() const noexcept
    {
        return LufsMaxxEditor::baseSize (isCompact ? View::compact : View::full);
    }

    //==============================================================================
    void describe()
    {
        namespace key = descriptions::key;
        using descriptions::tooltip;

        previousKey.setTooltip (tooltip (key::presetPrevious));
        nextKey.setTooltip (tooltip (key::presetNext));
        saveKey.setTooltip (tooltip (key::presetSave));
        presetDisplay.setTooltip (tooltip (key::presetMenu));
        viewKey.setTooltip (tooltip (isCompact ? key::viewExpand : key::viewCompact));

        const std::pair<juce::SettableTooltipClient*, const char*> controls[] = {
            { &gain, params::id::gain }, { &output, params::id::output }, { &link, params::id::link },
            { &truePeak, params::id::truePeak }, { &character, params::id::character }, { &style, params::id::style },
            { &liftOn, params::id::liftOn }, { &lift, params::id::lift }, { &clipOn, params::id::clipOn },
            { &clipMix, params::id::clipMix }, { &clipShape, params::id::clipShape }, { &punchOn, params::id::punchOn },
            { &punch, params::id::punch }, { &stereoTransient, params::id::stereoTransient },
            { &stereoSustain, params::id::stereoSustain }, { &stereoLink, params::id::stereoLink },
            { &dc, params::id::dc }, { &delta, params::id::delta }, { &bypass, params::id::bypass } };

        for (const auto& [control, id] : controls)
            control->setTooltip (tooltip (id));

        for (int i = 0; i < params::styleNames().size(); ++i)
            style.setSegmentTooltip (i, tooltip (descriptions::choiceKey (params::id::style, i).toStdString()));

        for (int i = 0; i < params::clipShapeNames().size(); ++i)
            clipShape.setSegmentTooltip (i, tooltip (descriptions::choiceKey (params::id::clipShape, i).toStdString()));

        lifting.setTooltip (tooltip (key::meterLift));
        catching.setTooltip (tooltip (key::meterCatch));
    }

    //==============================================================================
    void layOut()
    {
        if (isCompact)
            layOutCompact();
        else
            layOutFull();

        // layOut() runs before this Content has bounds: size the dialogs from the view.
        const auto size = viewSize();
        about.setBounds (0, 0, size.x, size.y);
        prompt.setBounds (0, 0, size.x, size.y);
    }

    void layOutFull()
    {
        // Header.
        previousKey.setKeyBounds (404, 8, 24, 24);
        presetDisplay.setBounds (431, 7, 258, 27);
        nextKey.setKeyBounds (692, 8, 24, 24);
        saveKey.setKeyBounds (720, 8, 24, 24);
        delta.setKeyBounds (892, 8, 72, 24);
        viewKey.setKeyBounds (972, 8, 24, 24);
        aboutKey.setKeyBounds (1004, 8, 24, 24);
        bypass.setKeyBounds (1036, 8, 68, 24);
        updateBar.setBounds (update::NoticeBar::fullBounds);   // where ANYMEANS is printed

        // Screen and meters, inside their bezels.
        screen->setBounds (full::screenBezel.reduced ((int) ember::bezelInset));
        meters.setBounds (full::meterBezel.reduced ((int) ember::bezelInset));

        // Modules under the screen.
        ui::ParamToggle* const switches[] = { &liftOn, &clipOn, &punchOn };
        ui::ParamSlider* const knobs[] = { &lift, &clipMix, &punch };

        for (int i = 0; i < 3; ++i)
        {
            switches[i]->setKeyBounds (full::moduleX[i] + 16, 558, 26, 14);
            knobs[i]->setKnobCentre (full::moduleX[i] + 104, full::moduleKnobY);
        }

        lifting.setBounds (full::moduleX[0] + 8, 678, 192, 20);
        clipShape.setBounds (290, 678, 134, 21);
        catching.setBounds (full::moduleX[2] + 8, 678, 192, 20);

        // Tower.
        gain.setKnobCentre (full::towerX, full::gainY);
        dc.setKeyBounds (672, 320, 100, 24);
        link.setKeyBounds (780, 320, 100, 24);
        character.setKnobCentre (full::towerX, 428);
        style.setBounds (672, 514, 208, 23);
        stereoTransient.setKnobCentre (716, 619);
        stereoSustain.setKnobCentre (836, 619);
        stereoLink.setKeyBounds (756, 609, 40, 20);

        // Output: the fader runs beside the meters, on the same rows.
        const auto faderTop = meters.getY() + meters.getLayout().rowTop;
        const auto faderBottom = meters.getY() + meters.getLayout().rowBottom;
        output.setBounds (1042, faderTop - 18, 60, faderBottom - faderTop + 72);
        output.setFaderTravel (18, 18 + faderBottom - faderTop);
        truePeak.setKeyBounds (948, 652, 120, 24);
    }

    void layOutCompact()
    {
        // Header.
        previousKey.setKeyBounds (282, 6, 20, 20);
        presetDisplay.setBounds (305, 5, 170, 23);
        nextKey.setKeyBounds (478, 6, 20, 20);
        saveKey.setKeyBounds (502, 6, 20, 20);
        delta.setKeyBounds (592, 6, 52, 20);
        viewKey.setKeyBounds (652, 6, 20, 20);
        aboutKey.setKeyBounds (680, 6, 20, 20);
        bypass.setKeyBounds (708, 6, 64, 20);
        updateBar.setBounds (update::NoticeBar::compactBounds);   // where ANYMEANS is printed

        // Gain column: the knob, its value on the GAIN line, then DC Filter and Gain Match, as wide
        // together as the engraved line under them.
        gain.setKnobCentre (compact::gainCentre.x, compact::gainCentre.y);
        dc.setKeyBounds (8, 124, 56, 16);
        link.setKeyBounds (68, 124, 68, 16);

        // Screens and meters, inside their bezels.
        loudness->setBounds (compact::loudnessBezel.reduced ((int) ember::bezelInset));
        bands->setBounds (compact::bandsBezel.reduced ((int) ember::bezelInset));
        meters.setBounds (compact::meterBezel.reduced ((int) ember::bezelInset));

        // Limiter: Response with its line level with GAIN, Style right under it. Then Stereo, with
        // Link between its knobs on the footer line, under their captions (the knobs end at y 224),
        // so no part of a knob lies round the key.
        character.setKnobCentre (372, 82);
        style.setBounds (291, 124, 162, 18);
        stereoTransient.setKnobCentre (328, compact::moduleKnobY);
        stereoSustain.setKnobCentre (416, compact::moduleKnobY);
        stereoLink.setKeyBounds (352, 226, 40, 16);

        // Modules along the bottom, in signal order: switch, knob, and a footer on the y 234 line.
        ui::ParamToggle* const switches[] = { &liftOn, &clipOn, &punchOn };
        ui::ParamSlider* const knobs[] = { &lift, &clipMix, &punch };

        for (int i = 0; i < 3; ++i)
        {
            switches[i]->setKeyBounds (compact::moduleX[i] + 8, 163, 22, 12);
            knobs[i]->setKnobCentre (compact::moduleX[i] + compact::moduleWidth / 2, compact::moduleKnobY);
        }

        lifting.setBounds (compact::moduleX[0] + 4, 227, 120, 14);
        clipShape.setBounds (compact::moduleX[1] + 9, 226, 110, 16);
        catching.setBounds (compact::moduleX[2] + 4, 227, 120, 14);

        // Output: the fader beside OUT, on the meters' rows. True Peak on the footer line.
        const auto faderTop = meters.getY() + meters.getLayout().rowTop;
        const auto faderBottom = meters.getY() + meters.getLayout().rowBottom;
        output.setBounds (720, faderTop - 12, 48, faderBottom - faderTop + 44);
        output.setFaderTravel (12, 12 + faderBottom - faderTop);
        truePeak.setKeyBounds (654, 226, 64, 16);
    }

    void resized() override
    {
        about.setBounds (getLocalBounds());
        prompt.setBounds (getLocalBounds());

        if (overlay != nullptr)
            overlay->setBounds (getLocalBounds());
    }

    //==============================================================================
    /** The scale engraved round the Gain knob: 0 to 20 dB, one tick per dB. */
    void paintGainScale (juce::Graphics& g, juce::Point<float> centre, const GainScale& scale)
    {
        const auto& range = gain.getParameter().getNormalisableRange();
        const auto steps = juce::jlimit (1, 40, juce::roundToInt (range.end - range.start));

        for (int i = 0; i <= steps; ++i)
        {
            const auto angle = ember::knobStart + (ember::knobEnd - ember::knobStart) * (float) i / (float) steps;
            const auto major = i % 5 == 0;

            g.setColour (juce::Colour (major ? 0xff7c8394 : 0xff4a4f5b));
            g.drawLine ({ centre.getPointOnCircumference (scale.tickFrom, angle),
                          centre.getPointOnCircumference (major ? scale.majorTo : scale.minorTo, angle) },
                        major ? scale.majorWidth : scale.minorWidth);

            if (major && scale.numbers)
            {
                const auto at = centre.getPointOnCircumference (scale.numberRadius, angle);
                g.setColour (col::inkFaint);
                ember::text (g, numberFont, juce::String (juce::roundToInt (range.start) + i), at.x, at.y + scale.numberDrop, Align::centre);
            }
        }
    }

    /** Everything that never changes: the chassis and what is printed and engraved on it. */
    void paintChassis (juce::Graphics& g)
    {
        if (isCompact)
            paintChassisCompact (g);
        else
            paintChassisFull (g);
    }

    void paintChassisFull (juce::Graphics& g)
    {
        ember::chassis (g, juce::Rectangle<float> ((float) baseWidth, (float) baseHeight));

        // Header: the name, the company (not while the update notice takes its place), an
        // engraved line under them.
        g.setColour (col::ink);
        ember::text (g, wordmarkLight, "LUFS", 16.0f, 27.0f);
        ember::text (g, wordmarkBold, "MAXX", 16.0f + ember::textWidth (wordmarkLight, "LUFS"), 27.0f);
        g.setColour (col::inkSoft);

        if (companyShown)
            ember::text (g, companyFont, "ANYMEANS", 176.0f, 27.0f);

        ember::grooveH (g, 0.0f, 40.0f, (float) baseWidth);

        ember::bezel (g, full::screenBezel.toFloat());
        ember::bezel (g, full::meterBezel.toFloat());

        // Modules: a title and where in the signal path each one sits.
        const char* const titles[] = { "LIFT", "SOFT CLIP", "PUNCH" };
        const char* const places[] = { "PRE", "PRE", "POST" };

        for (int i = 0; i < 3; ++i)
        {
            const auto x = (float) full::moduleX[i];
            g.setColour (col::ink);
            ember::text (g, titleFont, titles[i], x + 50.0f, 569.0f);
            g.setColour (col::inkFaint);
            ember::text (g, tagFont, places[i], x + 192.0f, 569.0f, Align::right);
        }

        ember::grooveV (g, 224.0f, 556.0f, 136.0f);
        ember::grooveV (g, 432.0f, 556.0f, 136.0f);

        // Gain: the scale engraved round the knob, 0 to 20 dB.
        paintGainScale (g, { (float) full::towerX, (float) full::gainY }, fullGainScale);

        // Limiter and Stereo.
        ember::grooveH (g, 672.0f, 358.0f, 208.0f);
        g.setColour (col::ink);
        ember::text (g, titleFont, "LIMITER", 672.0f, 381.0f);
        g.setColour (col::inkFaint);
        ember::text (g, tagFont, "FAST", 724.0f, 460.0f, Align::right);
        ember::text (g, tagFont, "SLOW", 828.0f, 460.0f);

        ember::grooveDashed (g, 672.0f, 550.0f, 208.0f);
        g.setColour (col::ink);
        ember::text (g, titleFont, "STEREO", 672.0f, 573.0f);
    }

    void paintChassisCompact (juce::Graphics& g)
    {
        ember::chassis (g, juce::Rectangle<float> ((float) compactWidth, (float) compactHeight));

        // Header: the name, the company (as far from the name, for its size, as in the full view;
        // not while the update notice takes its place), an engraved line under them.
        g.setColour (col::ink);
        ember::text (g, wordmarkLight, "LUFS", 8.0f, 21.0f);
        ember::text (g, wordmarkBold, "MAXX", 8.0f + ember::textWidth (wordmarkLight, "LUFS"), 21.0f);
        g.setColour (col::inkSoft);

        if (companyShown)
            ember::text (g, companyFont, "ANYMEANS", 124.0f, 21.0f);

        ember::grooveH (g, 0.0f, 32.0f, (float) compactWidth);

        ember::bezel (g, compact::loudnessBezel.toFloat());
        ember::bezel (g, compact::bandsBezel.toFloat());
        ember::bezel (g, compact::meterBezel.toFloat());

        // Gain: ticks only (the value is printed right under the knob), a line under its keys.
        paintGainScale (g, compact::gainCentre.toFloat(), compactGainScale);
        ember::grooveH (g, 8.0f, 152.0f, 128.0f);

        // Limiter and Stereo. LIMITER is on the top band's caption row (y 56), with INTEGRATED
        // and MULTIBAND on the screens.
        const auto x = (float) compact::limiterX;
        g.setColour (col::ink);
        ember::text (g, titleFont, "LIMITER", x, 56.0f);
        g.setColour (col::inkFaint);
        ember::text (g, tagFont, "FAST", 350.0f, 98.0f, Align::right);
        ember::text (g, tagFont, "SLOW", 394.0f, 98.0f);

        ember::grooveDashed (g, x, 152.0f, 168.0f);
        g.setColour (col::ink);
        ember::text (g, titleFont, "STEREO", x, 172.0f);

        // Modules: a title and where in the signal path each one sits.
        const char* const titles[] = { "LIFT", "SOFT CLIP", "PUNCH" };
        const char* const places[] = { "PRE", "PRE", "POST" };

        for (int i = 0; i < 3; ++i)
        {
            const auto left = (float) compact::moduleX[i];
            g.setColour (col::ink);
            ember::text (g, titleFont, titles[i], left + 36.0f, 172.0f);
            g.setColour (col::inkFaint);
            ember::text (g, tagFont, places[i], left + (float) compact::moduleWidth - 8.0f, 172.0f, Align::right);
        }

        // Separators in the bottom row only: in the top band the screen bezels part the columns.
        for (auto grooveX : { 140.0f, 276.0f, 468.0f })
            ember::grooveV (g, grooveX, 160.0f, 84.0f);
    }

    void paint (juce::Graphics& g) override
    {
        const auto size = viewSize().toFloat();
        const auto scale = juce::jlimit (0.5f, 3.0f, std::round (ember::pixelScale (g) * 64.0f) / 64.0f);

        if (! juce::approximatelyEqual (scale, chassisScale) || ! chassisImage.isValid())
        {
            chassisScale = scale;
            chassisImage = juce::Image (juce::Image::RGB, juce::roundToInt (std::ceil (size.x * scale)),
                                        juce::roundToInt (std::ceil (size.y * scale)), true);
            juce::Graphics ig (chassisImage);
            ig.addTransform (juce::AffineTransform::scale (scale));
            paintChassis (ig);
        }

        ember::drawScaled (g, chassisImage, juce::Rectangle<float> (size.x, size.y));

        // The one caption that dims with its module (the compact view prints no Shape caption).
        if (! isCompact)
        {
            g.setColour (col::inkSoft.withMultipliedAlpha (clipOn.getToggleState() ? 1.0f : 0.42f));
            ember::text (g, tagFont, "SHAPE", 248.0f, 691.0f);
        }
    }

    //==============================================================================
    void tick (float seconds, ui::DemoFeeder* demo)
    {
        lufsmaxx::MeterFrame frame;
        const auto fresh = processor.meters.readFrame (frame);

        if (fresh && demo != nullptr)
            demo->decorate (frame);

        const auto* shown = fresh ? &frame : nullptr;

        if (screen != nullptr)
        {
            screen->setCeilingDb ((float) output.getValue());
            screen->setTruePeakOn (truePeak.getToggleState());
            screen->setAutoReset (processor.getLoudnessAutoReset());
            screen->update (shown, seconds);
        }

        if (loudness != nullptr)
        {
            loudness->setCeilingDb ((float) output.getValue());
            loudness->setTruePeakOn (truePeak.getToggleState());
            loudness->setAutoReset (processor.getLoudnessAutoReset());
            loudness->update (seconds);
        }

        if (bands != nullptr)
            bands->update (shown, seconds);

        meters.update (shown, processor.getTotalNumOutputChannels(), seconds);

        lifting.update (fresh && liftOn.getToggleState() ? frame.liftDb : 0.0f, seconds);
        catching.update (fresh ? frame.catchReductionDb : 0.0f, seconds);

        // A module that is switched off shows its controls at reduced strength.
        const auto liftIsOn = liftOn.getToggleState(), clipIsOn = clipOn.getToggleState(), punchIsOn = punchOn.getToggleState();

        lift.setDimmed (! liftIsOn);
        lifting.setAlpha (liftIsOn ? 1.0f : 0.42f);
        clipMix.setDimmed (! clipIsOn);
        clipShape.setAlpha (clipIsOn ? 1.0f : 0.42f);
        punch.setDimmed (! punchIsOn);

        if (! isCompact && clipIsOn != clipWasOn)
        {
            clipWasOn = clipIsOn;
            repaint (240, 680, 48, 16);   // the Shape caption
        }

        // Whether the preset is modified is not broadcast: look.
        if (const auto modified = processor.presetManager.isModified(); modified != presetModified)
            refreshPreset();
    }

    //==============================================================================
    // Presets

    void changeListenerCallback (juce::ChangeBroadcaster*) override
    {
        refreshPreset();
    }

    void refreshPreset()
    {
        auto& presets = processor.presetManager;
        const auto current = presets.currentPreset();

        presetModified = presets.isModified();
        presetDisplay.setPreset (current.category, current.name, presetModified);

        // The compact display has no room for the category: it goes into the hover help.
        if (isCompact)
        {
            const auto help = descriptions::tooltip (descriptions::key::presetMenu);
            presetDisplay.setTooltip ((current.category.isNotEmpty() ? current.category + " preset" : juce::String ("Preset"))
                                      + "\n" + help.fromFirstOccurrenceOf ("\n", false, false));
        }
    }

    void showPresetMenu()
    {
        auto& presets = processor.presetManager;
        presets.refreshUserPresets();
        menuPresets = presets.allPresets();

        // One section per category, in the order the categories first appear.
        {
            juce::StringArray categories;

            for (const auto& preset : menuPresets)
                categories.addIfNotAlreadyThere (preset.category);

            std::stable_sort (menuPresets.begin(), menuPresets.end(), [&categories] (const auto& a, const auto& b)
            {
                return categories.indexOf (a.category) < categories.indexOf (b.category);
            });
        }

        const auto current = presets.currentPreset();
        juce::PopupMenu menu;
        juce::String category;

        for (size_t i = 0; i < menuPresets.size(); ++i)
        {
            const auto& preset = menuPresets[i];

            if (preset.category != category)
            {
                category = preset.category;
                menu.addSectionHeader (category);
            }

            const auto isCurrent = current.isValid() && preset.name == current.name && preset.isFactory == current.isFactory;
            menu.addItem ((int) i + 1, preset.name, true, isCurrent);
        }

        static const juce::String ellipsis (juce::CharPointer_UTF8 ("\xe2\x80\xa6"));

        menu.addSeparator();
        menu.addItem (MenuCommand::save, "Save", presets.canSave() && presetModified);
        menu.addItem (MenuCommand::saveAs, "Save As" + ellipsis);
        menu.addItem (MenuCommand::rename, "Rename" + ellipsis, current.isUser());
        menu.addItem (MenuCommand::remove, "Delete" + ellipsis, current.isUser());
        menu.addItem (MenuCommand::revert, "Revert Changes", current.isValid() && presetModified);
        menu.addSeparator();
        menu.addItem (MenuCommand::reveal, "Show Preset Folder");

        auto options = juce::PopupMenu::Options()
                           .withTargetComponent (presetDisplay)
                           .withMinimumWidth (presetDisplay.getWidth())
                           .withMaximumNumColumns (1);

        // The compact view is too low to hold the list inside it: there the menu opens as its own
        // window, at the scale of the display.
        if (! isCompact)
            options = options.withParentComponent (this);

        menu.setLookAndFeel (&getLookAndFeel());
        menuOpen = true;
        menu.showMenuAsync (options, [safe = juce::Component::SafePointer<Content> (this)] (int result)
        {
            if (safe == nullptr)
                return;

            safe->menuOpen = false;

            // A retired Content (the view changed while the menu was open) has no parent: ignore the choice.
            if (safe->getParentComponent() != nullptr)
                safe->handleMenu (result);
        });
    }

    void handleMenu (int result)
    {
        auto& presets = processor.presetManager;

        if (result >= 1 && result <= (int) menuPresets.size())
        {
            if (! presets.load (menuPresets[(size_t) result - 1]))
                prompt.showMessage ("Preset not loaded", "The preset file could not be read.");

            return;
        }

        switch (result)
        {
            case MenuCommand::save:    savePreset(); break;
            case MenuCommand::saveAs:  savePresetAs(); break;
            case MenuCommand::revert:  presets.reloadCurrent(); break;
            case MenuCommand::reveal:  presets.revealUserFolder(); break;

            case MenuCommand::rename:
                prompt.askForText ("Rename preset", "New name", presets.currentName(), "Rename", [this] (const juce::String& name)
                {
                    report ("Preset not renamed", processor.presetManager.renameCurrent (name));
                });
                break;

            case MenuCommand::remove:
                prompt.askToConfirm ("Delete preset", "Delete \"" + presets.currentName() + "\"? Your current settings stay as they are.",
                                     "Delete", [this]
                {
                    report ("Preset not deleted", processor.presetManager.deleteCurrent());
                });
                break;

            default: break;
        }
    }

    void savePreset()
    {
        auto& presets = processor.presetManager;

        if (presets.canSave())
            report ("Preset not saved", presets.save());
        else
            savePresetAs();   // factory presets cannot be overwritten
    }

    void savePresetAs()
    {
        const auto current = processor.presetManager.currentPreset();

        prompt.askForText ("Save preset", "Name", current.isUser() ? current.name : juce::String(), "Save", [this] (const juce::String& name)
        {
            auto& presets = processor.presetManager;

            if (! presets.userPresetExists (name))
            {
                report ("Preset not saved", presets.saveAs (name));
                return;
            }

            prompt.askToConfirm ("Replace preset", "A preset named \"" + name + "\" exists. Replace it?", "Replace", [this, name]
            {
                report ("Preset not saved", processor.presetManager.saveAs (name, {}, true));
            });
        });
    }

    void report (const juce::String& title, const juce::Result& result)
    {
        if (result.failed())
            prompt.showMessage (title, result.getErrorMessage());

        refreshPreset();
    }

    //==============================================================================
    /** Shows or hides About and settings. On hiding, `focusGear` gives the keyboard focus back to
        the gear key (a keyboard close); otherwise no key has it (a mouse close: hiding the panel
        gave the focus away), so a later Return goes to the host and never reopens the panel. */
    void showAbout (bool shouldShow, bool focusGear = false)
    {
        about.setVisible (shouldShow);

        if (shouldShow)
        {
            // Not toFront (true): that would move the focus from the panel's Close key (given when
            // the panel shows) to the panel itself, and Tab would then walk the header behind it.
            // From Close, Tab stays inside the panel (a keyboard focus container).
            about.toFront (false);
            about.focusClose();

            if (overlay != nullptr)
                overlay->toFront (false);

            if (onAboutShown != nullptr)
                onAboutShown();   // the update hook reads the switch from the user settings file again
        }
        else if (focusGear)
        {
            aboutKey.grabKeyboardFocus();
            aboutKey.showFocusRing();
        }
    }

    void setOverlay (std::unique_ptr<juce::Component> newOverlay)
    {
        if (overlay != nullptr)
            removeChildComponent (overlay.get());

        overlay = std::move (newOverlay);

        // Everything else is disabled while an overlay is up, so neither the mouse, the keyboard
        // nor an accessibility client can reach it.
        for (auto* child : getChildren())
            child->setEnabled (overlay == nullptr);

        showNoticeOrCompany();

        if (overlay != nullptr)
        {
            addAndMakeVisible (*overlay);
            overlay->setBounds (getLocalBounds());
            overlay->setEnabled (true);
            overlay->setAlwaysOnTop (true);
            overlay->toFront (true);
        }
    }

    /** Shows `n` in the header where ANYMEANS is printed (ANYMEANS is left out while it shows),
        or removes it. Hidden while an overlay is up. */
    void setUpdateNotice (const std::optional<update::Notice>& n)
    {
        notice = n;

        if (n.has_value())
            updateBar.setNotice (*n);

        showNoticeOrCompany();
    }

    /** The "Check for updates" switch in the panel (nothing: no update check to switch). The
        gear key is named for what the panel holds: "About and settings" with the switch, "About"
        without it (development builds only: a shipped build always has the update check). */
    void setUpdateSwitch (std::optional<bool> on)
    {
        about.setUpdateSwitch (on);

        const juce::String keyName (on.has_value() ? "About and settings" : "About");
        aboutKey.setName (keyName);
        aboutKey.setButtonText (keyName);
        aboutKey.setTitle (keyName);
        aboutKey.setTooltip (on.has_value() ? "About and settings\nProduct, version, licence and the update check."
                                            : "About\nProduct, version and licence.");
    }

    // The notice, if any, in ANYMEANS's place; under an overlay, ANYMEANS as without a notice.
    void showNoticeOrCompany()
    {
        const auto showNotice = notice.has_value() && overlay == nullptr;

        // The notice going (a dismissal from the keyboard) leaves no key with the focus. Without
        // this, hiding it with the focus on its x would ask the window for a key to focus: in the
        // Standalone, its "Settings..." key, which a later Return would press.
        if (! showNotice && updateBar.hasKeyboardFocus (true))
            updateBar.giveAwayKeyboardFocus();

        updateBar.setVisible (showNotice);

        if (companyShown == showNotice)
        {
            companyShown = ! showNotice;
            chassisImage = {};   // ANYMEANS is printed on the chassis
            repaint();
        }
    }

    //==============================================================================
    LufsMaxxProcessor& processor;
    juce::AudioProcessorValueTreeState& state;
    const bool isCompact;                                  // built for the compact view
    const float keyText = isCompact ? 7.5f : 8.5f;         // key names: size and letter spacing
    const float keyTracking = isCompact ? 0.08f : 0.14f;   // compact: tighter, so a lamp fits beside the name
    const ToggleKind lampKey = isCompact ? ToggleKind::keyCompact : ToggleKind::key;
    std::function<void (View)> onViewKey;
    std::function<void()> onAboutShown;   // set by the editor

    juce::Font wordmarkLight, wordmarkBold, companyFont, titleFont, tagFont, numberFont;
    juce::Image chassisImage;
    float chassisScale = 0.0f;

    // Header. The keys with a lamp have it in both views; in the compact one it sits closer to the name.
    ui::IconKey previousKey { ember::Icon::previous, "Previous preset" };
    ui::PresetDisplay presetDisplay { isCompact };
    ui::IconKey nextKey { ember::Icon::next, "Next preset" };
    ui::IconKey saveKey { ember::Icon::save, "Save preset" };
    ui::ParamToggle delta { state, params::id::delta, lampKey, {}, keyText, keyTracking };
    ui::IconKey viewKey { isCompact ? ember::Icon::expand : ember::Icon::collapse, isCompact ? "Full view" : "Compact view" };
    ui::IconKey aboutKey { ember::Icon::settings, "About" };   // a gear: users look there for settings
    ui::ParamToggle bypass { state, params::id::bypass, ToggleKind::bypass, {}, keyText, keyTracking };
    update::NoticeBar updateBar { isCompact };         // in ANYMEANS's place while a newer version is out
    std::optional<update::Notice> notice;
    bool companyShown = true;                           // ANYMEANS is printed (no notice shown)

    // Screens: the main screen in the full view; the loudness and multiband screens in the compact one.
    std::unique_ptr<ui::MainScreen> screen;
    std::unique_ptr<ui::LoudnessScreen> loudness;
    std::unique_ptr<ui::BandMeters> bands;
    ui::MeterStrip meters { isCompact ? ui::MeterStrip::compactLayout : ui::MeterStrip::fullLayout };

    // Modules.
    ui::ParamToggle liftOn { state, params::id::liftOn, ToggleKind::power };
    ui::ParamSlider lift { state, params::id::lift, isCompact ? SliderKind::compactSmall : SliderKind::inlined, "Amount" };
    ui::ActivityMeter lifting { "Lifting", 10.0f, true, isCompact ? 30 : 64, isCompact ? 7.0f : 8.0f };

    ui::ParamToggle clipOn { state, params::id::clipOn, ToggleKind::power };
    ui::ParamSlider clipMix { state, params::id::clipMix, isCompact ? SliderKind::compactSmall : SliderKind::inlined, "Mix" };
    ui::ChoiceSelector clipShape { state, params::id::clipShape,
                                   isCompact ? juce::Array<int> { 34, 34, 34 } : juce::Array<int> { 42, 42, 42 },
                                   isCompact ? 7.5f : 8.5f };

    ui::ParamToggle punchOn { state, params::id::punchOn, ToggleKind::power };
    ui::ParamSlider punch { state, params::id::punch, isCompact ? SliderKind::compactSmall : SliderKind::inlined, "Amount" };
    ui::ActivityMeter catching { "Catch", 6.0f, false, isCompact ? 36 : 56, isCompact ? 7.0f : 8.0f };

    // Gain, the limiter and Stereo (the tower in the full view).
    ui::ParamSlider gain { state, params::id::gain, isCompact ? SliderKind::compactHero : SliderKind::hero, "Gain" };
    ui::ParamToggle dc { state, params::id::dc, lampKey, "DC Filter", keyText, keyTracking };
    ui::ParamToggle link { state, params::id::link, lampKey, "Gain Match", keyText, keyTracking };
    ui::ParamSlider character { state, params::id::character, isCompact ? SliderKind::compactMid : SliderKind::mid, "Response" };
    ui::ChoiceSelector style { state, params::id::style,
                               isCompact ? juce::Array<int> { 32, 54, 34, 32 } : juce::Array<int> { 44, 66, 44, 44 },
                               isCompact ? 7.5f : 8.5f };
    ui::ParamSlider stereoTransient { state, params::id::stereoTransient, isCompact ? SliderKind::compactSmall : SliderKind::small, "Transient" };
    ui::ParamSlider stereoSustain { state, params::id::stereoSustain, isCompact ? SliderKind::compactSmall : SliderKind::small, "Sustain" };
    ui::ParamToggle stereoLink { state, params::id::stereoLink, ToggleKind::plain, "Link", keyText, keyTracking };

    // Output.
    ui::ParamSlider output { state, params::id::output, isCompact ? SliderKind::faderCompact : SliderKind::fader, "Output" };
    ui::ParamToggle truePeak { state, params::id::truePeak, lampKey, {}, keyText, keyTracking };

    // UI-only behaviours of the two Link switches.
    Follow gainMovesOutput { gain, output.getParameter(), link.getParameter(), -1.0f };
    Follow transientMovesSustain { stereoTransient, stereoSustain.getParameter(), stereoLink.getParameter(), 1.0f };
    Follow sustainMovesTransient { stereoSustain, stereoTransient.getParameter(), stereoLink.getParameter(), 1.0f };

    std::vector<presets::Preset> menuPresets;   // what the open preset menu lists
    bool presetModified = false;
    bool clipWasOn = false;
    bool menuOpen = false;   // a preset menu of this Content is open

    ui::AboutPanel about;
    ui::PromptPanel prompt;
    std::unique_ptr<juce::Component> overlay;

    juce::TooltipWindow tooltips { this, 650 };
};

//==============================================================================
LufsMaxxEditor::LufsMaxxEditor (LufsMaxxProcessor& p)
    : AudioProcessorEditor (&p), owner (p)
{
    setLookAndFeel (&lookAndFeel);
    setOpaque (true);

    // The keyboard focus goes only where the user clicks a key or Tabs to one (see
    // createKeyboardFocusTraverser()). Tab still wraps round the editor's keys.
    setFocusContainerType (FocusContainerType::keyboardFocusContainer);
    setMouseClickGrabsKeyboardFocus (false);

    // First, so that "--demo-view" can choose the view the editor opens in.
    demo = ui::DemoFeeder::createIfRequested (owner);

    // Reopen in the view and at the zoom saved with the session. A size of another shape (an older
    // session) says nothing about the zoom: start at 100 %.
    seen = owner.getEditorLayout();
    shownView = seen.view;
    const auto zoom = zoomOf (seen.view, seen.size).value_or (1.0);

    content = makeContent (shownView);
    addAndMakeVisible (*content);

    setResizable (true, true);
    const auto smallest = sizeFor (shownView, minZoom), largest = sizeFor (shownView, maxZoom);
    setResizeLimits (smallest.x, smallest.y, largest.x, largest.y);   // resizes; the setSize below wins
    getConstrainer()->setFixedAspectRatio ((double) baseSize (shownView).x / (double) baseSize (shownView).y);

    const auto size = sizeFor (shownView, zoom);
    setSize (size.x, size.y);
    chosenZoom = zoom;   // the limits above resized the editor once on the way: not a choice

    if (demo != nullptr)
        if (auto sample = ui::DemoFeeder::createSampleOverlayIfRequested())
            setOverlay (std::move (sample));

    // While not activated, the key-entry screen covers everything (it wins over the demo overlay).
    licenceHook = activation::EditorHook::create (owner.licence.get(), *this);

    // The update notice, a few seconds after opening, at most one request a day (update/UpdateUI.h),
    // and the "Check for updates" switch in the About and settings panel.
    updateHook = update::EditorHook::create (*this, owner);

    // "--demo-licence": a stand-in licence section in the About and settings panel, for
    // screenshots of a build without activation.
    if (demo != nullptr && ! content->about.hasExtra())
        if (auto sample = ui::DemoFeeder::createSampleLicenceIfRequested())
            setAboutExtra (std::move (sample));

    lastTick = juce::Time::getMillisecondCounterHiRes();
    startTimerHz (meterRateHz);
}

LufsMaxxEditor::~LufsMaxxEditor()
{
    stopTimer();

    // A compact preset menu is a window of its own, not a child of the Content: it would outlive
    // the editor (and its LookAndFeel). Only when one of this editor's menus is open, as in rebuild().
    const auto ownMenuOpen = std::any_of (retired.begin(), retired.end(), [] (const auto& c) { return c->menuOpen; });

    if (ownMenuOpen || (content != nullptr && content->menuOpen))
        juce::PopupMenu::dismissAllActiveMenus();

    updateHook.reset();   // never waits: the processor keeps the update checker
    licenceHook.reset();
    demo.reset();
    retired.clear();
    content.reset();
    setLookAndFeel (nullptr);
}

//==============================================================================
juce::Point<int> LufsMaxxEditor::baseSize (View view) noexcept
{
    return view == View::compact ? juce::Point<int> (compactWidth, compactHeight) : juce::Point<int> (baseWidth, baseHeight);
}

juce::Point<int> LufsMaxxEditor::sizeFor (View view, double zoom) noexcept
{
    const auto base = baseSize (view);
    const auto width = juce::roundToInt (base.x * juce::jlimit (minZoom, maxZoom, zoom));
    return { width, juce::roundToInt (width * (double) base.y / (double) base.x) };
}

std::optional<double> LufsMaxxEditor::zoomOf (View view, juce::Point<int> size) noexcept
{
    const auto base = baseSize (view);

    if (size.x <= 0 || size.y <= 0
        || std::abs ((double) size.x / size.y - (double) base.x / base.y) >= 0.02)
        return {};

    return (double) size.x / base.x;
}

double LufsMaxxEditor::fitZoom (View view, double zoom, juce::Rectangle<int> area) noexcept
{
    if (area.isEmpty())
        return zoom;

    const auto base = baseSize (view);
    const auto fits = juce::jmin ((double) area.getWidth() / base.x,
                                  (double) (area.getHeight() - hostChrome) / base.y);
    return juce::jmax (minZoom, juce::jmin (zoom, fits));
}

bool LufsMaxxEditor::isUpToDate (const EditorLayout& chosen, const EditorLayout& last, View shown, bool overlayUp) noexcept
{
    return chosen == last && shown == (overlayUp ? View::full : chosen.view);
}

LufsMaxxEditor::Shown LufsMaxxEditor::nextShown (const EditorLayout& chosen, bool overlayUp, double zoomNow,
                                                 juce::Rectangle<int> area) noexcept
{
    const auto view = overlayUp ? View::full : chosen.view;   // overlays always get the full view
    const auto own = zoomOf (chosen.view, chosen.size);       // the zoom the layout itself carries
    auto zoom = own.value_or (zoomNow);

    // The full view is about 2.8 times as tall as the compact one: when an overlay forces it on a
    // compact choice, it must still fit on the screen, or its controls end up below the edge.
    // The same when the layout carries no zoom of its own (an older session, or one saved before
    // the editor was first opened, restored while compact is shown): the zoom in use may be a
    // compact one, far too large for the full view.
    if (view != chosen.view || ! own.has_value())
        zoom = fitZoom (view, zoom, area);

    return { view, juce::jlimit (minZoom, maxZoom, zoom) };
}

//==============================================================================
juce::Rectangle<int> LufsMaxxEditor::displayArea() const
{
    const auto& displays = juce::Desktop::getInstance().getDisplays();
    const auto* display = isShowing() ? displays.getDisplayForRect (getScreenBounds()) : nullptr;

    if (display == nullptr)
        display = displays.getPrimaryDisplay();   // not on screen yet (the constructor)

    return display != nullptr ? display->userBounds.getSmallestIntegerContainer() : juce::Rectangle<int>();
}

std::unique_ptr<LufsMaxxEditor::Content> LufsMaxxEditor::makeContent (View view)
{
    auto c = std::make_unique<Content> (owner, view, [this] (View v) { requestView (v); });
    c->setBounds ({ 0, 0, baseSize (view).x, baseSize (view).y });

    // The notice's keys. A copy of the notice is passed: a dismiss empties updateNotice while
    // its handler runs. (Retired Contents keep these; the editor outlives them.)
    c->updateBar.onDownload = [this]
    {
        if (updateNotice.has_value() && onUpdateDownload != nullptr)
        {
            const auto n = *updateNotice;
            onUpdateDownload (n);
        }
    };

    c->updateBar.onDismiss = [this]
    {
        if (updateNotice.has_value() && onUpdateDismiss != nullptr)
        {
            const auto n = *updateNotice;
            onUpdateDismiss (n);
        }
    };

    c->setUpdateNotice (updateNotice);

    // The "Check for updates" switch in the About and settings panel (shown only while the update
    // hook sets it), and the panel opening.
    c->about.onUpdateSwitch = [this] (bool on)
    {
        updateSwitch = on;

        if (onUpdateSwitch != nullptr)
            onUpdateSwitch (on);
    };

    c->onAboutShown = [this]
    {
        if (onAboutOpened != nullptr)
            onAboutOpened();
    };

    c->setUpdateSwitch (updateSwitch);
    return c;
}

void LufsMaxxEditor::requestView (View view)
{
    // Keep the zoom the user chose, unless the other view would not fit on the screen at it: then
    // the largest zoom that fits (fitZoom). A fitted zoom is not a choice: chosenZoom stays, so the
    // way back returns to it.
    const EditorLayout layout { view, sizeFor (view, fitZoom (view, chosenZoom, displayArea())) };
    owner.setEditorLayout (layout);   // one write: no thread sees the view without its size
    seen = layout;                    // this editor's own write: followProcessor does not take its zoom as chosen

    // The view is saved with the session: tell the host the session changed, so closing the project
    // asks to save it. Corner resizes do not do this; a view switch is a deliberate choice.
    owner.updateHostDisplay (juce::AudioProcessor::ChangeDetails().withNonParameterStateChanged (true));

    followProcessor (true);   // at once; the old Content is retired, not deleted, so this is safe inside its click
}

void LufsMaxxEditor::followProcessor (bool fromViewKey)
{
    const auto chosen = owner.getEditorLayout();   // one read: the view and the size together
    const auto overlayUp = getOverlay() != nullptr;

    if (isUpToDate (chosen, seen, shownView, overlayUp))
        return;   // the usual case on every tick, decided before the display is looked up

    // A session restored while a prompt is open (a preset name being typed, a delete to confirm)
    // that would change the view waits until the prompt closes: a new Content would drop it
    // without an answer. `seen` stays, so the next tick tries again; resized() cannot store over
    // the restored layout meanwhile (its write only lands on `seen`). Under an overlay nothing
    // can be typed, so nothing waits then.
    if (chosen != seen && ! overlayUp && chosen.view != shownView && content->prompt.isVisible())
        return;

    // A layout this editor did not write (a session restored while it is open) brings the zoom
    // chosen with it. An older session's size (another shape) has none: the chosen zoom stays.
    if (chosen != seen)
        chosenZoom = zoomOf (chosen.view, chosen.size).value_or (chosenZoom);

    const auto next = nextShown (chosen, overlayUp, chosenZoom, displayArea());
    seen = chosen;

    if (next.view != shownView)
        rebuild (next.view, fromViewKey);

    applyZoom (next.zoom);
}

void LufsMaxxEditor::rebuild (View view, bool fromViewKey)
{
    // Only when this editor's own menu is open. A JUCE menu is modal, so while it is open no
    // other LufsMaxx instance in the process has one open: nobody else's menu is closed. (A menu
    // does not close itself when its target is deleted.)
    if (content->menuOpen)
        juce::PopupMenu::dismissAllActiveMenus();

    auto extra = content->about.takeExtra();          // the licence section
    const auto sticky = content->meters.getSticky();  // overs that stay until a click

    if (content->screen != nullptr)
        peakLabels = content->screen->getPeakLabels();   // kept here while the compact view is shown

    // A switch made from the keyboard (Return on the view key, its ring showing) keeps the ring
    // on the new view key, so the next Return switches back; after a click it shows none.
    const auto viewKeyRing = fromViewKey && content->viewKey.isFocusRingShown();

    removeChildComponent (content.get());
    retired.push_back (std::move (content));   // may be inside one of its callbacks: delete later

    shownView = view;
    content = makeContent (view);
    addAndMakeVisible (*content, 0);   // index 0: behind the resize corner
    content->about.setExtra (std::move (extra));
    content->meters.setSticky (sticky);

    if (content->screen != nullptr)
        content->screen->setPeakLabels (peakLabels);

    // The new limits, without resizing (setResizeLimits would resize and re-create the corner).
    // They are in place before applyZoom() resizes, so a host that checks them then sees these.
    const auto smallest = sizeFor (view, minZoom), largest = sizeFor (view, maxZoom);
    getConstrainer()->setSizeLimits (smallest.x, smallest.y, largest.x, largest.y);
    getConstrainer()->setFixedAspectRatio ((double) baseSize (view).x / (double) baseSize (view).y);

    // Only a switch made with the view key (a click, a key press or an accessibility press, which
    // does not move keyboard focus) puts focus on the new view key, so the user keeps their place.
    // A rebuild for a host restore or an overlay never takes focus: that could pull the host's
    // keyboard focus into the plug-in window. An editor not on screen (a test) has no focus to give.
    if (fromViewKey && content->isShowing())
    {
        content->viewKey.grabKeyboardFocus();

        if (viewKeyRing)
            content->viewKey.showFocusRing();
    }
}

void LufsMaxxEditor::applyZoom (double zoom)
{
    const juce::ScopedValueSetter<bool> applying (applyingZoom, true);   // resized(): not the user's choice
    const auto size = sizeFor (shownView, zoom);
    setSize (size.x, size.y);
    resized();   // also when the size did not change: a new Content needs its transform
    keepWindowOnScreen();
}

void LufsMaxxEditor::keepWindowOnScreen()
{
    // Only the Standalone app's window is the plug-in's to move; in a host, the host places it.
    // Growing to the full view from a compact window low on the screen would otherwise put the
    // bottom modules below the edge, out of reach.
    if (owner.wrapperType != juce::AudioProcessor::wrapperType_Standalone)
        return;

    auto* window = getTopLevelComponent();
    const auto area = displayArea();

    if (window == this || ! window->isOnDesktop() || area.isEmpty())
        return;

    auto frame = juce::BorderSize<int>();   // a native title bar and border, outside the window's bounds

    if (auto* peer = window->getPeer())
        if (const auto size = peer->getFrameSizeIfPresent())
            frame = *size;

    const auto outer = frame.addedTo (window->getBounds());
    const auto inside = outer.constrainedWithin (area);   // only its position is used: never resized

    if (inside.getPosition() != outer.getPosition())
        window->setTopLeftPosition (window->getPosition() + (inside.getPosition() - outer.getPosition()));
}

//==============================================================================
void LufsMaxxEditor::setOverlay (std::unique_ptr<juce::Component> overlay)
{
    if (overlay != nullptr && shownView != View::full)
    {
        // The chosen zoom if the full view fits on the screen at it, otherwise the largest that fits:
        // a licence card below the screen edge could not be reached (the view key is disabled under it).
        const auto zoom = fitZoom (View::full, chosenZoom, displayArea());
        rebuild (View::full, false);   // first, so the overlay is laid out in the full view; never takes focus
        applyZoom (zoom);
    }

    content->setOverlay (std::move (overlay));

    if (content->overlay == nullptr)
        followProcessor (false);   // back to the chosen view, at once

    if (onOverlayChanged != nullptr)
        onOverlayChanged (content->overlay != nullptr);   // last: the handler may start an update check
}

juce::Component* LufsMaxxEditor::getOverlay() const noexcept
{
    return content->overlay.get();
}

void LufsMaxxEditor::setAboutExtra (std::unique_ptr<juce::Component> component)
{
    content->about.setExtra (std::move (component));
}

void LufsMaxxEditor::setUpdateNotice (std::optional<update::Notice> notice)
{
    updateNotice = std::move (notice);
    content->setUpdateNotice (updateNotice);
}

void LufsMaxxEditor::setUpdateSwitch (std::optional<bool> on)
{
    updateSwitch = on;
    content->setUpdateSwitch (updateSwitch);
}

void LufsMaxxEditor::paint (juce::Graphics& g)
{
    g.fillAll (Style::background);
}

std::unique_ptr<juce::ComponentTraverser> LufsMaxxEditor::createKeyboardFocusTraverser()
{
    // JUCE asks getDefaultComponent() for a key to focus when a component that takes no focus is
    // clicked, or a focused one is hidden. Its answer is the first key in focus order, sorted top
    // to bottom: the update notice's (y 0), else "<". Here there is none; Tab works as before.
    struct NoDefaultKey final : juce::KeyboardFocusTraverser
    {
        juce::Component* getDefaultComponent (juce::Component*) override   { return nullptr; }
    };

    return std::make_unique<NoDefaultKey>();
}

void LufsMaxxEditor::resized()
{
    if (getWidth() <= 0 || getHeight() <= 0)
        return;   // not sized yet: there is nothing to scale to, or to store

    const auto base = baseSize (shownView);
    const auto scale = juce::jmin ((float) getWidth() / (float) base.x, (float) getHeight() / (float) base.y);
    const auto x = ((float) getWidth() - (float) base.x * scale) * 0.5f;
    const auto y = ((float) getHeight() - (float) base.y * scale) * 0.5f;

    content->setTransform (juce::AffineTransform::scale (scale).translated (x, y));

    // While an overlay shows the full view over a compact choice, the compact size stays as stored:
    // the overlay's zoom may have been fitted to the screen, and the chosen zoom must come back
    // when the overlay goes.
    if (shownView != seen.view)
        return;

    // A corner drag, or a host resizing the window: the user's choice, kept across a switch. A size
    // this editor set itself (applyZoom) may be fitted to the screen, and is not.
    if (! applyingZoom)
        chosenZoom = (double) scale;

    const EditorLayout wanted { shownView, sizeFor (shownView, (double) scale) };

    // Written only over the layout this editor last saw. If a host restored a session in between,
    // the write is dropped and the next tick follows the restored layout instead.
    if (wanted != seen && owner.replaceEditorLayout (seen, wanted))
        seen = wanted;
}

void LufsMaxxEditor::timerCallback()
{
    retired.clear();

    const auto now = juce::Time::getMillisecondCounterHiRes();
    const auto seconds = (float) juce::jlimit (0.0, 0.25, (now - lastTick) * 0.001);
    lastTick = now;

    content->tick (seconds, demo.get());

    // Follow a view key click, a session restored while the editor is open, or an overlay gone.
    followProcessor (false);
}
