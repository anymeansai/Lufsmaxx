#include "UpdateUI.h"

#include <atomic>

#include "PluginEditor.h"
#include "ui/Ember.h"

// Both come from plugin/CMakeLists.txt; a build without them has no update check.
#ifndef LUFSMAXX_STORE_URL
 #error "LUFSMAXX_STORE_URL comes from CMake (top-level CMakeLists.txt)"
#endif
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
    return allowedInThisProcess && ! disabledByEnvironment() && endpointAllowed (LUFSMAXX_STORE_URL);
   #else
    return false;
   #endif
}

Checker::Config pluginConfig()
{
    Checker::Config config;
    config.enabled = checksEnabled();
   #if LUFSMAXX_UPDATE_CHECK
    config.url = versionUrl (LUFSMAXX_STORE_URL, LUFSMAXX_PRODUCT_ID);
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
const NoticeBar::Layout& NoticeBar::layoutFor (bool compactView) noexcept
{
    // Full: 248 x 40; the text 8 to Download (66 x 24), 4 to the x (a 20 x 24 box, 18 glyph).
    // Compact: 176 x 32; the text 5 to Download (a 20 x 20 icon key), 2 to the x (14 x 20, 14 glyph).
    // Without Download the x follows the text at 6 (compact 5). The packing sets the keys' x;
    // their sizes and heights are these. The text starts 9 (compact 8) right of the lamp's
    // centre, so the lamp's glow stays clear of the first letter.
    static const Layout full    { { 12.0f, 20.0f }, 21, 8, 24, 9.0f,  8.5f, 8, 4, 6, { 0, 8, 66, 24 }, { 0, 8, 20, 24 }, 18.0f };
    static const Layout compact { { 10.0f, 16.0f }, 18, 6, 20, 8.25f, 8.0f, 5, 2, 5, { 0, 6, 20, 20 }, { 0, 6, 14, 20 }, 14.0f };
    return compactView ? compact : full;
}

int NoticeBar::maxTextWidth (bool withDownload) const noexcept
{
    // With the widest text the x ends exactly at the bar's right edge: 129 / 201 (full), 117 / 139 (compact).
    const auto width = (compact ? compactBounds : fullBounds).getWidth();
    const auto keys = withDownload ? layout.gapText + layout.downloadKey.getWidth() + layout.gapKeys
                                   : layout.gapNoDownload;
    return width - layout.textX - keys - layout.closeBox.getWidth();
}

NoticeBar::NoticeBar (bool compactIn)
    : compact (compactIn),
      layout (layoutFor (compactIn)),
      font (ember::label (layout.wordSize, Weight::medium)),
      numberFont (ember::mono (layout.numberSize)),
      shownFont (font),
      shownNumberFont (numberFont)
{
    setTitle ("Update available");

    if (compact)
        downloadKey = std::make_unique<ui::IconKey> (ember::Icon::download, "Download");
    else
        downloadKey = std::make_unique<ui::TextKey> ("Download", 8.5f, 0.14f);

    closeKey.setGlyphSize (layout.glyphSize);

    // Download in the lamp's light: the compact view's arrow stands in the header row with the
    // Save preset key's (an arrow into a tray), and must never be taken for it.
    downloadKey->setInkColour (col::lit);

    // A click on the bar or its keys never takes the keyboard focus, so a later Return cannot
    // open the download or dismiss the version (Tab still reaches both keys).
    setMouseClickGrabsKeyboardFocus (false);
    downloadKey->setMouseClickGrabsKeyboardFocus (false);

    downloadKey->onClick = [this] { if (onDownload != nullptr) onDownload(); };
    closeKey.onClick = [this] { if (onDismiss != nullptr) onDismiss(); };   // may hide this bar: nothing runs after it

    addChildComponent (*downloadKey);   // only with an installer for this platform (setNotice)
    addAndMakeVisible (closeKey);
    chooseText();
    layOut();
}

void NoticeBar::layOut()
{
    // The text box is exactly as wide as the text on show (never wider than the room for it), and
    // the keys follow it.
    const auto withDownload = downloadKey->isVisible();
    const auto width = juce::jmin ((int) std::ceil (shownWidth), maxTextWidth (withDownload));
    textArea = { layout.textX, layout.textY, width, layout.textHeight };

    auto x = textArea.getRight();

    if (withDownload)
    {
        x += layout.gapText;
        downloadKey->setKeyBounds (layout.downloadKey.withX (x));
        x += layout.downloadKey.getWidth() + layout.gapKeys;
    }
    else
    {
        x += layout.gapNoDownload;
    }

    closeKey.setBounds (layout.closeBox.withX (x));
}

void NoticeBar::resized()
{
    chooseText();
    layOut();
}

void NoticeBar::setNotice (const Notice& n)
{
    notice = n;
    downloadKey->setVisible (notice.url.isNotEmpty());   // no installer for this platform: no Download
    chooseText();
    layOut();

    const juce::String product (JucePlugin_Name);
    const auto named = product + " " + notice.version;

    setTooltip ("Update available\n" + asSentence (notice.text) + " You have " + JucePlugin_VersionString + ".");
    setDescription (notice.text);

    const auto downloadHelp = "Opens the download for " + named + " in your browser.";
    downloadKey->setTooltip ("Download\n" + downloadHelp);
    downloadKey->setDescription (downloadHelp);

    const auto dismissHelp = "Hides this notice. " + named + " will not be mentioned again.";
    closeKey.setTooltip ("Dismiss\n" + dismissHelp);
    closeKey.setDescription (dismissHelp);

    repaint();
}

void NoticeBar::use (const juce::String& line, const juce::String& numberRun)
{
    // Up to three runs: the version in DM Mono wherever it stands whole, the words round it in
    // Space Grotesk. Measured with the fonts as they are printed (squeezed or not).
    const auto at = findVersion (line, numberRun);
    const auto length = numberRun.length();

    shownFont = font.withHorizontalScale (squeeze);
    shownNumberFont = numberFont.withHorizontalScale (squeeze);

    shown = line;
    before = at < 0 ? line : line.substring (0, at);
    number = at < 0 ? juce::String() : line.substring (at, at + length);
    after = at < 0 ? juce::String() : line.substring (at + length);
    numberX = ember::textWidth (shownFont, before);
    afterX = numberX + ember::textWidth (shownNumberFont, number);
    shownWidth = afterX + ember::textWidth (shownFont, after);
}

void NoticeBar::chooseText()
{
    const auto available = (float) maxTextWidth (downloadKey->isVisible());
    squeeze = 1.0f;

    // The store's message: whole if it fits, else cut at a word end.
    if (notice.fromServer && notice.text.isNotEmpty())
    {
        use (notice.text);

        if (shownWidth <= available)
            return;

        const auto cut = cutAtWord (notice.text, [this, available] (const juce::String& line)
        {
            use (line);
            return shownWidth <= available;
        });

        if (cut.isNotEmpty())
        {
            use (cut);
            return;
        }
    }

    // No message, or not even its first word fits: the built sentence, never cut, squeezed
    // sideways (down to 0.85) if it must be. A version of 10 characters or fewer always fits so.
    // A longer one (never a real LufsMaxx version) drops the product name: "<version> is
    // available"; one longer still is cut at its end, never after a dot, with an ellipsis:
    // "999999999.99… is available". The hover help holds it all.
    const auto& version = notice.version;

    if (useSqueezed (builtText (JucePlugin_Name, version), available, version)
        || useSqueezed (version + " is available", available, version))
        return;

    for (auto n = version.length() - 1; n > 0; --n)
    {
        const auto start = version.substring (0, n);

        if (! start.endsWithChar ('.') && useSqueezed (start + ellipsis + " is available", available, start))
            return;
    }
}

bool NoticeBar::useSqueezed (const juce::String& line, float available, const juce::String& numberRun)
{
    squeeze = 1.0f;
    use (line, numberRun);

    if (shownWidth > available && shownWidth > 0.0f)
    {
        squeeze = juce::jlimit (0.85f, 1.0f, available / shownWidth);
        use (shown, numberRun);

        // Rounding in the shaper: never let the squeezed line overrun by a fraction.
        for (auto i = 0; i < 4 && shownWidth > available && squeeze > 0.85f; ++i)
        {
            squeeze = juce::jmax (0.85f, squeeze - 0.002f);
            use (shown, numberRun);
        }
    }

    return shownWidth <= available;
}

void NoticeBar::paint (juce::Graphics& g)
{
    ember::lamp (g, layout.lampCentre, true);

    const auto x = (float) textArea.getX();
    const auto baseline = (float) textArea.getCentreY() + layout.wordSize * 0.35f;

    // In the key captions' tone, a step brighter than the captions printed on the chassis, so the
    // small mixed-case line stays easy to read. Clipped to the text box (one unit more on the
    // right, where a last glyph may overhang its advance): nothing the server sends can draw over
    // the keys, which stand 5 units or more away.
    g.reduceClipRegion (textArea.withWidth (textArea.getWidth() + 1));
    g.setColour (col::keyText);
    ember::text (g, shownFont, before, x, baseline);
    ember::text (g, shownNumberFont, number, x + numberX, baseline);
    ember::text (g, shownFont, after, x + afterX, baseline);
}

bool NoticeBar::hitTest (int x, int y)
{
    // KeyButtons carry an ember::keyMargin shadow margin that is not part of the key; the flat x
    // (GlyphButton) has none: its whole box takes the click.
    const auto onDownloadKey = downloadKey != nullptr && downloadKey->isVisible()
                               && downloadKey->getBounds().reduced (ember::keyMargin).contains (x, y);
    return textArea.contains (x, y) || onDownloadKey || closeKey.getBounds().contains (x, y);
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

    editor.onUpdateDownload = [] (const Notice& n)
    {
        if (n.url.isNotEmpty())
            openInBrowser (n.url);
    };

    editor.onUpdateDismiss = [this] (const Notice& n) { checker->dismiss (n.version); };
    editor.onUpdateSwitch = [this] (bool on) { checker->setCheckOn (on); };
    editor.onAboutOpened = [this] { checker->reread(); };   // a switch another DAW changed shows
    editor.onOverlayChanged = [this] (bool overlayUp) { setCounted (! overlayUp); };

    checker->addListener (this);
    editor.setUpdateSwitch (checker->isCheckOn());
    updateNoticeChanged();     // a notice this process already knows shows at once

    // A run a few seconds later may update it, unless an overlay (the licence key screen, made
    // before this hook) covers the editor: then once it goes.
    setCounted (editor.getOverlay() == nullptr);
}

EditorHook::~EditorHook()
{
    checker->removeListener (this);
    setCounted (false);   // never waits
    editor.onUpdateDownload = nullptr;
    editor.onUpdateDismiss = nullptr;
    editor.onUpdateSwitch = nullptr;
    editor.onAboutOpened = nullptr;
    editor.onOverlayChanged = nullptr;
    editor.setUpdateSwitch (std::nullopt);
}

// An editor counts as open for the checker only while no overlay covers it. The licence key
// screen is an overlay: it hides the notice and the gear key (About and settings), so the switch
// cannot be reached, and no request may go out before the user can turn it off.
void EditorHook::setCounted (bool c)
{
    if (c == counted)
        return;

    counted = c;

    if (c)
        checker->editorOpened();
    else
        checker->editorClosed();
}

void EditorHook::updateNoticeChanged()
{
    editor.setUpdateNotice (checker->getNotice());
}

void EditorHook::updateSwitchChanged()
{
    editor.setUpdateSwitch (checker->isCheckOn());
}

} // namespace update
