#pragma once

#include <memory>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "lufsmaxx/Limiter.h"

namespace ui
{

/** Demo mode, for the Standalone app only: started with "--demo" on the command line, it plays
    a generated drum-and-bass loop through the processor from its own thread, so the meters and
    the history move without an audio device (handy for screenshots).

    It never exists in the plug-in formats, and on macOS (where no Standalone is built) it is not
    even compiled in. While it runs, the Standalone's audio device is detached from the
    processor; it is attached again when the demo stops. */
class DemoFeeder
{
public:
    /** A running demo if this is the Standalone app and "--demo" was given; otherwise nullptr.
        With it, "--demo-preset=N" starts on factory preset N and "--demo-view=compact" (or
        "=full") opens the editor in that view; the editor calls this before it builds its view. */
    static std::unique_ptr<DemoFeeder> createIfRequested (juce::AudioProcessor& processor);

    virtual ~DemoFeeder() = default;

    /** The placeholder engine reports no per-band reduction and no smoothing speed. While the
        demo runs, this fills in plausible values derived from the overall reduction so those
        displays can be checked too. Does nothing once the engine reports its own. */
    virtual void decorate (lufsmaxx::MeterFrame& frame) = 0;

    /** With "--demo-overlay" also on the command line: a stand-in for the licence screen, to
        check LufsMaxxEditor::setOverlay(). Its Close button removes it. Otherwise nullptr. */
    static std::unique_ptr<juce::Component> createSampleOverlayIfRequested();

    /** With "--demo-licence" also on the command line: a stand-in for the licence section of the
        About and settings panel (392 x 96, as the activation's own), for screenshots of a build
        without activation. Its Deactivate button does nothing. Otherwise nullptr. */
    static std::unique_ptr<juce::Component> createSampleLicenceIfRequested();
};

} // namespace ui
