#pragma once
#include <juce_core/juce_core.h>

namespace gocue::livemix
{
class LiveMixSettings;

class LoginItem
{
public:
    enum class Status { off, enabled, needsApproval, notFound };
    struct Location
    {
        juce::String bundle;
        bool diskImage = false;
        bool temporary() const { return diskImage || bundle.contains ("/AppTranslocation/"); }
    };

    virtual ~LoginItem() = default;
    static LoginItem& system();
    virtual Status status() const = 0;
    bool enabled() const { return status() == Status::enabled; }

    // Empty on success, otherwise the message for the settings window.
    juce::String setEnabled (LiveMixSettings&, bool);
    juce::String refreshAfterMove (LiveMixSettings&);

private:
    virtual Location location() const = 0;
    virtual juce::String changeRegistration (bool) = 0;
};
}
