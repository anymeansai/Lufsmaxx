#include "Style.h"

#include "LufsMaxxAssets.h"

// The fonts Ember draws with, from this plug-in's binary data.
ember::FontSources ember::fontSources()
{
    namespace assets = LufsMaxxAssets;

    FontSources sources;
    sources.labelRegular  = { assets::SpaceGroteskRegular_ttf,  (size_t) assets::SpaceGroteskRegular_ttfSize };
    sources.labelMedium   = { assets::SpaceGroteskMedium_ttf,   (size_t) assets::SpaceGroteskMedium_ttfSize };
    sources.labelSemibold = { assets::SpaceGroteskSemiBold_ttf, (size_t) assets::SpaceGroteskSemiBold_ttfSize };
    sources.monoLight     = { assets::DMMonoLight_ttf,          (size_t) assets::DMMonoLight_ttfSize };
    sources.monoRegular   = { assets::DMMonoRegular_ttf,        (size_t) assets::DMMonoRegular_ttfSize };
    sources.monoMedium    = { assets::DMMonoMedium_ttf,         (size_t) assets::DMMonoMedium_ttfSize };
    return sources;
}

namespace ui
{

namespace
{
    juce::Font make (const juce::Typeface::Ptr& typeface, float height, float tracking = 0.0f)
    {
        auto options = (typeface != nullptr ? juce::FontOptions (typeface) : juce::FontOptions())
                           .withHeight (height);

        if (tracking > 0.0f)
            options = options.withKerningFactor (tracking);

        return juce::Font (options);
    }
}

juce::Font Style::regular (float height)
{
    const juce::SharedResourcePointer<Typefaces> typefaces;
    return make (typefaces->labelRegular, height);
}

juce::Font Style::semibold (float height)
{
    const juce::SharedResourcePointer<Typefaces> typefaces;
    return make (typefaces->labelSemibold, height);
}

juce::Font Style::caption (float height)
{
    const juce::SharedResourcePointer<Typefaces> typefaces;
    return make (typefaces->labelSemibold, height, 0.1f);
}

void Style::drawCard (juce::Graphics& g, juce::Rectangle<float> bounds)
{
    juce::Path shape;
    shape.addRoundedRectangle (bounds, radiusLarge);
    ember::shadow (g, shape, juce::Colours::black.withAlpha (0.7f), 24, { 0, 10 });

    g.setColour (juce::Colours::black.withAlpha (0.8f));
    g.fillRoundedRectangle (bounds.expanded (1.0f), radiusLarge + 1.0f);

    g.setGradientFill (juce::ColourGradient (juce::Colour (0xff1c1f27), 0.0f, bounds.getY(),
                                             juce::Colour (0xff13151a), 0.0f, bounds.getBottom(), false));
    g.fillPath (shape);

    g.setGradientFill (juce::ColourGradient (juce::Colours::white.withAlpha (0.12f), 0.0f, bounds.getY(),
                                             juce::Colours::white.withAlpha (0.0f), 0.0f, bounds.getY() + 8.0f, false));
    g.drawRoundedRectangle (bounds.reduced (0.5f), radiusLarge - 0.5f, 1.0f);
}

} // namespace ui
