#pragma once

#include "StudioStyle.h"
#include "StudioText.h"

namespace gocue::livemix::studio
{

/** The mock's pt-button with a word (the 합방 choices, 내보내기): grey with a 1 px bevel, blue when it is the one chosen
    (setOn), dimmed while it cannot be used. It never takes the keyboard: Space stays the transport's. */
class PtTextButton : public juce::Button
{
public:
    explicit PtTextButton (const juce::String& text) : juce::Button (text) { setWantsKeyboardFocus (false); }

    void setOn (bool shouldBeOn)
    {
        if (on != shouldBeOn)
        {
            on = shouldBeOn;
            repaint();
        }
    }

    bool isOn() const noexcept { return on; }

    /** An icon in place of the word (트랙 크기's + and −); the word stays the button's name for screen readers. */
    void setIcon (const char* svg) { glyph = look::icon::path (svg); }

    static juce::Font font() { return look::words (12.0f); }

    /** The width its word needs with 'padding' on each side, frame included. */
    int widthFor (int padding) const
    {
        return juce::GlyphArrangement::getStringWidthInt (font(), getButtonText()) + 2 * padding + 2;
    }

    void paintButton (juce::Graphics& g, bool, bool down) override
    {
        using namespace look;
        const auto r = getLocalBounds();
        const bool off = ! isEnabled();
        const bool pressed = down && ! on && ! off;

        g.setColour (on ? ptOnFace : off ? ptOffFace : pressed ? ptFace.darker (0.18f) : ptFace);
        g.fillRect (r);

        if (on)
            bevel (g, r, ptOnTop, ptOnDark, ptOnDark, ptOnLeft);
        else if (pressed)
            bevel (g, r, ptDark, ptTop, ptTop, ptDark);
        else
            bevel (g, r, ptTop, ptDark, ptDark, ptLeft);

        const auto ink = on ? ptOnText : off ? ptOffText : ptText;
        if (! glyph.isEmpty())
        {
            icon::draw (g, glyph, r.toFloat().translated (0.0f, pressed ? 1.0f : 0.0f).withSizeKeepingCentre (12.0f, 12.0f),
                        ink, false);
            return;
        }
        g.setColour (ink);
        g.setFont (font());
        g.drawText (getButtonText(), r.translated (0, pressed ? 1 : 0), juce::Justification::centred, false);
    }

private:
    bool on = false;
    juce::Path glyph;
};

/** A pt-button that opens a menu (녹음 모니터): its value at the left and a caret at the right. A warning (the chosen
    output pair is not on this device) puts the warning triangle before the value; the value keeps the button's own
    ink, which the warning colour would not read on. In a narrow bar an output pair's channel name gives way first,
    then the caret, so the pair (기본: the whole word) reads whole (review 2026-12-10: '3-4  OUT 2' read '… 2'). */
class PtMenuButton : public juce::Button
{
public:
    PtMenuButton() : juce::Button ({}) { setWantsKeyboardFocus (false); }

    void setValue (const juce::String& newValue, bool isWarning)
    {
        if (newValue != value || isWarning != warning)
        {
            value = newValue;
            warning = isWarning;
            repaint();
        }
    }

    const juce::String& getValue() const noexcept { return value; }
    bool isWarning() const noexcept { return warning; }

    /** The words the button shows at its size, and whether its caret is drawn there. */
    juce::String getShownValue() const { return text::pairValueText (PtTextButton::font(), value, boxes().words.getWidth()); }
    bool showsCaret() const { return ! boxes().caret.isEmpty(); }

    void paintButton (juce::Graphics& g, bool, bool down) override
    {
        using namespace look;
        const auto r = getLocalBounds();
        const bool off = ! isEnabled();
        const bool pressed = down && ! off;

        g.setColour (off ? ptOffFace : pressed ? ptFace.darker (0.18f) : ptFace);
        g.fillRect (r);
        if (pressed)
            bevel (g, r, ptDark, ptTop, ptTop, ptDark);
        else
            bevel (g, r, ptTop, ptDark, ptDark, ptLeft);

        const auto ink = off ? ptOffText : ptText;
        const auto b = boxes();
        const auto sunk = [pressed] (juce::Rectangle<int> box) { return box.translated (0, pressed ? 1 : 0); };
        if (! b.caret.isEmpty())
            icon::draw (g, caret, sunk (b.caret).toFloat().withSizeKeepingCentre (12.0f, 12.0f), ink, true);
        if (warning)
            icon::draw (g, alert, sunk (b.alert).toFloat().withSizeKeepingCentre (14.0f, 14.0f),
                        off ? ptOffText : warningText, false);

        g.setColour (ink);
        g.setFont (PtTextButton::font());
        g.drawText (text::pairValueText (PtTextButton::font(), value, b.words.getWidth()), sunk (b.words),
                    juce::Justification::centredLeft, false);
    }

private:
    struct Boxes { juce::Rectangle<int> alert, caret, words; };

