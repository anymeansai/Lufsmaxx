#include "UpdateUI.h"

#include <atomic>

#include "PluginEditor.h"
#include "ui/Ember.h"

// Both come from plugin/CMakeLists.txt; a build without them has no update check.
#ifndef LUFSMAXX_UPDATE_CHECK
 #define LUFSMAXX_UPDATE_CHECK 0
#endif

namespace update
{

namespace col = ember::col;
using ember::Weight;

namespace
{
    std::atomic<bool> allowedInThisProcess { true };

    std::optional<Checker::Config>& testConfig()
    {
        static std::optional<Checker::Config> config;   // message thread only
        return config;
    }

    const juce::String ellipsis (juce::CharPointer_UTF8 ("\xe2\x80\xa6"));

    juce::String asSentence (const juce::String& text)
    {
        return text.endsWithChar ('.') || text.endsWithChar ('!') || text.endsWithChar ('?') || text.endsWith (ellipsis)
                   ? text : text + ".";
    }

    /** Where `version` stands whole in `line` (not inside a longer number such as 10.10.25 or
        0.10.2.1), or -1. */
    int findVersion (const juce::String& line, const juce::String& version)
    {
        if (version.isEmpty())
            return -1;

        const auto isDigit = [] (juce::juce_wchar c) { return c >= '0' && c <= '9'; };

        for (auto at = line.indexOf (version); at >= 0; at = line.indexOf (at + 1, version))
        {
            const auto end = at + version.length();
            const auto partOfNumberBefore = at > 0 && (isDigit (line[at - 1]) || line[at - 1] == '.');
            const auto partOfNumberAfter = isDigit (line[end]) || (line[end] == '.' && isDigit (line[end + 1]));

            if (! partOfNumberBefore && ! partOfNumberAfter)
                return at;
        }

        return -1;
    }
}

//==============================================================================
void allowChecksInThisProcess (bool allowed) noexcept
{
    allowedInThisProcess = allowed;
}

bool checksEnabled()
{
   #if LUFSMAXX_UPDATE_CHECK
    return allowedInThisProcess && ! disabledByEnvironment() && endpointAllowed (LUFSMAXX_UPDATE_URL);
   #else
    return false;
   #endif
}

Checker::Config pluginConfig()
{
    Checker::Config config;
    config.enabled = checksEnabled();
   #if LUFSMAXX_UPDATE_CHECK
    config.url = versionUrl (LUFSMAXX_UPDATE_URL, LUFSMAXX_PRODUCT_ID);
   #endif
    config.productName = JucePlugin_Name;
    config.currentVersion = JucePlugin_VersionString;
    config.settingsFile = Settings::defaultFile();
    config.makeTransport = [] { return activation::createJuceHttpTransport(); };
    return config;
}

void setPluginConfigForTests (std::optional<Checker::Config> config)
{
    JUCE_ASSERT_MESSAGE_THREAD
    testConfig() = std::move (config);
}

PluginChecker::PluginChecker()
    : Checker (testConfig().has_value() ? *testConfig() : pluginConfig())
{
}

void openInBrowser (const juce::String& url)
{
    // Not a parsed juce::URL: that would re-encode the query ('+' as %20, '/' and ':' in values
    // escaped) and could break an exact or signed download link.
    const auto checked = safeHttpsUrl (url);

    if (checked.isNotEmpty())
        juce::URL::createWithoutParsing (checked).launchInDefaultBrowser();
}

//==============================================================================
NoticeBar::NoticeBar (bool compactIn)
    : compact (compactIn),
      textSize (compactIn ? 7.75f : 9.0f),
      font (ember::label (textSize, Weight::medium)),
      numberFont (ember::mono (textSize - 0.5f)),
      downloadKey ("Download", compactIn ? 7.5f : 8.5f, compactIn ? 0.08f : 0.14f)
{
    setTitle ("Update available");

    downloadKey.onClick = [this] { if (onDownload != nullptr) onDownload(); };
    closeKey.onClick = [this] { if (onDismiss != nullptr) onDismiss(); };   // may hide this bar: nothing runs after it

    addAndMakeVisible (downloadKey);
    addAndMakeVisible (closeKey);
    layOut();
}

void NoticeBar::layOut()
{
    // Fixed places in the bar's own units (see fullBounds / compactBounds): the lamp, the text,
    // then the keys, the same height as the header's other keys. Download and x stand 4 apart,
    // as the preset keys do, and at least 12 from the preset group's first key (<), so the two
    // groups read apart.
    if (compact)
    {
        lampCentre = { 10.0f, 16.0f };
        textArea = { 18, 6, 69, 20 };
        downloadKey.setKeyBounds (94, 6, 54, 20);
        closeKey.setKeyBounds (152, 6, 20, 20);
    }
    else
    {
        lampCentre = { 12.0f, 20.0f };
        textArea = { 21, 8, 127, 24 };
        downloadKey.setKeyBounds (156, 8, 66, 24);
        closeKey.setKeyBounds (226, 8, 24, 24);
    }
}

void NoticeBar::resized()
{
    layOut();
    chooseText();
}

void NoticeBar::setNotice (const Notice& n)
{
    notice = n;
    chooseText();

    const juce::String product (JucePlugin_Name);
    const auto named = product + " " + notice.version;

    setTooltip ("Update available\n" + asSentence (notice.text) + " You have " + JucePlugin_VersionString + ".");
    setDescription (notice.text);

    const auto downloadHelp = "Opens the download for " + named + " in your browser.";
    downloadKey.setTooltip ("Download\n" + downloadHelp);
    downloadKey.setDescription (downloadHelp);

    const auto dismissHelp = "Hides this notice. " + named + " will not be mentioned again.";
    closeKey.setTooltip ("Dismiss\n" + dismissHelp);
    closeKey.setDescription (dismissHelp);

    repaint();
}

void NoticeBar::use (const juce::String& line)
{
    // Up to three runs: the version in DM Mono wherever it stands whole, the words round it in
    // Space Grotesk.
    const auto at = findVersion (line, notice.version);
    const auto length = notice.version.length();

    shown = line;
    before = at < 0 ? line : line.substring (0, at);
    number = at < 0 ? juce::String() : line.substring (at, at + length);
    after = at < 0 ? juce::String() : line.substring (at + length);
    numberX = ember::textWidth (font, before);
    afterX = numberX + ember::textWidth (numberFont, number);
    shownWidth = afterX + ember::textWidth (font, after);
}

bool NoticeBar::useCut (const juce::String& line, int shortest)
{
    const auto available = (float) textArea.getWidth();
    const auto at = findVersion (line, notice.version);
    const auto end = at + notice.version.length();

    for (auto length = line.length() - 1; length >= shortest; --length)
    {
        if (at >= 0 && length > at && length < end)
            continue;   // never half a version: the cut goes after it or before it

        const auto start = line.substring (0, length).trimEnd();

        if (start.isEmpty())
            break;

        use (start + ellipsis);

        if (shownWidth <= available)
            return true;
    }

    return false;
}

void NoticeBar::chooseText()
{
    const auto available = (float) textArea.getWidth();
    const auto forms = displayForms (notice, JucePlugin_Name);

    // The full view: the server's message whenever there is one, cut if it must be.
    if (! compact && notice.fromServer)
    {
        use (forms[0]);

        if (shownWidth <= available || useCut (forms[0], 1))
            return;
    }

    // Otherwise the first line that fits whole.
    for (const auto& line : forms)
    {
        use (line);

        if (shownWidth <= available)
            return;
    }

    // None does: the shortest, its words after the version cut. The version itself is never cut.
    const auto& last = forms[forms.size() - 1];

    // Failing that, the version alone (a version of nearly maxVersionLength characters in the
    // compact view), clipped to the text area if even that is too wide.
    if (! useCut (last, findVersion (last, notice.version) + notice.version.length()))
        use (notice.version);
}

void NoticeBar::paint (juce::Graphics& g)
{
    ember::lamp (g, lampCentre, true);

    const auto x = (float) textArea.getX();
    const auto baseline = (float) textArea.getCentreY() + textSize * 0.35f;

    // In the key captions' tone, a step brighter than the captions printed on the chassis, so the
    // small mixed-case line stays easy to read.
    g.reduceClipRegion (textArea);   // nothing the server sends can draw over the keys
    g.setColour (col::keyText);
    ember::text (g, font, before, x, baseline);
    ember::text (g, numberFont, number, x + numberX, baseline);
    ember::text (g, font, after, x + afterX, baseline);
}

bool NoticeBar::hitTest (int x, int y)
{
    const auto onKey = [x, y] (const juce::Component& key)
    {
        return key.getBounds().reduced (ember::keyMargin).contains (x, y);
    };

    return textArea.contains (x, y) || onKey (downloadKey) || onKey (closeKey);
}

//==============================================================================
std::unique_ptr<EditorHook> EditorHook::create (LufsMaxxEditor& editor, LufsMaxxProcessor& processor)
{
    if (testConfig().has_value())
        return std::make_unique<EditorHook> (editor, processor);

    if (! checksEnabled() || processor.wrapperType == juce::AudioProcessor::wrapperType_Undefined)
        return nullptr;

    return std::make_unique<EditorHook> (editor, processor);
}

EditorHook::EditorHook (LufsMaxxEditor& e, LufsMaxxProcessor& processor)
    : editor (e)
{
    // The processor keeps the checker from now on, so closing this editor never waits for a check.
    if (processor.updateChecker == nullptr)
        processor.updateChecker = std::make_unique<CheckerHold>();

    editor.onUpdateDownload = [] (const Notice& n) { openInBrowser (n.url); };
    editor.onUpdateDismiss = [this] (const Notice& n) { checker->dismiss (n.version); };

    checker->addListener (this);
    updateNoticeChanged();     // a notice this process already knows shows at once
    checker->editorOpened();   // and a run a few seconds later may update it
}

EditorHook::~EditorHook()
{
    checker->removeListener (this);
    checker->editorClosed();   // never waits
    editor.onUpdateDownload = nullptr;
    editor.onUpdateDismiss = nullptr;
}

void EditorHook::updateNoticeChanged()
{
    editor.setUpdateNotice (checker->getNotice());
}

} // namespace update
