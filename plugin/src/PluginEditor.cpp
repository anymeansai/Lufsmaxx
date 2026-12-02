#include "PluginEditor.h"

#include <array>
#include <cmath>

#include "activation/ActivationUI.h"
#include "ui/DemoFeeder.h"
#include "ui/Meters.h"
#include "ui/Panels.h"

using ui::Style;

namespace
{
    constexpr int minWidth = LufsMaxxEditor::baseWidth * 3 / 4;
    constexpr int maxWidth = LufsMaxxEditor::baseWidth * 2;
    constexpr double aspectRatio = (double) LufsMaxxEditor::baseWidth / (double) LufsMaxxEditor::baseHeight;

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

    void setUpCaption (juce::Label& label, const juce::String& text, juce::Justification justification,
                       juce::Font font, juce::Colour colour)
    {
        label.setText (text, juce::dontSendNotification);
        label.setFont (font);
        label.setColour (juce::Label::textColourId, colour);
        label.setJustificationType (justification);
        label.setBorderSize ({});
        label.setInterceptsMouseClicks (false, false);
    }
}

//==============================================================================
/** Everything inside the editor, at base size. */
struct LufsMaxxEditor::Content final : public juce::Component
{
    explicit Content (LufsMaxxProcessor& p)
        : processor (p),
          state (p.apvts),
          wordmarkFont (Style::semibold (19.0f)),
          companyFont (Style::regular (11.5f)),
          captionFont (Style::caption (10.0f)),
          statusNameFont (Style::semibold (12.0f)),
          statusValueFont (Style::regular (12.0f))
    {
        setTitle ("LufsMaxx");
        setFocusContainerType (FocusContainerType::focusContainer);
        setOpaque (true);

        describe();

        // Header.
        addAndMakeVisible (aboutButton);
        addAndMakeVisible (bypass);
        aboutButton.onClick = [this] { showAbout (true); };

        // Left: Gain, Output and their switches.
        for (auto* c : std::initializer_list<juce::Component*> { &gain, &output, &link, &truePeak })
            addAndMakeVisible (c);

        // Centre and right: displays.
        for (auto* c : std::initializer_list<juce::Component*> { &history, &bands, &speed, &levels, &loudness })
            addAndMakeVisible (c);

        loudness.onReset = [this] { processor.meters.requestLoudnessReset(); };

        // Modules.
        for (auto* card : cards())
            addAndMakeVisible (card);

        characterCard.addAndMakeVisible (character);
        characterCard.addAndMakeVisible (characterFast);
        characterCard.addAndMakeVisible (characterSlow);
        characterCard.addAndMakeVisible (styleCaption);
        characterCard.addAndMakeVisible (style);
        setUpCaption (characterFast, "fast and loud", juce::Justification::centredLeft, Style::regular (10.5f), Style::textSoft);
        setUpCaption (characterSlow, "slow and smooth", juce::Justification::centredRight, Style::regular (10.5f), Style::textSoft);
        setUpCaption (styleCaption, "STYLE", juce::Justification::centredLeft, Style::caption (10.0f), Style::textDim);

        liftCard.setPowerSwitch (&liftOn);
        liftCard.addAndMakeVisible (lift);

        clipCard.setPowerSwitch (&clipOn);
        clipCard.addAndMakeVisible (clipMix);
        clipCard.addAndMakeVisible (clipShape);

        punchCard.setPowerSwitch (&punchOn);
        punchCard.addAndMakeVisible (punch);

        stereoCard.setHeaderAccessory (&stereoLink);
        stereoCard.addAndMakeVisible (transientCaption);
        stereoCard.addAndMakeVisible (stereoTransient);
        stereoCard.addAndMakeVisible (sustainCaption);
        stereoCard.addAndMakeVisible (stereoSustain);
        setUpCaption (transientCaption, "TRANSIENT", juce::Justification::centredLeft, Style::caption (10.0f), Style::textDim);
        setUpCaption (sustainCaption, "SUSTAIN", juce::Justification::centredLeft, Style::caption (10.0f), Style::textDim);
        stereoTransient.setValueWidth (38);
        stereoSustain.setValueWidth (38);

        utilityCard.addAndMakeVisible (dc);
        utilityCard.addAndMakeVisible (delta);

        addChildComponent (about);
        about.onClose = [this] { showAbout (false); };

        layOut();
    }

