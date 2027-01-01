#pragma once
#include <juce_gui_basics/juce_gui_basics.h>

namespace gocue::livemix
{
class MainComponent;

std::unique_ptr<juce::MenuBarModel> installMacCommands (MainComponent&, std::function<void (int)>);
bool macWindowIsShowing (const juce::Component&);
void activateMacWindow (juce::Component&);
}
