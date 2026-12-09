#pragma once

#include <functional>
#include <memory>
#include <optional>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "UpdateChecker.h"
#include "ui/Controls.h"

class LufsMaxxEditor;
class LufsMaxxProcessor;

/** The plug-in side of the update check: when the plug-in may check, its checker (one per
    process), the notice in the editor's header, and the glue that connects them. */
namespace update
{

/** Turns real checks off for the rest of this process (the plug-in test calls this before it
    opens an editor). Any thread. */
void allowChecksInThisProcess (bool allowed) noexcept;

/** True when the plug-in may check: built with LUFSMAXX_UPDATE_CHECK, allowed in this process,
    LUFSMAXX_NO_UPDATE_CHECK not set, and LUFSMAXX_STORE_URL passes endpointAllowed(). */
bool checksEnabled();

/** The plug-in's checker config: LUFSMAXX_STORE_URL + LUFSMAXX_PRODUCT_ID, JucePlugin_Name,
    JucePlugin_VersionString, Settings::defaultFile(), activation::createJuceHttpTransport, and
    enabled = checksEnabled(). Building it connects to nothing. */
Checker::Config pluginConfig();

/** Tests only. While set, the shared checker is built from `config` (a fake transport, a
    temporary user settings file) instead of pluginConfig(), and EditorHook::create() makes a hook for
    any wrapper type, even while checksEnabled() is false. Set it before the first editor opens;
    clear it (nullopt) once the processors that had editors are gone (they keep the checker).
    Message thread. */
void setPluginConfigForTests (std::optional<Checker::Config> config);

/** The one Checker per process, held through juce::SharedResourcePointer by each EditorHook
    and by each processor that has had an editor (CheckerHold): made when the first editor opens,
    destroyed (cancelling a running request) when the last such processor goes, that is, when the
    plug-in is unloaded. So closing an editor never waits for a check. */
struct PluginChecker final : Checker
{
    PluginChecker();   // the test config when set, else pluginConfig()
};

/** Kept by LufsMaxxProcessor from its first editor on (EditorHook makes it): keeps the shared
    checker, its notice and a check it is running alive while the plug-in is loaded. Made and
    destroyed on the message thread. */
struct CheckerHold
{
    juce::SharedResourcePointer<PluginChecker> checker;
};

//==============================================================================
/** The update notice in the editor's header: a lit lamp, one line of text, a Download key (only
    when the store sent an installer for this platform) and a flat dismiss x. Two layouts: the
    full view's (fullBounds) and the compact view's (compactBounds), in base units; the editor
    places it where the company name is printed. The version number is printed in DM Mono and the
    words in Space Grotesk Medium (EMBER rule 5), at 8 pt or more.

    The text: the store's message when there is one, cut at a word end with an ellipsis if it is
    too wide (the built sentence if not even its first word fits); otherwise the built sentence
    "LufsMaxx 0.10.2 is available", never cut, squeezed sideways (down to 0.85) if it must be.
    Only a version too long for that (over 10 characters; never a real one) drops the product
    name, and one longer still is cut at its end with an ellipsis ("999999999.99… is
    available"). The whole text is in the hover help (a store message
    up to maxMessageLength characters). The keys follow the text (packed): Download
    `gapText` after it, the x `gapKeys` after Download, or the x `gapNoDownload` after the text.
    With the widest text the x ends at the bar's right edge.

    Only the text and the keys take the mouse; the rest (right of the x) lets clicks through.
    A click on the bar or its keys never takes the keyboard focus (Tab reaches the keys). Download
    is printed in the lamp's light (ember::col::lit), unlike the header's keys. Message thread. */
class NoticeBar final : public juce::Component,
                        public juce::SettableTooltipClient
{
public:
    explicit NoticeBar (bool compact);

    static inline const juce::Rectangle<int> fullBounds { 140, 0, 248, 40 };    // in the full view (1120 x 720)
    static inline const juce::Rectangle<int> compactBounds { 98, 0, 176, 32 };  // in the compact view (780 x 256)

    /** The layout of one view, in the bar's own units. */
    struct Layout
    {
        juce::Point<float> lampCentre;
        int textX, textY, textHeight;
        float wordSize, numberSize;       // pt: Space Grotesk Medium, DM Mono
        int gapText, gapKeys, gapNoDownload;
        juce::Rectangle<int> downloadKey; // the visible key (x from the packing); placed with setKeyBounds()
        juce::Rectangle<int> closeBox;    // the x's whole box (x from the packing); placed with setBounds()
        float glyphSize;
    };

    static const Layout& layoutFor (bool compact) noexcept;

    /** The widest text, with or without the Download key. */
    int maxTextWidth (bool withDownload) const noexcept;

    void setNotice (const Notice&);

    /** The line on show (the message, cut, or the built sentence), the part of it printed in DM
        Mono (the version, or its start when a too-long version is cut; empty when the line does
        not hold it), its width with both fonts
        (squeezed), the horizontal squeeze (1: none), the text box (exactly as wide as the text,
        local) and the font sizes. */
    const juce::String& getShownText() const noexcept      { return shown; }
    const juce::String& getShownVersion() const noexcept   { return number; }
    float getShownWidth() const noexcept                   { return shownWidth; }
    float getSqueeze() const noexcept                      { return squeeze; }
    juce::Rectangle<int> getTextArea() const noexcept      { return textArea; }
    float getTextSize() const noexcept                     { return layout.wordSize; }
    float getNumberSize() const noexcept                   { return layout.numberSize; }
    bool isDownloadShown() const noexcept                  { return downloadKey->isVisible(); }

    std::function<void()> onDownload, onDismiss;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool hitTest (int x, int y) override;   // the text or a key

private:
    void layOut();                                 // packs the keys after the text
    void chooseText();                             // the rules in the class comment
    // Shows `line`, split into runs (`numberRun` in DM Mono where it stands whole), and measures
    // it at `squeeze`.
    void use (const juce::String& line, const juce::String& numberRun);
    void use (const juce::String& line)   { use (line, notice.version); }
    // Shows `line`, squeezed to fit (down to 0.85); false if it still does not.
    bool useSqueezed (const juce::String& line, float available, const juce::String& numberRun);

    const bool compact;
    const Layout& layout;
    Notice notice;
    juce::String shown;
    juce::String before, number, after;   // `shown` in runs: words, the version (DM Mono), words
    float shownWidth = 0.0f, numberX = 0.0f, afterX = 0.0f;
    float squeeze = 1.0f;
    juce::Font font;          // Space Grotesk Medium
    juce::Font numberFont;    // DM Mono, a little smaller: its digits stand taller
    juce::Font shownFont, shownNumberFont;   // the two at `squeeze`
    juce::Rectangle<int> textArea;
    std::unique_ptr<ui::KeyButton> downloadKey;   // TextKey (full), IconKey (compact)
    ui::GlyphButton closeKey { ember::Icon::close, "Dismiss" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NoticeBar)
};

//==============================================================================
/** Owned by the editor: shows the shared checker's notice in it, opens Download, stores a
    dismissal, shows and sets the "Check for updates" switch in the About and settings panel
    (and has the checker read the user settings file again when the panel opens), and tells the
    checker when an editor opens and closes. An editor counts as open only while no overlay (the
    licence key screen) covers it: the switch cannot be reached under it, so no request goes out
    then. Gives `processor` its CheckerHold. Message thread. */
class EditorHook final : private Checker::Listener
{
public:
    /** With the test config set: always a hook. Otherwise nullptr when checksEnabled() is false
        or the processor's wrapper type is wrapperType_Undefined (a processor built directly, as
        the tests do). */
    static std::unique_ptr<EditorHook> create (LufsMaxxEditor&, LufsMaxxProcessor&);

    EditorHook (LufsMaxxEditor&, LufsMaxxProcessor&);
    ~EditorHook() override;   // stops listening, tells the checker; clears the editor's callbacks and hides the switch

private:
    void updateNoticeChanged() override;
    void updateSwitchChanged() override;
    void setCounted (bool);   // tells the checker an editor opened or closed, once each way

    LufsMaxxEditor& editor;
    juce::SharedResourcePointer<PluginChecker> checker;
    bool counted = false;     // this editor counts as open for the checker

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditorHook)
};

/** Opens `url` in the browser if it is a safe https URL (safeHttpsUrl), exactly as given; an
    empty one opens nothing. Message thread. */
void openInBrowser (const juce::String& url);

} // namespace update