    //==============================================================================
    void describe()
    {
        gain.setDescription ("How hard the signal is driven into the limiter");
        output.setDescription ("Output ceiling. Alt-click resets");
        link.setDescription ("While on, dragging Gain moves Output the opposite way, for level-matched listening");
        truePeak.setDescription ("Also catch the peaks between samples");
        character.setDescription ("Low: fast and loud. High: slow and smooth");
        style.setDescription ("How slow the smoothing may get");
        liftOn.setDescription ("Raises quiet passages and leaves loud ones alone");
        lift.setDescription ("Most lift for quiet material");
        clipOn.setDescription ("Rounds off peaks before the limiter");
        clipMix.setDescription ("How much of the soft-clipped signal is used");
        clipShape.setDescription ("Drive of the soft clipper");
        punchOn.setDescription ("Brings attacks forward");
        punch.setDescription ("How much the attacks are emphasised");
        stereoTransient.setDescription ("0 % linked, 100 % independent channels on transients");
        stereoSustain.setDescription ("0 % linked, 100 % independent channels on sustained sound");
        stereoLink.setDescription ("Move Transient and Sustain together");
        dc.setDescription ("Removes DC offset");
        delta.setDescription ("Listen to only what the processing changes");
        bypass.setDescription ("Latency-compensated bypass");
    }

    std::array<ui::ModuleCard*, 6> cards() noexcept
    {
        return { &characterCard, &liftCard, &clipCard, &punchCard, &stereoCard, &utilityCard };
    }

    //==============================================================================
    // Layout, in base units (900 x 540).
    static constexpr int margin = 16, gap = 8;
    static inline const juce::Rectangle<int> headerArea { 0, 0, 900, 48 };
    static inline const juce::Rectangle<int> statusArea { 232, 12, 452, 24 };
    static inline const juce::Rectangle<int> leftPanel { 16, 56, 236, 300 };
    static inline const juce::Rectangle<int> centrePanel { 260, 56, 384, 300 };
    static inline const juce::Rectangle<int> rightPanel { 652, 56, 232, 300 };

