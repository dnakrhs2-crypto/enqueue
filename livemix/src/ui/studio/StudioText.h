#pragma once

#include "ui/Widgets.h"

#include <cmath>

/** Text that has to fit a fixed width in the 레코딩 window and its export window: a status line in two lines, a path
    and a track name shortened in the middle. JUCE's own wrapping breaks inside Korean words ('않았습 / 니다') and its
    '...' cuts off the end of a name, where two names usually differ. */
namespace gocue::livemix::studio::text
{

inline bool fits (const juce::Font& font, const juce::String& s, int width)
{
    return juce::GlyphArrangement::getStringWidthInt (font, s) <= width;
}

/** Where a file path starts in a message ('... 없습니다. C:\...\검증.lmrec', Japanese '...できません。C:\...'): a drive
    ('C:\', 'C:/') or a share ('\\') not inside a Latin word. -1 without one. Our messages put the path last. */
inline int pathStart (const juce::String& message)
{
    for (int i = 0; i + 2 < message.length(); ++i)
    {
        if (i > 0 && message[i - 1] < 128 && juce::CharacterFunctions::isLetterOrDigit (message[i - 1]))
            continue;
        const auto c = message[i];
        const bool drive = c < 128 && juce::CharacterFunctions::isLetter (c) && message[i + 1] == ':'
                           && (message[i + 2] == '\\' || message[i + 2] == '/');
        if (drive || (c == '\\' && message[i + 1] == '\\'))
            return i;
    }
    return -1;
}

/** A name in 'width' with its start and its last word ('메인 마이크 콘덴서 왼쪽' -> '메인 마이크 콘… 왼쪽'): names that
    differ only at the end still look different. One word: its start and its last characters. */
inline juce::String middleText (const juce::Font& font, const juce::String& name, int width)
{
    const auto trimmed = name.trim();
    if (fits (font, trimmed, width))
        return trimmed;

    const auto dots = ko ("…");
    const int space = trimmed.lastIndexOfChar (' ');
    auto tail = space > 0 ? trimmed.substring (space) : trimmed.getLastCharacters (juce::jmax (1, trimmed.length() / 3));
    while (tail.length() > 1 && ! fits (font, dots + tail, width))
        tail = tail.substring (1);

    auto head = trimmed.dropLastCharacters (tail.length());
    while (head.isNotEmpty() && ! fits (font, head.trimEnd() + dots + tail, width))
        head = head.dropLastCharacters (1);
    return head.trimEnd() + dots + tail;
}

/** '3-4' of an output pair as the main window's pickers write it ('3-4  Out 3', or '3-4' alone); empty for any other
    value ('기본'). */
inline juce::String pairOf (const juce::String& value)
{
    const auto pair = value.upToFirstOccurrenceOf ("  ", false, false);
    return pair.contains ("-") && pair.containsOnly ("0123456789-") ? pair : juce::String();
}

/** An output pair in 'width' (녹음 모니터, review 2026-12-10: the pair is what tells two outputs apart): the channel's
    name gives way first - shortened at its end, then left out - and nothing is left when not even the pair fits (the
    button's tooltip has it whole). Anything else ('기본') as middleText(). */
inline juce::String pairValueText (const juce::Font& font, const juce::String& value, int width)
{
    if (fits (font, value, width))
        return value;

    const auto pair = pairOf (value);
    if (pair.isEmpty())
        return middleText (font, value, width);

    const auto name = value.fromFirstOccurrenceOf ("  ", false, false);
    for (int keep = name.length() - 1; keep >= 3; --keep)
        if (const auto shortened = pair + "  " + name.substring (0, keep).trimEnd() + ko ("…"); fits (font, shortened, width))
            return shortened;
    return fits (font, pair, width) ? pair : juce::String();
}

/** Whether 'value' keeps what tells it apart in 'width': an output pair its number, anything else ('기본') every letter. */
inline bool keyPartFits (const juce::Font& font, const juce::String& value, int width)
{
    const auto pair = pairOf (value);
    return fits (font, pair.isEmpty() ? value : pair, width);
}

/** A path in 'width': the drive, then as many of the last folders as fit, '…' between (RecordingWindow.cpp's rule, so
    the windows shorten a path alike). A last name too long by itself keeps its start and its last word. */
inline juce::String folderText (const juce::Font& font, const juce::String& path, int width)
{
    const auto fitting = [&] (const juce::String& s) { return fits (font, s, width); };
    if (fitting (path))
        return path;

    const int first = path.indexOfAnyOf ("\\/"), last = path.lastIndexOfAnyOf ("\\/");
    if (first < 0)
        return ellipsisedText (font, path, width);
    const auto dots = ko ("…");

    // A last name too long by itself keeps its last word and extension, not only its start - a file deep down or a
    // file or folder right under the drive: 'C:\…\방송 녹음 아주 긴… 세션.lmrec', 'D:\방송 녹음 아주 긴… 세션.lmrec'
    const auto withLastName = [&] (const juce::String& start, const juce::String& orElse)
    {
        const int room = width - juce::GlyphArrangement::getStringWidthInt (font, start);
        return room > 0 ? start + middleText (font, path.substring (last + 1), room) : ellipsisedText (font, orElse, width);
    };
    if (first == last)
        return withLastName (path.substring (0, first + 1), path);

    auto prefix = path.substring (0, first + 1);
    auto suffix = path.substring (last);
    if (! fitting (prefix + dots + suffix))
        return withLastName (prefix + dots + path.substring (last, last + 1), prefix + dots + suffix);

    const int next = path.indexOfAnyOf ("\\/", first + 1);
    if (next < last && fitting (path.substring (0, next + 1) + dots + suffix))
        prefix = path.substring (0, next + 1);
    for (int end = last; end > prefix.length();)
    {
        const int previous = path.substring (0, end).lastIndexOfAnyOf ("\\/");
        if (previous < prefix.length() || ! fitting (prefix + dots + path.substring (previous)))
            break;
        suffix = path.substring (previous);
        end = previous;
    }
    return prefix + dots + suffix;
}

/** The start of 'text' that fits one line of 'width', broken after a word - or, when not even the first word fits
    (Japanese has no spaces), after the last character that fits. 'rest' gets the remainder. */
inline juce::String takeLine (const juce::Font& font, const juce::String& text, int width, juce::String& rest)
{
    if (fits (font, text, width))
    {
        rest.clear();
        return text;
    }

    int end = -1;
    for (int i = text.indexOfChar (' '); i > 0; i = text.indexOfChar (i + 1, ' '))
    {
        if (! fits (font, text.substring (0, i), width))
            break;
        end = i;
    }

    if (end < 0)
    {
        end = text.length() - 1;
        while (end > 1 && ! fits (font, text.substring (0, end), width))
            --end;
    }
    rest = text.substring (end).trimStart();
    return text.substring (0, end).trimEnd();
}

/** A message in at most two lines of 'width', never broken inside a word. A path at its end gets the second line to
    itself, shortened in the middle, and the reason keeps the first; text still too long ends in '…'. Line breaks in the
    message count as spaces. */
inline juce::String twoLines (const juce::Font& font, const juce::String& message, int width)
{
    auto flat = message.replaceCharacters ("\r\n", "  ").trim();
    while (flat.contains ("  "))
        flat = flat.replace ("  ", " ");
    if (flat.isEmpty() || width <= 0 || fits (font, flat, width))
        return flat;

    if (const int at = pathStart (flat); at >= 0)
    {
        const auto reason = flat.substring (0, at).trimEnd(), path = flat.substring (at);
        if (reason.isEmpty())
            return folderText (font, path, width);
        return ellipsisedText (font, reason, width) + "\n" + folderText (font, path, width);
    }

    juce::String rest;
    const auto first = takeLine (font, flat, width, rest);
    return rest.isEmpty() ? first : first + "\n" + ellipsisedText (font, rest, width);
}

/** A label whose text shows in at most two lines of its width (twoLines). getText() stays the whole message; the
    border is not used. */
class TwoLineMessage : public juce::Label
{
public:
    TwoLineMessage()
    {
        setBorderSize (juce::BorderSize<int> (0));
        setMinimumHorizontalScale (1.0f);
    }

    /** What it draws. */
    juce::String getShownText() const { return twoLines (getFont(), getText(), getWidth()); }

    /** The lines the text takes at 'width' (0 when there is none). */
    int linesAt (int width) const
    {
        const auto shown = twoLines (getFont(), getText(), width);
        return shown.isEmpty() ? 0 : 1 + shown.length() - shown.removeCharacters ("\n").length();
    }

    /** The height of 'lines' lines. */
    int heightFor (int lines) const { return (int) std::ceil (getFont().getHeight() * (float) lines); }

    void paint (juce::Graphics& g) override
    {
        g.setColour (findColour (textColourId).withMultipliedAlpha (isEnabled() ? 1.0f : 0.5f));
        g.setFont (getFont());
        g.drawFittedText (getShownText(), getLocalBounds(), getJustificationType(), 2, 1.0f);
    }
};

} // namespace gocue::livemix::studio::text
