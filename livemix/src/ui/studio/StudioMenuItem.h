#pragma once

#include "Localisation.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>

namespace gocue::livemix::studio
{

/** The menu bar's [레코딩] (gom 2026-12-09: "레코딩 버튼은 프로그램 상단에 도움말 옆에 … 그거 누르면 별도의 레코딩창이
    나오게") and the 레코딩 window's [오디오 불러오기]: drawn by the look and feel as one more menu bar item, right after
    the last menu, a press calling onClick - [오디오 불러오기] opens its dialog at once, [레코딩] drops its own menu
    (gom 12/10), lit as the bar's items are while their menu is open. A component of its own on top of the bar: the
    bar's own items open the model's menus, and an empty one would leave the bar believing a menu is open. */
class StudioMenuItem : public juce::Component
{
public:
    StudioMenuItem (juce::MenuBarComponent& bar, const juce::String& label, const juce::String& id) : menuBar (bar)
    {
        setComponentID (id);
        setTitle (label);
        setMouseCursor (juce::MouseCursor::NormalCursor);
    }

    std::function<void()> onClick;

    /** A menu of its own hangs from it (MainComponent's [레코딩]): lit until that closes. */
    void setMenuOpen (bool open)
    {
        menuOpen = open;
        repaint();
    }
    bool isMenuOpen() const noexcept { return menuOpen; }

    /** Right after the bar's menus ('names', the model's), as wide as the bar would make a sixth item. */
    void placeAfter (const juce::StringArray& names)
    {
        auto& lf = menuBar.getLookAndFeel();
        int x = 0;
        for (int i = 0; i < names.size(); ++i)
            x += lf.getMenuBarItemWidth (menuBar, i, names[i]);
        const auto bar = menuBar.getBounds();
        setBounds (bar.getX() + x, bar.getY(), lf.getMenuBarItemWidth (menuBar, names.size(), getTitle()), bar.getHeight());
    }

    void paint (juce::Graphics& g) override
    {
        getLookAndFeel().drawMenuBarItem (g, getWidth(), getHeight(), 0, getTitle(), isMouseOver() || held || menuOpen,
                                          held || menuOpen, isMouseOver(), menuBar);
    }

    void mouseEnter (const juce::MouseEvent&) override { repaint(); }
    void mouseExit (const juce::MouseEvent&) override { repaint(); }

    void mouseDown (const juce::MouseEvent&) override
    {
        held = true;   // a menu opens on the press: so does this
        repaint();
        if (onClick)
            onClick();
    }

    void mouseUp (const juce::MouseEvent&) override
    {
        held = false;
        repaint();
    }

private:
    juce::MenuBarComponent& menuBar;
    bool held = false, menuOpen = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StudioMenuItem)
};

} // namespace gocue::livemix::studio