    void layOut()
    {
        aboutButton.setBounds (716, 11, 64, 26);
        bypass.setBounds (788, 11, 96, 26);

        // Left.
        gain.setBounds (leftPanel.getCentreX() - 95, 80, 190, 190);
        output.setBounds (leftPanel.getRight() - 12 - 112, 282, 112, 28);
        link.setBounds (leftPanel.getX() + 12, 318, 102, 26);
        truePeak.setBounds (leftPanel.getRight() - 12 - 102, 318, 102, 26);

        // Centre.
        history.setBounds (272, 84, 280, 216);
        bands.setBounds (564, 84, 68, 234);
        speed.setBounds (272, 314, 280, 26);

        // Right.
        levels.setBounds (664, 84, 92, 260);
        loudness.setBounds (776, 84, 100, 260);

        // Modules.
        const int top = 364, height = 160;
        const int widths[] = { 236, 100, 168, 100, 140, 84 };
        int x = margin;

        for (size_t i = 0; i < cards().size(); ++i)
        {
            cards()[i]->setBounds (x, top, widths[i], height);
            x += widths[i] + gap;
        }

        auto body = characterCard.getBodyArea();
        character.setBounds (body.getX(), body.getY() + 2, body.getWidth(), 24);
        characterFast.setBounds (body.getX(), body.getY() + 28, 100, 14);
        characterSlow.setBounds (body.getRight() - 52 - 110, body.getY() + 28, 110, 14);
        styleCaption.setBounds (body.getX(), body.getY() + 56, 100, 14);
        style.setBounds (body.getX(), body.getY() + 72, body.getWidth(), 30);

        for (auto* card : { &liftCard, &punchCard })
        {
            auto* knob = card == &liftCard ? &lift : &punch;
            knob->setBounds (card->getBodyArea().withSizeKeepingCentre (72, 90).withY (card->getBodyArea().getY() + 6));
        }

        body = clipCard.getBodyArea();
        clipMix.setBounds (body.getX() - 2, body.getY() + 6, 72, 90);
        clipShape.setBounds (body.getRight() - 62, body.getY() + 4, 62, 90);

        body = stereoCard.getBodyArea();
        transientCaption.setBounds (body.getX(), body.getY() + 2, body.getWidth(), 14);
        stereoTransient.setBounds (body.getX(), body.getY() + 18, body.getWidth(), 24);
        sustainCaption.setBounds (body.getX(), body.getY() + 52, body.getWidth(), 14);
        stereoSustain.setBounds (body.getX(), body.getY() + 68, body.getWidth(), 24);

        body = utilityCard.getBodyArea();
        dc.setBounds (body.getX(), body.getY() + 10, body.getWidth(), 26);
        delta.setBounds (body.getX(), body.getY() + 46, body.getWidth(), 26);

        about.setBounds (getLocalBounds().isEmpty() ? juce::Rectangle<int> (baseWidth, baseHeight) : getLocalBounds());
    }

    void resized() override
    {
        about.setBounds (getLocalBounds());

        if (overlay != nullptr)
            overlay->setBounds (getLocalBounds());
    }

    //==============================================================================
    void paint (juce::Graphics& g) override
    {
        g.fillAll (Style::background);

        // Header: mark, name, company.
        ui::drawLogoMark (g, { 18.0f, 13.0f, 22.0f, 22.0f });
        g.setFont (wordmarkFont);
        g.setColour (Style::text);
        g.drawText ("LufsMaxx", juce::Rectangle<float> (48.0f, 12.0f, 100.0f, 24.0f), juce::Justification::centredLeft, false);
        g.setFont (companyFont);
        g.setColour (Style::textDim);
        g.drawText ("AnyMeans Audio", juce::Rectangle<float> (134.0f, 13.0f, 96.0f, 24.0f), juce::Justification::centredLeft, false);

        paintStatus (g);

        for (auto panel : { leftPanel, centrePanel, rightPanel })
        {
            g.setColour (Style::panel);
            g.fillRoundedRectangle (panel.toFloat(), Style::radiusLarge);
            g.setColour (Style::outline);
            g.drawRoundedRectangle (panel.toFloat().reduced (0.5f), Style::radiusLarge, Style::outlineWidth);
        }

        g.setFont (captionFont);
        g.setColour (Style::textDim);
        auto caption = [&g] (const char* text, int x, int y, int w = 120)
        {
            g.drawText (text, juce::Rectangle<int> (x, y, w, 14), juce::Justification::centredLeft, false);
        };

        caption ("GAIN", 28, 64);
        caption ("OUTPUT", 28, 289);
        caption ("HISTORY", 272, 64);
        caption ("BANDS", 564, 64);
        caption ("LEVELS", 664, 64);
        caption ("LOUDNESS", 776, 64);

        // History legend.
        auto legend = [&g] (const char* text, juce::Colour colour, int x)
        {
            g.setColour (colour);
            g.fillRoundedRectangle (juce::Rectangle<float> ((float) x, 68.0f, 8.0f, 6.0f), 1.5f);
            g.setColour (Style::textDim);
            g.drawText (text, juce::Rectangle<int> (x + 12, 64, 80, 14), juce::Justification::centredLeft, false);
        };

        legend ("OUTPUT", Style::level, 400);
        legend ("REDUCTION", Style::accent, 470);
    }

