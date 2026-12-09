#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "PluginProcessor.h"
#include "ui/Controls.h"
#include "ui/Style.h"
#include "update/UpdateRules.h"

namespace ui { class DemoFeeder; }
namespace activation { class EditorHook; }
namespace update { class EditorHook; }

/** The LufsMaxx editor, in the Ember look (ui/Ember.h).

    Two views of the same controls. Every parameter can be reached in both.
    - Full (1120 x 720 base units): the main screen (loudness, history, multiband) with the Lift,
      Soft Clip and Punch modules under it; the tower (Gain, the limiter's Response and Style,
      Stereo); the meter strip with the Output fader beside it.
    - Compact (780 x 256): Gain, a small loudness screen, the limiter and Stereo, a small
      multiband screen and the meters, with the three modules along the bottom.
    The header of both holds the presets, Delta, the view key, About and Bypass. The view key
    switches views. The view and the size are kept together in the plug-in state; a session
    restored while the editor is open may change both (a change of view waits while a prompt is
    open, so the prompt is not dropped unanswered).

    Each view is laid out at its base size and scaled as a whole, so it can be resized by its
    corner from 75 % to 200 % with a fixed aspect ratio, and stays sharp at any size and pixel
    density. Switching keeps the zoom, unless the other view would not fit on the screen at it;
    then it takes the largest zoom that fits (fitZoom), and the zoom the user chose comes back with
    the next switch. In the Standalone app a switch also moves the window back inside the screen.

    Hooks for other parts of the plug-in (the licence screens, the update check):
    - setOverlay(): a component over the whole editor that blocks everything underneath. While an
      overlay is up the editor shows the full view (fitted to the screen if needed), so an overlay
      is always laid out at baseWidth x baseHeight (1120 x 720).
    - setAboutExtra(): content under the product details in the About and settings panel.
    - setUpdateNotice(): the notice that a newer LufsMaxx is out (update/UpdateUI.h). It sits in
      the header of both views where the company name is printed (which is left out while it
      shows), covers no control, and is hidden while an overlay is up.
    - setUpdateSwitch(): the "Check for updates" switch in the About and settings panel (its
      SETTINGS row), shown only while an update hook sets it.
    setOverlay() and setAboutExtra() receive components laid out in base-size units; ui::Style
    (ui/Style.h) has the colours, fonts and radii to match the rest of the editor, and a tooltip
    set on a component shows as hover help like everywhere else.
*/
class LufsMaxxEditor final : public juce::AudioProcessorEditor,
                             private juce::Timer
{
public:
    using View = LufsMaxxProcessor::EditorView;
    using EditorLayout = LufsMaxxProcessor::EditorLayout;

    explicit LufsMaxxEditor (LufsMaxxProcessor&);
    ~LufsMaxxEditor() override;

    /** Covers the whole editor with `overlay`, on top of every control including the header,
        and blocks mouse, keyboard and accessibility interaction with everything underneath until
        it is removed again with nullptr. The overlay is always laid out at baseWidth x baseHeight
        (1120 x 720), in both views: while it is up the editor shows the full view, at the chosen
        zoom if that fits on the screen. It is scaled with the editor and is responsible for its
        own background; a translucent one lets the dimmed editor show through. Replaces any
        previous overlay. */
    void setOverlay (std::unique_ptr<juce::Component> overlay);

    /** The current overlay, or nullptr. */
    juce::Component* getOverlay() const noexcept;

    /** Content for the About and settings panel, in the area under the product name, version,
        company and SETTINGS row (392 x 96 base units, in both views). Replaces any previous
        content; nullptr clears it. */
    void setAboutExtra (std::unique_ptr<juce::Component> component);

    /** Shows `notice` in the header of both views, or removes it (nothing). Kept across view
        switches. Message thread only. */
    void setUpdateNotice (std::optional<update::Notice> notice);
    const std::optional<update::Notice>& getUpdateNotice() const noexcept   { return updateNotice; }

    /** Called on the message thread when the user clicks the notice's Download or x, with a copy
        of the notice (the handler may remove the editor's own). Set by update::EditorHook; nothing
        happens while unset. */
    std::function<void (const update::Notice&)> onUpdateDownload, onUpdateDismiss;

    /** Shows the "Check for updates" switch in the About and settings panel, on or off, or hides
        it (nothing). Kept across view switches. Message thread only. */
    void setUpdateSwitch (std::optional<bool> on);
    const std::optional<bool>& getUpdateSwitch() const noexcept   { return updateSwitch; }

    /** Called on the message thread when the user flips the switch (with its new state), each
        time the About and settings panel opens, and each time an overlay goes up or away (with
        whether one is up now). Set by update::EditorHook; nothing happens while unset. */
    std::function<void (bool on)> onUpdateSwitch;
    std::function<void()> onAboutOpened;
    std::function<void (bool overlayUp)> onOverlayChanged;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** Tab moves through the editor's keys as usual, but nothing inside the editor is ever the
        "default" key JUCE gives the keyboard focus to when a part that takes no focus is clicked
        (the background, a knob, the notice's text), when a focused key is hidden (the notice's x
        after a dismissal), or when the window gets the focus. So a later Return or Space never
        presses a key the user did not click or Tab to (Download, the x, "<"): it goes to the host.
        With setMouseClickGrabsKeyboardFocus (false) on the editor and its Content, and the editor
        a keyboard focus container (a host window's own traverser does not look inside it). */
    std::unique_ptr<juce::ComponentTraverser> createKeyboardFocusTraverser() override;

    static constexpr int baseWidth = 1120, baseHeight = 720;        ///< the full view (and every overlay)
    static constexpr int compactWidth = 780, compactHeight = 256;   ///< the compact view
    static constexpr double minZoom = 0.75, maxZoom = 2.0;

    /** Screen height left free for a host's window frame, title bar and plug-in header when a
        switch has to fit the editor on the screen, in screen pixels. Generous: the Standalone app
        takes 64 and some hosts more; too little puts the bottom of the editor below the edge. */
    static constexpr int hostChrome = 100;

    /** The size of `view` at 100 %. */
    static juce::Point<int> baseSize (View view) noexcept;

    /** The editor size of `view` at `zoom` (1 = 100 %), with the zoom kept within minZoom..maxZoom. */
    static juce::Point<int> sizeFor (View view, double zoom) noexcept;

    /** The zoom that `size` is of `view`; nothing if `size` does not have that view's shape (its
        aspect ratio differs by 0.02 or more) or is empty. */
    static std::optional<double> zoomOf (View view, juce::Point<int> size) noexcept;

    /** `zoom`, or the largest zoom at which `view` fits in `area` (a display's user area, with
        hostChrome left free) if `zoom` does not; never below minZoom. An empty area means no
        limit. */
    static double fitZoom (View view, double zoom, juce::Rectangle<int> area) noexcept;

    /** A view and the zoom to show it at. */
    struct Shown
    {
        View view;
        double zoom;
    };

    /** The rules the editor follows the processor by; public so the plug-in tests can check
        them. `chosen` is the processor's layout, `last` the layout the editor last followed or
        stored, `shown` the view on screen. True if nothing needs to change: the layout is the one
        last seen and the view on screen is the chosen one, or the full view while an overlay is up. */
    static bool isUpToDate (const EditorLayout& chosen, const EditorLayout& last, View shown, bool overlayUp) noexcept;

    /** What to show for `chosen`: its view, or the full view while an overlay is up. The zoom is
        the one `chosen.size` has, or `zoomNow` if that size does not have the view's shape (an
        older session). The zoom is fitted to `area` (fitZoom) when an overlay forces the full
        view on a compact choice, and when it is `zoomNow` (which may be a compact zoom, too large
        for the full view). */
    static Shown nextShown (const EditorLayout& chosen, bool overlayUp, double zoomNow, juce::Rectangle<int> area) noexcept;

private:
    struct Content;

    void timerCallback() override;
    void requestView (View view);                    // the view key
    void followProcessor (bool fromViewKey = false); // show the processor's view and size (timer, clicks, overlays)
    void rebuild (View view, bool fromViewKey);      // a new Content for `view`, with limits and aspect ratio
    std::unique_ptr<Content> makeContent (View view);
    void applyZoom (double zoom);                    // setSize for the shown view, then resized()
    void keepWindowOnScreen();                       // Standalone only: move its window back inside the display
    juce::Rectangle<int> displayArea() const;        // the user area of the display the editor is on

    LufsMaxxProcessor& owner;
    juce::SharedResourcePointer<ui::Style::Typefaces> typefaces;   // fonts stay loaded while open
    ui::LookAndFeel lookAndFeel;
    std::unique_ptr<Content> content;
    std::vector<std::unique_ptr<Content>> retired;   // replaced Contents, deleted on the next timer tick
    std::unique_ptr<ui::DemoFeeder> demo;    // Standalone "--demo" only
    std::unique_ptr<activation::EditorHook> licenceHook;   // key entry and About section; nullptr without activation
    std::optional<update::Notice> updateNotice;            // shown in the header of either view
    std::optional<bool> updateSwitch;                      // the About and settings panel's switch, when shown
    std::unique_ptr<update::EditorHook> updateHook;        // nullptr when update checks are off

    View shownView = View::full;
    EditorLayout seen;                               // the processor's layout as last followed or stored
    double chosenZoom = 1.0;                         // the user's zoom: a corner drag or a restored session, never a fitted one
    bool applyingZoom = false;                       // inside applyZoom(): resized() leaves chosenZoom alone
    bool peakLabels = true;                          // the full view's Peak Labels key, kept while compact is shown
    double lastTick = 0.0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LufsMaxxEditor)
};
