#include "Style.h"

#include "LufsMaxxAssets.h"

namespace ui
{

Style::Typefaces::Typefaces()
    : regular (juce::Typeface::createSystemTypefaceFor (LufsMaxxAssets::InterRegular_ttf,
                                                         (size_t) LufsMaxxAssets::InterRegular_ttfSize)),
      semibold (juce::Typeface::createSystemTypefaceFor (LufsMaxxAssets::InterSemiBold_ttf,
                                                          (size_t) LufsMaxxAssets::InterSemiBold_ttfSize))
{
    jassert (regular != nullptr && semibold != nullptr);
}

namespace
{
    juce::Font make (juce::Typeface::Ptr typeface, float height, float tracking = 0.0f)
    {
        auto options = (typeface != nullptr ? juce::FontOptions (typeface) : juce::FontOptions())
                           .withHeight (height);

        if (tracking != 0.0f)
            options = options.withKerningFactor (tracking);

        return juce::Font (options);
    }
}

juce::Font Style::regular (float height)
{
    const juce::SharedResourcePointer<Typefaces> typefaces;
    return make (typefaces->regular, height);
}

juce::Font Style::semibold (float height)
{
    const juce::SharedResourcePointer<Typefaces> typefaces;
    return make (typefaces->semibold, height);
}

juce::Font Style::caption (float height)
{
    const juce::SharedResourcePointer<Typefaces> typefaces;
    return make (typefaces->semibold, height, 0.07f);
}

} // namespace ui