    void paintStatus (juce::Graphics& g)
    {
        auto area = statusArea.toFloat();

        if (statusName.isEmpty())
        {
            g.setFont (statusValueFont);
            g.setColour (Style::textDim);
            static const auto hint = juce::String (juce::CharPointer_UTF8 (
                "Drag to adjust  \xc2\xb7  Shift-drag: fine  \xc2\xb7  Double-click: default  \xc2\xb7  Double-click a value: type"));
            g.drawText (hint, area, juce::Justification::centred, true);
            return;
        }

        const auto nameWidth = juce::GlyphArrangement::getStringWidth (statusNameFont, statusName);
        const auto valueWidth = juce::GlyphArrangement::getStringWidth (statusValueFont, statusValue);
        const auto detailWidth = statusDetail.isEmpty() ? 0.0f : juce::GlyphArrangement::getStringWidth (statusValueFont, statusDetail);
        const auto total = juce::jmin (area.getWidth(), nameWidth + 10.0f + valueWidth + (detailWidth > 0.0f ? 14.0f + detailWidth : 0.0f));

        area = area.withSizeKeepingCentre (total, area.getHeight());

        g.setFont (statusNameFont);
        g.setColour (Style::text);
        g.drawText (statusName, area.removeFromLeft (nameWidth + 1.0f), juce::Justification::centredLeft, false);
        area.removeFromLeft (9.0f);

        g.setFont (statusValueFont);
        g.setColour (Style::textSoft);
        g.drawText (statusValue, area.removeFromLeft (juce::jmin (area.getWidth(), valueWidth + 1.0f)), juce::Justification::centredLeft, true);

        if (detailWidth > 0.0f && area.getWidth() > 30.0f)
        {
            area.removeFromLeft (13.0f);
            g.setColour (Style::textDim);
            g.drawText (statusDetail, area, juce::Justification::centredLeft, true);
        }
    }

    //==============================================================================
    void tick (float seconds, ui::DemoFeeder* demo)
    {
        lufsmaxx::MeterFrame frame;
        const auto fresh = processor.meters.readFrame (frame);

        if (fresh && demo != nullptr)
            demo->decorate (frame);

        reductionShown = juce::jmax (fresh ? frame.totalReductionDb : 0.0f, reductionShown - 20.0f * seconds);
        gain.setReduction (reductionShown);

        bands.update (fresh ? frame.bandReductionDb : nullptr, seconds);
        speed.update (fresh ? frame.speed : -1.0f, seconds);
        levels.update (fresh ? &frame : nullptr, processor.getTotalNumOutputChannels(), seconds);
        history.update();
        history.setCeilingDb ((float) output.getValue());
        loudness.update (processor.meters.readLoudness());

        // Modules that are switched off show their controls greyed out.
        lift.setDimmed (! liftCard.isOn());
        clipMix.setDimmed (! clipCard.isOn());
        clipShape.setDimmed (! clipCard.isOn());
        punch.setDimmed (! punchCard.isOn());

        for (size_t i = 0; i < cards().size(); ++i)
        {
            const auto on = cards()[i]->isOn();

            if (on != cardWasOn[i])
            {
                cardWasOn[i] = on;
                cards()[i]->repaint();
            }
        }

        updateStatus();
    }

    void updateStatus()
    {
        const ui::StatusSource* source = nullptr;
        juce::Component* described = nullptr;

        auto* under = juce::Desktop::getInstance().getMainMouseSource().getComponentUnderMouse();

        if (under != nullptr && isParentOf (under))
        {
            for (auto* c = under; c != nullptr && c != this; c = c->getParentComponent())
            {
                if (auto* s = dynamic_cast<const ui::StatusSource*> (c))
                {
                    source = s;
                    described = c;
                    break;
                }
            }
        }

        juce::String name, value, detail;

        if (source != nullptr)
        {
            const auto text = source->getStatusText();
            name = text.upToFirstOccurrenceOf ("\t", false, false);
            value = text.fromFirstOccurrenceOf ("\t", false, false);
            detail = described->getDescription();
        }

        if (name != statusName || value != statusValue || detail != statusDetail)
        {
            statusName = name;
            statusValue = value;
            statusDetail = detail;
            repaint (statusArea);
        }
    }