    /** Where the triangle, the caret and the words go at this size: the caret's box is empty when only its room lets
        the pair (기본: the whole word) read whole. */
    Boxes boxes() const
    {
        Boxes b;
        auto inside = getLocalBounds().reduced (9, 0);
        if (warning)
        {
            b.alert = inside.removeFromLeft (14);
            inside.removeFromLeft (5);
        }
        const auto font = PtTextButton::font();
        if (text::keyPartFits (font, value, inside.getWidth() - 12 - 6) || ! text::keyPartFits (font, value, inside.getWidth()))
        {
            b.caret = inside.removeFromRight (12);
            inside.removeFromRight (6);
        }
        b.words = inside;
        return b;
    }

    juce::String value;
    bool warning = false;
    const juce::Path caret = look::icon::path (look::icon::caretDown), alert = look::icon::path (look::icon::alertTriangle);
};

/** ■ ▶ ●: the mock's transport buttons. ▶ shows sunk while playing, ● red while recording. */
class TransportButton : public juce::Button
{
public:
    enum class Kind { stop, play, record };

    explicit TransportButton (Kind k)
        : juce::Button ({}), kind (k),
          glyph (look::icon::path (k == Kind::stop ? look::icon::stop : k == Kind::play ? look::icon::play : look::icon::record))
    {
        setWantsKeyboardFocus (false);
    }

    void setLit (bool shouldBeLit)
    {
        if (lit != shouldBeLit)
        {
            lit = shouldBeLit;
            repaint();
        }
    }

    void paintButton (juce::Graphics& g, bool, bool down) override
    {
        using namespace look;
        const auto r = getLocalBounds();
        auto colour = kind == Kind::stop ? stopIcon : kind == Kind::play ? playIcon : recordIcon;

        if (lit && kind == Kind::record)
        {
            g.setGradientFill (juce::ColourGradient (recordOnTop, 0.0f, (float) r.getY(),
                                                     recordOnBottom, 0.0f, (float) r.getY() + (float) r.getHeight() * 0.55f, false));
            g.fillRect (r);
            bevel (g, r, recordOnLight, recordOnDark, recordOnDark, recordOnLight);
            colour = recordOnIcon;
        }
        else if ((lit && kind == Kind::play) || down)
        {
            g.setColour (playOnFace);
            g.fillRect (r);
            bevel (g, r, playOnDark, playOnLight, playOnLight, playOnDark);
        }
        else
        {
            g.setColour (transportFace);
            g.fillRect (r);
            bevel (g, r, ptTop, ptDark, ptDark, ptLeft);
        }

        icon::draw (g, glyph, r.toFloat().withSizeKeepingCentre (18.0f, 18.0f), colour, false);
    }

private:
    Kind kind;
    juce::Path glyph;
    bool lit = false;
};

/** Under ▶ (gom 2026-12-09, the B mock): where the playhead goes when playback stops. Lit blue, the default: back to
    where playing started; grey: where it stopped. A take always leaves it at the take's end. */
class ReturnButton : public juce::Button
{
public:
    ReturnButton() : juce::Button ({}), glyph (look::icon::path (look::icon::repeat))
    {
        setClickingTogglesState (true);
        setWantsKeyboardFocus (false);
    }

    void paintButton (juce::Graphics& g, bool, bool down) override
    {
        using namespace look;
        const auto r = getLocalBounds();
        const bool on = getToggleState();

        if (down)
        {
            g.setColour (playOnFace);
            g.fillRect (r);
            bevel (g, r, playOnDark, playOnLight, playOnLight, playOnDark);
        }
        else if (on)
        {
            g.setColour (ptOnFace);
            g.fillRect (r);
            bevel (g, r, ptOnTop, ptOnDark, ptOnDark, ptOnLeft);
        }
        else
        {
            g.setColour (transportFace);
            g.fillRect (r);
            bevel (g, r, ptTop, ptDark, ptDark, ptLeft);
        }

        icon::draw (g, glyph, r.toFloat().withSizeKeepingCentre (18.0f, 18.0f), on ? ptOnText : ptOffText, false);
    }

private:
    juce::Path glyph;
};

/** ◀ ▶ − + and the waveform's two sizes in the bottom bar (19 x 17); the icon dims when it can go no further. */
class BarIconButton : public juce::Button
{
public:
    BarIconButton (const char* svg, bool filledIcon) : BarIconButton (look::icon::path (svg), filledIcon) {}

    BarIconButton (juce::Path icon24, bool filledIcon)
        : juce::Button ({}), glyph (std::move (icon24)), filled (filledIcon)
    {
        setWantsKeyboardFocus (false);
    }

    void paintButton (juce::Graphics& g, bool, bool down) override
    {
        using namespace look;
        const auto r = getLocalBounds();
        g.setColour (down ? bottomButton.darker (0.3f) : bottomButton);
        g.fillRect (r);

        if (down)
            bevel (g, r, bottomDark, bottomLight, bottomLight, bottomDark);
        else
            bevel (g, r, bottomLight, bottomDark, bottomDark, bottomLight);

        icon::draw (g, glyph, r.toFloat().withSizeKeepingCentre (11.0f, 11.0f),
                    isEnabled() ? bottomIcon : bottomIcon.withAlpha (0.4f), filled);
    }

private:
    juce::Path glyph;
    bool filled;
};

} // namespace gocue::livemix::studio
