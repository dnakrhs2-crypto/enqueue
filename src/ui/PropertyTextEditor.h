#pragma once

#include "app/ProjectDocument.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>

namespace gocue
{
// Keep the last displayed text, including its rounding. Enter, a row click and
// JUCE's queued focus-loss notification must consume the same edit only once.
class PropertyTextEditor final : public juce::TextEditor
{
public:
    enum class Format { text, integer, decimal, time };
    explicit PropertyTextEditor (Format f = Format::text) : format (f) {}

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
        const auto value = getText();
        if (value == syncedText)
            return false;
        if (format != Format::text && ! completeNumber (value.trim()))
        {
            setText (syncedText, false);
            return false;
        }
        syncedText = value;
        return true;
    }

private:
    // JUCE's numeric conversions accept empty input and numeric prefixes. Only
    // commit a whole number or time, before any clamping or destructive resize.
    bool completeNumber (juce::String value) const
    {
        if (format == Format::integer)
            return value.isNotEmpty() && value.containsOnly ("0123456789");

        if (format == Format::time)
        {
            const auto parts = juce::StringArray::fromTokens (value, ":", "");
            if (parts.isEmpty() || parts.size() > 3) return false;
            for (int i = 0; i < parts.size() - 1; ++i)
                if (parts[i].isEmpty() || ! parts[i].containsOnly ("0123456789")) return false;
            value = parts[parts.size() - 1];
        }
        else if (value.startsWithChar ('-') || value.startsWithChar ('+'))
            value = value.substring (1);

        return value.isNotEmpty() && value.containsOnly ("0123456789.") && ! value.endsWithChar ('.')
            && value.indexOfChar ('.') == value.lastIndexOfChar ('.') && std::isfinite (value.getDoubleValue());
    }

    void focusLost (FocusChangeType cause) override
    {
        commitPending();   // before the row click changes the selection
        TextEditor::focusLost (cause);
    }
    const Format format;
    juce::String syncedText;
};
}