    //==============================================================================
    void showAbout (bool shouldShow)
    {
        about.setVisible (shouldShow);

        if (shouldShow)
        {
            about.toFront (true);

            if (overlay != nullptr)
                overlay->toFront (false);
        }
        else
        {
            aboutButton.grabKeyboardFocus();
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

        if (overlay != nullptr)
        {
            addAndMakeVisible (*overlay);
            overlay->setBounds (getLocalBounds());
            overlay->setEnabled (true);
            overlay->setAlwaysOnTop (true);
            overlay->toFront (true);
        }
    }

    //==============================================================================
    LufsMaxxProcessor& processor;
    juce::AudioProcessorValueTreeState& state;

    juce::Font wordmarkFont, companyFont, captionFont, statusNameFont, statusValueFont;
    juce::String statusName, statusValue, statusDetail;

    ui::FlatButton aboutButton { "About", "About\tProduct, version and licence" };
    ui::ParamToggle bypass { state, params::id::bypass, ui::ParamToggle::Kind::bypass };

    ui::ParamSlider gain { state, params::id::gain, ui::ParamSlider::Kind::bigKnob };
    ui::ParamSlider output { state, params::id::output, ui::ParamSlider::Kind::numberBox };
    ui::ParamToggle link { state, params::id::link, ui::ParamToggle::Kind::pill, "Link" };
    ui::ParamToggle truePeak { state, params::id::truePeak, ui::ParamToggle::Kind::pill };

    ui::HistoryView history { processor.meters };
    ui::BandMeters bands;
    ui::SpeedIndicator speed;
    ui::LevelMeters levels;
    ui::LoudnessPanel loudness;

    ui::ModuleCard characterCard { "Character" }, liftCard { "Lift" }, clipCard { "Soft Clip" },
                   punchCard { "Punch" }, stereoCard { "Stereo" }, utilityCard { "Utility" };

    ui::ParamSlider character { state, params::id::character, ui::ParamSlider::Kind::linear };
    juce::Label characterFast, characterSlow, styleCaption;
    ui::ChoiceSelector style { state, params::id::style, false };

    ui::ParamToggle liftOn { state, params::id::liftOn, ui::ParamToggle::Kind::power };
    ui::ParamSlider lift { state, params::id::lift, ui::ParamSlider::Kind::knob };

    ui::ParamToggle clipOn { state, params::id::clipOn, ui::ParamToggle::Kind::power };
    ui::ParamSlider clipMix { state, params::id::clipMix, ui::ParamSlider::Kind::knob };
    ui::ChoiceSelector clipShape { state, params::id::clipShape, true };

    ui::ParamToggle punchOn { state, params::id::punchOn, ui::ParamToggle::Kind::power };
    ui::ParamSlider punch { state, params::id::punch, ui::ParamSlider::Kind::knob };

    ui::ParamToggle stereoLink { state, params::id::stereoLink, ui::ParamToggle::Kind::chain };
    juce::Label transientCaption, sustainCaption;
    ui::ParamSlider stereoTransient { state, params::id::stereoTransient, ui::ParamSlider::Kind::linear };
    ui::ParamSlider stereoSustain { state, params::id::stereoSustain, ui::ParamSlider::Kind::linear };

    ui::ParamToggle dc { state, params::id::dc, ui::ParamToggle::Kind::check, "DC Filter" };
    ui::ParamToggle delta { state, params::id::delta, ui::ParamToggle::Kind::check };

    // UI-only behaviours of the two Link switches.
    Follow gainMovesOutput { gain, output.getParameter(), link.getParameter(), -1.0f };
    Follow transientMovesSustain { stereoTransient, stereoSustain.getParameter(), stereoLink.getParameter(), 1.0f };
    Follow sustainMovesTransient { stereoSustain, stereoTransient.getParameter(), stereoLink.getParameter(), 1.0f };

    ui::AboutPanel about;
    std::unique_ptr<juce::Component> overlay;

    float reductionShown = 0.0f;
    std::array<bool, 6> cardWasOn {};
};

//==============================================================================
LufsMaxxEditor::LufsMaxxEditor (LufsMaxxProcessor& p)
    : AudioProcessorEditor (&p), owner (p)
{
    setLookAndFeel (&lookAndFeel);
    setOpaque (true);

    content = std::make_unique<Content> (owner);
    content->setBounds (0, 0, baseWidth, baseHeight);
    addAndMakeVisible (*content);

    setResizable (true, true);
    setResizeLimits (minWidth, juce::roundToInt (minWidth / aspectRatio), maxWidth, juce::roundToInt (maxWidth / aspectRatio));
    getConstrainer()->setFixedAspectRatio (aspectRatio);

    // Reopen at the size saved with the session.
    const auto size = sizeFor (owner.getEditorSize());
    setSize (size.getWidth(), size.getHeight());

    demo = ui::DemoFeeder::createIfRequested (owner);

    if (demo != nullptr)
        if (auto sample = ui::DemoFeeder::createSampleOverlayIfRequested())
            setOverlay (std::move (sample));

    // While not activated, the key-entry screen covers everything (it wins over the demo overlay).
    licenceHook = activation::EditorHook::create (owner.licence.get(), *this);

    lastTick = juce::Time::getMillisecondCounterHiRes();
    startTimerHz (meterRateHz);
}

LufsMaxxEditor::~LufsMaxxEditor()
{
    stopTimer();
    licenceHook.reset();
    demo.reset();
    content.reset();
    setLookAndFeel (nullptr);
}

juce::Rectangle<int> LufsMaxxEditor::sizeFor (juce::Point<int> wanted) const
{
    const auto width = wanted.x > 0 ? juce::jlimit (minWidth, maxWidth, wanted.x) : baseWidth;
    return { width, juce::roundToInt (width / aspectRatio) };
}

void LufsMaxxEditor::setOverlay (std::unique_ptr<juce::Component> overlay)
{
    content->setOverlay (std::move (overlay));
}

juce::Component* LufsMaxxEditor::getOverlay() const noexcept
{
    return content->overlay.get();
}

void LufsMaxxEditor::setAboutExtra (std::unique_ptr<juce::Component> component)
{
    content->about.setExtra (std::move (component));
}

void LufsMaxxEditor::paint (juce::Graphics& g)
{
    g.fillAll (Style::background);
}

void LufsMaxxEditor::resized()
{
    const auto scale = juce::jmin ((float) getWidth() / (float) baseWidth, (float) getHeight() / (float) baseHeight);
    const auto x = ((float) getWidth() - (float) baseWidth * scale) * 0.5f;
    const auto y = ((float) getHeight() - (float) baseHeight * scale) * 0.5f;

    content->setTransform (juce::AffineTransform::scale (scale).translated (x, y));

    storedSize = { getWidth(), getHeight() };
    owner.setEditorSize (getWidth(), getHeight());
}

void LufsMaxxEditor::timerCallback()
{
    const auto now = juce::Time::getMillisecondCounterHiRes();
    const auto seconds = (float) juce::jlimit (0.0, 0.25, (now - lastTick) * 0.001);
    lastTick = now;

    content->tick (seconds, demo.get());

    // A session restored while the editor is open may bring a different size.
    const auto wanted = owner.getEditorSize();

    if (wanted.x > 0 && wanted.y > 0 && wanted != storedSize)
    {
        storedSize = wanted;
        const auto size = sizeFor (wanted);
        setSize (size.getWidth(), size.getHeight());
    }
}
