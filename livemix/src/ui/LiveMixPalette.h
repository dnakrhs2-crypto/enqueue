#pragma once

#include <juce_graphics/juce_graphics.h>
#if JUCE_MAC
 #include "Localisation.h"
#endif

namespace gocue::livemix::Palette
{

// the "다크 콘솔" mock (gom, 2026-09-04): every colour of the app lives here
const juce::Colour background   { 0xff15171b };
const juce::Colour bar          { 0xff1b1e24 };   // top bar, status bar, drawers
const juce::Colour card         { 0xff1f2228 };
const juce::Colour card2        { 0xff272b32 };   // fields, buttons, chips
const juce::Colour masterCard   { 0xff232733 };
const juce::Colour line         { 0xff2f343c };
const juce::Colour text         { 0xfff1f2f4 };
const juce::Colour dimText      { 0xff98a0ab };
const juce::Colour accent       { 0xff4c8dff };
const juce::Colour lampOn       { 0xff35d07f };
const juce::Colour lampOff      { 0xff3a3f47 };
const juce::Colour meterBg      { 0xff111317 };
const juce::Colour slotBg       { 0xff2a2e36 };
const juce::Colour slotLine     { 0xff3a404a };
const juce::Colour brand        { 0xffe5302d };   // the red ON tile
const juce::Colour danger       { 0xffff5a5f };   // red text and lines on the dark background
const juce::Colour dangerFill   { 0xffcc3339 };   // a red button's fill: its white text reads (5.1:1, danger's is 3.05:1)
const juce::Colour meterGreen   { 0xff22c55e };
const juce::Colour meterYellow  { 0xffeab308 };
const juce::Colour meterRed     { 0xffef4444 };

constexpr float cardRadius = 14.0f;
constexpr float controlRadius = 9.0f;

} // namespace gocue::livemix::Palette

namespace gocue::livemix
{
/** Every text size in the app goes through this: gom (2026-09-04) wanted the whole UI's text larger. */
constexpr float textScale = 1.2f;
inline float pt (float size) noexcept { return size * textScale; }

#if JUCE_MAC
constexpr float japaneseFontScale = 0.93f;
constexpr float englishFontScale = 0.97f;
constexpr float windowsLineHeight = 1.329f;

inline float macFontScale (const juce::String& family)
{
    if (currentLanguage() == Language::ja)
        return japaneseFontScale;
    return currentLanguage() == Language::en && family == "Helvetica Neue" ? englishFontScale : 1.0f;
}

inline juce::FontOptions macFontOptions (juce::FontOptions options, float points)
{
    if (currentLanguage() == Language::ja)
        options = options.withFeatureEnabled ("palt");

    // Hiragino lacks Hangul. Apple SD Gothic Neo also covers kana, so put it
    // second even in English and Korean sessions with Japanese track names.
    return options.withPointHeight (points * macFontScale (options.getName()))
                  .withFallbacks ({ "Hiragino Sans", "Apple SD Gothic Neo" });
}
#endif

inline juce::FontOptions uiFontOptions (float height, int style = juce::Font::plain)
{
    const juce::FontOptions options (height, style);
   #if JUCE_MAC
    // Keep JUCE's original line box for layout, independent of the face used for each glyph.
    const auto family = uiTypefaceFor (currentLanguage());
    const float ratio = windowsLineHeight / macFontScale (family);
    return macFontOptions (options.withName (family), height / windowsLineHeight)
        .withAscentOverride (ratio * 0.8f).withDescentOverride (ratio * 0.2f);
   #else
    return options;
   #endif
}
} // namespace gocue::livemix
