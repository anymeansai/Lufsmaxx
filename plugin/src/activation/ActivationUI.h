#pragma once

#include <atomic>
#include <memory>

#include <juce_gui_basics/juce_gui_basics.h>

#include "LicenceManager.h"
#include "ui/Controls.h"

class LufsMaxxEditor;

/** The plug-in side of licence activation: the store's constants, the key-entry screen, the
    licence section of the About and settings panel, and the glue that shows and hides them. */
namespace activation
{

/** The store's address and the page behind "Buy a licence". */
#ifndef LUFSMAXX_STORE_URL
 #error "LUFSMAXX_STORE_URL comes from CMake (top-level CMakeLists.txt)"
#endif
inline constexpr const char* storeUrl = LUFSMAXX_STORE_URL;   // the one store address (activation and update check)
inline constexpr const char* buyUrl = "https://anymeansaudio.com";

/** The plug-in's LicenceManager: the store, LufsMaxx's product ID (LUFSMAXX_PRODUCT_ID), the
    store's public key and the default activation file. Keeps `processingEnabled` equal to
    isActivated(). */
std::unique_ptr<LicenceManager> createPluginLicence (std::atomic<bool>& processingEnabled);

//==============================================================================
/** A button filled with the accent colour, for the one main action on a screen. */
class AccentButton final : public juce::Button
{
public:
    explicit AccentButton (const juce::String& text);
    void paintButton (juce::Graphics&, bool isHighlighted, bool isDown) override;

private:
    juce::Font font;
};

//==============================================================================
/** Covers the editor while LufsMaxx is not activated: the key field, Activate, Buy a licence. */
class ActivationScreen final : public juce::Component,
                               private LicenceManager::Listener
{
public:
    explicit ActivationScreen (LicenceManager&);
    ~ActivationScreen() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void licenceChanged() override;
    void reformatKey();
    void startActivation();
    void showStatus (const juce::String& text, juce::Colour colour);
    void focusKeyField();
    juce::Rectangle<int> cardArea() const;

    LicenceManager& manager;

    juce::TextEditor keyField;
    juce::Label status;
    AccentButton activateButton { "Activate" };
    ui::FlatButton buyButton { "Buy a licence", "Buy a licence\tOpens the AnyMeans Audio store in your browser" };
    juce::Font nameFont, bodyFont, captionFont, smallFont;
    bool formatting = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ActivationScreen)
};

//==============================================================================
/** The licence part of the About and settings panel: state, the key with only its last five
    characters shown, and Deactivate (which asks for a second click to confirm). */
class LicenceSection final : public juce::Component,
                             private LicenceManager::Listener,
                             private juce::Timer
{
public:
    explicit LicenceSection (LicenceManager&);
    ~LicenceSection() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void licenceChanged() override;
    void timerCallback() override;
    void deactivateClicked();
    void update();

    LicenceManager& manager;

    ui::FlatButton deactivateButton { "Deactivate", "Deactivate\tFrees the key for another computer" };
    juce::Label message;
    juce::Font captionFont, stateFont, keyFont;
    bool confirming = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LicenceSection)
};

//==============================================================================
/** Owned by the editor: puts the ActivationScreen over it while not activated (and takes it
    away on activation, without reopening the editor) and the LicenceSection into its About
    panel. */
class EditorHook final : private LicenceManager::Listener
{
public:
    /** nullptr when `manager` is nullptr (a build without activation). */
    static std::unique_ptr<EditorHook> create (LicenceManager* manager, LufsMaxxEditor& editor);

    EditorHook (LicenceManager&, LufsMaxxEditor&);
    ~EditorHook() override;

private:
    void licenceChanged() override;

    LicenceManager& manager;
    LufsMaxxEditor& editor;
    juce::Component::SafePointer<juce::Component> screen;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditorHook)
};

} // namespace activation
