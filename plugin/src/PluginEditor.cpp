#include "PluginEditor.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "Descriptions.h"
#include "activation/ActivationUI.h"
#include "ui/DemoFeeder.h"
#include "ui/Meters.h"
#include "ui/Panels.h"

using ui::Style;
using ember::Align;
using ember::Weight;
namespace col = ember::col;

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

    //==============================================================================
    // Layout, in base units (1120 x 720). The three columns: screen, tower, meters.
    const juce::Rectangle<int> screenBezel { 16, 56, 624, 472 };
    const juce::Rectangle<int> meterBezel { 912, 56, 132, 560 };

    constexpr int moduleX[] = { 16, 224, 432 };      // Lift, Soft Clip, Punch: 208 wide each
    constexpr int moduleKnobY = 617;
    constexpr int towerX = 776;                       // the axis Gain, Response and Stereo share
    constexpr int gainY = 172;

    // Ids of the preset menu's commands (presets themselves use 1 upwards).
    enum MenuCommand { save = 1001, saveAs, rename, remove, revert, reveal };
}

//==============================================================================
/** Everything inside the editor, at base size. */
struct LufsMaxxEditor::Content final : public juce::Component,
                                       private juce::ChangeListener
{
    explicit Content (LufsMaxxProcessor& p)
        : processor (p),
          state (p.apvts),
          wordmarkLight (ember::label (18.0f, Weight::regular, 0.167f)),
          wordmarkBold (ember::label (18.0f, Weight::semibold, 0.167f)),
          companyFont (ember::label (8.0f, Weight::semibold, 0.25f)),
          titleFont (ember::label (10.0f, Weight::semibold, 0.15f)),
          tagFont (ember::label (8.0f, Weight::semibold, 0.18f)),
          numberFont (ember::mono (8.5f))
    {
        setTitle ("LufsMaxx");
        setFocusContainerType (FocusContainerType::focusContainer);
        setOpaque (true);

        for (auto* c : std::initializer_list<juce::Component*> {
                 &previousKey, &presetDisplay, &nextKey, &saveKey, &delta, &aboutKey, &bypass,
                 &screen, &meters,
                 &liftOn, &lift, &lifting, &clipOn, &clipMix, &clipShape, &punchOn, &punch, &catching,
                 &gain, &dc, &link, &character, &style, &stereoTransient, &stereoSustain, &stereoLink,
                 &output, &truePeak })
            addAndMakeVisible (c);

        describe();

        // Header.
        previousKey.onClick = [this] { processor.presetManager.loadPrevious(); };
        nextKey.onClick = [this] { processor.presetManager.loadNext(); };
        saveKey.onClick = [this] { savePreset(); };
        presetDisplay.onClick = [this] { showPresetMenu(); };
        aboutKey.onClick = [this] { showAbout (true); };

        processor.presetManager.addChangeListener (this);
        refreshPreset();

        // Screen.
        screen.setCrossovers (LufsMaxxProcessor::crossoverFrequenciesHz().data());
        screen.setAutoReset (processor.getLoudnessAutoReset());
        screen.onAutoReset = [this] (bool on) { processor.setLoudnessAutoReset (on); };
        screen.onReset = [this] { processor.meters.requestLoudnessReset(); };

        // Dialogs.
        addChildComponent (about);
        about.onClose = [this] { showAbout (false); };

        addChildComponent (prompt);
        prompt.onClose = [this] { presetDisplay.grabKeyboardFocus(); };

        layOut();
    }

    ~Content() override
    {
        processor.presetManager.removeChangeListener (this);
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
        aboutKey.setTooltip ("About\nProduct, version and licence.");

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
        // Header.
        previousKey.setKeyBounds (404, 8, 24, 24);
        presetDisplay.setBounds (431, 7, 258, 27);
        nextKey.setKeyBounds (692, 8, 24, 24);
        saveKey.setKeyBounds (720, 8, 24, 24);
        delta.setKeyBounds (924, 8, 72, 24);
        aboutKey.setKeyBounds (1004, 8, 24, 24);
        bypass.setKeyBounds (1036, 8, 68, 24);

        // Screen and meters, inside their bezels.
        screen.setBounds (screenBezel.reduced ((int) ember::bezelInset));
        meters.setBounds (meterBezel.reduced ((int) ember::bezelInset));

        // Modules under the screen.
        ui::ParamToggle* const switches[] = { &liftOn, &clipOn, &punchOn };
        ui::ParamSlider* const knobs[] = { &lift, &clipMix, &punch };

        for (int i = 0; i < 3; ++i)
        {
            switches[i]->setKeyBounds (moduleX[i] + 16, 558, 26, 14);
            knobs[i]->setKnobCentre (moduleX[i] + 104, moduleKnobY);
        }

        lifting.setBounds (moduleX[0] + 8, 678, 192, 20);
        clipShape.setBounds (290, 678, 134, 21);
        catching.setBounds (moduleX[2] + 8, 678, 192, 20);

        // Tower.
        gain.setKnobCentre (towerX, gainY);
        dc.setKeyBounds (672, 320, 100, 24);
        link.setKeyBounds (780, 320, 100, 24);
        character.setKnobCentre (towerX, 428);
        style.setBounds (672, 514, 208, 23);
        stereoTransient.setKnobCentre (716, 619);
        stereoSustain.setKnobCentre (836, 619);
        stereoLink.setKeyBounds (756, 609, 40, 20);

        // Output: the fader runs beside the meters, on the same rows.
        const auto faderTop = meters.getY() + ui::MeterStrip::rowTop;
        const auto faderBottom = meters.getY() + ui::MeterStrip::rowBottom;
        output.setBounds (1042, faderTop - 18, 60, faderBottom - faderTop + 72);
        output.setFaderTravel (18, 18 + faderBottom - faderTop);
        truePeak.setKeyBounds (948, 652, 120, 24);

        about.setBounds (0, 0, baseWidth, baseHeight);
        prompt.setBounds (0, 0, baseWidth, baseHeight);
    }

    void resized() override
    {
        about.setBounds (getLocalBounds());
        prompt.setBounds (getLocalBounds());

        if (overlay != nullptr)
            overlay->setBounds (getLocalBounds());
    }

    //==============================================================================
    /** Everything that never changes: the chassis and what is printed and engraved on it. */
    void paintChassis (juce::Graphics& g)
    {
        ember::chassis (g, juce::Rectangle<float> ((float) baseWidth, (float) baseHeight));

        // Header: the name, the company, an engraved line under them.
        g.setColour (col::ink);
        ember::text (g, wordmarkLight, "LUFS", 16.0f, 27.0f);
        ember::text (g, wordmarkBold, "MAXX", 16.0f + ember::textWidth (wordmarkLight, "LUFS"), 27.0f);
        g.setColour (col::inkSoft);
        ember::text (g, companyFont, "ANYMEANS", 176.0f, 27.0f);
        ember::grooveH (g, 0.0f, 40.0f, (float) baseWidth);

        ember::bezel (g, screenBezel.toFloat());
        ember::bezel (g, meterBezel.toFloat());

        // Modules: a title and where in the signal path each one sits.
        const char* const titles[] = { "LIFT", "SOFT CLIP", "PUNCH" };
        const char* const places[] = { "PRE", "PRE", "POST" };

        for (int i = 0; i < 3; ++i)
        {
            const auto x = (float) moduleX[i];
            g.setColour (col::ink);
            ember::text (g, titleFont, titles[i], x + 50.0f, 569.0f);
            g.setColour (col::inkFaint);
            ember::text (g, tagFont, places[i], x + 192.0f, 569.0f, Align::right);
        }

        ember::grooveV (g, 224.0f, 556.0f, 136.0f);
        ember::grooveV (g, 432.0f, 556.0f, 136.0f);

        // Gain: the scale engraved round the knob, 0 to 20 dB.
        {
            const juce::Point<float> centre ((float) towerX, (float) gainY);
            const auto& range = gain.getParameter().getNormalisableRange();
            const auto steps = juce::jlimit (1, 40, juce::roundToInt (range.end - range.start));

            for (int i = 0; i <= steps; ++i)
            {
                const auto angle = ember::knobStart + (ember::knobEnd - ember::knobStart) * (float) i / (float) steps;
                const auto major = i % 5 == 0;

                g.setColour (juce::Colour (major ? 0xff7c8394 : 0xff4a4f5b));
                g.drawLine ({ centre.getPointOnCircumference (91.35f, angle),
                              centre.getPointOnCircumference (major ? 97.2f : 94.05f, angle) }, major ? 1.45f : 1.0f);

                if (major)
                {
                    const auto at = centre.getPointOnCircumference (108.0f, angle);
                    g.setColour (col::inkFaint);
                    ember::text (g, numberFont, juce::String (juce::roundToInt (range.start) + i), at.x, at.y + 3.0f, Align::centre);
                }
            }
        }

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

    void paint (juce::Graphics& g) override
    {
        const auto scale = juce::jlimit (0.5f, 3.0f, std::round (ember::pixelScale (g) * 64.0f) / 64.0f);

        if (! juce::approximatelyEqual (scale, chassisScale) || ! chassisImage.isValid())
        {
            chassisScale = scale;
            chassisImage = juce::Image (juce::Image::RGB, juce::roundToInt (std::ceil ((float) baseWidth * scale)),
                                        juce::roundToInt (std::ceil ((float) baseHeight * scale)), true);
            juce::Graphics ig (chassisImage);
            ig.addTransform (juce::AffineTransform::scale (scale));
            paintChassis (ig);
        }

        ember::drawScaled (g, chassisImage, juce::Rectangle<float> ((float) baseWidth, (float) baseHeight));

        // The one caption that dims with its module.
        g.setColour (col::inkSoft.withMultipliedAlpha (clipOn.getToggleState() ? 1.0f : 0.42f));
        ember::text (g, tagFont, "SHAPE", 248.0f, 691.0f);
    }

    //==============================================================================
    void tick (float seconds, ui::DemoFeeder* demo)
    {
        lufsmaxx::MeterFrame frame;
        const auto fresh = processor.meters.readFrame (frame);

        if (fresh && demo != nullptr)
            demo->decorate (frame);

        const auto* shown = fresh ? &frame : nullptr;

        screen.setCeilingDb ((float) output.getValue());
        screen.setTruePeakOn (truePeak.getToggleState());
        screen.setAutoReset (processor.getLoudnessAutoReset());
        screen.update (shown, seconds);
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

        if (clipIsOn != clipWasOn)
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

        menu.setLookAndFeel (&getLookAndFeel());
        menu.showMenuAsync (juce::PopupMenu::Options()
                                .withTargetComponent (presetDisplay)
                                .withParentComponent (this)
                                .withMinimumWidth (presetDisplay.getWidth())
                                .withMaximumNumColumns (1),
                            [safe = juce::Component::SafePointer<Content> (this)] (int result)
                            {
                                if (safe != nullptr)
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
            aboutKey.grabKeyboardFocus();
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

    juce::Font wordmarkLight, wordmarkBold, companyFont, titleFont, tagFont, numberFont;
    juce::Image chassisImage;
    float chassisScale = 0.0f;

    // Header.
    ui::IconKey previousKey { ember::Icon::previous, "Previous preset" };
    ui::PresetDisplay presetDisplay;
    ui::IconKey nextKey { ember::Icon::next, "Next preset" };
    ui::IconKey saveKey { ember::Icon::save, "Save preset" };
    ui::ParamToggle delta { state, params::id::delta, ui::ParamToggle::Kind::key };
    ui::IconKey aboutKey { ember::Icon::about, "About" };
    ui::ParamToggle bypass { state, params::id::bypass, ui::ParamToggle::Kind::bypass };

    // Screens.
    ui::MainScreen screen { processor.meters };
    ui::MeterStrip meters;

    // Modules under the screen.
    ui::ParamToggle liftOn { state, params::id::liftOn, ui::ParamToggle::Kind::power };
    ui::ParamSlider lift { state, params::id::lift, ui::ParamSlider::Kind::inlined, "Amount" };
    ui::ActivityMeter lifting { "Lifting", 10.0f, true, 64 };

    ui::ParamToggle clipOn { state, params::id::clipOn, ui::ParamToggle::Kind::power };
    ui::ParamSlider clipMix { state, params::id::clipMix, ui::ParamSlider::Kind::inlined, "Mix" };
    ui::ChoiceSelector clipShape { state, params::id::clipShape, { 42, 42, 42 } };

    ui::ParamToggle punchOn { state, params::id::punchOn, ui::ParamToggle::Kind::power };
    ui::ParamSlider punch { state, params::id::punch, ui::ParamSlider::Kind::inlined, "Amount" };
    ui::ActivityMeter catching { "Catch", 6.0f, false, 56 };

    // Tower.
    ui::ParamSlider gain { state, params::id::gain, ui::ParamSlider::Kind::hero, "Gain" };
    ui::ParamToggle dc { state, params::id::dc, ui::ParamToggle::Kind::key, "DC Filter" };
    ui::ParamToggle link { state, params::id::link, ui::ParamToggle::Kind::key, "Gain Match" };
    ui::ParamSlider character { state, params::id::character, ui::ParamSlider::Kind::mid, "Response" };
    ui::ChoiceSelector style { state, params::id::style, { 44, 66, 44, 44 } };
    ui::ParamSlider stereoTransient { state, params::id::stereoTransient, ui::ParamSlider::Kind::small, "Transient" };
    ui::ParamSlider stereoSustain { state, params::id::stereoSustain, ui::ParamSlider::Kind::small, "Sustain" };
    ui::ParamToggle stereoLink { state, params::id::stereoLink, ui::ParamToggle::Kind::plain, "Link" };

    // Output.
    ui::ParamSlider output { state, params::id::output, ui::ParamSlider::Kind::fader, "Output" };
    ui::ParamToggle truePeak { state, params::id::truePeak, ui::ParamToggle::Kind::key };

    // UI-only behaviours of the two Link switches.
    Follow gainMovesOutput { gain, output.getParameter(), link.getParameter(), -1.0f };
    Follow transientMovesSustain { stereoTransient, stereoSustain.getParameter(), stereoLink.getParameter(), 1.0f };
    Follow sustainMovesTransient { stereoSustain, stereoTransient.getParameter(), stereoLink.getParameter(), 1.0f };

    std::vector<presets::Preset> menuPresets;   // what the open preset menu lists
    bool presetModified = false;
    bool clipWasOn = false;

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

    content = std::make_unique<Content> (owner);
    content->setBounds (0, 0, baseWidth, baseHeight);
    addAndMakeVisible (*content);

    // Read the saved size first: applying the limits below already resizes the editor.
    const auto size = sizeFor (owner.getEditorSize());

    setResizable (true, true);
    setResizeLimits (minWidth, juce::roundToInt (minWidth / aspectRatio), maxWidth, juce::roundToInt (maxWidth / aspectRatio));
    getConstrainer()->setFixedAspectRatio (aspectRatio);

    // Reopen at the size saved with the session.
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
    // A size saved by the earlier, wider-shaped editor says nothing about this one: start at 100 %.
    const auto usable = wanted.x > 0 && wanted.y > 0
                        && std::abs ((double) wanted.x / (double) wanted.y - aspectRatio) < 0.02;

    const auto width = usable ? juce::jlimit (minWidth, maxWidth, wanted.x) : baseWidth;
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
