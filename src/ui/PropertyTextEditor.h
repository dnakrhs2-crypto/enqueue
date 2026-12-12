#pragma once

#include "app/ProjectDocument.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace gocue
{
// Keep the last displayed text, including its rounding. Enter, a row click and
// JUCE's queued focus-loss notification must consume the same edit only once.
class PropertyTextEditor final : public juce::TextEditor
{
public:
    void bind (ProjectDocument& doc, std::function<void()> commit, bool releaseOnReturn = true)
    {
        onFocusLost = [this, &doc, commit]
        {
            if (! doc.isReplacingModel() && takePendingEdit())
                commit();
        };
        onReturnKey = [this, releaseOnReturn]
        {
            commitPending();
            if (releaseOnReturn) giveAwayKeyboardFocus();
        };
        onEscapeKey = [this]
        {
            setText (syncedText, false);
            giveAwayKeyboardFocus();
        };
    }

    void commitPending() { if (onFocusLost) onFocusLost(); }
    void syncText (const juce::String& value) { setText (value, false); syncedText = value; }
    void showValue (const juce::String& value)
    {
        if (! hasKeyboardFocus (true) || getText() == syncedText)
            syncText (value);
    }
    bool takePendingEdit()
    {
        const bool changed = getText() != syncedText;
        syncedText = getText();
        return changed;
    }

private:
    void focusLost (FocusChangeType cause) override
    {
        commitPending();   // before the row click changes the selection
        TextEditor::focusLost (cause);
    }
    juce::String syncedText;
};
}
