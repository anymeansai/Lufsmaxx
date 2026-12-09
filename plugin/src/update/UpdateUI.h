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
    LUFSMAXX_NO_UPDATE_CHECK not set, and LUFSMAXX_UPDATE_URL passes endpointAllowed(). */
bool checksEnabled();

/** The plug-in's checker config: LUFSMAXX_UPDATE_URL + LUFSMAXX_PRODUCT_ID, JucePlugin_Name,
    JucePlugin_VersionString, Settings::defaultFile(), activation::createJuceHttpTransport, and
    enabled = checksEnabled(). Building it connects to nothing. */
Checker::Config pluginConfig();

/** Tests only. While set, the shared checker is built from `config` (a fake transport, a
    temporary settings file) instead of pluginConfig(), and EditorHook::create() makes a hook for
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
/** The update notice in the editor's header: a lit lamp, one line of text, a Download key and a
    dismiss key (x). Two layouts: the full view's (fullBounds) and the compact view's
    (compactBounds), in base units; the editor places it where the company name is printed.
    The version number is printed in DM Mono and the words in Space Grotesk Medium (EMBER rule 5).
    Only the text and the two keys take the mouse; the rest lets clicks through. Message thread. */
class NoticeBar final : public juce::Component,
                        public juce::SettableTooltipClient
{
public:
    explicit NoticeBar (bool compact);

    static inline const juce::Rectangle<int> fullBounds { 140, 0, 258, 40 };    // in the full view (1120 x 720)
    static inline const juce::Rectangle<int> compactBounds { 98, 0, 178, 32 };  // in the compact view (780 x 256)

    void setNotice (const Notice&);

    /** The line on show (one of displayForms(), perhaps cut), the part of it printed in DM Mono
        (the version; empty when the line does not hold it whole), its width with both fonts, and
        the area it must fit (local). */
    const juce::String& getShownText() const noexcept      { return shown; }
    const juce::String& getShownVersion() const noexcept   { return number; }
    float getShownWidth() const noexcept                   { return shownWidth; }
    juce::Rectangle<int> getTextArea() const noexcept      { return textArea; }

    std::function<void()> onDownload, onDismiss;

    void paint (juce::Graphics&) override;
    void resized() override;
    bool hitTest (int x, int y) override;   // the text or either key

private:
    void layOut();
    void chooseText();                             // see displayForms() for the rules
    void use (const juce::String& line);           // shows `line`, split into runs, and measures it
    bool useCut (const juce::String& line, int shortest);   // the longest start of `line` that fits, with an ellipsis

    const bool compact;
    const float textSize;
    Notice notice;
    juce::String shown;
    juce::String before, number, after;   // `shown` in runs: words, the version (DM Mono), words
    float shownWidth = 0.0f, numberX = 0.0f, afterX = 0.0f;
    juce::Font font;          // Space Grotesk Medium
    juce::Font numberFont;    // DM Mono, half a point smaller: its digits stand taller
    juce::Rectangle<int> textArea;
    juce::Point<float> lampCentre;
    ui::TextKey downloadKey;
    ui::IconKey closeKey { ember::Icon::close, "Dismiss" };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (NoticeBar)
};

//==============================================================================
/** Owned by the editor: shows the shared checker's notice in it, opens Download, stores a
    dismissal, and tells the checker when an editor opens and closes. Gives `processor` its
    CheckerHold. Message thread. */
class EditorHook final : private Checker::Listener
{
public:
    /** With the test config set: always a hook. Otherwise nullptr when checksEnabled() is false
        or the processor's wrapper type is wrapperType_Undefined (a processor built directly, as
        the tests do). */
    static std::unique_ptr<EditorHook> create (LufsMaxxEditor&, LufsMaxxProcessor&);

    EditorHook (LufsMaxxEditor&, LufsMaxxProcessor&);
    ~EditorHook() override;   // stops listening, tells the checker; clears the editor's two callbacks

private:
    void updateNoticeChanged() override;

    LufsMaxxEditor& editor;
    juce::SharedResourcePointer<PluginChecker> checker;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditorHook)
};

/** Opens `url` in the browser if it is a safe https URL (safeHttpsUrl), exactly as given.
    Message thread. */
void openInBrowser (const juce::String& url);

} // namespace update
